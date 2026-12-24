#ifndef PL_HPWL_GRADIENT_CU_HPP
#define PL_HPWL_GRADIENT_CU_HPP

// hpwl_gradient_CU -- the WA-wirelength gradient per node (and the total HPWL as a by-product) from
// the static pin-record stream, one axis per call, for a design split into chunks of at most
// SLOT_CAPACITY on-chip slots (one chunk when it fits). Same math as sw_only
// computeHpwlPartials_CPU (Partials.cpp): exponents shifted by the net's bbox, exp from the host
// LUT exp(-d/gamma) with linear interpolation. Nets of 2..96 pins.
//
// Chunks. Every movable node has one OWNER chunk (packer rule C1). Each net is homed in one chunk;
// when it uses a node owned elsewhere, its chunk is a BORROWER of that node and keeps a copy of it
// in a BORROWED slot (a borrowed node, packer rule C7). A chunk's slots, low to high:
//
//     [0, first_private_slot)                    owned movable slots, every shared one among them (C8)
//     [first_private_slot, first_borrowed_slot)  owned movable slots no other chunk borrows
//     [first_borrowed_slot, first_fixed_slot)    borrowed rows: one block per owner it borrows from
//     [first_fixed_slot, num_slots)              fixed pins: position only, never a gradient
//
//   compute_pass   for each chunk: load all its positions (zeroing grad in the same pass), refresh
//                  macro pins, run the gradient beat loop, fold macro pins, and drain owned and
//                  borrowed gradients to grad_DDR
// The borrowed copies are exchanged around this CU, by iteration_update_CU (#47 B4 = A): its STEP
// writes every borrowed row's position before the call, and its COMBINE adds the borrowed rows'
// gradients into their owners after it. Here an owned slot's gradient is only its own chunk's part. Meow.
//
// The beat loop is three stages in a DATAFLOW region, joined by streams (hpwl_gradient/), fed by a
// two-port DDR fetch (record_fetch: alternate 4 KB blocks on two ports, merged back in order):
//   hpwl_CU     gather -> bbox trees -> each pin's net (max, min); HPWL total
//   wa_sums      per-pin exp terms (Dhar Fig. 5) -> four sum trees (Fig. 6/7)
//   wa_gradient  per-pin combiner (Fig. 8, eq. 4) -> merge -> scatter-add
//
// A macro pin is never a borrowed slot (packer rule C6): a chunk using a pin of a macro owned elsewhere
// holds the macro in its borrowed rows and the pin as a local slot. So each chunk refreshes its pins
// after receive and folds them in compute_pass, its borrowed macros included; a macro's
// gradient then crosses chunks like a cell's, and only cells and macros cross (#47). Meow.
//
// Brought together 2026-10-06 (#45) from vck5000/bring_up/: hpwl_gradient_computer_v2 (this top,
// renamed) and hpwl_gradient_computer (gradient_beat_loop), @ 41f2193. Meow.

#include "modules/hpwl_gradient/slot_arrays.hpp"
#include "modules/hpwl_gradient/slot_passes.hpp"
#include "modules/hpwl_gradient/record_gather.hpp"
#include "modules/hpwl_gradient/record_fetch.hpp"
#include "modules/hpwl_gradient/wa_gradient.hpp"   // includes wa_sums, hpwl_CU
#ifdef PL_WA_FIXED
#include "modules/hpwl_gradient/fixed_passes.hpp"  // the R24 build's converters and passes (wa_gamma_hw.hpp)
#endif

namespace plalgo {

// The record stream -> scatter-added gradient (and the chunk's total HPWL), against positions already
// resident in pos_URAM and a grad_URAM the caller has zeroed.
// Deadlock bound: B reads a large net's first beat, then blocks on net_bboxes until A has finished
// the net's last real beat; likewise C on net_sums. A writes the net's bbox `skew` pipeline states
// AFTER its beat write (the window tree sits between them), and a stalled pipeline stalls whole, so
// by the time the bbox write is reached A has pushed `skew` beats of the NEXT net too:
//     depth >= extent - 1 + skew      (extent <= MAX_NET_EXTENT, packer rule L8)
// Measured skew at 3.33 ns (csynth 2026-10-02): A 6 states (pin_beats @20, net_bboxes @26), B 7
// (sum_beats @37, net_sums @44). Co-sim confirms the formula on a net of extent 13: depth 19 passes,
// 18 deadlocks on sum_beats (cosim/cosim_depth.tcl). Depth 2*MAX_NET_EXTENT leaves 17 states of skew
// margin at no extra cost: above 16, HLS puts each beat FIFO in 29 BRAM18, the same at 19 and 32.
// The per-net streams only absorb how many nets a stage runs ahead of the next. Meow.
#ifndef PL_BEAT_FIFO_DEPTH
#define PL_BEAT_FIFO_DEPTH (2 * pinrec::MAX_NET_EXTENT)   // override (-D) only for the co-sim depth sweep
#endif
constexpr int BEAT_FIFO_DEPTH = PL_BEAT_FIFO_DEPTH;

#ifndef PL_WA_FIXED   // the float CU, the default build; the R24 fixed-point build is at the end of this file. Meow.

#ifdef PL_HPWL_COUNTERS
// gradient_beat_loop with a stream_probe on each of its three streams: same stages, deeper FIFOs, so the
// deadlock bound above holds. The records probe's starved count is the two-port fetch falling behind. Meow.
static void gradient_beat_loop(hls::burst_maxi<pinrec::RecordBeat> records_a_DDR,
                               hls::burst_maxi<pinrec::RecordBeat> records_b_DDR, int first_beat, int num_beats,
                               const int group_end_REG[pinrec::NUM_GROUP_ENDS],
                               const float pos_URAM[pinrec::BANKS][ROWS_PER_BANK],
                               const float offset_BRAM[pinrec::LANES][OFFSET_TABLE_MAX],
                               const LutPair lut_BRAM[EXP_LOOKUPS][GRAD_LUT_MAX], int lut_size,
                               float inv_lut_step, float inv_gamma,
                               float grad_URAM[pinrec::BANKS][ROWS_PER_BANK], int first_fixed_slot,
                               int offset_bits, int64_t& chunk_hpwl_fixed, hls::stream<CounterMark>& marks) {
#pragma HLS DATAFLOW
    hls::stream<pinrec::RecordBeat> a_beats, b_beats;
#pragma HLS STREAM variable=a_beats depth=RECORD_PORT_FIFO_BEATS
#pragma HLS STREAM variable=b_beats depth=RECORD_PORT_FIFO_BEATS
#pragma HLS BIND_STORAGE variable=a_beats type=fifo impl=bram
#pragma HLS BIND_STORAGE variable=b_beats type=fifo impl=bram
    hls::stream<pinrec::RecordBeat> ddr_beats, record_beats;
    hls::stream<PinBeat> stage_a_beats, pin_beats;
    hls::stream<SumBeat> stage_b_beats, sum_beats;
    hls::stream<NetBbox> net_bboxes;
    hls::stream<NetSum>  net_sums;
    hls::stream<ProbeCounts> records_counts, pins_counts, sums_counts;
#pragma HLS STREAM variable=ddr_beats depth=4
#pragma HLS STREAM variable=record_beats depth=4
#pragma HLS STREAM variable=stage_a_beats depth=4
#pragma HLS STREAM variable=pin_beats depth=BEAT_FIFO_DEPTH
#pragma HLS STREAM variable=stage_b_beats depth=4
#pragma HLS STREAM variable=sum_beats depth=BEAT_FIFO_DEPTH
#pragma HLS STREAM variable=net_bboxes depth=16
#pragma HLS STREAM variable=net_sums depth=16

    read_record_blocks(records_a_DDR, first_beat, num_beats, 0, a_beats);   // record_fetch.hpp
    read_record_blocks(records_b_DDR, first_beat, num_beats, 1, b_beats);
    merge_record_blocks(a_beats, b_beats, first_beat, num_beats, ddr_beats);
    stream_probe(ddr_beats, record_beats, num_beats, records_counts);
    hpwl_CU(record_beats, num_beats, group_end_REG, pos_URAM, offset_BRAM, offset_bits,
            stage_a_beats, net_bboxes, chunk_hpwl_fixed);
    stream_probe(stage_a_beats, pin_beats, num_beats, pins_counts);
    wa_sums(pin_beats, net_bboxes, num_beats, lut_BRAM, lut_size, inv_lut_step, stage_b_beats, net_sums);
    stream_probe(stage_b_beats, sum_beats, num_beats, sums_counts);
    wa_gradient(sum_beats, net_sums, num_beats, inv_gamma, grad_URAM, first_fixed_slot);
    report_probes(records_counts, pins_counts, sums_counts, marks);
}
#else
static void gradient_beat_loop(hls::burst_maxi<pinrec::RecordBeat> records_a_DDR,
                               hls::burst_maxi<pinrec::RecordBeat> records_b_DDR, int first_beat, int num_beats,
                               const int group_end_REG[pinrec::NUM_GROUP_ENDS],
                               const float pos_URAM[pinrec::BANKS][ROWS_PER_BANK],
                               const float offset_BRAM[pinrec::LANES][OFFSET_TABLE_MAX],
                               const LutPair lut_BRAM[EXP_LOOKUPS][GRAD_LUT_MAX], int lut_size,
                               float inv_lut_step, float inv_gamma,
                               float grad_URAM[pinrec::BANKS][ROWS_PER_BANK], int first_fixed_slot,
                               int offset_bits, int64_t& chunk_hpwl_fixed) {
#pragma HLS DATAFLOW // the two-port fetch and three stages working simultaneously, joined by streams
    hls::stream<pinrec::RecordBeat> a_beats, b_beats;   // each port's blocks, to the merge
#pragma HLS STREAM variable=a_beats depth=RECORD_PORT_FIFO_BEATS
#pragma HLS STREAM variable=b_beats depth=RECORD_PORT_FIFO_BEATS
#pragma HLS BIND_STORAGE variable=a_beats type=fifo impl=bram
#pragma HLS BIND_STORAGE variable=b_beats type=fifo impl=bram
    hls::stream<pinrec::RecordBeat> record_beats;   // the merged beats, in buffer order, to Stage A
#pragma HLS STREAM variable=record_beats depth=4
    hls::stream<PinBeat> pin_beats;  // stream between Stage A (hpwl_CU) and Stage B (wa_sums)
    hls::stream<SumBeat> sum_beats;  // stream between Stage B (wa_sums) and Stage C (wa_gradient)
    hls::stream<NetBbox> net_bboxes; // A -> B, one per large net
    hls::stream<NetSum>  net_sums;   // B -> C, one per large net
#pragma HLS STREAM variable=pin_beats depth=BEAT_FIFO_DEPTH
#pragma HLS STREAM variable=sum_beats depth=BEAT_FIFO_DEPTH
#pragma HLS STREAM variable=net_bboxes depth=16
#pragma HLS STREAM variable=net_sums depth=16

    // Records from DDR: ports A and B read alternate 4 KB blocks, the merge puts them back in order
    read_record_blocks(records_a_DDR, first_beat, num_beats, 0, a_beats);   // record_fetch.hpp
    read_record_blocks(records_b_DDR, first_beat, num_beats, 1, b_beats);
    merge_record_blocks(a_beats, b_beats, first_beat, num_beats, record_beats);

    // Stage A: read record beats, gather positions from pos_URAM, compute each pin's bbox, sum the nets' HPWL
    hpwl_CU(record_beats, num_beats, group_end_REG, pos_URAM, offset_BRAM, offset_bits,   // hpwl_CU.hpp
            pin_beats, net_bboxes, chunk_hpwl_fixed);

    // Stage B: read each pin's bbox, compute its exp terms, write four sum trees to sum_beats
    wa_sums(pin_beats, net_bboxes, num_beats, lut_BRAM, lut_size, inv_lut_step, sum_beats, net_sums);   // wa_sums.hpp

    // Stage C: read each pin's sum trees, compute its gradient, scatter-add results into grad_URAM
    wa_gradient(sum_beats, net_sums, num_beats, inv_gamma, grad_URAM, first_fixed_slot);   // wa_gradient.hpp
}
#endif // PL_HPWL_COUNTERS

// The axis picks pos_y / grad_y over pos_x / grad_x: in the unified top (pl/src/top.cpp) they are
// iteration_update_CU's own per-axis ports, so one instance serves both axes without aliasing a buffer. Meow.
static void hpwl_gradient_CU(
        int                             axis,
        const pinrec::ChunkDesc*        chunks_DDR,        // [num_chunks]
        const int32_t*                  group_ends_DDR,  // [num_chunks * NUM_GROUP_ENDS]
        int                             num_chunks,
        hls::burst_maxi<pinrec::RecordBeat> records_a_DDR, // every chunk's stream, concatenated, this axis
        hls::burst_maxi<pinrec::RecordBeat> records_b_DDR, // the SAME buffer, on a second port (record_fetch.hpp)
        const pinrec::SlotBeat*         pos_x_DDR,         // every chunk's slot-major positions, borrowed rows already sent
        const pinrec::SlotBeat*         pos_y_DDR,
        const pinrec::MacroBeat*        macro_beats_DDR,   // every chunk's refresh / fold beats, this axis
        const pinrec::SlotBeat*         macro_offsets_DDR, // beat for beat: the lanes' pin offsets, this axis
        const float*                    offset_table_DDR,  // [offset_table_size] shared by all chunks
        int                             offset_table_size,
        const float*                    exp_lut_DDR,       // [lut_size] exp(-t) table
        int                             lut_size,
        pinrec::SlotBeat*               grad_x_DDR,        // same layout as pos_x_DDR; movable slots written
        pinrec::SlotBeat*               grad_y_DDR,
        int                             offset_bits,
        float                           inv_gamma,
        float                           inv_lut_step,
        int64_t&                        hpwl_total_fixed  // this axis, pinrec::hpwl_to_fixed units
        PL_MARKS_PARAM) {

    ONCHIP_ARRAY float pos_URAM[pinrec::BANKS][ROWS_PER_BANK];
#pragma HLS ARRAY_PARTITION variable=pos_URAM complete dim=1
#pragma HLS BIND_STORAGE variable=pos_URAM type=ram_2p impl=uram

    ONCHIP_ARRAY float grad_URAM[pinrec::BANKS][ROWS_PER_BANK];
#pragma HLS ARRAY_PARTITION variable=grad_URAM complete dim=1
#pragma HLS BIND_STORAGE variable=grad_URAM type=ram_2p impl=uram

    ONCHIP_ARRAY float offset_BRAM[pinrec::LANES][OFFSET_TABLE_MAX];
#pragma HLS ARRAY_PARTITION variable=offset_BRAM complete dim=1

    ONCHIP_ARRAY LutPair lut_BRAM[EXP_LOOKUPS][GRAD_LUT_MAX];
#pragma HLS ARRAY_PARTITION variable=lut_BRAM complete dim=1

    // control registers for the beat loop, loaded once per chunk
    int group_end_REG[pinrec::NUM_GROUP_ENDS];
#pragma HLS ARRAY_PARTITION variable=group_end_REG complete dim=0

    load_offset_table(offset_table_DDR, offset_table_size, offset_BRAM PL_MARKS_ARG);   // record_gather.hpp
    load_exp_lut(exp_lut_DDR, lut_size, lut_BRAM PL_MARKS_ARG);   // wa_sums.hpp

    int64_t hpwl_sum = 0;
    // For each chunk: load all its positions (owned, borrowed, fixed) into URAM, compute every one of
    // its nets' gradient contributions, and write its owned and borrowed gradients to DDR, where
    // iteration_update_CU's COMBINE picks up the borrowed ones. Meow.
compute_pass:
    for (int k = 0; k < num_chunks; k++) {
        const pinrec::ChunkDesc desc = chunks_DDR[k];
        const int movable_slot_beats = desc.first_fixed_slot / pinrec::LANES;
        int64_t chunk_hpwl_fixed;
        if (axis) load_pos_zero_grad(pos_y_DDR + desc.slot_beat_offset, desc.num_slot_beats, movable_slot_beats,   // slot_arrays.hpp
                                     pos_URAM, grad_URAM PL_MARKS_ARG);
        else      load_pos_zero_grad(pos_x_DDR + desc.slot_beat_offset, desc.num_slot_beats, movable_slot_beats,
                                     pos_URAM, grad_URAM PL_MARKS_ARG);
        refresh_macro_pins(macro_beats_DDR + desc.macro_beat_offset, macro_offsets_DDR + desc.macro_beat_offset, desc.num_macro_beats, pos_URAM PL_MARKS_ARG);   // slot_arrays.hpp; borrowed macros arrived with the borrowed rows (C6)
        load_group_ends(group_ends_DDR + k * pinrec::NUM_GROUP_ENDS, group_end_REG PL_MARKS_ARG);   // record_gather.hpp
        gradient_beat_loop(records_a_DDR, records_b_DDR, desc.record_beat_offset, desc.num_beats, group_end_REG, pos_URAM,   // this file
                           offset_BRAM, lut_BRAM, lut_size, inv_lut_step, inv_gamma, grad_URAM,
                           desc.first_fixed_slot, offset_bits, chunk_hpwl_fixed PL_MARKS_ARG);
        hpwl_sum += chunk_hpwl_fixed;
        // pos_URAM is passed as the fold's scratch accumulator: positions are dead once the beat loop is done. Meow.
        fold_macro_pins(macro_beats_DDR + desc.macro_beat_offset, desc.num_macro_beats, grad_URAM, pos_URAM PL_MARKS_ARG);   // slot_arrays.hpp
        if (axis) drain_slot_array(grad_URAM, movable_slot_beats, grad_y_DDR + desc.slot_beat_offset PL_MARKS_ARG);   // slot_arrays.hpp
        else      drain_slot_array(grad_URAM, movable_slot_beats, grad_x_DDR + desc.slot_beat_offset PL_MARKS_ARG);
    }
    hpwl_total_fixed = hpwl_sum;
#ifdef PL_HPWL_COUNTERS
    marks.write(CounterMark{MARK_DONE, 0});
#endif
}

// One axis's buffers: the standalone top and the checks, which run the axes as separate calls. Meow.
static void hpwl_gradient_CU(
        const pinrec::ChunkDesc* chunks_DDR, const int32_t* group_ends_DDR, int num_chunks,
        hls::burst_maxi<pinrec::RecordBeat> records_a_DDR, hls::burst_maxi<pinrec::RecordBeat> records_b_DDR,
        const pinrec::SlotBeat* pos_DDR, const pinrec::MacroBeat* macro_beats_DDR, const pinrec::SlotBeat* macro_offsets_DDR,
        const float* offset_table_DDR, int offset_table_size, const float* exp_lut_DDR, int lut_size,
        pinrec::SlotBeat* grad_DDR, int offset_bits, float inv_gamma, float inv_lut_step, int64_t& hpwl_total_fixed
        PL_MARKS_PARAM) {
#pragma HLS INLINE
    hpwl_gradient_CU(0, chunks_DDR, group_ends_DDR, num_chunks, records_a_DDR, records_b_DDR, pos_DDR, pos_DDR, macro_beats_DDR,
                     macro_offsets_DDR, offset_table_DDR, offset_table_size, exp_lut_DDR, lut_size, grad_DDR, grad_DDR,
                     offset_bits, inv_gamma, inv_lut_step, hpwl_total_fixed PL_MARKS_ARG);
}

#else // PL_WA_FIXED
// The R24 fixed-point CU (#45; the registered divergence, CLAUDE.md): the same passes, chunk loop and
// three-stage beat loop as the float build, on integers. Golden: sw_flat with wa_arith = "fixed" and the
// R24 wa_widths (placer/wa_fixed.cpp), bit for bit. The format boundaries are in fixed_passes.hpp; the
// host's inputs (static tables in fixed, per-iteration scalars) come from host/sw_flat/wa_fixed_device.hpp.
// Its DDR ports and record stream are the float build's: offset_table and exp_lut carry integers. Meow.
#ifdef PL_HPWL_COUNTERS
#error "PL_HPWL_COUNTERS is not built for PL_WA_FIXED"
#endif

static void gradient_beat_loop(hls::burst_maxi<pinrec::RecordBeat> records_a_DDR,
                               hls::burst_maxi<pinrec::RecordBeat> records_b_DDR, int first_beat, int num_beats,
                               const int group_end_REG[pinrec::NUM_GROUP_ENDS],
                               const slot_word_t pos_URAM[pinrec::BANKS][ROWS_PER_BANK],
                               const pos_q_t offset_BRAM[pinrec::LANES][OFFSET_TABLE_MAX],
                               const hpwlfx::LutPairQ<R24Cfg> lut_BRAM[EXP_LOOKUPS][GRAD_LUT_MAX],
                               const hpwlfx::RecipSeedQ<R24Cfg> seed_ROM[RECIP_COPIES][RECIP_CELLS],
                               hpwlfx::GammaScalars sc, slot_word_t grad_URAM[pinrec::BANKS][ROWS_PER_BANK],
                               int first_fixed_slot, int offset_bits, int64_t& chunk_hpwl_q) {
#pragma HLS DATAFLOW // the two-port fetch and three stages working simultaneously, joined by streams
    hls::stream<pinrec::RecordBeat> a_beats, b_beats;   // each port's blocks, to the merge
#pragma HLS STREAM variable=a_beats depth=RECORD_PORT_FIFO_BEATS
#pragma HLS STREAM variable=b_beats depth=RECORD_PORT_FIFO_BEATS
#pragma HLS BIND_STORAGE variable=a_beats type=fifo impl=bram
#pragma HLS BIND_STORAGE variable=b_beats type=fifo impl=bram
    hls::stream<pinrec::RecordBeat> record_beats;   // the merged beats, in buffer order, to stage A
#pragma HLS STREAM variable=record_beats depth=4
    hls::stream<hpwlfx::PinBeatQ<hpwlfx::GPOS_BITS>> pin_beats;    // A -> B
    hls::stream<hpwlfx::GammaSumBeat<R24Cfg>> sum_beats;            // B -> C
    hls::stream<hpwlfx::NetBboxQ<hpwlfx::GPOS_BITS>> net_bboxes;   // A -> B, one per large net
    hls::stream<hpwlfx::GammaNetSum<R24Cfg>> net_sums;              // B -> C, one per large net
#pragma HLS STREAM variable=pin_beats depth=BEAT_FIFO_DEPTH
#pragma HLS STREAM variable=sum_beats depth=BEAT_FIFO_DEPTH
#pragma HLS STREAM variable=net_bboxes depth=16
#pragma HLS STREAM variable=net_sums depth=16

    read_record_blocks(records_a_DDR, first_beat, num_beats, 0, a_beats);   // record_fetch.hpp
    read_record_blocks(records_b_DDR, first_beat, num_beats, 1, b_beats);
    merge_record_blocks(a_beats, b_beats, first_beat, num_beats, record_beats);
    // Stage A: gather Q.P positions, each pin's net bbox, the nets' spans summed (fixed_beat.hpp)
    hpwlfx::stage_a_fixed<hpwlfx::GPOS_BITS, slot_word_t>(record_beats, num_beats, group_end_REG, pos_URAM, offset_BRAM,
                                                          offset_bits, pin_beats, net_bboxes, chunk_hpwl_q);
    // Stage B: LUT index, exp terms, the four sums (wa_gamma_hw.hpp)
    hpwlfx::stage_b_gamma<R24Cfg>(pin_beats, net_bboxes, num_beats, lut_BRAM, sc, sum_beats, net_sums);
    // Stage C: reciprocal, mean, combiner, merge, scatter-add (wa_gamma_hw.hpp)
    hpwlfx::stage_c_gamma<R24Cfg>(sum_beats, net_sums, num_beats, seed_ROM, grad_URAM, first_fixed_slot);
}

static void hpwl_gradient_CU(
        int                             axis,
        const pinrec::ChunkDesc*        chunks_DDR,
        const int32_t*                  group_ends_DDR,
        int                             num_chunks,
        hls::burst_maxi<pinrec::RecordBeat> records_a_DDR,
        hls::burst_maxi<pinrec::RecordBeat> records_b_DDR,
        const pinrec::SlotBeat*         pos_x_DDR,         // floats, except fixed-pin slots: the host's Q.P words
        const pinrec::SlotBeat*         pos_y_DDR,
        const pinrec::MacroBeat*        macro_beats_DDR,
        const pinrec::SlotBeat*         macro_offsets_DDR, // the lanes' pin offsets as Q.P words, this axis
        const int32_t*                  offset_table_DDR,  // [offset_table_size] Q.P
        int                             offset_table_size,
        const int32_t*                  exp_lut_DDR,       // [lut_size] round(exp(-0.05 i) 2^24)
        int                             lut_size,
        pinrec::SlotBeat*               grad_x_DDR,        // floats, as the float build
        pinrec::SlotBeat*               grad_y_DDR,
        int                             offset_bits,
        pinrec::WaFixedScalars          wa_scalars,
        int64_t&                        hpwl_total_fixed) {

    ONCHIP_ARRAY slot_word_t pos_URAM[pinrec::BANKS][ROWS_PER_BANK];
#pragma HLS ARRAY_PARTITION variable=pos_URAM complete dim=1
#if PL_SLOT_BITS == 32
// Two 32-bit words per 72-bit UltraScale+ URAM row: 256 URAM on the U55C, 512 without. Meow.
#pragma HLS ARRAY_RESHAPE variable=pos_URAM cyclic factor=2 dim=2
#endif
#pragma HLS BIND_STORAGE variable=pos_URAM type=ram_2p impl=uram

    ONCHIP_ARRAY slot_word_t grad_URAM[pinrec::BANKS][ROWS_PER_BANK];
#pragma HLS ARRAY_PARTITION variable=grad_URAM complete dim=1
#if PL_SLOT_BITS == 32
#pragma HLS ARRAY_RESHAPE variable=grad_URAM cyclic factor=2 dim=2
#endif
#pragma HLS BIND_STORAGE variable=grad_URAM type=ram_2p impl=uram

    ONCHIP_ARRAY pos_q_t offset_BRAM[pinrec::LANES][OFFSET_TABLE_MAX];
#pragma HLS ARRAY_PARTITION variable=offset_BRAM complete dim=1

    ONCHIP_ARRAY hpwlfx::LutPairQ<R24Cfg> lut_BRAM[EXP_LOOKUPS][GRAD_LUT_MAX];
#pragma HLS ARRAY_PARTITION variable=lut_BRAM complete dim=1

    ONCHIP_ARRAY hpwlfx::RecipSeedQ<R24Cfg> seed_ROM[RECIP_COPIES][RECIP_CELLS];
#pragma HLS ARRAY_PARTITION variable=seed_ROM complete dim=1

    int group_end_REG[pinrec::NUM_GROUP_ENDS];
#pragma HLS ARRAY_PARTITION variable=group_end_REG complete dim=0

    load_offset_table_fixed(offset_table_DDR, offset_table_size, offset_BRAM);   // fixed_passes.hpp
    load_exp_lut_fixed(exp_lut_DDR, lut_size, lut_BRAM);
    load_recip_seeds(seed_ROM);
    const hpwlfx::GammaScalars sc = {hpwlfx::mlo_t(wa_scalars.lut_mult_lo), wa_scalars.lut_shift, ap_uint<34>(wa_scalars.d_sat),
                                     wa_scalars.d_shift, lut_size};

    int64_t hpwl_sum = 0;   // Q.P: the chunks' spans, shifted to hpwl_to_fixed units once at the end
    // For each chunk, as the float build: positions in (converted), macro pins refreshed, the beat loop,
    // macro pins folded, owned and borrowed gradients out (converted). Meow.
compute_pass:
    for (int k = 0; k < num_chunks; k++) {
        const pinrec::ChunkDesc desc = chunks_DDR[k];
        const int movable_slot_beats = desc.first_fixed_slot / pinrec::LANES;
        int64_t chunk_hpwl_q;
        if (axis) load_pos_zero_grad_fixed(pos_y_DDR + desc.slot_beat_offset, desc.num_slot_beats, movable_slot_beats,
                                           wa_scalars.pos_frac, pos_URAM, grad_URAM);
        else      load_pos_zero_grad_fixed(pos_x_DDR + desc.slot_beat_offset, desc.num_slot_beats, movable_slot_beats,
                                           wa_scalars.pos_frac, pos_URAM, grad_URAM);
        refresh_macro_pins_fixed(macro_beats_DDR + desc.macro_beat_offset, macro_offsets_DDR + desc.macro_beat_offset,
                                 desc.num_macro_beats, pos_URAM);
        load_group_ends(group_ends_DDR + k * pinrec::NUM_GROUP_ENDS, group_end_REG);   // record_gather.hpp
        gradient_beat_loop(records_a_DDR, records_b_DDR, desc.record_beat_offset, desc.num_beats, group_end_REG, pos_URAM,
                           offset_BRAM, lut_BRAM, seed_ROM, sc, grad_URAM, desc.first_fixed_slot, offset_bits, chunk_hpwl_q);
        hpwl_sum += chunk_hpwl_q;
        fold_macro_pins_fixed(macro_beats_DDR + desc.macro_beat_offset, desc.num_macro_beats, grad_URAM, pos_URAM);
        if (axis) drain_grad_fixed(grad_URAM, movable_slot_beats, grad_y_DDR + desc.slot_beat_offset);
        else      drain_grad_fixed(grad_URAM, movable_slot_beats, grad_x_DDR + desc.slot_beat_offset);
    }
    // The model shifts each net's span by 24 - P before summing; a shift distributes over an exact sum. Meow.
    hpwl_total_fixed = hpwl_sum << (pinrec::HPWL_FRAC_BITS - wa_scalars.pos_frac);
}

// One axis's buffers: the standalone top and the checks. Meow.
static void hpwl_gradient_CU(
        const pinrec::ChunkDesc* chunks_DDR, const int32_t* group_ends_DDR, int num_chunks,
        hls::burst_maxi<pinrec::RecordBeat> records_a_DDR, hls::burst_maxi<pinrec::RecordBeat> records_b_DDR,
        const pinrec::SlotBeat* pos_DDR, const pinrec::MacroBeat* macro_beats_DDR, const pinrec::SlotBeat* macro_offsets_DDR,
        const int32_t* offset_table_DDR, int offset_table_size, const int32_t* exp_lut_DDR, int lut_size,
        pinrec::SlotBeat* grad_DDR, int offset_bits, pinrec::WaFixedScalars wa_scalars, int64_t& hpwl_total_fixed) {
#pragma HLS INLINE
    hpwl_gradient_CU(0, chunks_DDR, group_ends_DDR, num_chunks, records_a_DDR, records_b_DDR, pos_DDR, pos_DDR, macro_beats_DDR,
                     macro_offsets_DDR, offset_table_DDR, offset_table_size, exp_lut_DDR, lut_size, grad_DDR, grad_DDR,
                     offset_bits, wa_scalars, hpwl_total_fixed);
}
#endif // PL_WA_FIXED

} // namespace plalgo

#endif // PL_HPWL_GRADIENT_CU_HPP
