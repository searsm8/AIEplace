// density_force_check -- #48 plan step 3: pl/src/modules/density_force_CU.hpp against sw_flat's
// Placer::separable_force ([sw_flat] force_sum = "separable"), on a real design part-way through placement,
// BIT FOR BIT, both axes.
//
//   density_force_check <config.toml> [iterations=30]
//
// Runs sw_flat_place to `iterations` with the device's density settings (as bin_density_check), then gives
// density_force_CU the same probe positions, footprint table (weight unscaled), slow list, the placer's field
// per axis, density_weight and COMBINE's chunk descriptors, and maps its stream back to slots by COMBINE's
// walk. Checks, each a verdict:
//   [1] force     every OWNED and FILLER slot's force bit-equal to separable_force, per axis; every other
//                 lane of the stream 0; the stream exactly COMBINE's beat count
//   [2] coverage  every OWNED / FILLER slot lies in the walk, and every slow slot is one of them
//   [3] mutant    every bin of E raised by one ulp: over half the forces must change
//   [4] mutant    the last slow slot dropped from the list: its force must change (designs with slow slots)
//   [5] order     the bin-by-bin sum (force_sum = "bins") differs from the CU somewhere: the check can tell
//                 one summation order from another
// Meow.

#include "density_inputs.hpp"

#include "modules/density_force_CU.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace sw_flat;
using pinrec::LANES;

namespace {

bool same_bits(float a, float b) { return std::memcmp(&a, &b, sizeof a) == 0; }

struct Walk { std::vector<long> beats; };   // COMBINE's walk, beat by beat

struct Inputs {
    std::vector<pinrec::SlotBeat> pos_x, pos_y;
    std::vector<densrec::FootprintBeat> index;
    std::vector<pinrec::ChunkDesc> chunks;
    int filler_beat_offset = 0, num_filler_beats = 0;
};

// One axis on the CU; returns its stream as a per-slot image (NaN where the walk never went). Meow.
std::vector<float> run_device(const Placer& p, const DensityInputs& in, const Inputs& dev, const std::vector<float>& field,
                              const Walk& walk, long& beats_out) {
    std::vector<pinrec::SlotBeat> field_beats(field.size() / LANES);
    fieldtile::to_tiles(field.data(), &field_beats[0].v[0], p.bins);   // efield_CU's DDR layout. Meow.
    hls::stream<pinrec::SlotBeat> out;
    plalgo::density_force_CU(dev.pos_x.data(), dev.pos_y.data(), dev.index.data(), in.slow.data(), (int)in.slow.size(),
                             in.footprints.data(), (int)in.footprints.size(), field_beats.data(), p.bins, p.bin_w, p.bin_h,
                             in.inv_bin_w, in.inv_bin_h, p.density_weight, (int)dev.chunks.size(), dev.chunks.data(),
                             dev.filler_beat_offset, dev.num_filler_beats, out);
    std::vector<float> image(p.layout.num_slots, NAN);
    beats_out = 0;
    pinrec::SlotBeat beat;
    while (out.read_nb(beat)) {
        if (beats_out < (long)walk.beats.size())
            for (int j = 0; j < LANES; j++) image[walk.beats[beats_out] * LANES + j] = beat.v[j];
        beats_out++;
    }
    return image;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: density_force_check <config.toml> [iterations]\n"); return 2; }
    PlacerConfig cfg = read_placer_config(argv[1]);
    cfg.dump_schedule_trace = false;
    cfg.slot_order_deposit = true;
    cfg.overflow_snapshot = true;
    cfg.fixed_base_exact = true;
    cfg.deposit_fixed = true;
    cfg.bin_index_multiply = true;
    cfg.force_separable = true;
    Placer p;
    p.setup(cfg);
    const std::string tag = p.design.name + " (grid " + std::to_string(p.bins) + ")";
    if (p.bins > densrec::GRID_MAX || p.bins % fieldtile::TILE || p.layout.first_filler_slot % LANES) {
        printf("FAIL %s: grid outside the CU's range or filler tail not beat-aligned\n", tag.c_str());
        return 1;
    }
    p.run_until(argc > 2 ? atoi(argv[2]) : 30);

    const DensityInputs in = make_density_inputs(p);
    const long num_slots = p.layout.num_slots;
    Inputs dev;
    dev.pos_x.resize(num_slots / LANES); dev.pos_y.resize(num_slots / LANES); dev.index.resize(num_slots / LANES);
    for (long s = 0; s < num_slots; s++) {
        dev.pos_x[s / LANES].v[s % LANES] = p.next.probe_pos[s].x;
        dev.pos_y[s / LANES].v[s % LANES] = p.next.probe_pos[s].y;
        dev.index[s / LANES].idx[s % LANES] = in.index[s];
    }
    dev.chunks = packer::chunked_device_arrays(p.chunked, 0, std::vector<float>(p.chunked.global.kind.size(), 0.0f)).desc;
    dev.filler_beat_offset = (int)(p.layout.first_filler_slot / LANES);
    dev.num_filler_beats = (int)((num_slots - p.layout.first_filler_slot) / LANES);

    Walk walk;
    for (const pinrec::ChunkDesc& d : dev.chunks)
        for (int b = 0; b < d.first_borrowed_slot / LANES; b++) walk.beats.push_back(d.slot_beat_offset + b);
    for (int b = 0; b < dev.num_filler_beats; b++) walk.beats.push_back(dev.filler_beat_offset + b);

    bool ok = true;
    std::vector<char> in_walk(num_slots, 0);
    for (long beat : walk.beats) for (int j = 0; j < LANES; j++) in_walk[beat * LANES + j] = 1;
    long movable = 0, missing = 0, slow_missing = 0;
    for (long s = 0; s < num_slots; s++) {
        const bool m = p.layout.role[s] == SlotRole::OWNED || p.layout.role[s] == SlotRole::FILLER;
        movable += m;
        missing += m && !in_walk[s];
    }
    for (const densrec::SlowSlot& slow : in.slow) slow_missing += !in_walk[slow.slot];
    const bool coverage_ok = missing == 0 && slow_missing == 0 && (int)in.slow.size() <= plalgo::SLOW_MAX;
    printf("%s [2] %s walk: %zu beats, %ld movable slots (%ld outside it), %zu slow (%ld outside it, max %d)\n",
           coverage_ok ? "ok  " : "FAIL", tag.c_str(), walk.beats.size(), movable, missing, in.slow.size(), slow_missing,
           plalgo::SLOW_MAX);
    ok &= coverage_ok;
    if (!coverage_ok) { printf("FAIL %s\n", tag.c_str()); return 1; }

    std::vector<Gradient> golden(num_slots);
    for (long s = 0; s < num_slots; s++)
        if (p.layout.role[s] == SlotRole::OWNED || p.layout.role[s] == SlotRole::FILLER) golden[s] = p.separable_force(s, p.density_weight);

    std::vector<float> field[2];
    for (int axis = 0; axis < 2; axis++) {
        field[axis].resize(p.efield.size());
        for (size_t bin = 0; bin < p.efield.size(); bin++) field[axis][bin] = axis ? p.efield[bin].y : p.efield[bin].x;
    }
    auto golden_of = [&](long s, int axis) { return axis ? golden[s].y : golden[s].x; };

    std::vector<float> device[2];
    for (int axis = 0; axis < 2; axis++) {
        long beats = 0, differ = 0, nonzero_other = 0, first_bad = -1;
        device[axis] = run_device(p, in, dev, field[axis], walk, beats);
        for (long beat : walk.beats)
            for (int j = 0; j < LANES; j++) {
                const long s = beat * LANES + j;
                const bool m = p.layout.role[s] == SlotRole::OWNED || p.layout.role[s] == SlotRole::FILLER;
                if (m && !same_bits(device[axis][s], golden_of(s, axis))) { differ++; if (first_bad < 0) first_bad = s; }
                if (!m && !same_bits(device[axis][s], 0.0f)) nonzero_other++;
            }
        const bool axis_ok = differ == 0 && nonzero_other == 0 && beats == (long)walk.beats.size();
        printf("%s [1] %s axis %c after %d iterations: %ld of %ld slots differ, %ld other lanes nonzero, %ld of %zu beats",
               axis_ok ? "ok  " : "FAIL", tag.c_str(), "xy"[axis], p.iteration, differ, movable, nonzero_other, beats,
               walk.beats.size());
        if (first_bad >= 0) printf("; slot %ld: CU %.9e sw_flat %.9e", first_bad, device[axis][first_bad], golden_of(first_bad, axis));
        printf("\n");
        ok &= axis_ok;
    }

    // [3]: every bin one ulp up. One bin alone is not a fair mutant: at a window's edge its term can be lost
    // in the rounding of the sum (seen on mms/adaptec1). With all of a cell's bins nudged, most forces
    // must move; the bound is half the slots. Meow.
    std::vector<float> nudged = field[0];
    for (float& e : nudged) e = std::nextafter(e, INFINITY);
    long beats = 0, nudge_differ = 0;
    const std::vector<float> nudged_force = run_device(p, in, dev, nudged, walk, beats);
    for (long s = 0; s < num_slots; s++)
        if (p.layout.role[s] == SlotRole::OWNED || p.layout.role[s] == SlotRole::FILLER)
            nudge_differ += !same_bits(nudged_force[s], device[0][s]);
    const bool nudge_caught = 2 * nudge_differ > movable;
    printf("%s [3] %s mutant (E one ulp up everywhere): %ld of %ld forces changed\n", nudge_caught ? "ok  " : "FAIL",
           tag.c_str(), nudge_differ, movable);
    ok &= nudge_caught;

    if (!in.slow.empty()) {
        DensityInputs dropped = in;
        const long slow_slot = dropped.slow.back().slot;
        dropped.slow.pop_back();
        const bool drop_caught = !same_bits(run_device(p, dropped, dev, field[0], walk, beats)[slow_slot], device[0][slow_slot]);
        printf("%s [4] %s mutant (slow slot %ld dropped): its force %s\n", drop_caught ? "ok  " : "FAIL", tag.c_str(),
               slow_slot, drop_caught ? "changed" : "UNCHANGED");
        ok &= drop_caught;
    }

    long order_differ = 0;
    p.cfg.force_separable = false;
    for (long s = 0; s < num_slots; s++)
        if (p.layout.role[s] == SlotRole::OWNED || p.layout.role[s] == SlotRole::FILLER)
            order_differ += !same_bits(p.electrostatic_force(s, p.density_weight).x, device[0][s]);
    printf("%s [5] %s the bin-by-bin order differs from the CU on %ld of %ld slots (axis x)\n", order_differ ? "ok  " : "FAIL",
           tag.c_str(), order_differ, movable);
    ok &= order_differ > 0;

    printf("%s %s\n", ok ? "PASS" : "FAIL", tag.c_str());
    return ok ? 0 : 1;
}
