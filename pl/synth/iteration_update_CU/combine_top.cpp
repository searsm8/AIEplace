// combine_top.cpp -- UPDATE_COMBINE alone, for a bounded C-synthesis run. Bundles as iteration_update_CU_top. Meow.

#include "modules/iteration_update_CU.hpp"

using namespace plalgo;

extern "C" void combine_top(
        int num_chunks, const pinrec::ChunkDesc* chunks, const pinrec::FusedOwnerDesc* owners, const uint64_t* fused_ops,
        int filler_beat_offset, int num_filler_beats, const uint16_t* movable,
        const pinrec::SlotBeat* force_x, const pinrec::SlotBeat* force_y,
        const pinrec::SlotBeat* cur_probe_x, const pinrec::SlotBeat* cur_probe_y,
        const pinrec::SlotBeat* cur_grad_x, const pinrec::SlotBeat* cur_grad_y,
        const pinrec::SlotBeat* next_probe_x, const pinrec::SlotBeat* next_probe_y,
        const pinrec::SlotBeat* next_grad_x, const pinrec::SlotBeat* next_grad_y,
        pinrec::SlotBeat* combined_x, pinrec::SlotBeat* combined_y,
        const pinrec::SlotBeat* inv_precond, float* norms) {
#pragma HLS INTERFACE m_axi port=chunks      bundle=gmem0 offset=slave
#pragma HLS INTERFACE m_axi port=owners      bundle=gmem0 offset=slave
#pragma HLS INTERFACE m_axi port=fused_ops   bundle=gmem1 offset=slave
#pragma HLS INTERFACE m_axi port=movable     bundle=gmem2 offset=slave
#pragma HLS INTERFACE m_axi port=force_x     bundle=gmem3 offset=slave
#pragma HLS INTERFACE m_axi port=force_y     bundle=gmem4 offset=slave
#pragma HLS INTERFACE m_axi port=cur_probe_x bundle=gmem7 offset=slave
#pragma HLS INTERFACE m_axi port=cur_probe_y bundle=gmem8 offset=slave
#pragma HLS INTERFACE m_axi port=cur_grad_x  bundle=gmem9 offset=slave
#pragma HLS INTERFACE m_axi port=cur_grad_y  bundle=gmem10 offset=slave
#pragma HLS INTERFACE m_axi port=next_probe_x bundle=gmem13 offset=slave
#pragma HLS INTERFACE m_axi port=next_probe_y bundle=gmem14 offset=slave
#pragma HLS INTERFACE m_axi port=next_grad_x bundle=gmem15 offset=slave
#pragma HLS INTERFACE m_axi port=next_grad_y bundle=gmem16 offset=slave
#pragma HLS INTERFACE m_axi port=inv_precond bundle=gmem17 offset=slave
#pragma HLS INTERFACE m_axi port=norms       bundle=gmem22 offset=slave
#pragma HLS INTERFACE m_axi port=combined_x  bundle=gmem23 offset=slave
#pragma HLS INTERFACE m_axi port=combined_y  bundle=gmem24 offset=slave
    static float ring_BRAM[MAX_BORROWERS][2][pinrec::BANKS][RING_ROWS];
#pragma HLS ARRAY_PARTITION variable=ring_BRAM complete dim=1
#pragma HLS ARRAY_PARTITION variable=ring_BRAM complete dim=2
#pragma HLS ARRAY_PARTITION variable=ring_BRAM complete dim=3
#pragma HLS BIND_STORAGE variable=ring_BRAM type=ram_2p impl=bram
    combine_pass(num_chunks, chunks, owners, fused_ops, filler_beat_offset, num_filler_beats, movable, force_x, force_y,
                 cur_probe_x, cur_probe_y, cur_grad_x, cur_grad_y, next_probe_x, next_probe_y, next_grad_x, next_grad_y,
                 combined_x, combined_y, inv_precond, ring_BRAM, norms);
}
