// density_force_CU_top.cpp -- standalone kernel top for density_force_CU's C-synthesis check (#48 plan step 4,
// before it moves inside bin_density_CU): one m_axi bundle per DDR stream, the force out as an AXI stream. Meow.

#include "modules/density_force_CU.hpp"

using namespace plalgo;

extern "C" void density_force_CU_top(
        const pinrec::SlotBeat*        pos_x,
        const pinrec::SlotBeat*        pos_y,
        const densrec::FootprintBeat*  footprint_idx,
        const densrec::SlowSlot*       slow_slots,
        int                            num_slow,
        const densrec::Footprint*      footprints,
        int                            num_footprints,
        const pinrec::SlotBeat*        field,
        int                            grid_bins,         // not "bins": a SystemVerilog keyword
        float                          bin_w,
        float                          bin_h,
        float                          inv_bin_w,
        float                          inv_bin_h,
        float                          lambda,
        int                            num_chunks,
        const pinrec::ChunkDesc*       chunks,
        int                            filler_beat_offset,
        int                            num_filler_beats,
        hls::stream<pinrec::SlotBeat>& force_out) {
#pragma HLS INTERFACE m_axi port=pos_x         bundle=gmem0 offset=slave
#pragma HLS INTERFACE m_axi port=pos_y         bundle=gmem1 offset=slave
#pragma HLS INTERFACE m_axi port=footprint_idx bundle=gmem2 offset=slave
#pragma HLS INTERFACE m_axi port=footprints    bundle=gmem3 offset=slave
#pragma HLS INTERFACE m_axi port=field         bundle=gmem4 offset=slave
#pragma HLS INTERFACE m_axi port=slow_slots    bundle=gmem6 offset=slave
#pragma HLS INTERFACE m_axi port=chunks        bundle=gmem7 offset=slave
#pragma HLS INTERFACE axis  port=force_out
    density_force_CU(pos_x, pos_y, footprint_idx, slow_slots, num_slow, footprints, num_footprints, field, grid_bins, bin_w, bin_h,
                     inv_bin_w, inv_bin_h, lambda, num_chunks, chunks, filler_beat_offset, num_filler_beats, force_out);
}
