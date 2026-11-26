// gather_cosim_top.cpp -- the force gather (density_force_DDR) for RTL co-simulation, on its own banks, with
// `depth=` on every m_axi port (gather_cosim_tb.cpp pads its arrays to them). Meow.

#include "modules/density_force_CU.hpp"

using namespace plalgo;

extern "C" void gather_cosim_top(
        const pinrec::SlotBeat*        pos_x,
        const pinrec::SlotBeat*        pos_y,
        const densrec::FootprintBeat*  footprint_idx,
        const densrec::SlowSlot*       slow_slots,
        int                            num_slow,
        const densrec::Footprint*      footprints,
        int                            num_footprints,
        const pinrec::SlotBeat*        field,
        int                            grid_bins,
        float                          bin_w,
        float                          bin_h,
        float                          inv_bin_w,
        float                          inv_bin_h,
        float                          lambda,
        int                            num_chunks,
        const pinrec::ChunkDesc*       chunks,
        int                            filler_beat_offset,
        int                            num_filler_beats,
        pinrec::SlotBeat*              force,
        int                            num_force_beats) {
#pragma HLS INTERFACE m_axi port=pos_x         bundle=gmem0 offset=slave depth=64
#pragma HLS INTERFACE m_axi port=field         bundle=gmem0 offset=slave depth=256
#pragma HLS INTERFACE m_axi port=pos_y         bundle=gmem1 offset=slave depth=64
#pragma HLS INTERFACE m_axi port=slow_slots    bundle=gmem1 offset=slave depth=16
#pragma HLS INTERFACE m_axi port=footprint_idx bundle=gmem2 offset=slave depth=64
#pragma HLS INTERFACE m_axi port=footprints    bundle=gmem2 offset=slave depth=16
#pragma HLS INTERFACE m_axi port=chunks        bundle=gmem2 offset=slave depth=4
#pragma HLS INTERFACE m_axi port=force         bundle=gmem3 offset=slave depth=64
    static rho_word field_URAM[NUM_BANKS][BANK_WORDS];
#pragma HLS ARRAY_PARTITION variable=field_URAM complete dim=1
#pragma HLS BIND_STORAGE variable=field_URAM type=ram_t2p impl=uram latency=3
    density_force_DDR(pos_x, pos_y, footprint_idx, slow_slots, num_slow, footprints, num_footprints, field, grid_bins, bin_w,
                      bin_h, inv_bin_w, inv_bin_h, lambda, num_chunks, chunks, filler_beat_offset, num_filler_beats, field_URAM,
                      force, num_force_beats);
}
