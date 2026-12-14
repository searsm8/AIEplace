// deposit_view_tb.cpp -- ../../cosim/cosim_tb.cpp (the deposit bench and its golden, unchanged) run on the combined
// density_CU_top in mode 0: the bench's call goes to deposit_view, which pads its arrays to the co-sim depths and
// passes dummies for the gather's ports. Meow.

#define density_CU_top deposit_view
#include "../../cosim/cosim_tb.cpp"
#undef density_CU_top

extern "C" void density_CU_top(int, const pinrec::SlotBeat*, const pinrec::SlotBeat*, const densrec::FootprintBeat*, int, int,
                               const densrec::SlowSlot*, int, int, const densrec::Footprint*, int, const densrec::FixedBeat*,
                               int, float, float, float, float, float, float, unsigned int, pinrec::SlotBeat*,
                               unsigned long long*, const pinrec::SlotBeat*, float, int, const pinrec::ChunkDesc*, int, int,
                               pinrec::SlotBeat*);

template <typename T>
static std::vector<T> padded(const T* data, int count, int depth) {
    std::vector<T> out(depth);
    std::memset(out.data(), 0, sizeof(T) * depth);
    std::memcpy(out.data(), data, sizeof(T) * count);
    return out;
}

extern "C" void deposit_view(const pinrec::SlotBeat* pos_x, const pinrec::SlotBeat* pos_y,
                             const densrec::FootprintBeat* footprint_idx, int num_slot_beats, int num_cell_beats,
                             const densrec::SlowSlot* slow_slots, int num_slow_cells, int num_slow,
                             const densrec::Footprint* footprints, int num_footprints, const densrec::FixedBeat* fixed_base,
                             int grid_bins, float bin_w, float bin_h, float inv_bin_w, float inv_bin_h, float fixed_scale,
                             float rho_unit, unsigned int overflow_cap, pinrec::SlotBeat* rho,
                             unsigned long long* overflow_excess) {
    const int grid_beats = grid_bins * grid_bins / pinrec::LANES;
    auto x = padded(pos_x, BEATS_MAX, 400), y = padded(pos_y, BEATS_MAX, 400);
    auto index = padded(footprint_idx, BEATS_MAX, 400);
    auto slow = padded(slow_slots, 8, 16);
    auto table = padded(footprints, TABLE_DEPTH, 16);
    auto base = padded(fixed_base, grid_beats, 256);
    std::vector<pinrec::SlotBeat> rho_out(256), field(256), force(400);
    std::vector<pinrec::ChunkDesc> chunks(4);
    std::memset(field.data(), 0, sizeof(pinrec::SlotBeat) * 256);
    std::memset(chunks.data(), 0, sizeof(pinrec::ChunkDesc) * 4);
    density_CU_top(0, x.data(), y.data(), index.data(), num_slot_beats, num_cell_beats, slow.data(), num_slow_cells,
                   num_slow, table.data(), num_footprints, base.data(), grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h,
                   fixed_scale, rho_unit, overflow_cap, rho_out.data(), overflow_excess, field.data(), 1.0f, 0,
                   chunks.data(), 0, 0, force.data());
    std::memcpy(rho, rho_out.data(), sizeof(pinrec::SlotBeat) * grid_beats);
}
