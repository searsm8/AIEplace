// iteration_update_CU_top.cpp -- standalone kernel top for the module's C-synthesis check (#45 step 6).
// The m_axi bundles are update_CU's 8 (pl/src/update_CU.cpp explains the map), so cosim/ exercises their sharing. Scalars
// on control. Meow.

#include "modules/iteration_update_CU.hpp"

using namespace plalgo;

extern "C" void iteration_update_CU_top(
        int mode, int axis, int num_chunks,   // axis: COMBINE's (0 = x, 1 = y); STEP ignores it
        const pinrec::ChunkDesc* chunks, const pinrec::FusedOwnerDesc* owners, const uint64_t* fused_ops,
        int filler_beat_offset, int num_filler_beats, const uint16_t* movable,
        const pinrec::SlotBeat* force_x, const pinrec::SlotBeat* force_y,
        const pinrec::SlotBeat* cur_node_x, const pinrec::SlotBeat* cur_node_y,
        const pinrec::SlotBeat* cur_probe_x, const pinrec::SlotBeat* cur_probe_y,
        const pinrec::SlotBeat* cur_grad_x, const pinrec::SlotBeat* cur_grad_y,
        pinrec::SlotBeat* next_node_x, pinrec::SlotBeat* next_node_y,
        pinrec::SlotBeat* next_probe_x, pinrec::SlotBeat* next_probe_y,
        const pinrec::SlotBeat* next_grad_x, const pinrec::SlotBeat* next_grad_y,
        pinrec::SlotBeat* combined_x, pinrec::SlotBeat* combined_y,   // the host passes next_grad's buffers
        pinrec::SlotBeat* inv_precond,
        const pinrec::SlotWordBeat* slot_words, const pinrec::SlotConstants* slot_table, int num_table_rows,
        UpdateScalars scalars, float* norms) {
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

    iteration_update_CU(mode, axis, num_chunks, chunks, owners, fused_ops, filler_beat_offset, num_filler_beats, movable,
                        force_x, force_y, cur_node_x, cur_node_y, cur_probe_x, cur_probe_y, cur_grad_x, cur_grad_y,
                        next_node_x, next_node_y, next_probe_x, next_probe_y, next_grad_x, next_grad_y, combined_x, combined_y, inv_precond,
                        slot_words, slot_table, num_table_rows, scalars, norms);
}
