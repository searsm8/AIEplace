// placer_pl.cpp -- kernel 1 of the placer_pl xclbin (#45): the per-iteration slot passes that are not density, on
// one clock of their own. A launch runs the phases set in `phase_mask`, always in this order:
//
//   PHASE_STEP       update_step_CU: k -> k+1 into the next buffers, borrowed copies sent
//   PHASE_HPWL_X     hpwl_gradient_CU, x: next probe positions -> next gradient (WL only), HPWL
//   PHASE_HPWL_Y     the same, y
//   PHASE_COMBINE_X  update_combine_CU, x: borrowed gradients merged, - density force, norms
//   PHASE_COMBINE_Y  the same, y
//
// The xclbin's other two kernels sit between a launch of STEP .. HPWL and one of COMBINE: density_CU_top
// (synth/density_CU: the deposit, then each axis's gather) and efield_CU_top with the AIE FFT graph (the field). All
// three meet in DDR, never through the host: the gather writes force_x / force_y at their own slots, which COMBINE
// reads with its other slot arrays, and the deposit and the gather read the next probe positions STEP wrote.
//
// This is pl/src/top.cpp without DEPOSIT and GATHER (Mark, 2026-11-26: three kernels in one xclbin, because the one
// kernel did not route above 219.7 MHz, HANDOFF_45_full_top_20261117.md 4.6). Ports: top's 24 bundles less the
// density-only arrays; the CUs never run at once, so each array rides a bundle another phase leaves idle. Every scalar
// is its own argument: sw_emu (2022.2) cannot pass a by-value struct. Meow.

#include "modules/hpwl_gradient_CU.hpp"
#include "modules/update_combine_CU.hpp"
#include "modules/update_step_CU.hpp"

using namespace plalgo;

enum PlacerPhase {
    PHASE_STEP = 0, PHASE_HPWL_X = 1, PHASE_HPWL_Y = 2, PHASE_COMBINE_X = 3, PHASE_COMBINE_Y = 4, NUM_PHASES = 5
};
constexpr int phase_bit(int phase) { return 1 << phase; }
constexpr int PHASES_HPWL = phase_bit(PHASE_HPWL_X) | phase_bit(PHASE_HPWL_Y);
constexpr int PHASES_COMBINE = phase_bit(PHASE_COMBINE_X) | phase_bit(PHASE_COMBINE_Y);

// -DPL_WA_FIXED builds hpwl_gradient_CU on R24n36 (#45): its offset and exp tables carry integers and its two
// float scalars become pinrec::WaFixedScalars' five. Nothing else in the interface changes. Meow.
#ifdef PL_WA_FIXED
using wa_table_t = int32_t;
#else
using wa_table_t = float;
#endif

extern "C" void placer_pl(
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
        const pinrec::SlotBeat* force_x, const pinrec::SlotBeat* force_y,   // density_CU_top's gather, at their slots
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
        float* norms) {
// gmem0, gmem19 and gmem22 carry descriptors, tables and scalars, never a stream: 16 beats in flight, not 256, so
// their buffers fit in LUTRAM/SRL (top.cpp, ft_cu2). The streamed bundles keep the default. Meow.
#pragma HLS INTERFACE m_axi port=chunks        bundle=gmem0 offset=slave num_read_outstanding=2 max_read_burst_length=8 num_write_outstanding=2 max_write_burst_length=8
#pragma HLS INTERFACE m_axi port=owners        bundle=gmem0 offset=slave num_read_outstanding=2 max_read_burst_length=8 num_write_outstanding=2 max_write_burst_length=8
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
#pragma HLS INTERFACE m_axi port=next_node_y   bundle=gmem12 offset=slave
#pragma HLS INTERFACE m_axi port=next_probe_x  bundle=gmem13 offset=slave
#pragma HLS INTERFACE m_axi port=next_probe_y  bundle=gmem14 offset=slave
#pragma HLS INTERFACE m_axi port=next_grad_x   bundle=gmem15 offset=slave
#pragma HLS INTERFACE m_axi port=next_grad_y   bundle=gmem16 offset=slave
#pragma HLS INTERFACE m_axi port=inv_precond   bundle=gmem17 offset=slave
#pragma HLS INTERFACE m_axi port=slot_words    bundle=gmem18 offset=slave
#pragma HLS INTERFACE m_axi port=slot_table    bundle=gmem19 offset=slave num_read_outstanding=2 max_read_burst_length=8 num_write_outstanding=2 max_write_burst_length=8
#pragma HLS INTERFACE m_axi port=norms         bundle=gmem22 offset=slave num_read_outstanding=2 max_read_burst_length=8 num_write_outstanding=2 max_write_burst_length=8
#pragma HLS INTERFACE m_axi port=hpwl_totals   bundle=gmem22 offset=slave num_read_outstanding=2 max_read_burst_length=8 num_write_outstanding=2 max_write_burst_length=8
#pragma HLS INTERFACE m_axi port=combined_x    bundle=gmem23 offset=slave
#pragma HLS INTERFACE m_axi port=combined_y    bundle=gmem24 offset=slave
// 32 bits, as in hpwl_gradient_CU_top: wider, HLS loses these tables' bursts. Meow.
#pragma HLS INTERFACE m_axi port=group_ends    bundle=gmem25 offset=slave max_widen_bitwidth=32
#pragma HLS INTERFACE m_axi port=offset_table  bundle=gmem25 offset=slave max_widen_bitwidth=32
#pragma HLS INTERFACE m_axi port=exp_lut       bundle=gmem25 offset=slave max_widen_bitwidth=32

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

    // One call site per CU, so each is one instance in hardware, reused across the phases. Meow.
phases:
    for (int phase = 0; phase < NUM_PHASES; phase++) {
#pragma HLS LOOP_TRIPCOUNT max=5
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
        } else {
            update_combine_CU(phase == PHASE_COMBINE_Y, num_chunks, chunks, owners, fused_ops, filler_beat_offset, num_filler_beats,
                              movable, force_x, force_y, cur_grad_x, cur_grad_y, next_grad_x, next_grad_y,
                              combined_x, combined_y, inv_precond, norms);
        }
    }
}
