// density_CU_top.cpp -- standalone kernel top for the density CU (#48): the deposit (bin_density_CU) and,
// on the same 64 URAM banks, one axis of the force gather (density_force_CU), selected by `mode`. On the device
// the two run in turn each iteration on one set of banks; this kernel is how they are routed together, alone.
// Scalars on control. Named for both outputs, the density map and the density force: renamed from
// bin_density_CU_top (and pl/synth/bin_density_CU) by Mark, 2026-11-26.
// Kernel 2 of placer_pl (#45, 2026-11-26): the gather writes each force at its own slot and the overflow excess goes
// to DDR, so placer_pl's COMBINE and the host read them where they are. Meow.

#include "modules/density_force_CU.hpp"

using namespace plalgo;

constexpr int MODE_DEPOSIT = 0;   // rho and the overflow excess from the positions
constexpr int MODE_GATHER  = 1;   // one axis's forces from that axis's field

extern "C" void density_CU_top(
        int                            mode,
        const pinrec::SlotBeat*        pos_x,
        const pinrec::SlotBeat*        pos_y,
        const densrec::FootprintBeat*  footprint_idx,
        int                            num_slot_beats,
        int                            num_cell_beats,
        const densrec::SlowSlot*       slow_slots,
        int                            num_slow_cells,
        int                            num_slow,
        const densrec::Footprint*      footprints,
        int                            num_footprints,
        const densrec::FixedBeat*      fixed_base,
        int                            grid_bins,         // not "bins": a SystemVerilog keyword, which breaks co-sim. Meow.
        float                          bin_w,
        float                          bin_h,
        float                          inv_bin_w,
        float                          inv_bin_h,
        float                          fixed_scale,
        float                          rho_unit,
        unsigned int                   overflow_cap,
        pinrec::SlotBeat*              rho,
        unsigned long long*            overflow_excess,   // deposit out: [1], in DDR (XRT cannot read an s_axilite output)
        const pinrec::SlotBeat*        field,             // gather: this axis's E, efield_CU's tiles
        float                          lambda,
        int                            num_chunks,
        const pinrec::ChunkDesc*       chunks,
        int                            filler_beat_offset,
        int                            num_filler_beats,
        pinrec::SlotBeat*              force) {           // gather out: at each owned / filler slot, num_slot_beats long
// Three read ports, one per stream a walk reads at a beat per cycle (the deposit's deal_beats, the gather's
// gather_prepare); every other input rides on one of them, read in a phase of its own (#48: was 7 ports). The
// forces get the fourth: they are written while the walk reads. The excess shares gmem2's narrow tables. Meow.
#pragma HLS INTERFACE m_axi port=pos_x         bundle=gmem0 offset=slave
#pragma HLS INTERFACE m_axi port=fixed_base    bundle=gmem0 offset=slave
#pragma HLS INTERFACE m_axi port=rho           bundle=gmem0 offset=slave
#pragma HLS INTERFACE m_axi port=field         bundle=gmem0 offset=slave
#pragma HLS INTERFACE m_axi port=pos_y         bundle=gmem1 offset=slave
#pragma HLS INTERFACE m_axi port=slow_slots    bundle=gmem1 offset=slave
#pragma HLS INTERFACE m_axi port=footprint_idx bundle=gmem2 offset=slave
#pragma HLS INTERFACE m_axi port=footprints    bundle=gmem2 offset=slave
#pragma HLS INTERFACE m_axi port=chunks        bundle=gmem2 offset=slave
#pragma HLS INTERFACE m_axi port=overflow_excess bundle=gmem2 offset=slave
#pragma HLS INTERFACE m_axi port=force         bundle=gmem3 offset=slave

    // The banks both modes share. ram_t2p: two words per bank per cycle for the loads and the drain, read and
    // write for drain_bank_column, two reads for gather_column. Static: one set of URAMs for both branches. Meow.
    static rho_word rho_URAM[NUM_BANKS][BANK_WORDS];
#pragma HLS ARRAY_PARTITION variable=rho_URAM complete dim=1
#pragma HLS BIND_STORAGE variable=rho_URAM type=ram_t2p impl=uram latency=3

    if (mode == MODE_DEPOSIT) {
        uint64_t excess = 0;
        bin_density(pos_x, pos_y, footprint_idx, num_slot_beats, num_cell_beats, slow_slots, num_slow_cells, num_slow,
                    footprints, num_footprints, fixed_base, grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h, fixed_scale,
                    rho_unit, overflow_cap, rho, excess, rho_URAM);
        *overflow_excess = excess;
    } else {
        density_force_slots(pos_x, pos_y, footprint_idx, slow_slots, num_slow, footprints, num_footprints, field, grid_bins,
                            bin_w, bin_h, inv_bin_w, inv_bin_h, lambda, num_chunks, chunks, filler_beat_offset, num_filler_beats,
                            rho_URAM, force);
    }
}
