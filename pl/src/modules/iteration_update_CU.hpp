#ifndef PL_ITERATION_UPDATE_CU_HPP
#define PL_ITERATION_UPDATE_CU_HPP

// iteration_update_CU -- sw_flat's Placer::iteration_update (host/sw_flat/placer/placer.cpp) on the PL, in
// slot order, with #47's borrowed exchange folded in (B4 = A). Two calls per iteration, because the BB
// step length needs a sum over every slot before the first slot can step, and the host's schedule sits
// between (PLAN_45_iteration_update_CU_20261029.md):
//
//   UPDATE_COMBINE  merge_borrowed_gradients + combine_gradients + lipschitz_estimate's gradient sum, ONE
//                   AXIS per call (`axis`; Mark 2026-11-06, so each axis's force gather can stream into it).
//                   next_grad (owned) = WL gradient + each borrower's gradient for it - density force;
//                   that axis's norms = |P^-1 (g_next - g)|^2, |g_wl|_1, |g_density|_1, each summed over
//                   the slots of that axis alone (sw_flat combine = "per_axis"); combine_norm adds the two.
//   UPDATE_STEP     update_precond_weights + take_step after the host swapped the [current, next]
//                   buffers (that swap IS cache_state). inv_precond, next node / probe positions, and the
//                   new probe positions sent into every borrower's block; norms_out = |a1|_1, |a2|_1,
//                   |v_next - v|^2, step length. The third is the next STEP's BB numerator: STEP has both
//                   positions, so COMBINE reads no probe array (REPORT_45_update_traffic_20261102.md).
//
// norms is one buffer for all three calls: COMBINE x's three, COMBINE y's three, then STEP's four. With
// step_from_norms, STEP forms lipschitz_estimate's step from both COMBINEs' |P^-1 (g_next - g)|^2 and the
// previous STEP's |v_next - v|^2
// before it overwrites them, so the host's schedule need not wait for COMBINE (#44,
// PLAN_44_device_step_length_20261105.md).
//
// Both stream each chunk's OWNED beats [slot_beat_offset, + first_borrowed_slot / 16), then the filler
// tail, as segments of one loop; a lane is updated only if `movable` says it is OWNED or FILLER (row
// padding is not). The shared beats (below first_private_slot, C8) run beside the owner's fused op list
// (borrowed_exchange.hpp); a beat costs one cycle plus its extra ops. Every sum is slot_reduce.hpp's order,
// which sw_flat's `reductions = "lanes"` reproduces. The density force is an input until a force gather
// produces it (#48). Per-lane arithmetic is sw_flat's expression for expression: bit-exact by construction,
// held so by host/sw_flat/test/iteration_update_check.cpp. Meow.

#include "format/slot_constants.hpp"
#include "modules/iteration_update/bb_step.hpp"
#include "modules/iteration_update/borrowed_exchange.hpp"
#include "modules/iteration_update/slot_reduce.hpp"
#include "modules/hpwl_gradient/slot_arrays.hpp"   // ONCHIP_ARRAY

#include <cmath>
#ifndef PL_TIER1_STUB   // tier-1 harnesses supply an hls::stream stand-in (test/tier1_stub.hpp)
#include <hls_stream.h>
#endif

// Cycles per beat of the math loops (Mark, 2026-11-01). HLS shares every float unit over this many cycles:
// 640 -> 408 DSP at 2, and the three CUs fit the chip's 1,968 at 1,923. The arithmetic is unchanged. Meow.
#ifndef PL_UPDATE_BEAT_II
#define PL_UPDATE_BEAT_II 2
#endif

namespace plalgo {

enum UpdateMode { UPDATE_COMBINE = 0, UPDATE_STEP = 1 };

// Host -> device, UPDATE_STEP only. lambda_area_coef = precond_coef * density_weight, as sw_flat forms it.
// step_length is read only when step_from_norms is 0: initialization's steps, whose length the host estimates. Meow.
struct UpdateScalars {
    float step_length, momentum_coeff, lambda_area_coef;
    int   precond_enabled;
    int   step_from_norms;
};

// The norms buffer: COMBINE x writes [0, 3), COMBINE y [3, 6), STEP [6, 10). Meow.
constexpr int COMBINE_NORMS = 0, COMBINE_AXIS_NORMS = 3, STEP_NORMS = 6, NUM_NORMS = 10;
constexpr int NORM_GRAD = 0, NORM_GWL = 1, NORM_GDEN = 2;   // within one axis's COMBINE block
constexpr int NORM_POS = STEP_NORMS + 2;             // |v_next - v|^2
constexpr int NORM_STEP_LENGTH = STEP_NORMS + 3;     // the step STEP took

// A COMBINE norm over both axes: the x call's sum, then the y call's, as sw_flat adds them. The ONE place
// that order lives, for STEP and the host alike. Meow.
static float combine_norm(const float norms[NUM_NORMS], int k) {
    return norms[COMBINE_NORMS + k] + norms[COMBINE_NORMS + COMBINE_AXIS_NORMS + k];
}

// std::max(a, b) and std::clamp(v, lo, hi) as libstdc++ writes them, so a NaN goes where sw_flat's goes. Meow.
static float std_max(float a, float b) { return a < b ? b : a; }
static float std_clamp(float v, float lo, float hi) { return v < lo ? lo : (hi < v ? hi : v); }

struct Segment { int base, owned_beats, shared_beats, num_ops, op_offset; bool filler; };

static Segment segment_of(int seg, int num_chunks, const pinrec::ChunkDesc* chunks_DDR, const pinrec::FusedOwnerDesc& own,
                          int filler_beat_offset, int num_filler_beats, bool send) {
#pragma HLS INLINE
    Segment g;
    g.filler = seg == num_chunks;
    if (g.filler) { g.base = filler_beat_offset; g.owned_beats = num_filler_beats; g.shared_beats = 0; g.num_ops = 0; g.op_offset = 0; return g; }
    const pinrec::ChunkDesc desc = chunks_DDR[seg];
    g.base = desc.slot_beat_offset;
    g.owned_beats = desc.first_borrowed_slot / pinrec::LANES;
    g.shared_beats = desc.first_private_slot / pinrec::LANES;
    g.num_ops = send ? own.num_send_ops : own.num_merge_ops;
    g.op_offset = send ? own.send_op_offset : own.merge_op_offset;
    return g;
}

// One segment for the process that walks its op list. Meow.
struct OwnedSegment { Segment g; pinrec::FusedOwnerDesc own; };

// The beats one reader streams for a segment. Meow.
struct BeatRange { int base, num_beats; };

constexpr int READ_FIFO_DEPTH = 16;
constexpr int COMBINE_READERS = 6;   // movable, force, cur_grad, inv_precond, combine_stage, the combined writer
constexpr int STEP_READERS    = 9;   // movable, cur_node x/y, cur_probe x/y, cur_grad x/y, slot_words, step_stage

// Every process needs the segments, and chunks_DDR and owners_DDR have one reader in a dataflow region, so
// this reads them and hands each process its copy. Meow.
template <int NUM_READERS>
static void segment_source(int num_chunks, const pinrec::ChunkDesc* chunks_DDR, const pinrec::FusedOwnerDesc* owners_DDR,
                           int filler_beat_offset, int num_filler_beats, bool send,
                           hls::stream<OwnedSegment>& segments, hls::stream<BeatRange> ranges[NUM_READERS]) {
segment_source_loop:
    for (int seg = 0; seg <= num_chunks; seg++) {
        OwnedSegment out;
        out.own = seg < num_chunks ? owners_DDR[seg] : pinrec::FusedOwnerDesc{};
        out.g = segment_of(seg, num_chunks, chunks_DDR, out.own, filler_beat_offset, num_filler_beats, send);
        segments.write(out);
        const BeatRange range = {out.g.base, out.g.owned_beats};
        for (int r = 0; r < NUM_READERS; r++) {
#pragma HLS UNROLL
            ranges[r].write(range);
        }
    }
}

// A plain sequential loop in its own function is what lets HLS infer the burst (pl/synth/update_ports). Meow.
template <class T>
static void read_beat_range(const T* a_DDR, int base, int num_beats, hls::stream<T>& a_out) {
read_beat_range_loop:
    for (int b = 0; b < num_beats; b++) {
#pragma HLS LOOP_TRIPCOUNT max=65536
#pragma HLS PIPELINE II=1
        a_out.write(a_DDR[base + b]);
    }
}

// One array, in owned-beat order, ahead of the math: no array read here is written in the same call. Meow.
template <class T>
static void read_owned_beats(const T* a_DDR, int num_chunks, hls::stream<BeatRange>& ranges, hls::stream<T>& a_out) {
read_owned_beats_loop:
    for (int seg = 0; seg <= num_chunks; seg++) {
        const BeatRange range = ranges.read();
        read_beat_range(a_DDR, range.base, range.num_beats, a_out);
    }
}

// One axis's array: two plain loops, never a selected pointer, as hpwl_gradient_CU picks its axis. Meow.
template <class T>
static void read_axis_owned_beats(int axis, const T* x_DDR, const T* y_DDR, int num_chunks, hls::stream<BeatRange>& ranges,
                                  hls::stream<T>& a_out) {
    if (axis) read_owned_beats(y_DDR, num_chunks, ranges, a_out);
    else      read_owned_beats(x_DDR, num_chunks, ranges, a_out);
}

// The writer's mirror of read_beat_range: a sequential loop of its own, so the write bursts. Meow.
template <class T>
static void write_beat_range(T* a_DDR, int base, int num_beats, hls::stream<T>& a_in) {
write_beat_range_loop:
    for (int b = 0; b < num_beats; b++) {
#pragma HLS LOOP_TRIPCOUNT max=65536
#pragma HLS PIPELINE II=1
        a_DDR[base + b] = a_in.read();
    }
}

// One axis's owned beats back to DDR, in the order combine_stage produced them. Meow.
template <class T>
static void write_axis_owned_beats(int axis, T* x_DDR, T* y_DDR, int num_chunks, hls::stream<BeatRange>& ranges, hls::stream<T>& a_in) {
write_owned_beats_loop:
    for (int seg = 0; seg <= num_chunks; seg++) {
        const BeatRange range = ranges.read();
        if (axis) write_beat_range(y_DDR, range.base, range.num_beats, a_in);
        else      write_beat_range(x_DDR, range.base, range.num_beats, a_in);
    }
}

static void reset_exchange(int next_row_REG[MAX_BORROWERS][pinrec::BANKS], int beat_count_REG[MAX_BORROWERS],
                           bool held_REG[MAX_BORROWERS][pinrec::LANES]) {
#pragma HLS INLINE
    for (int s = 0; s < MAX_BORROWERS; s++) {
        beat_count_REG[s] = 0;
        for (int b = 0; b < pinrec::BANKS; b++) next_row_REG[s][b] = 0;
        for (int j = 0; j < pinrec::LANES; j++) held_REG[s][j] = false;
    }
}

// One owned or filler beat with its borrowed gradients merged in, on its way to the combine. Meow.
struct MergedBeat {
    pinrec::SlotBeat wl;   // this call's axis: WL gradient + every borrower's
};

// Stage 1: the exchange. Every chunk's fused merge ops beside its owned beats, then the fillers. The ring's
// helpers move both axis slots; this call fills slot 0 with its axis and leaves slot 1 at zero. Meow.
static void merge_stage(int axis, int num_chunks, hls::stream<OwnedSegment>& segments, const uint64_t* fused_ops_DDR,
                        const pinrec::SlotBeat* next_grad_x_DDR, const pinrec::SlotBeat* next_grad_y_DDR,
                        float ring_BRAM[MAX_BORROWERS][2][pinrec::BANKS][RING_ROWS], hls::stream<MergedBeat>& merged) {
    int next_row_REG[MAX_BORROWERS][pinrec::BANKS];
#pragma HLS ARRAY_PARTITION variable=next_row_REG complete dim=0
    int beat_count_REG[MAX_BORROWERS];
#pragma HLS ARRAY_PARTITION variable=beat_count_REG complete dim=0
    float addend_REG[MAX_BORROWERS][2][pinrec::LANES];
#pragma HLS ARRAY_PARTITION variable=addend_REG complete dim=0
    bool held_REG[MAX_BORROWERS][pinrec::LANES];
#pragma HLS ARRAY_PARTITION variable=held_REG complete dim=0

merge_segments:
    for (int seg = 0; seg <= num_chunks; seg++) {
        const OwnedSegment owned = segments.read();
        const pinrec::FusedOwnerDesc own = owned.own;
        const Segment g = owned.g;
        reset_exchange(next_row_REG, beat_count_REG, held_REG);
        int t = 0;
        // One op or one private beat per cycle. A beat is finished at its BOUNDARY op (private beats are
        // all boundary): its owner lanes then hold the WL gradient plus every borrowed one. Meow.
    merge_beats:
        for (int i = 0; i < g.num_ops + g.owned_beats - g.shared_beats; i++) {
#pragma HLS LOOP_TRIPCOUNT max=65536
#pragma HLS PIPELINE II=1
            // No DEPENDENCE on ring_BRAM: with it, 166 of 801 beats merged wrong in RTL (co-sim 2026-11-04). Meow.
            const FusedOp op = decode_fused_op(i < g.num_ops ? fused_ops_DDR[g.op_offset + i] : pinrec::FUSED_BOUNDARY);
            const int beat_addr = op.beat ? own.block_beat_offset[op.borrower] + beat_count_REG[op.borrower] : g.base + t;
            // One read site per array per cycle: a borrowed block's beat, or the owned beat's WL gradient. Meow.
            pinrec::SlotBeat grad_in[2];
            for (int j = 0; j < pinrec::LANES; j++) { grad_in[0].v[j] = 0.0f; grad_in[1].v[j] = 0.0f; }
            if (op.beat || (op.boundary && !g.filler)) {
                if (axis) grad_in[0] = next_grad_y_DDR[beat_addr];
                else      grad_in[0] = next_grad_x_DDR[beat_addr];
            }
            if (op.beat) merge_load_beat(op, grad_in, ring_BRAM, beat_count_REG);
            else         merge_group(op, ring_BRAM, next_row_REG, addend_REG, held_REG);
            if (op.boundary) {
                MergedBeat out;
                for (int j = 0; j < pinrec::LANES; j++) {
                    float add[MAX_BORROWERS];
                    bool held[MAX_BORROWERS];
                    for (int s = 0; s < MAX_BORROWERS; s++) {
                        add[s] = addend_REG[s][0][j];
                        held[s] = held_REG[s][j];
                        held_REG[s][j] = false;
                    }
                    out.wl.v[j] = merge_chain(grad_in[0].v[j], add, held);   // merge_borrowed_gradients
                }
                merged.write(out);
                t++;
            }
        }
    }
}

// Stage 2: combine_gradients and lipschitz_estimate's terms for this call's axis, per beat, and its three
// norms. The combined beats go to write_axis_owned_beats. Meow.
static void combine_stage(int num_chunks, hls::stream<BeatRange>& ranges, hls::stream<MergedBeat>& merged, hls::stream<uint16_t>& movable_in,
                          hls::stream<pinrec::SlotBeat>& force_in, hls::stream<pinrec::SlotBeat>& cur_grad_in,
                          hls::stream<pinrec::SlotBeat>& inv_precond_in, hls::stream<pinrec::SlotBeat>& combined_out,
                          float norms_out[COMBINE_AXIS_NORMS]) {
    SlotReducer grad_sum, gwl_sum, gden_sum;
#pragma HLS ARRAY_PARTITION variable=grad_sum.acc complete
#pragma HLS ARRAY_PARTITION variable=gwl_sum.acc complete
#pragma HLS ARRAY_PARTITION variable=gden_sum.acc complete
    grad_sum.clear(); gwl_sum.clear(); gden_sum.clear();

combine_segments:
    for (int seg = 0; seg <= num_chunks; seg++) {
        const BeatRange range = ranges.read();
        const bool filler = seg == num_chunks;
    combine_beats:
        for (int t = 0; t < range.num_beats; t++) {
#pragma HLS LOOP_TRIPCOUNT max=65536
#pragma HLS PIPELINE II=PL_UPDATE_BEAT_II
            const MergedBeat in = merged.read();
            const uint16_t movable = movable_in.read();
            const pinrec::SlotBeat force = force_in.read(), cur_grad = cur_grad_in.read();
            const pinrec::SlotBeat ipw = inv_precond_in.read();
            pinrec::SlotBeat out;
            float grad_terms[pinrec::LANES], gwl_terms[pinrec::LANES], gden_terms[pinrec::LANES];
#pragma HLS ARRAY_PARTITION variable=grad_terms complete
#pragma HLS ARRAY_PARTITION variable=gwl_terms complete
#pragma HLS ARRAY_PARTITION variable=gden_terms complete
            for (int j = 0; j < pinrec::LANES; j++) {
                const bool m = (movable >> j) & 1;
                const float wl = in.wl.v[j];
                // combine_gradients: the two L1 terms, then g -= electro. Meow.
                gwl_terms[j]  = m && !filler ? fabsf(wl) : 0.0f;
                gden_terms[j] = m ? fabsf(force.v[j]) : 0.0f;
                const float g = wl - force.v[j];
                out.v[j] = m ? g : wl;
                // lipschitz_estimate's gradient term. Meow.
                const float dg = ipw.v[j] * (g - cur_grad.v[j]);
                grad_terms[j] = m ? dg * dg : 0.0f;
            }
            combined_out.write(out);
            grad_sum.add_beat(grad_terms);
            gwl_sum.add_beat(gwl_terms);
            gden_sum.add_beat(gden_terms);
        }
    }
    norms_out[NORM_GRAD] = grad_sum.total();
    norms_out[NORM_GWL] = gwl_sum.total();
    norms_out[NORM_GDEN] = gden_sum.total();
}

// Two stages, because one loop holding both never finished scheduling (90 min, 2026-10-29). next_grad and
// combined are one DDR buffer under two arguments, so neither process both reads and writes one: the
// merge reads owned rows and borrowed blocks, the combine rewrites owned rows, and a beat is rewritten
// only after the merge has read it. Meow.
static void combine_pass(int axis, int num_chunks, const pinrec::ChunkDesc* chunks_DDR, const pinrec::FusedOwnerDesc* owners_DDR,
                         const uint64_t* fused_ops_DDR, int filler_beat_offset, int num_filler_beats,
                         const uint16_t* movable_DDR, const pinrec::SlotBeat* force_x_DDR, const pinrec::SlotBeat* force_y_DDR,
                         const pinrec::SlotBeat* cur_grad_x_DDR, const pinrec::SlotBeat* cur_grad_y_DDR,
                         const pinrec::SlotBeat* next_grad_x_DDR, const pinrec::SlotBeat* next_grad_y_DDR,
                         pinrec::SlotBeat* combined_x_DDR, pinrec::SlotBeat* combined_y_DDR,
                         const pinrec::SlotBeat* inv_precond_DDR,
                         float ring_BRAM[MAX_BORROWERS][2][pinrec::BANKS][RING_ROWS], float norms_out[COMBINE_AXIS_NORMS]) {
#pragma HLS DATAFLOW
    hls::stream<OwnedSegment> segments;
#pragma HLS STREAM variable=segments depth=2
    hls::stream<BeatRange> ranges[COMBINE_READERS];
#pragma HLS STREAM variable=ranges depth=4
    hls::stream<MergedBeat> merged;
#pragma HLS STREAM variable=merged depth=4
    hls::stream<uint16_t> movable_s;
#pragma HLS STREAM variable=movable_s depth=READ_FIFO_DEPTH
    hls::stream<pinrec::SlotBeat> force_s, cur_grad_s, inv_precond_s, combined_s;
#pragma HLS STREAM variable=force_s depth=READ_FIFO_DEPTH
#pragma HLS STREAM variable=cur_grad_s depth=READ_FIFO_DEPTH
#pragma HLS STREAM variable=inv_precond_s depth=READ_FIFO_DEPTH
#pragma HLS STREAM variable=combined_s depth=READ_FIFO_DEPTH
    segment_source<COMBINE_READERS>(num_chunks, chunks_DDR, owners_DDR, filler_beat_offset, num_filler_beats, false, segments, ranges);
    read_owned_beats(movable_DDR, num_chunks, ranges[0], movable_s);
    read_axis_owned_beats(axis, force_x_DDR, force_y_DDR, num_chunks, ranges[1], force_s);
    read_axis_owned_beats(axis, cur_grad_x_DDR, cur_grad_y_DDR, num_chunks, ranges[2], cur_grad_s);
    read_owned_beats(inv_precond_DDR, num_chunks, ranges[3], inv_precond_s);
    merge_stage(axis, num_chunks, segments, fused_ops_DDR, next_grad_x_DDR, next_grad_y_DDR, ring_BRAM, merged);
    combine_stage(num_chunks, ranges[4], merged, movable_s, force_s, cur_grad_s, inv_precond_s, combined_s, norms_out);
    write_axis_owned_beats(axis, combined_x_DDR, combined_y_DDR, num_chunks, ranges[5], combined_s);
}

// One beat's new probe positions, both axes, on their way to the send. Meow.
struct ProbeBeat { pinrec::SlotBeat axis[2]; };

// Stage 1: new preconditioner, the Nesterov step and the die clamp, every chunk's owned beats, then the fillers. Meow.
static void step_stage(int num_chunks, hls::stream<BeatRange>& ranges, hls::stream<uint16_t>& movable_in,
                       hls::stream<pinrec::SlotBeat>& cur_node_x_in, hls::stream<pinrec::SlotBeat>& cur_node_y_in,
                       hls::stream<pinrec::SlotBeat>& cur_probe_x_in, hls::stream<pinrec::SlotBeat>& cur_probe_y_in,
                       hls::stream<pinrec::SlotBeat>& cur_grad_x_in, hls::stream<pinrec::SlotBeat>& cur_grad_y_in,
                       hls::stream<pinrec::SlotWordBeat>& slot_words_in,
                       pinrec::SlotBeat* next_node_x_DDR, pinrec::SlotBeat* next_node_y_DDR, pinrec::SlotBeat* inv_precond_DDR,
                       const pinrec::SlotConstants* slot_table_DDR, int num_table_rows,
                       UpdateScalars sc, hls::stream<ProbeBeat>& new_probes, float norms_out[4]) {
    SlotReducer a1_sum, a2_sum, pos_sum;
#pragma HLS ARRAY_PARTITION variable=a1_sum.acc complete
#pragma HLS ARRAY_PARTITION variable=a2_sum.acc complete
#pragma HLS ARRAY_PARTITION variable=pos_sum.acc complete
    a1_sum.clear(); a2_sum.clear(); pos_sum.clear();

    // One copy of the table per lane: every lane looks up its own row in the same beat. Meow.
    ONCHIP_ARRAY pinrec::SlotConstants table_BRAM[pinrec::LANES][pinrec::SLOT_TABLE_ROWS];
#pragma HLS ARRAY_PARTITION variable=table_BRAM complete dim=1
load_table:
    for (int row = 0; row < num_table_rows; row++) {
#pragma HLS LOOP_TRIPCOUNT max=128
#pragma HLS PIPELINE II=1
        const pinrec::SlotConstants constants = slot_table_DDR[row];
        for (int j = 0; j < pinrec::LANES; j++) table_BRAM[j][row] = constants;
    }

step_segments:
    for (int seg = 0; seg <= num_chunks; seg++) {
        const BeatRange range = ranges.read();
    step_beats:
        for (int t = 0; t < range.num_beats; t++) {
#pragma HLS LOOP_TRIPCOUNT max=65536
            // frp: the default stall enable fanned out to ~97 K pins (HLS est.); its output full_n flags were 2 K failing
            // endpoints in the routed top (EXPLAINER_45_update_cu_congestion_20261109.md). merge_beats cannot take frp:
            // HLS refuses it on a loop with m_axi reads inside. Meow.
#pragma HLS PIPELINE II=PL_UPDATE_BEAT_II style=frp
            const int addr = range.base + t;
            const uint16_t movable = movable_in.read();
            const pinrec::SlotBeat cnx = cur_node_x_in.read(), cny = cur_node_y_in.read();
            const pinrec::SlotBeat cpx = cur_probe_x_in.read(), cpy = cur_probe_y_in.read();
            const pinrec::SlotBeat cgx = cur_grad_x_in.read(), cgy = cur_grad_y_in.read();
            const pinrec::SlotWordBeat words = slot_words_in.read();
            pinrec::SlotBeat node_x, node_y, ipw_out;
            ProbeBeat probe_out;
            float a1_terms[pinrec::LANES], a2_terms[pinrec::LANES], pos_terms[pinrec::LANES];
#pragma HLS ARRAY_PARTITION variable=a1_terms complete
#pragma HLS ARRAY_PARTITION variable=a2_terms complete
#pragma HLS ARRAY_PARTITION variable=pos_terms complete
            for (int j = 0; j < pinrec::LANES; j++) {
                const bool m = (movable >> j) & 1;
                const uint32_t word = words.word[j];
                const pinrec::SlotConstants constants = table_BRAM[j][(word >> pinrec::SLOT_WORD_PIN_BITS) & (pinrec::SLOT_TABLE_ROWS - 1)];
                const float pins = (float)(word & ((1u << pinrec::SLOT_WORD_PIN_BITS) - 1));
                // update_precond_weights. precond_weight starts at 1, so with the preconditioner off
                // inv_precond stays 1 and needs no read. Meow.
                const float a2 = sc.lambda_area_coef * constants.area;
                a1_terms[j] = m ? pins : 0.0f;
                a2_terms[j] = m ? a2 : 0.0f;
                const float weight = std_max(1.0f, pins + a2);
                const float ipw = sc.precond_enabled ? 1.0f / weight : 1.0f;
                // step_all_nodes: u_next = v - step * P^-1 g; v_next = u_next + momentum (u_next - u). Meow.
                float nx = cpx.v[j] - sc.step_length * (ipw * cgx.v[j]);
                float ny = cpy.v[j] - sc.step_length * (ipw * cgy.v[j]);
                float px = nx + sc.momentum_coeff * (nx - cnx.v[j]);
                float py = ny + sc.momentum_coeff * (ny - cny.v[j]);
                // enforce_die_boundaries. Meow.
                nx = std_clamp(nx, constants.die_lo_x, constants.die_hi_x); ny = std_clamp(ny, constants.die_lo_y, constants.die_hi_y);
                px = std_clamp(px, constants.die_lo_x, constants.die_hi_x); py = std_clamp(py, constants.die_lo_y, constants.die_hi_y);
                // lipschitz_estimate's position term, for the next COMBINE's step length. Meow.
                const float dx = px - cpx.v[j], dy = py - cpy.v[j];
                pos_terms[j] = m ? dx * dx + dy * dy : 0.0f;
                node_x.v[j] = m ? nx : cnx.v[j];
                node_y.v[j] = m ? ny : cny.v[j];
                probe_out.axis[0].v[j] = m ? px : cpx.v[j];
                probe_out.axis[1].v[j] = m ? py : cpy.v[j];
                ipw_out.v[j] = ipw;   // a lane that is not movable is never read: every read is masked
            }
            next_node_x_DDR[addr] = node_x;
            next_node_y_DDR[addr] = node_y;
            inv_precond_DDR[addr] = ipw_out;
            new_probes.write(probe_out);
            a1_sum.add_beat(a1_terms);
            a2_sum.add_beat(a2_terms);
            pos_sum.add_beat(pos_terms);
        }
    }
    norms_out[0] = a1_sum.total();
    norms_out[1] = a2_sum.total();
    norms_out[2] = pos_sum.total();
    norms_out[3] = sc.step_length;
}

// Stage 2: the owned probe positions, and each shared slot's new position into its borrowers' blocks. Apart from
// the step because the ring is written and read in neighbouring ops: inside the 138-stage math loop, a BEAT op read
// the ring before the group ahead of it had written (RTL only; C runs one op at a time). Meow.
static void send_stage(int num_chunks, hls::stream<OwnedSegment>& segments, const uint64_t* fused_ops_DDR,
                       pinrec::SlotBeat* next_probe_x_DDR, pinrec::SlotBeat* next_probe_y_DDR,
                       float ring_BRAM[MAX_BORROWERS][2][pinrec::BANKS][RING_ROWS], hls::stream<ProbeBeat>& new_probes) {
    int next_row_REG[MAX_BORROWERS][pinrec::BANKS];
#pragma HLS ARRAY_PARTITION variable=next_row_REG complete dim=0
    int beat_count_REG[MAX_BORROWERS];
#pragma HLS ARRAY_PARTITION variable=beat_count_REG complete dim=0
    bool held_REG[MAX_BORROWERS][pinrec::LANES];   // unused by send; reset_exchange's shape
#pragma HLS ARRAY_PARTITION variable=held_REG complete dim=0
    float new_probe_REG[2][pinrec::LANES];         // the beat's new probe positions, for its later groups
#pragma HLS ARRAY_PARTITION variable=new_probe_REG complete dim=0

send_segments:
    for (int seg = 0; seg <= num_chunks; seg++) {
        const OwnedSegment owned = segments.read();
        const pinrec::FusedOwnerDesc own = owned.own;
        const Segment g = owned.g;
        reset_exchange(next_row_REG, beat_count_REG, held_REG);
        int t = 0;
        // One op or one private beat per cycle. A beat arrives at its BOUNDARY op, the first of its span, so that
        // op's group and the span's later ones send the new positions. Meow.
    send_beats:
        for (int i = 0; i < g.num_ops + g.owned_beats - g.shared_beats; i++) {
#pragma HLS LOOP_TRIPCOUNT max=65536
#pragma HLS PIPELINE II=1
#pragma HLS DEPENDENCE variable=next_probe_x_DDR inter false
#pragma HLS DEPENDENCE variable=next_probe_y_DDR inter false
// No DEPENDENCE on ring_BRAM here: a BEAT op can read the row the op before it wrote, so HLS must order them. Meow.
            const FusedOp op = decode_fused_op(i < g.num_ops ? fused_ops_DDR[g.op_offset + i] : pinrec::FUSED_BOUNDARY);
            const int addr = g.base + t;
            pinrec::SlotBeat probe_out[2];
            if (op.boundary) {
                const ProbeBeat beat = new_probes.read();
                probe_out[0] = beat.axis[0];
                probe_out[1] = beat.axis[1];
                for (int j = 0; j < pinrec::LANES; j++) {
                    new_probe_REG[0][j] = beat.axis[0].v[j];
                    new_probe_REG[1][j] = beat.axis[1].v[j];
                }
                t++;
            }
            int probe_addr = addr;
            if (op.beat) {
                probe_addr = own.block_beat_offset[op.borrower] + beat_count_REG[op.borrower];
                send_drain_beat(op, ring_BRAM, beat_count_REG, probe_out);
            } else {
                send_group(op, new_probe_REG, ring_BRAM, next_row_REG);
            }
            // One write site per array per cycle: the owned beat at its boundary, or a block beat. Meow.
            if (op.beat || op.boundary) { next_probe_x_DDR[probe_addr] = probe_out[0]; next_probe_y_DDR[probe_addr] = probe_out[1]; }
        }
    }
}

static void step_pass(int num_chunks, const pinrec::ChunkDesc* chunks_DDR, const pinrec::FusedOwnerDesc* owners_DDR,
                      const uint64_t* fused_ops_DDR, int filler_beat_offset, int num_filler_beats,
                      const uint16_t* movable_DDR,
                      const pinrec::SlotBeat* cur_node_x_DDR, const pinrec::SlotBeat* cur_node_y_DDR,
                      const pinrec::SlotBeat* cur_probe_x_DDR, const pinrec::SlotBeat* cur_probe_y_DDR,
                      const pinrec::SlotBeat* cur_grad_x_DDR, const pinrec::SlotBeat* cur_grad_y_DDR,
                      pinrec::SlotBeat* next_node_x_DDR, pinrec::SlotBeat* next_node_y_DDR,
                      pinrec::SlotBeat* next_probe_x_DDR, pinrec::SlotBeat* next_probe_y_DDR,
                      pinrec::SlotBeat* inv_precond_DDR,
                      const pinrec::SlotWordBeat* slot_words_DDR, const pinrec::SlotConstants* slot_table_DDR, int num_table_rows,
                      UpdateScalars sc, float ring_BRAM[MAX_BORROWERS][2][pinrec::BANKS][RING_ROWS], float norms_out[4]) {
#pragma HLS DATAFLOW
    hls::stream<OwnedSegment> segments;
#pragma HLS STREAM variable=segments depth=2
    hls::stream<BeatRange> ranges[STEP_READERS];
#pragma HLS STREAM variable=ranges depth=4
    hls::stream<uint16_t> movable_s;
#pragma HLS STREAM variable=movable_s depth=READ_FIFO_DEPTH
    hls::stream<pinrec::SlotBeat> cur_node_x_s, cur_node_y_s, cur_probe_x_s, cur_probe_y_s, cur_grad_x_s, cur_grad_y_s;
#pragma HLS STREAM variable=cur_node_x_s depth=READ_FIFO_DEPTH
#pragma HLS STREAM variable=cur_node_y_s depth=READ_FIFO_DEPTH
#pragma HLS STREAM variable=cur_probe_x_s depth=READ_FIFO_DEPTH
#pragma HLS STREAM variable=cur_probe_y_s depth=READ_FIFO_DEPTH
#pragma HLS STREAM variable=cur_grad_x_s depth=READ_FIFO_DEPTH
#pragma HLS STREAM variable=cur_grad_y_s depth=READ_FIFO_DEPTH
    hls::stream<pinrec::SlotWordBeat> slot_words_s;
#pragma HLS STREAM variable=slot_words_s depth=READ_FIFO_DEPTH
    hls::stream<ProbeBeat> new_probes;
#pragma HLS STREAM variable=new_probes depth=4
    segment_source<STEP_READERS>(num_chunks, chunks_DDR, owners_DDR, filler_beat_offset, num_filler_beats, true, segments, ranges);
    read_owned_beats(movable_DDR, num_chunks, ranges[0], movable_s);
    read_owned_beats(cur_node_x_DDR, num_chunks, ranges[1], cur_node_x_s);
    read_owned_beats(cur_node_y_DDR, num_chunks, ranges[2], cur_node_y_s);
    read_owned_beats(cur_probe_x_DDR, num_chunks, ranges[3], cur_probe_x_s);
    read_owned_beats(cur_probe_y_DDR, num_chunks, ranges[4], cur_probe_y_s);
    read_owned_beats(cur_grad_x_DDR, num_chunks, ranges[5], cur_grad_x_s);
    read_owned_beats(cur_grad_y_DDR, num_chunks, ranges[6], cur_grad_y_s);
    read_owned_beats(slot_words_DDR, num_chunks, ranges[7], slot_words_s);
    step_stage(num_chunks, ranges[8], movable_s, cur_node_x_s, cur_node_y_s, cur_probe_x_s, cur_probe_y_s, cur_grad_x_s, cur_grad_y_s,
               slot_words_s, next_node_x_DDR, next_node_y_DDR, inv_precond_DDR, slot_table_DDR, num_table_rows, sc, new_probes, norms_out);
    send_stage(num_chunks, segments, fused_ops_DDR, next_probe_x_DDR, next_probe_y_DDR, ring_BRAM, new_probes);
}

static void iteration_update_CU(
        int                              mode,               // UpdateMode
        int                              axis,               // COMBINE: 0 = x, 1 = y; STEP ignores it (both axes)
        int                              num_chunks,
        const pinrec::ChunkDesc*         chunks_DDR,         // [num_chunks]: slot_beat_offset, first_private_slot, first_borrowed_slot
        const pinrec::FusedOwnerDesc*    owners_DDR,         // [num_chunks]: each owner's fused op lists and borrower blocks
        const uint64_t*                  fused_ops_DDR,      // pin_record.hpp FUSED_*
        int                              filler_beat_offset, // the filler tail, in beats
        int                              num_filler_beats,
        const uint16_t*                  movable_DDR,        // per beat: bit j set when slot 16b+j is OWNED or FILLER
        // Per slot, both axes (COMBINE reads and writes only `axis`'s). cur = iteration k (after the host's
        // swap in STEP), next = k + 1. Meow.
        const pinrec::SlotBeat* force_x_DDR, const pinrec::SlotBeat* force_y_DDR,           // COMBINE: electrostatic_force, lambda in
        const pinrec::SlotBeat* cur_node_x_DDR,  const pinrec::SlotBeat* cur_node_y_DDR,    // STEP
        const pinrec::SlotBeat* cur_probe_x_DDR, const pinrec::SlotBeat* cur_probe_y_DDR,   // STEP
        const pinrec::SlotBeat* cur_grad_x_DDR,  const pinrec::SlotBeat* cur_grad_y_DDR,
        pinrec::SlotBeat* next_node_x_DDR, pinrec::SlotBeat* next_node_y_DDR,
        pinrec::SlotBeat* next_probe_x_DDR, pinrec::SlotBeat* next_probe_y_DDR,             // STEP writes owned rows and borrowed blocks
        const pinrec::SlotBeat* next_grad_x_DDR, const pinrec::SlotBeat* next_grad_y_DDR,   // COMBINE: read (owned, blocks)
        pinrec::SlotBeat* combined_x_DDR, pinrec::SlotBeat* combined_y_DDR,                 // COMBINE: owned rewritten; the SAME buffers as next_grad
        pinrec::SlotBeat* inv_precond_DDR,                                                   // 1 / precond_weight: COMBINE reads, STEP writes
        const pinrec::SlotWordBeat* slot_words_DDR,                                         // STEP: constant, table row + pin count (fillers' pins 0)
        const pinrec::SlotConstants* slot_table_DDR, int num_table_rows,                    // STEP: constant, area and die ranges
        UpdateScalars                    scalars,
        float                            norms_out[NUM_NORMS]) {
    // One ring per (borrower, axis, bank): each bank is addressed by at most one entry per cycle. Shared by
    // the two modes, which never run together. Meow.
    ONCHIP_ARRAY float ring_BRAM[MAX_BORROWERS][2][pinrec::BANKS][RING_ROWS];
#pragma HLS ARRAY_PARTITION variable=ring_BRAM complete dim=1
#pragma HLS ARRAY_PARTITION variable=ring_BRAM complete dim=2
#pragma HLS ARRAY_PARTITION variable=ring_BRAM complete dim=3
#pragma HLS BIND_STORAGE variable=ring_BRAM type=ram_2p impl=bram

    if (mode == UPDATE_COMBINE)
        combine_pass(axis, num_chunks, chunks_DDR, owners_DDR, fused_ops_DDR, filler_beat_offset, num_filler_beats, movable_DDR,
                     force_x_DDR, force_y_DDR, cur_grad_x_DDR, cur_grad_y_DDR,
                     next_grad_x_DDR, next_grad_y_DDR, combined_x_DDR, combined_y_DDR,
                     inv_precond_DDR, ring_BRAM, norms_out + COMBINE_NORMS + COMBINE_AXIS_NORMS * axis);
    else {
        // Read before step_pass overwrites STEP's four. Meow.
        UpdateScalars sc = scalars;
        if (scalars.step_from_norms) sc.step_length = bb_step_length(norms_out[NORM_POS], combine_norm(norms_out, NORM_GRAD));
        step_pass(num_chunks, chunks_DDR, owners_DDR, fused_ops_DDR, filler_beat_offset, num_filler_beats, movable_DDR,
                  cur_node_x_DDR, cur_node_y_DDR, cur_probe_x_DDR, cur_probe_y_DDR, cur_grad_x_DDR, cur_grad_y_DDR,
                  next_node_x_DDR, next_node_y_DDR, next_probe_x_DDR, next_probe_y_DDR, inv_precond_DDR,
                  slot_words_DDR, slot_table_DDR, num_table_rows, sc, ring_BRAM, norms_out + STEP_NORMS);
    }
}

} // namespace plalgo

#endif // PL_ITERATION_UPDATE_CU_HPP
