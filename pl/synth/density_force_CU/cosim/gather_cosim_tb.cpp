// gather_cosim_tb.cpp -- RTL co-simulation bench for the bank-column force gather (#48 step 4).
//
// What only the RTL can get wrong: a multiply-add fused into one rounding, the two ports' lane pick, the per-lane
// slow streams and the finish FIFO's pairing with the column sums. So the stream has: beats where all 16 slots sit on
// one spot (both lanes read every bank of their windows: both ports busy), beats of random cells, NO_DEPOSIT padding,
// cells clipped at the die edge, two chunks with borrowed beats the walk must skip, a filler tail, and slow macros,
// two of them in one lane on consecutive steps. The field is random with mixed signs and exponents.
//
// Golden: window_sum (the padded separable chain, plain C on a bank image of the field) per fast slot, times
// (lambda * weight); per slow slot the tile sums in tile order. Every force must match BIT FOR BIT, and the stream
// must cover steps that share a bank, steps that do not, and both lanes' slow paths; no step may need more than the
// URAM's two ports. Exit 0 = match. Meow.

#include "modules/density_force_CU.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

using namespace plalgo;

extern "C" void gather_cosim_top(const pinrec::SlotBeat*, const pinrec::SlotBeat*, const densrec::FootprintBeat*,
                                 const densrec::SlowSlot*, int, const densrec::Footprint*, int, const pinrec::SlotBeat*, int,
                                 float, float, float, float, float, int, const pinrec::ChunkDesc*, int, int,
                                 pinrec::SlotBeat*, int);

constexpr int BEATS_MAX = 64, TABLE_DEPTH = 16, SLOW_DEPTH = 16, CHUNKS_DEPTH = 4;
constexpr int GRID = densrec::GRID_MAX, GRID_BEATS = GRID * GRID / pinrec::LANES;
constexpr float BIN_W = 4.0f, BIN_H = 4.0f, TD = 0.8f, LAMBDA = 0.37f;
constexpr uint32_t FILLER = 3, MACRO = 4;

int main() {
    std::mt19937 rng(48);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    const float die = GRID * BIN_W;

    std::vector<densrec::Footprint> table(TABLE_DEPTH);
    const float widths[] = {5.0f, 7.0f, 3.0f, 4.5f};
    for (int t = 0; t < 4; t++) table[t] = densrec::make_footprint(widths[t], 4.0f, false, BIN_W, BIN_H, TD, true);
    table[MACRO] = densrec::make_footprint(40.0f, 36.0f, true, BIN_W, BIN_H, TD, true);
    const int num_footprints = 5;

    // Two chunks (owned beats, then 2 borrowed beats the walk skips), then the filler tail. Meow.
    const int owned[2] = {14, 12}, borrowed = 2, filler_beats = 6;
    std::vector<pinrec::ChunkDesc> chunks(CHUNKS_DEPTH);
    int beat = 0;
    std::vector<int> walked;
    for (int k = 0; k < 2; k++) {
        std::memset(&chunks[k], 0, sizeof chunks[k]);
        chunks[k].slot_beat_offset = beat;
        chunks[k].first_borrowed_slot = owned[k] * pinrec::LANES;
        for (int b = 0; b < owned[k]; b++) walked.push_back(beat + b);
        beat += owned[k] + borrowed;
    }
    const int filler_offset = beat;
    for (int b = 0; b < filler_beats; b++) walked.push_back(beat + b);
    const int num_beats = beat + filler_beats;

    std::vector<pinrec::SlotBeat> pos_x(BEATS_MAX), pos_y(BEATS_MAX);
    std::vector<densrec::FootprintBeat> index(BEATS_MAX);
    for (int b = 0; b < BEATS_MAX; b++)
        for (int j = 0; j < pinrec::LANES; j++) { pos_x[b].v[j] = NAN; pos_y[b].v[j] = NAN; index[b].idx[j] = densrec::NO_DEPOSIT; }
    std::vector<densrec::SlowSlot> slow(SLOW_DEPTH);
    int num_slow = 0;
    for (int b : walked) {
        const bool filler = b >= filler_offset;
        const bool pile = (b % 5 == 1);                 // all 16 on one spot
        for (int j = 0; j < pinrec::LANES; j++) {
            float x, y;
            if (pile) { x = 100.3f; y = 60.7f; }
            else if (j == 7 && b % 3 == 0) { x = die - 3.0f; y = -2.5f; }   // clipped at the die edge
            else { x = unit(rng) * (die - 6.0f); y = unit(rng) * (die - 6.0f); }
            pos_x[b].v[j] = x; pos_y[b].v[j] = y;
            index[b].idx[j] = filler ? FILLER : (j % 11 == 5 ? densrec::NO_DEPOSIT : (uint32_t)((b + j) % 3));
        }
    }
    // Slow macros: lane 0 (slots 0..7 of a beat) on two consecutive steps (slots 16b+0, 16b+1). And the card's deadlock
    // (adaptec1, bigblue4): 11 lane-0 macros on beats 2..12 before lane 1's first (beat 13). A single feeder in slot
    // order deadlocks the RTL (co-sim, 2026-11-26): the lane-0 run fills lane 0's 4-deep FIFO while the walk waits on
    // lane 1's first read. Ascending slot order. Meow.
    const int slow_slots[] = {2 * 16 + 4, 3 * 16 + 0, 3 * 16 + 1, 5 * 16 + 6,
                              6 * 16 + 2, 7 * 16 + 2, 8 * 16 + 2, 9 * 16 + 2, 10 * 16 + 2, 11 * 16 + 2, 12 * 16 + 2,
                              13 * 16 + 13, chunks[1].slot_beat_offset * 16 + 16 * 2 + 14};
    for (int s : slow_slots) {
        pos_x[s / 16].v[s % 16] = 70.0f + 10.0f * num_slow; pos_y[s / 16].v[s % 16] = 30.0f + 20.0f * num_slow;
        index[s / 16].idx[s % 16] = densrec::NO_DEPOSIT;
        slow[num_slow++] = densrec::SlowSlot{(uint32_t)s, MACRO};
    }

    // The field: random, mixed signs, exponents across 2^-20 .. 2^10; and its bank image for the golden. Meow.
    std::vector<float> field((size_t)GRID * GRID);
    for (float& e : field) e = (unit(rng) - 0.5f) * std::ldexp(1.0f, (int)(unit(rng) * 30.0f) - 20);
    std::vector<pinrec::SlotBeat> field_beats(GRID_BEATS);
    fieldtile::to_tiles(field.data(), &field_beats[0].v[0], GRID);   // efield_CU's DDR layout. Meow.
    static rho_word image[NUM_BANKS][BANK_WORDS];
    for (int col = 0; col < GRID; col++)
        for (int row = 0; row < GRID; row++) image[bank_of(col, row)][address_of(col, row)] = float_to_word(field[(size_t)col * GRID + row]);

    // Golden, per walked slot, and the coverage: how many lanes read each bank in a step. Meow.
    std::vector<float> expect;
    int over_ports = 0, shared = 0, clean = 0, slow_hits = 0;
    for (int b : walked) {
        for (int j = 0; j < pinrec::LANES; j++) {
            const int slot = b * 16 + j;
            const uint32_t idx = index[b].idx[j];
            float f = 0.0f;
            if (idx != densrec::NO_DEPOSIT) {
                const densrec::Footprint& fp = table[idx];
                const Window w = footprint_window(pos_x[b].v[j], pos_y[b].v[j], fp, GRID, 1.0f / BIN_W, 1.0f / BIN_H);
                f = (LAMBDA * fp.weight) * window_sum(w, w.col_lo, w.row_lo, BIN_W, BIN_H, image);
            } else {
                for (int s = 0; s < num_slow; s++)
                    if ((int)slow[s].slot == slot) {
                        const densrec::Footprint& fp = table[MACRO];
                        const Window w = footprint_window(pos_x[b].v[j], pos_y[b].v[j], fp, GRID, 1.0f / BIN_W, 1.0f / BIN_H);
                        float total = 0.0f;
                        for (int tc = w.col_lo / WINDOW; tc <= w.col_hi / WINDOW; tc++)
                            for (int tr = w.row_lo / WINDOW; tr <= w.row_hi / WINDOW; tr++)
                                total += window_sum(w, WINDOW * tc, WINDOW * tr, BIN_W, BIN_H, image);
                        f = (LAMBDA * fp.weight) * total;
                        slow_hits++;
                    }
            }
            expect.push_back(f);
        }
        for (int step = 0; step < GATHER_STEPS; step++) {
            int readers[NUM_BANKS] = {};
            for (int l = 0; l < GATHER_LANES; l++) {
                const int j = GATHER_STEPS * l + step;
                if (index[b].idx[j] == densrec::NO_DEPOSIT) continue;
                const Window w = footprint_window(pos_x[b].v[j], pos_y[b].v[j], table[index[b].idx[j]], GRID, 1.0f / BIN_W, 1.0f / BIN_H);
                for (int col = w.col_lo; col <= w.col_hi; col++)
                    for (int row = w.row_lo; row <= w.row_hi; row++)
                        if (overlap_x(w, col, BIN_W) > 0.0f && overlap_y(w, row, BIN_H) > 0.0f) readers[bank_of(col, row)]++;
            }
            int most_readers = 0;
            for (int r : readers) most_readers = std::max(most_readers, r);
            over_ports += most_readers > FIELD_PORTS;
            (most_readers > 1 ? shared : clean)++;
        }
    }

    const int num_force_beats = (int)walked.size();
    std::vector<pinrec::SlotBeat> force(BEATS_MAX);
    gather_cosim_top(pos_x.data(), pos_y.data(), index.data(), slow.data(), num_slow, table.data(), num_footprints,
                     field_beats.data(), GRID, BIN_W, BIN_H, 1.0f / BIN_W, 1.0f / BIN_H, LAMBDA, 2, chunks.data(),
                     filler_offset, filler_beats, force.data(), num_force_beats);

    int differ = 0, first = -1;
    for (size_t i = 0; i < expect.size(); i++) {
        const float got = force[i / pinrec::LANES].v[i % pinrec::LANES];
        if (std::memcmp(&got, &expect[i], sizeof got)) { differ++; if (first < 0) first = (int)i; }
    }
    const bool covered = over_ports == 0 && shared > 0 && clean > 0 && slow_hits == num_slow;
    printf("gather cosim: grid %d, %d walked beats of %d, %d steps share a bank, %d do not, %d exceed its ports, %d of %d slow slots walked: "
           "%d of %zu forces differ", GRID, num_force_beats, num_beats, shared, clean, over_ports, slow_hits, num_slow, differ, expect.size());
    if (first >= 0)
        printf(" (first: walked slot %d, got %.9g, expect %.9g)", first, force[first / 16].v[first % 16], expect[first]);
    const bool ok = differ == 0 && covered;
    printf(" -> %s\n", ok ? "PASS" : (covered ? "FAIL" : "FAIL (coverage)"));
    return ok ? 0 : 1;
}
