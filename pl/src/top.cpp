// top.cpp -- the unified kernel (#45): hpwl_gradient_CU, bin_density_CU with its force gather (density_force_CU),
// update_step_CU and update_combine_CU, in one kernel. A launch runs the phases set in `phase_mask`, always in
// this order:
//
//   PHASE_STEP       update_step_CU: k -> k+1 into the next buffers, borrowed copies sent
//   PHASE_HPWL_X     hpwl_gradient_CU, x: next probe positions -> next gradient (WL only), HPWL
//   PHASE_HPWL_Y     the same, y
//   PHASE_DEPOSIT    bin_density_CU: next probe positions -> rho (to DDR, for the host's field solve) and the
//                    overflow excess
//   PHASE_GATHER_X   density_force_CU, x: E_x (from the host) -> force_x at every owned / filler slot
//   PHASE_COMBINE_X  update_combine_CU, x: borrowed gradients merged, - density force, norms
//   PHASE_GATHER_Y   the same, y
//   PHASE_COMBINE_Y
//
// Until the AI Engine FFT lands the field solve is on the host, so an iteration with the field on is two launches:
// PHASES_A (STEP .. DEPOSIT), the host's field solve, then PHASES_B (GATHER x .. COMBINE y). PHASES_FIELD_OFF is the
// partial top's one launch (no density force; force_x / force_y are the host's zeros). Between launches the host
// reads the HPWL, the excess and the norms, runs the schedule and swaps the current / next buffers.
//
// Ports: the CUs never run at once, so each array rides a bundle another phase leaves idle; 24 bundles, as the
// partial top (cutting them raised congestion, REPORT_45_top_ports_timing). The density CU reads the positions STEP
// wrote through the same next_probe arguments hpwl reads (no aliased argument, which RTL co-sim would copy apart).
// Every scalar is its own argument: sw_emu (2022.2) cannot pass a by-value struct. HANDOFF_45_full_top_20261117.md. Meow.

#include "modules/density_force_CU.hpp"
#include "modules/hpwl_gradient_CU.hpp"
#include "modules/update_combine_CU.hpp"
#include "modules/update_step_CU.hpp"

using namespace plalgo;

enum TopPhase {
    PHASE_STEP = 0, PHASE_HPWL_X = 1, PHASE_HPWL_Y = 2, PHASE_DEPOSIT = 3,
    PHASE_GATHER_X = 4, PHASE_COMBINE_X = 5, PHASE_GATHER_Y = 6, PHASE_COMBINE_Y = 7, NUM_PHASES = 8
};
constexpr int phase_bit(int phase) { return 1 << phase; }
constexpr int PHASES_A = phase_bit(PHASE_STEP) | phase_bit(PHASE_HPWL_X) | phase_bit(PHASE_HPWL_Y) | phase_bit(PHASE_DEPOSIT);
constexpr int PHASES_B = phase_bit(PHASE_GATHER_X) | phase_bit(PHASE_COMBINE_X) | phase_bit(PHASE_GATHER_Y) | phase_bit(PHASE_COMBINE_Y);
constexpr int PHASES_HPWL = phase_bit(PHASE_HPWL_X) | phase_bit(PHASE_HPWL_Y);
constexpr int PHASES_COMBINE = phase_bit(PHASE_COMBINE_X) | phase_bit(PHASE_COMBINE_Y);
constexpr int PHASES_GATHER = phase_bit(PHASE_GATHER_X) | phase_bit(PHASE_GATHER_Y);
constexpr int PHASES_FIELD_OFF = phase_bit(PHASE_STEP) | PHASES_HPWL | PHASES_COMBINE;

// -DPL_WA_FIXED builds hpwl_gradient_CU on R24n36 (#45): its offset and exp tables carry integers and its two
// float scalars become pinrec::WaFixedScalars' five. Nothing else in the interface changes. Meow.
#ifdef PL_WA_FIXED
using wa_table_t = int32_t;
#else
using wa_table_t = float;
#endif

extern "C" void top(
        int phase_mask, int num_chunks,
        const pinrec::ChunkDesc* chunks,          // [2 * num_chunks]: x, then y with its record and macro offsets
        const int32_t* group_ends,
        hls::burst_maxi<pinrec::RecordBeat> records,     // x then y
        hls::burst_maxi<pinrec::RecordBeat> records_b,   // the host passes the records buffer here too
        const pinrec::MacroBeat* macro_beats,     // x then y
        const pinrec::SlotBeat* macro_offsets,    // x then y
        const wa_table_t* offset_table,           // x then y
        int offset_table_size_x, int offset_table_size_y,
        const wa_table_t* exp_lut, int lut_size, int offset_bits,
#ifdef PL_WA_FIXED
        unsigned int lut_mult_lo, int lut_shift, unsigned long long d_sat, int d_shift, int pos_frac,
#else
        float inv_gamma, float inv_lut_step,
#endif
        int64_t* hpwl_totals,                     // [2], per axis
        const pinrec::FusedOwnerDesc* owners, const uint64_t* fused_ops,
        int filler_beat_offset, int num_filler_beats, const uint16_t* movable,
        pinrec::SlotBeat* force_x, pinrec::SlotBeat* force_y,     // written by GATHER, read by COMBINE
        const pinrec::SlotBeat* cur_node_x, const pinrec::SlotBeat* cur_node_y,
        const pinrec::SlotBeat* cur_probe_x, const pinrec::SlotBeat* cur_probe_y,
        const pinrec::SlotBeat* cur_grad_x, const pinrec::SlotBeat* cur_grad_y,
        pinrec::SlotBeat* next_node_x, pinrec::SlotBeat* next_node_y,
        pinrec::SlotBeat* next_probe_x, pinrec::SlotBeat* next_probe_y,
        pinrec::SlotBeat* next_grad_x, pinrec::SlotBeat* next_grad_y,
        pinrec::SlotBeat* combined_x, pinrec::SlotBeat* combined_y,   // the host passes next_grad's buffers
        pinrec::SlotBeat* inv_precond,
        const pinrec::SlotWordBeat* slot_words, const pinrec::SlotConstants* slot_table, int num_table_rows,
        float step_length, float momentum_coeff, float lambda_area_coef, int precond_enabled, int step_from_norms,
        float* norms,
        const densrec::FootprintBeat* footprint_idx,   // per slot: footprint table index, or NO_DEPOSIT
        const densrec::SlowSlot* slow_slots, int num_slow_cells, int num_slow,
        const densrec::Footprint* footprints, int num_footprints,   // weight unscaled
        const densrec::FixedBeat* fixed_base,     // the capped fixed-node map, fixed units, col-major
        int grid_bins,                            // not "bins": a SystemVerilog keyword, which breaks co-sim
        float bin_w, float bin_h, float inv_bin_w, float inv_bin_h, float fixed_scale, float rho_unit,
        unsigned int overflow_cap, int num_slot_beats, int num_cell_beats,
        pinrec::SlotBeat* rho,                    // out: bin density, col-major, for the host's field solve
        uint64_t* overflow_excess,                // out: [1] B' excess, fixed units
        const pinrec::SlotBeat* field,            // E_x then E_y, col-major, each grid_bins^2 / 16 beats
        float force_lambda) {                     // the density weight the force is formed with
// gmem0, gmem19 and gmem22 carry descriptors, tables and scalars, read once per launch, segment or slow cell, never a
// stream: their adapters keep 16 beats in flight (2 x 8) instead of the default 256 (16 x 16), so the buffers fit in
// LUTRAM/SRL and free ~14 RAMB36 (ft_pb: gmem0 7 + 1/2, gmem19 4, gmem22 2). The streamed bundles keep the default,
// which hides the DDR round trip (REPORT_45_hpwl_ddr_speed); their BRAM count is set by the 512-bit width anyway. Meow.
#pragma HLS INTERFACE m_axi port=chunks        bundle=gmem0 offset=slave num_read_outstanding=2 max_read_burst_length=8 num_write_outstanding=2 max_write_burst_length=8
#pragma HLS INTERFACE m_axi port=owners        bundle=gmem0 offset=slave num_read_outstanding=2 max_read_burst_length=8 num_write_outstanding=2 max_write_burst_length=8
#pragma HLS INTERFACE m_axi port=slow_slots    bundle=gmem0 offset=slave num_read_outstanding=2 max_read_burst_length=8 num_write_outstanding=2 max_write_burst_length=8
#pragma HLS INTERFACE m_axi port=footprints    bundle=gmem0 offset=slave num_read_outstanding=2 max_read_burst_length=8 num_write_outstanding=2 max_write_burst_length=8
#pragma HLS INTERFACE m_axi port=fused_ops     bundle=gmem1 offset=slave
#pragma HLS INTERFACE m_axi port=movable       bundle=gmem2 offset=slave
#pragma HLS INTERFACE m_axi port=force_x       bundle=gmem3 offset=slave
#pragma HLS INTERFACE m_axi port=records       bundle=gmem3 offset=slave
#pragma HLS INTERFACE m_axi port=force_y       bundle=gmem4 offset=slave
#pragma HLS INTERFACE m_axi port=records_b     bundle=gmem4 offset=slave
#pragma HLS INTERFACE m_axi port=cur_node_x    bundle=gmem5 offset=slave
#pragma HLS INTERFACE m_axi port=macro_beats   bundle=gmem5 offset=slave
#pragma HLS INTERFACE m_axi port=cur_node_y    bundle=gmem6 offset=slave
#pragma HLS INTERFACE m_axi port=macro_offsets bundle=gmem6 offset=slave
#pragma HLS INTERFACE m_axi port=cur_probe_x   bundle=gmem7 offset=slave
#pragma HLS INTERFACE m_axi port=cur_probe_y   bundle=gmem8 offset=slave
#pragma HLS INTERFACE m_axi port=cur_grad_x    bundle=gmem9 offset=slave
#pragma HLS INTERFACE m_axi port=cur_grad_y    bundle=gmem10 offset=slave
#pragma HLS INTERFACE m_axi port=next_node_x   bundle=gmem11 offset=slave
#pragma HLS INTERFACE m_axi port=fixed_base    bundle=gmem11 offset=slave
#pragma HLS INTERFACE m_axi port=rho           bundle=gmem11 offset=slave
#pragma HLS INTERFACE m_axi port=field         bundle=gmem11 offset=slave
#pragma HLS INTERFACE m_axi port=next_node_y   bundle=gmem12 offset=slave
#pragma HLS INTERFACE m_axi port=next_probe_x  bundle=gmem13 offset=slave
#pragma HLS INTERFACE m_axi port=next_probe_y  bundle=gmem14 offset=slave
#pragma HLS INTERFACE m_axi port=next_grad_x   bundle=gmem15 offset=slave
#pragma HLS INTERFACE m_axi port=next_grad_y   bundle=gmem16 offset=slave
#pragma HLS INTERFACE m_axi port=inv_precond   bundle=gmem17 offset=slave
#pragma HLS INTERFACE m_axi port=slot_words    bundle=gmem18 offset=slave
#pragma HLS INTERFACE m_axi port=footprint_idx bundle=gmem18 offset=slave
#pragma HLS INTERFACE m_axi port=slot_table    bundle=gmem19 offset=slave num_read_outstanding=2 max_read_burst_length=8 num_write_outstanding=2 max_write_burst_length=8
#pragma HLS INTERFACE m_axi port=norms         bundle=gmem22 offset=slave num_read_outstanding=2 max_read_burst_length=8 num_write_outstanding=2 max_write_burst_length=8
#pragma HLS INTERFACE m_axi port=hpwl_totals   bundle=gmem22 offset=slave num_read_outstanding=2 max_read_burst_length=8 num_write_outstanding=2 max_write_burst_length=8
#pragma HLS INTERFACE m_axi port=overflow_excess bundle=gmem22 offset=slave num_read_outstanding=2 max_read_burst_length=8 num_write_outstanding=2 max_write_burst_length=8
#pragma HLS INTERFACE m_axi port=combined_x    bundle=gmem23 offset=slave
#pragma HLS INTERFACE m_axi port=combined_y    bundle=gmem24 offset=slave
// 32 bits, as in hpwl_gradient_CU_top: wider, HLS loses these tables' bursts. Meow.
#pragma HLS INTERFACE m_axi port=group_ends    bundle=gmem25 offset=slave max_widen_bitwidth=32
#pragma HLS INTERFACE m_axi port=offset_table  bundle=gmem25 offset=slave max_widen_bitwidth=32
#pragma HLS INTERFACE m_axi port=exp_lut       bundle=gmem25 offset=slave max_widen_bitwidth=32

    // The density CU's 64 banks: the deposit's rho, then each axis's E for the gather (rho is in DDR by then).
    // ram_t2p: two words per bank per cycle for the loads and the drain, read and write for drain_banks, two reads
    // for gather_columns. Static: one set of URAMs for every phase (as bin_density_CU_top). Meow.
    static rho_word rho_URAM[NUM_BANKS][BANK_WORDS];
#pragma HLS ARRAY_PARTITION variable=rho_URAM complete dim=1
#pragma HLS BIND_STORAGE variable=rho_URAM type=ram_t2p impl=uram latency=3

    UpdateScalars step_scalars;
    step_scalars.step_length = step_length;
    step_scalars.momentum_coeff = momentum_coeff;
    step_scalars.lambda_area_coef = lambda_area_coef;
    step_scalars.precond_enabled = precond_enabled;
    step_scalars.step_from_norms = step_from_norms;
#ifdef PL_WA_FIXED
    pinrec::WaFixedScalars wa_scalars;
    wa_scalars.lut_mult_lo = lut_mult_lo;
    wa_scalars.lut_shift = lut_shift;
    wa_scalars.d_sat = d_sat;
    wa_scalars.d_shift = d_shift;
    wa_scalars.pos_frac = pos_frac;
#endif
    const int grid_beats = grid_bins * grid_bins / pinrec::LANES;

    // One call site per CU, so each is one instance in hardware, reused across the phases. Meow.
phases:
    for (int phase = 0; phase < NUM_PHASES; phase++) {
#pragma HLS LOOP_TRIPCOUNT max=8
        if (!((phase_mask >> phase) & 1)) continue;
        if (phase == PHASE_HPWL_X || phase == PHASE_HPWL_Y) {
            const int axis = phase - PHASE_HPWL_X;
            int64_t hpwl_fixed;
            hpwl_gradient_CU(axis, chunks + axis * num_chunks, group_ends, num_chunks, records, records_b,
                             next_probe_x, next_probe_y, macro_beats, macro_offsets,
                             offset_table + axis * offset_table_size_x, axis ? offset_table_size_y : offset_table_size_x,
#ifdef PL_WA_FIXED
                             exp_lut, lut_size, next_grad_x, next_grad_y, offset_bits, wa_scalars, hpwl_fixed);
#else
                             exp_lut, lut_size, next_grad_x, next_grad_y, offset_bits, inv_gamma, inv_lut_step, hpwl_fixed);
#endif
            hpwl_totals[axis] = hpwl_fixed;
        } else if (phase == PHASE_STEP) {
            update_step_CU(num_chunks, chunks, owners, fused_ops, filler_beat_offset, num_filler_beats, movable,
                           cur_node_x, cur_node_y, cur_probe_x, cur_probe_y, cur_grad_x, cur_grad_y,
                           next_node_x, next_node_y, next_probe_x, next_probe_y, inv_precond,
                           slot_words, slot_table, num_table_rows, step_scalars, norms);
        } else if (phase == PHASE_DEPOSIT) {
            uint64_t excess = 0;
            bin_density(next_probe_x, next_probe_y, footprint_idx, num_slot_beats, num_cell_beats, slow_slots, num_slow_cells,
                        num_slow, footprints, num_footprints, fixed_base, grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h,
                        fixed_scale, rho_unit, overflow_cap, rho, excess, rho_URAM);
            *overflow_excess = excess;
        } else if (phase == PHASE_GATHER_X || phase == PHASE_GATHER_Y) {
            // A selected pointer, which HLS handles badly; this one-kernel top is superseded by placer_pl.cpp and is kept
            // compiling for its g++ gate only. Meow.
            const int axis = phase == PHASE_GATHER_Y;
            density_force_slots(next_probe_x, next_probe_y, footprint_idx, slow_slots, num_slow, footprints, num_footprints,
                                field + axis * grid_beats, grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h, force_lambda,
                                num_chunks, chunks, filler_beat_offset, num_filler_beats, rho_URAM, axis ? force_y : force_x);
        } else {
            update_combine_CU(phase == PHASE_COMBINE_Y, num_chunks, chunks, owners, fused_ops, filler_beat_offset, num_filler_beats,
                              movable, force_x, force_y, cur_grad_x, cur_grad_y, next_grad_x, next_grad_y,
                              combined_x, combined_y, inv_precond, norms);
        }
    }
}
