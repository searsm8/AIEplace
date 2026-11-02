// update_traffic_check -- iteration_update_CU's DDR reductions on every design, without the CU's cost per
// iteration (iteration_update_check holds the CU itself to the same bits on 5 designs).
//
//   update_traffic_check <config.toml> [iterations=30]
//
//   [1] STEP's constants: every movable slot rebuilt from build_step_constants' word + table must equal the
//       placer's area, pins and die ranges, bit for bit.
//   [2] |v_next - v|^2 summed in STEP, where both positions are in hand, so COMBINE need not read the four
//       probe arrays. Each iteration's sum must equal lipschitz_estimate's, bit for bit.
//
// A mutant (one slot's term dropped) must change the sum, or [2] proves nothing. Meow.

#include "placer/placer.hpp"

#include "../../../pl/test/tier1_stub.hpp"   // PL_TIER1_STUB + hls::stream stand-in, BEFORE the module
#include "modules/iteration_update_CU.hpp"
#include "step_constants.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

constexpr int STREAMS_TODAY = 31, STREAMS_REDUCED = 21;   // COMBINE 13 + STEP 18; COMBINE 9 + STEP 12

uint32_t bits_of(float value) { uint32_t b; std::memcpy(&b, &value, sizeof b); return b; }

pinrec::SlotConstants constants_of(const sw_flat::Placer& p, long slot, const float die_size[2], const float clamp_size[2]) {
    pinrec::SlotConstants c;
    pinrec::die_range(p.layout.width[slot], clamp_size[0], die_size[0], c.die_lo_x, c.die_hi_x);
    pinrec::die_range(p.layout.height[slot], clamp_size[1], die_size[1], c.die_lo_y, c.die_hi_y);
    c.area = p.area[slot];
    return c;
}

float step_pos_norm(sw_flat::Placer& p, long dropped_term = -1) {
    std::vector<float> terms(p.reduce_slots.size());
    for (size_t i = 0; i < terms.size(); i++) {
        const long slot = p.reduce_slots[i];
        const float dx = p.next.probe_pos[slot].x - p.current.probe_pos[slot].x;
        const float dy = p.next.probe_pos[slot].y - p.current.probe_pos[slot].y;
        terms[i] = (long)i == dropped_term ? 0.0f : dx * dx + dy * dy;
    }
    return p.reduce_sum(terms);
}

long largest_term(const sw_flat::Placer& p) {
    long best = 0;
    float best_term = -1.0f;
    for (size_t i = 0; i < p.reduce_slots.size(); i++) {
        const long slot = p.reduce_slots[i];
        const float dx = p.next.probe_pos[slot].x - p.current.probe_pos[slot].x;
        const float dy = p.next.probe_pos[slot].y - p.current.probe_pos[slot].y;
        if (dx * dx + dy * dy > best_term) { best_term = dx * dx + dy * dy; best = (long)i; }
    }
    return best;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: update_traffic_check <config.toml> [iterations]\n"); return 2; }
    const int iterations = argc > 2 ? std::atoi(argv[2]) : 30;
    sw_flat::Placer p;
    p.setup(sw_flat::read_placer_config(argv[1]));
    if (!p.cfg.reductions_lanes) { fprintf(stderr, "update_traffic_check: needs reductions = \"lanes\"\n"); return 2; }

    const float die_size[2] = {(float)p.die_w, (float)p.die_h};
    const float clamp_size[2] = {p.cfg.enable_density_clamp ? p.bin_w * (float)M_SQRT2 : 0.0f, p.cfg.enable_density_clamp ? p.bin_h * (float)M_SQRT2 : 0.0f};

    std::vector<float> pins(p.layout.num_slots, 0.0f);
    uint32_t max_pins = 0;
    for (int i = 0; i < p.filler_start; i++) {
        pins[p.reduce_slots[i]] = p.num_pins[p.reduce_slots[i]];
        max_pins = std::max(max_pins, (uint32_t)p.num_pins[p.reduce_slots[i]]);
    }
    const sw_flat::StepConstants constants = sw_flat::build_step_constants(p.layout.num_slots, p.reduce_slots, p.layout.width, p.layout.height,
                                                                           pins, clamp_size, die_size);
    long constants_differ = 0;
    for (long slot : p.reduce_slots) {
        const uint32_t word = constants.words[slot / pinrec::LANES].word[slot % pinrec::LANES];
        const pinrec::SlotConstants& rebuilt = constants.table[word >> pinrec::SLOT_WORD_PIN_BITS];
        const pinrec::SlotConstants today = constants_of(p, slot, die_size, clamp_size);
        const float pins_rebuilt = (float)(word & ((1u << pinrec::SLOT_WORD_PIN_BITS) - 1));
        constants_differ += std::memcmp(&rebuilt, &today, sizeof today) != 0 || bits_of(pins_rebuilt) != bits_of(pins[slot]);
    }

    const long beats = (long)p.lane_beats.size();
    printf("[info] beats %ld; DDR per iteration, slot arrays only: %.1f MB today, %.1f MB reduced\n", beats,
           beats * 64.0 * STREAMS_TODAY / 1e6, beats * 64.0 * STREAMS_REDUCED / 1e6);
    printf("[info] table %zu rows; max pins %u\n", constants.table.size(), max_pins);
    bool ok = true;
    if (constants_differ) { printf("FAIL [1] %ld slots differ rebuilt from word + table\n", constants_differ); ok = false; }
    else printf("ok   [1] %zu slots rebuilt from word + table\n", p.reduce_slots.size());

    p.initialization();
    long norms_differ = 0, mutants_missed = 0;
    int checked = 0;
    while (checked < iterations) {
        const float summed_in_step = step_pos_norm(p);
        const float mutant = step_pos_norm(p, largest_term(p));
        p.compute_hpwl_partials();
        p.compute_electric_fields();
        p.merge_borrowed_gradients();
        p.combine_gradients();
        p.step_length = p.lipschitz_estimate();
        norms_differ += bits_of(summed_in_step) != bits_of(p.last_pos_norm_sq);
        mutants_missed += bits_of(mutant) == bits_of(p.last_pos_norm_sq);
        checked++;
        p.record_iteration_results();
        p.update_schedule();
        if (p.check_convergence() || p.nan_detected) break;
        ++p.iteration;
        p.update_precond_weights();
        p.take_step();
    }
    if (norms_differ) { printf("FAIL [2] %ld of %d iterations differ\n", norms_differ, checked); ok = false; }
    else printf("ok   [2] |v_next - v|^2 from STEP on %d iterations\n", checked);
    if (mutants_missed) { printf("FAIL [2] the mutant survived %ld of %d iterations\n", mutants_missed, checked); ok = false; }
    printf(ok ? "PASS: update_traffic_check\n" : "FAIL: update_traffic_check\n");
    return ok ? 0 : 1;
}
