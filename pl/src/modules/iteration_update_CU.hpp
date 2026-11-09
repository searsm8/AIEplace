#ifndef PL_ITERATION_UPDATE_CU_HPP
#define PL_ITERATION_UPDATE_CU_HPP

// iteration_update_CU -- sw_flat's Placer::iteration_update (host/sw_flat/placer/placer.cpp) on the PL, in
// slot order, with #47's borrowed exchange folded in (B4 = A). Two CUs since 2026-11-09 (Mark), because the BB
// step length needs a sum over every slot before the first slot can step, and the host's schedule sits
// between (PLAN_45_iteration_update_CU_20261029.md):
//
//   update_combine_CU  (update_combine_CU.hpp)  one axis per call: borrowed gradients merged, - density force, norms
//   update_step_CU     (update_step_CU.hpp)     preconditioner, Nesterov step, die clamp, probes sent to borrowers
//
// norms is one buffer for all three calls: COMBINE x's three, COMBINE y's three, then STEP's four.
// top.cpp calls the two CUs directly. This one-call form remains for the harnesses and the standalone synth
// top, which drive both halves through `mode`. Meow.

#include "modules/update_combine_CU.hpp"
#include "modules/update_step_CU.hpp"

namespace plalgo {

enum UpdateMode { UPDATE_COMBINE = 0, UPDATE_STEP = 1 };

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
    if (mode == UPDATE_COMBINE)
        update_combine_CU(axis, num_chunks, chunks_DDR, owners_DDR, fused_ops_DDR, filler_beat_offset, num_filler_beats, movable_DDR,
                          force_x_DDR, force_y_DDR, cur_grad_x_DDR, cur_grad_y_DDR,
                          next_grad_x_DDR, next_grad_y_DDR, combined_x_DDR, combined_y_DDR, inv_precond_DDR, norms_out);
    else
        update_step_CU(num_chunks, chunks_DDR, owners_DDR, fused_ops_DDR, filler_beat_offset, num_filler_beats, movable_DDR,
                       cur_node_x_DDR, cur_node_y_DDR, cur_probe_x_DDR, cur_probe_y_DDR, cur_grad_x_DDR, cur_grad_y_DDR,
                       next_node_x_DDR, next_node_y_DDR, next_probe_x_DDR, next_probe_y_DDR, inv_precond_DDR,
                       slot_words_DDR, slot_table_DDR, num_table_rows, scalars, norms_out);
}

} // namespace plalgo

#endif // PL_ITERATION_UPDATE_CU_HPP
