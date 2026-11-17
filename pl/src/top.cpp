// top.cpp -- the unified kernel, partial (#45, Mark 2026-11-05): hpwl_gradient_CU, update_step_CU and
// update_combine_CU (split from iteration_update_CU 2026-11-09), no density path yet. One launch is one
// iteration's device work, in phases:
//
//   PHASE_STEP     update_step_CU: k -> k+1 into the next buffers, borrowed copies sent
//   PHASE_HPWL_X   hpwl_gradient_CU, x: next probe positions -> next gradient (WL only), HPWL
//   PHASE_HPWL_Y   the same, y
//   PHASE_COMBINE_X  update_combine_CU, x: borrowed gradients merged, + density force, norms
//   PHASE_COMBINE_Y  the same, y (COMBINE runs one axis per call, #48: each axis's force gather streams in)
//
// [first_phase, end_phase) runs, so the first launch can be COMBINE alone. Between launches the host reads the
// HPWL and norms, runs the schedule and swaps the current / next buffers. COMBINE then STEP would need that swap
// inside a launch; STEP first does not. The field solve and force gather go between PHASE_HPWL_Y and
// PHASE_COMBINE_X once they exist; until then density_force is a host input (zeros for sw_flat field = "off").
//
// Ports: hpwl_gradient_CU and the two update CUs never run at once, so hpwl's streams ride iteration_update's
// bundles, 24 in all. Its positions and gradient are iteration_update's own next_probe / next_grad ports
// (no aliased argument, which RTL co-sim would copy apart); its records and macro arrays hold both axes, x
// then y, located through chunks[num_chunks + k] for y. Meow.

#include "modules/hpwl_gradient_CU.hpp"
#include "modules/update_combine_CU.hpp"
#include "modules/update_step_CU.hpp"

using namespace plalgo;

enum TopPhase { PHASE_STEP = 0, PHASE_HPWL_X = 1, PHASE_HPWL_Y = 2, PHASE_COMBINE_X = 3, PHASE_COMBINE_Y = 4, NUM_PHASES = 5 };

// -DPL_WA_FIXED builds hpwl_gradient_CU on R24 (#45): its offset and exp tables carry integers and its two
// float scalars become pinrec::WaFixedScalars. Nothing else in the interface changes. Meow.
#ifdef PL_WA_FIXED
using wa_table_t = int32_t;
#else
using wa_table_t = float;
#endif

extern "C" void top(
        int first_phase, int end_phase, int num_chunks,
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
        pinrec::WaFixedScalars wa_scalars,
#else
        float inv_gamma, float inv_lut_step,
#endif
        int64_t* hpwl_totals,                     // [2], per axis
        const pinrec::FusedOwnerDesc* owners, const uint64_t* fused_ops,
        int filler_beat_offset, int num_filler_beats, const uint16_t* movable,
        const pinrec::SlotBeat* force_x, const pinrec::SlotBeat* force_y,
        const pinrec::SlotBeat* cur_node_x, const pinrec::SlotBeat* cur_node_y,
        const pinrec::SlotBeat* cur_probe_x, const pinrec::SlotBeat* cur_probe_y,
        const pinrec::SlotBeat* cur_grad_x, const pinrec::SlotBeat* cur_grad_y,
        pinrec::SlotBeat* next_node_x, pinrec::SlotBeat* next_node_y,
        pinrec::SlotBeat* next_probe_x, pinrec::SlotBeat* next_probe_y,
        pinrec::SlotBeat* next_grad_x, pinrec::SlotBeat* next_grad_y,
        pinrec::SlotBeat* combined_x, pinrec::SlotBeat* combined_y,   // the host passes next_grad's buffers
        pinrec::SlotBeat* inv_precond,
        const pinrec::SlotWordBeat* slot_words, const pinrec::SlotConstants* slot_table, int num_table_rows,
        UpdateScalars step_scalars, UpdateScalars combine_scalars,   // combine_scalars: unread, COMBINE takes none. Meow.
        float* norms) {
#pragma HLS INTERFACE m_axi port=chunks        bundle=gmem0 offset=slave
#pragma HLS INTERFACE m_axi port=owners        bundle=gmem0 offset=slave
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
#pragma HLS INTERFACE m_axi port=slot_table    bundle=gmem19 offset=slave
#pragma HLS INTERFACE m_axi port=norms         bundle=gmem22 offset=slave
#pragma HLS INTERFACE m_axi port=hpwl_totals   bundle=gmem22 offset=slave
#pragma HLS INTERFACE m_axi port=combined_x    bundle=gmem23 offset=slave
#pragma HLS INTERFACE m_axi port=combined_y    bundle=gmem24 offset=slave
// 32 bits, as in hpwl_gradient_CU_top: wider, HLS loses these tables' bursts. Meow.
#pragma HLS INTERFACE m_axi port=group_ends    bundle=gmem25 offset=slave max_widen_bitwidth=32
#pragma HLS INTERFACE m_axi port=offset_table  bundle=gmem25 offset=slave max_widen_bitwidth=32
#pragma HLS INTERFACE m_axi port=exp_lut       bundle=gmem25 offset=slave max_widen_bitwidth=32

    // One call site per CU, so each is one instance in hardware, reused across the phases. Meow.
phases:
    for (int phase = first_phase; phase < end_phase; phase++) {
#pragma HLS LOOP_TRIPCOUNT max=5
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
