// gather_read_model -- #48 plan step 2: how many cells per cycle the force gather (density_force_CU) can
// read its field at, from bin_density_CU's 64 URAM banks (8 x 8 interleaved, bank = 8*(col%8) + row%8),
// each true dual port: two reads per bank per cycle. Every cell reads the bins of its window (<= 4 x 4, so
// <= 16 distinct banks, one read each); the padded positions outside it read nothing.
//
//   gather_read_model <config.toml> [iteration=30]
//
// Runs sw_flat_place to `iteration` with the device's density settings, then streams the fast slots
// (OWNED and FILLER, fits_window) in COMBINE's walk order -- ascending slot, which is each chunk's owned
// beats, then the filler tail -- through L lanes per cycle:
//   in-order       take cells in stream order while each still finds a free port on every bank it reads;
//                  the first that does not stalls to the next cycle
//   ooo-W          each cycle, scan the W oldest unissued cells oldest first and issue any that fit, up
//                  to L; W is the reorder buffer the in-order output would need
// Prints cells per cycle for each, against L (the most L lanes can give) and 128 ports / reads per cell
// (every port busy). Two lanes always issue (any two windows fit in two ports per bank): checked.
//   quad           the bank-column gather (#48, 2026-11-14): 4 lanes in lockstep, lane l taking slots 4l..4l+3 of
//                  each beat one per cycle, so a cycle's quad is slots 16b + k, +4, +8, +12; a quad takes 1 cycle,
//                  or 2 if any bank is read by 3 or 4 of its lanes. Every slot of every beat, the dead ones
//                  reading nothing (so borrowed beats, which the walk skips, are counted too). Meow.

#include "density_inputs.hpp"
#include "modules/bin_density_CU.hpp"

#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace sw_flat;

namespace {

constexpr int PORTS = 2;
constexpr int LANES[] = {2, 4, 8};
constexpr int LOOKAHEAD[] = {16, 64};

bool fits(uint64_t mask, const int used[plalgo::NUM_BANKS]) {
    for (uint64_t rest = mask; rest; rest &= rest - 1)
        if (used[__builtin_ctzll(rest)] >= PORTS) return false;
    return true;
}

void take(uint64_t mask, int used[plalgo::NUM_BANKS]) {
    for (uint64_t rest = mask; rest; rest &= rest - 1) used[__builtin_ctzll(rest)]++;
}

long cycles_in_order(const std::vector<uint64_t>& cells, int lanes) {
    long cycles = 0;
    for (size_t next = 0; next < cells.size(); cycles++) {
        int used[plalgo::NUM_BANKS] = {};
        for (int l = 0; l < lanes && next < cells.size() && fits(cells[next], used); l++) take(cells[next++], used);
    }
    return cycles;
}

long cycles_out_of_order(const std::vector<uint64_t>& cells, int lanes, int lookahead) {
    std::vector<char> issued(cells.size(), 0);
    size_t head = 0;
    long cycles = 0;
    while (head < cells.size()) {
        int used[plalgo::NUM_BANKS] = {};
        int taken = 0;
        for (size_t i = head; i < cells.size() && i < head + lookahead && taken < lanes; i++)
            if (!issued[i] && fits(cells[i], used)) { take(cells[i], used); issued[i] = 1; taken++; }
        while (head < cells.size() && issued[head]) head++;
        cycles++;
    }
    return cycles;
}

// Cycles for the quad scheme over every slot's bank mask (0 for a slot that reads nothing). Meow.
long cycles_quad(const std::vector<uint64_t>& slot_masks) {
    long cycles = 0;
    for (size_t beat = 0; beat * pinrec::LANES < slot_masks.size(); beat++)
        for (int k = 0; k < 4; k++) {
            int used[plalgo::NUM_BANKS] = {};
            bool conflict = false;
            for (int l = 0; l < 4; l++) {
                const size_t slot = beat * pinrec::LANES + 4 * l + k;
                const uint64_t mask = slot < slot_masks.size() ? slot_masks[slot] : 0;
                for (uint64_t rest = mask; rest; rest &= rest - 1) conflict |= ++used[__builtin_ctzll(rest)] > PORTS;
            }
            cycles += conflict ? 2 : 1;
        }
    return cycles;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: gather_read_model <config.toml> [iteration]\n"); return 2; }
    PlacerConfig cfg = read_placer_config(argv[1]);
    cfg.dump_schedule_trace = false;
    cfg.slot_order_deposit = true;
    cfg.overflow_snapshot = true;
    cfg.fixed_base_exact = true;
    cfg.deposit_fixed = true;
    cfg.bin_index_multiply = true;
    cfg.force_separable = true;
    Placer placer;
    placer.setup(cfg);
    placer.run_until(argc > 2 ? atoi(argv[2]) : 30);

    const DensityInputs in = make_density_inputs(placer);
    std::vector<uint64_t> cells, slot_masks(placer.layout.num_slots, 0);
    double reads = 0;
    for (long slot = 0; slot < placer.layout.num_slots; slot++) {
        const uint32_t idx = in.index[slot];
        if (idx == densrec::NO_DEPOSIT) continue;
        const Position& p = placer.next.probe_pos[slot];
        const plalgo::Window w = plalgo::footprint_window(p.x, p.y, in.footprints[idx], placer.bins, in.inv_bin_w, in.inv_bin_h);
        uint64_t mask = 0;
        for (int col = w.col_lo; col <= w.col_hi; col++)
            for (int row = w.row_lo; row <= w.row_hi; row++) mask |= 1ull << plalgo::bank_of(col, row);
        cells.push_back(mask);
        slot_masks[slot] = mask;
        reads += __builtin_popcountll(mask);
    }
    const double per_cell = reads / cells.size();
    printf("%s grid %d, iteration %d: %zu fast cells, %zu slow; %.2f reads per cell (all 128 ports busy: %.2f cells/cycle)\n",
           placer.design.name.c_str(), placer.bins, placer.iteration, cells.size(), in.slow.size(), per_cell,
           plalgo::NUM_BANKS * PORTS / per_cell);

    bool ok = true;
    printf("  %5s %10s %10s %10s\n", "lanes", "in-order", "ooo-16", "ooo-64");
    for (int lanes : LANES) {
        const double in_order = (double)cells.size() / cycles_in_order(cells, lanes);
        printf("  %5d %10.3f", lanes, in_order);
        for (int lookahead : LOOKAHEAD) printf(" %10.3f", (double)cells.size() / cycles_out_of_order(cells, lanes, lookahead));
        printf("\n");
        if (lanes == 2 && cycles_in_order(cells, 2) != (long)(cells.size() + 1) / 2) ok = false;
    }
    const long quad = cycles_quad(slot_masks), two_lane = (long)(slot_masks.size() / pinrec::LANES) * (pinrec::LANES / 2);
    printf("  quad (4 lanes, 1 or 2 cycles): %ld cycles, %.3f cells/cycle; 2 lanes (today): %ld cycles; %.2fx\n",
           quad, (double)cells.size() / quad, two_lane, (double)two_lane / quad);
    printf("%s two lanes never stall\n", ok ? "ok  " : "FAIL");
    return ok ? 0 : 1;
}
