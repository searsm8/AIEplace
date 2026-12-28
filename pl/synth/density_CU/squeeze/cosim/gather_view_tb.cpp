// gather_view_tb.cpp -- ../../../density_force_CU/cosim/gather_cosim_tb.cpp (the gather bench and its golden, unchanged)
// run on the combined density_CU_top in mode 1: the bench's call goes to gather_view, which pads its arrays to the
// co-sim depths, passes dummies for the deposit's ports, and packs the forces the kernel wrote at their slots into the
// walk order the bench compares. Meow.

#define gather_cosim_top gather_view
#include "../../../density_force_CU/cosim/gather_cosim_tb.cpp"
#undef gather_cosim_top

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

extern "C" void gather_view(const pinrec::SlotBeat* pos_x, const pinrec::SlotBeat* pos_y,
                            const densrec::FootprintBeat* footprint_idx, const densrec::SlowSlot* slow_slots, int num_slow,
                            const densrec::Footprint* footprints, int num_footprints, const pinrec::SlotBeat* field,
                            int grid_bins, float bin_w, float bin_h, float inv_bin_w, float inv_bin_h, float lambda,
                            int num_chunks, const pinrec::ChunkDesc* chunks, int filler_beat_offset, int num_filler_beats,
                            pinrec::SlotBeat* force, int num_force_beats) {
    auto x = padded(pos_x, BEATS_MAX, 400), y = padded(pos_y, BEATS_MAX, 400);
    auto index = padded(footprint_idx, BEATS_MAX, 400);
    auto slow = padded(slow_slots, SLOW_DEPTH, 16);
    auto table = padded(footprints, TABLE_DEPTH, 16);
    auto field_in = padded(field, GRID_BEATS, 256);
    auto chunk_in = padded(chunks, CHUNKS_DEPTH, 4);
    std::vector<densrec::FixedBeat> base(256);
    std::memset(base.data(), 0, sizeof(densrec::FixedBeat) * 256);
    std::vector<pinrec::SlotBeat> rho(256), at_slots(400);
    std::memset(at_slots.data(), 0, sizeof(pinrec::SlotBeat) * 400);
    unsigned long long excess = 0;
    density_CU_top(1, x.data(), y.data(), index.data(), 0, 0, slow.data(), 0, num_slow, table.data(), num_footprints,
                   base.data(), grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h, 1.0f, 1.0f, 0, rho.data(), &excess,
                   field_in.data(), lambda, num_chunks, chunk_in.data(), filler_beat_offset, num_filler_beats,
                   at_slots.data());
    int out = 0;
    for (int k = 0; k < num_chunks; k++)
        for (int b = 0; b < (int)(chunks[k].first_borrowed_slot / pinrec::LANES); b++)
            force[out++] = at_slots[chunks[k].slot_beat_offset + b];
    for (int b = 0; b < num_filler_beats; b++) force[out++] = at_slots[filler_beat_offset + b];
    if (out != num_force_beats) printf("gather_view: packed %d beats, the bench walked %d\n", out, num_force_beats);
}
