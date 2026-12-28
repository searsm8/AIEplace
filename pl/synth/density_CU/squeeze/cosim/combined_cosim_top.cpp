// combined_cosim_top.cpp -- ../../density_CU_top.cpp for RTL co-simulation: the same body (density_CU, both modes on one
// density_region) and bundles, plus `depth=` on every m_axi port, which co-simulation needs to size its memories. The
// two benches (deposit_view_tb.cpp, gather_view_tb.cpp) pad every array they pass to these depths. Meow.

#include "modules/density_force_CU.hpp"

using namespace plalgo;

constexpr int COSIM_SLOT_BEATS = 400, COSIM_GRID_BEATS = 256, COSIM_TABLE = 16, COSIM_SLOW = 16, COSIM_CHUNKS = 4;

extern "C" void density_CU_top(
        int mode, const pinrec::SlotBeat* pos_x, const pinrec::SlotBeat* pos_y, const densrec::FootprintBeat* footprint_idx,
        int num_slot_beats, int num_cell_beats, const densrec::SlowSlot* slow_slots, int num_slow_cells, int num_slow,
        const densrec::Footprint* footprints, int num_footprints, const densrec::FixedBeat* fixed_base, int grid_bins,
        float bin_w, float bin_h, float inv_bin_w, float inv_bin_h, float fixed_scale, float rho_unit,
        unsigned int overflow_cap, pinrec::SlotBeat* rho, unsigned long long* overflow_excess,
        const pinrec::SlotBeat* field, float lambda, int num_chunks, const pinrec::ChunkDesc* chunks,
        int filler_beat_offset, int num_filler_beats, pinrec::SlotBeat* force) {
#pragma HLS INTERFACE m_axi port=pos_x           bundle=gmem0 offset=slave depth=400
#pragma HLS INTERFACE m_axi port=fixed_base      bundle=gmem0 offset=slave depth=256
#pragma HLS INTERFACE m_axi port=rho             bundle=gmem0 offset=slave depth=256
#pragma HLS INTERFACE m_axi port=field           bundle=gmem0 offset=slave depth=256
#pragma HLS INTERFACE m_axi port=pos_y           bundle=gmem1 offset=slave depth=400
#pragma HLS INTERFACE m_axi port=slow_slots      bundle=gmem1 offset=slave depth=16
#pragma HLS INTERFACE m_axi port=footprint_idx   bundle=gmem2 offset=slave depth=400
#pragma HLS INTERFACE m_axi port=footprints      bundle=gmem2 offset=slave depth=16
#pragma HLS INTERFACE m_axi port=chunks          bundle=gmem2 offset=slave depth=4
#pragma HLS INTERFACE m_axi port=overflow_excess bundle=gmem2 offset=slave depth=1
#pragma HLS INTERFACE m_axi port=force           bundle=gmem3 offset=slave depth=400
    static rho_word rho_URAM[NUM_BANKS][BANK_WORDS];
#pragma HLS ARRAY_PARTITION variable=rho_URAM complete dim=1
#pragma HLS BIND_STORAGE variable=rho_URAM type=ram_t2p impl=uram latency=3
    uint64_t excess = 0;
    density_CU(mode, pos_x, pos_y, footprint_idx, num_slot_beats, num_cell_beats, slow_slots, num_slow_cells, num_slow,
               footprints, num_footprints, fixed_base, grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h, fixed_scale, rho_unit,
               overflow_cap, rho, excess, field, lambda, num_chunks, chunks, filler_beat_offset, num_filler_beats, force,
               rho_URAM);
    if (mode == 0) *overflow_excess = excess;
}
