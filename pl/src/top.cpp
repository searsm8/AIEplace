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
// bundles, 9 in all (table below). Its positions and gradient are iteration_update's own next_probe / next_grad ports
// (no aliased argument, which RTL co-sim would copy apart); its records and macro arrays hold both axes, x
// then y, located through chunks[num_chunks + k] for y. Meow.

#include "modules/hpwl_gradient_CU.hpp"
#include "modules/update_combine_CU.hpp"
#include "modules/update_step_CU.hpp"

using namespace plalgo;

enum TopPhase { PHASE_STEP = 0, PHASE_HPWL_X = 1, PHASE_HPWL_Y = 2, PHASE_COMBINE_X = 3, PHASE_COMBINE_Y = 4, NUM_PHASES = 5 };

extern "C" void top(
        int first_phase, int end_phase, int num_chunks,
        const pinrec::ChunkDesc* chunks,          // [2 * num_chunks]: x, then y with its record and macro offsets
        const int32_t* group_ends,
        hls::burst_maxi<pinrec::RecordBeat> records,     // x then y
        hls::burst_maxi<pinrec::RecordBeat> records_b,   // the host passes the records buffer here too
        const pinrec::MacroBeat* macro_beats,     // x then y
        const pinrec::SlotBeat* macro_offsets,    // x then y
        const float* offset_table,                // x then y
        int offset_table_size_x, int offset_table_size_y,
        const float* exp_lut, int lut_size, int offset_bits, float inv_gamma, float inv_lut_step,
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
// 9 bundles (24 until 2026-11-11). The phases never overlap, so a bundle carries one array per role and phase.
// Inside a phase, arrays that different dataflow processes stream at once sit on different channels: a shared
// read channel lets one stream's full FIFO stall another's data (pl/synth/update_ports). By phase:
//
//   bundle.ch   STEP                  HPWL axis a              COMBINE axis a
//   gmem1.0     R cur_node_x          R records                R force_x
//   gmem1.1     W next_node_x
//   gmem2.0     R cur_node_y          R records_b              R force_y
//   gmem2.1     W next_node_y
//   gmem3.0     R cur_probe_x         W next_grad_x (drain)    R next_grad_x (merge)
//   gmem3.1     W next_probe_x        R next_probe_x (load)    W combined_x
//   gmem4.*     the same, y
//   gmem5.0     R cur_grad_x          R macro_beats            R cur_grad_x (x)
//   gmem5.1     R cur_grad_y                                   R cur_grad_y (y)
//   gmem5.2     W inv_precond                                  R inv_precond
//   gmem6.0     R slot_words          R macro_offsets
//   gmem6.1     R chunks, owners      R chunks, W hpwl_totals  R chunks, owners
//   gmem6.2     R slot_table, W norms                          W norms
//   gmem7       R movable (16 bits)                            R movable
//   gmem8       R fused_ops (64 bits)                          R fused_ops
//   gmem0       (32 bits)             R group_ends, offset_table, exp_lut
//
// STEP's 7 reads + 5 writes bind: every 512-bit bundle carries at most 2 slot reads in one phase (gmem5). The
// narrow arrays keep their own bundles because HLS 2022.2 bursts only an array as wide as its bundle's bus:
// on a shared 512-bit bundle movable, fused_ops and the tables became single-beat reads (csynth, 2026-11-11).
// The structs and scalars need no burst, so they ride gmem6. Meow.
#pragma HLS INTERFACE m_axi port=records       bundle=gmem1 channel=0 offset=slave
#pragma HLS INTERFACE m_axi port=cur_node_x    bundle=gmem1 channel=0 offset=slave
#pragma HLS INTERFACE m_axi port=force_x       bundle=gmem1 channel=0 offset=slave
#pragma HLS INTERFACE m_axi port=next_node_x   bundle=gmem1 channel=1 offset=slave
#pragma HLS INTERFACE m_axi port=records_b     bundle=gmem2 channel=0 offset=slave
#pragma HLS INTERFACE m_axi port=cur_node_y    bundle=gmem2 channel=0 offset=slave
#pragma HLS INTERFACE m_axi port=force_y       bundle=gmem2 channel=0 offset=slave
#pragma HLS INTERFACE m_axi port=next_node_y   bundle=gmem2 channel=1 offset=slave
#pragma HLS INTERFACE m_axi port=cur_probe_x   bundle=gmem3 channel=0 offset=slave
#pragma HLS INTERFACE m_axi port=next_grad_x   bundle=gmem3 channel=0 offset=slave
#pragma HLS INTERFACE m_axi port=next_probe_x  bundle=gmem3 channel=1 offset=slave
#pragma HLS INTERFACE m_axi port=combined_x    bundle=gmem3 channel=1 offset=slave
#pragma HLS INTERFACE m_axi port=cur_probe_y   bundle=gmem4 channel=0 offset=slave
#pragma HLS INTERFACE m_axi port=next_grad_y   bundle=gmem4 channel=0 offset=slave
#pragma HLS INTERFACE m_axi port=next_probe_y  bundle=gmem4 channel=1 offset=slave
#pragma HLS INTERFACE m_axi port=combined_y    bundle=gmem4 channel=1 offset=slave
#pragma HLS INTERFACE m_axi port=cur_grad_x    bundle=gmem5 channel=0 offset=slave
#pragma HLS INTERFACE m_axi port=macro_beats   bundle=gmem5 channel=0 offset=slave
#pragma HLS INTERFACE m_axi port=cur_grad_y    bundle=gmem5 channel=1 offset=slave
#pragma HLS INTERFACE m_axi port=inv_precond   bundle=gmem5 channel=2 offset=slave
#pragma HLS INTERFACE m_axi port=slot_words    bundle=gmem6 channel=0 offset=slave
#pragma HLS INTERFACE m_axi port=macro_offsets bundle=gmem6 channel=0 offset=slave
#pragma HLS INTERFACE m_axi port=chunks        bundle=gmem6 channel=1 offset=slave
#pragma HLS INTERFACE m_axi port=owners        bundle=gmem6 channel=1 offset=slave
#pragma HLS INTERFACE m_axi port=hpwl_totals   bundle=gmem6 channel=1 offset=slave
#pragma HLS INTERFACE m_axi port=slot_table    bundle=gmem6 channel=2 offset=slave
#pragma HLS INTERFACE m_axi port=norms         bundle=gmem6 channel=2 offset=slave
#pragma HLS INTERFACE m_axi port=movable       bundle=gmem7 offset=slave
#pragma HLS INTERFACE m_axi port=fused_ops     bundle=gmem8 offset=slave
// 32 bits, as in hpwl_gradient_CU_top: wider, HLS loses these tables' bursts. Meow.
#pragma HLS INTERFACE m_axi port=group_ends    bundle=gmem0 offset=slave max_widen_bitwidth=32
#pragma HLS INTERFACE m_axi port=offset_table  bundle=gmem0 offset=slave max_widen_bitwidth=32
#pragma HLS INTERFACE m_axi port=exp_lut       bundle=gmem0 offset=slave max_widen_bitwidth=32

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
                             exp_lut, lut_size, next_grad_x, next_grad_y, offset_bits, inv_gamma, inv_lut_step, hpwl_fixed);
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
