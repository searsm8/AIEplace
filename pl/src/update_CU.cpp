// update_CU.cpp -- kernel 1 of the placer_pl xclbin (#45): the per-iteration slot passes that are not density and not
// the gradient, on one clock of their own. A launch runs the phases set in `phase_mask`, always in this order:
//
//   PHASE_STEP       update_step_CU: k -> k+1 into the next buffers, borrowed copies sent
//   PHASE_COMBINE_X  update_combine_CU, x: borrowed gradients merged, - density force, norms
//   PHASE_COMBINE_Y  the same, y
//
// The xclbin's other kernels run between a launch of STEP and one of COMBINE: hpwl_gradient_pl (hpwl_gradient_pl.cpp:
// next probe positions -> next gradient, HPWL), density_CU_top (synth/density_CU: the deposit, then each axis's
// gather) and efield_CU_top with the AIE FFT graph (the field). All meet in DDR, never through the host: the gradient
// and the deposit read the next probe positions STEP wrote, and COMBINE reads the gradient and the gather's force_x /
// force_y at their slots.
//
// This is pl/src/top.cpp without DEPOSIT, GATHER (Mark, 2026-11-26: three kernels in one xclbin, because the one
// kernel did not route above 219.7 MHz, HANDOFF_45_full_top_20261117.md 4.6) and, since try 10 (Mark, 2026-12-02),
// HPWL. Ports: top's bundles less the density-only and gradient-only arrays; the CUs never run at once, so each array
// rides a bundle another phase leaves idle. Every scalar is its own argument: sw_emu (2022.2) cannot pass a by-value
// struct. Meow.

#include "modules/update_combine_CU.hpp"
#include "modules/update_step_CU.hpp"

using namespace plalgo;

enum PlacerPhase { PHASE_STEP = 0, PHASE_COMBINE_X = 1, PHASE_COMBINE_Y = 2, NUM_PHASES = 3 };
constexpr int phase_bit(int phase) { return 1 << phase; }
constexpr int PHASES_COMBINE = phase_bit(PHASE_COMBINE_X) | phase_bit(PHASE_COMBINE_Y);

extern "C" void update_CU(
        int phase_mask, int num_chunks,
        const pinrec::ChunkDesc* chunks,          // [2 * num_chunks]: x, then y
        const pinrec::FusedOwnerDesc* owners, const uint64_t* fused_ops,
        int filler_beat_offset, int num_filler_beats, const uint16_t* movable,
        const pinrec::SlotBeat* force_x, const pinrec::SlotBeat* force_y,   // density_CU_top's gather, at their slots
        const pinrec::SlotBeat* cur_node_x, const pinrec::SlotBeat* cur_node_y,
        const pinrec::SlotBeat* cur_probe_x, const pinrec::SlotBeat* cur_probe_y,
        const pinrec::SlotBeat* cur_grad_x, const pinrec::SlotBeat* cur_grad_y,
        pinrec::SlotBeat* next_node_x, pinrec::SlotBeat* next_node_y,
        pinrec::SlotBeat* next_probe_x, pinrec::SlotBeat* next_probe_y,
        pinrec::SlotBeat* next_grad_x, pinrec::SlotBeat* next_grad_y,   // hpwl_gradient_pl's
        pinrec::SlotBeat* combined_x, pinrec::SlotBeat* combined_y,     // the host passes next_grad's buffers
        pinrec::SlotBeat* inv_precond,
        const pinrec::SlotWordBeat* slot_words, const pinrec::SlotConstants* slot_table, int num_table_rows,
        float step_length, float momentum_coeff, float lambda_area_coef, int precond_enabled, int step_from_norms,
        float* norms) {
// 8 bundles (23 until 2026-12-22; 51ac9d6's map, less its hpwl arrays). The full card has 23 NoC slots for the four
// kernels' m_axi ports; at 38 ports v++ put a 512-bit SmartConnect with a clock crossing on 15 of them, 133 K FF in
// full_card_10. The phases never overlap, so a bundle carries one array per role and phase. Arrays that different
// processes stream at once sit on different channels: on one shared channel a full FIFO stalls the others' data
// (pl/synth/update_ports). By phase:
//
//   bundle.ch   STEP                  COMBINE axis a
//   gmem1.0     R cur_node_x          R force_x
//   gmem1.1     W next_node_x
//   gmem2.*     the same, y
//   gmem3.0     R cur_probe_x         R next_grad_x (merge)
//   gmem3.1     W next_probe_x        W combined_x
//   gmem4.*     the same, y
//   gmem5.0     R cur_grad_x          R cur_grad_x (x)
//   gmem5.1     R cur_grad_y          R cur_grad_y (y)
//   gmem5.2     W inv_precond         R inv_precond
//   gmem6.0     R slot_words
//   gmem6.1     R chunks, owners      R chunks, owners
//   gmem6.2     R slot_table, norms; W norms
//   gmem7       R movable (16 bits)   R movable
//   gmem8       R fused_ops (64 bits) R fused_ops
//
// movable and fused_ops keep their own bundles: HLS 2022.2 bursts an array only if it is as wide as its bundle. Meow.
#pragma HLS INTERFACE m_axi port=cur_node_x    bundle=gmem1 channel=0 offset=slave
#pragma HLS INTERFACE m_axi port=force_x       bundle=gmem1 channel=0 offset=slave
#pragma HLS INTERFACE m_axi port=next_node_x   bundle=gmem1 channel=1 offset=slave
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
#pragma HLS INTERFACE m_axi port=cur_grad_y    bundle=gmem5 channel=1 offset=slave
#pragma HLS INTERFACE m_axi port=inv_precond   bundle=gmem5 channel=2 offset=slave
#pragma HLS INTERFACE m_axi port=slot_words    bundle=gmem6 channel=0 offset=slave
#pragma HLS INTERFACE m_axi port=chunks        bundle=gmem6 channel=1 offset=slave
#pragma HLS INTERFACE m_axi port=owners        bundle=gmem6 channel=1 offset=slave
#pragma HLS INTERFACE m_axi port=slot_table    bundle=gmem6 channel=2 offset=slave
#pragma HLS INTERFACE m_axi port=norms         bundle=gmem6 channel=2 offset=slave
#pragma HLS INTERFACE m_axi port=movable       bundle=gmem7 offset=slave
#pragma HLS INTERFACE m_axi port=fused_ops     bundle=gmem8 offset=slave

    UpdateScalars step_scalars;
    step_scalars.step_length = step_length;
    step_scalars.momentum_coeff = momentum_coeff;
    step_scalars.lambda_area_coef = lambda_area_coef;
    step_scalars.precond_enabled = precond_enabled;
    step_scalars.step_from_norms = step_from_norms;

    // One call site per CU, so each is one instance in hardware, reused across the phases. Meow.
phases:
    for (int phase = 0; phase < NUM_PHASES; phase++) {
#pragma HLS LOOP_TRIPCOUNT max=3
        if (!((phase_mask >> phase) & 1)) continue;
        if (phase == PHASE_STEP) {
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
