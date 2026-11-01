#ifndef PL_TEST_HPWL_COUNTERS_CHECK_HPP
#define PL_TEST_HPWL_COUNTERS_CHECK_HPP

// hpwl_counters_check -- reads the log hpwl_gradient_CU's cycle_recorder writes (-DPL_HPWL_COUNTERS)
// into per-stage cycles, and asserts it. Shared by the tier-1 harness and hpwl_gradient_xrt.
//
// Structure holds everywhere: every expected mark, in order, stamps never going backwards, every
// probe forwarding exactly the chunk's beats. `real_cycles` adds what only a clocked run can claim
// (hw_emu, hw; g++ and sw_emu have no clock): a stage takes at least its beats, and the probes,
// counting on their own, agree with the stamps on how long the beat loop ran. Meow.

#include "modules/hpwl_gradient/cycle_counters.hpp"

#include <algorithm>
#include <cstdio>
#include <vector>

namespace counters {

using plalgo::CounterEntry;

constexpr int NUM_STAGES = plalgo::MARK_DONE + 1;
constexpr int BEAT_LOOP_LATENCY_MAX = 256;   // stage C's tail and the region's start: observed well under this
inline const char* STAGE_NAME[NUM_STAGES] = {"offset_table", "exp_lut", "load", "refresh", "group_ends", "beat_loop", "fold", "drain", "finish"};

// One call's log, added up. stage_beats[s] is the beats the packer says stage s moves. Meow.
struct Summary {
    uint64_t total = 0;
    uint64_t stage[NUM_STAGES] = {};
    uint64_t stage_beats[NUM_STAGES] = {};
    uint64_t probe[9] = {};   // PROBE_RECORDS_STARVED .. PROBE_SUMS_BEATS
};

// `log` as the recorder wrote it. Returns the number of violations, each printed. Meow.
inline int check_counter_log(const CounterEntry* log, const std::vector<pinrec::ChunkDesc>& desc, bool real_cycles, Summary& out)
{
    int failures = 0;
    const auto fail = [&](const char* what, long k, long have, long want) {
        printf("FAIL counters: %s, chunk %ld: %ld, need %ld\n", what, k, have, want);
        failures++;
    };
    const int num_entries = (int)log[0].value;
    if (num_entries >= plalgo::MAX_COUNTER_ENTRIES) { fail("log full", -1, num_entries, plalgo::MAX_COUNTER_ENTRIES - 1); return failures; }

    int entry = 0;
    uint64_t previous_stamp = 0;
    // The next entry, which must be `id`; its span since the previous stage mark goes to `stage`.
    // stamp_entries_on reads the stamp that many entries later. Meow.
    const auto take_stage = [&](uint32_t id, long k, uint64_t beats, int stamp_entries_on = 0) -> uint64_t {
        if (entry >= num_entries || log[entry + 1].id != id) { fail("mark out of order", k, entry < num_entries ? (long)log[entry + 1].id : -1, id); return 0; }
        const uint64_t stamp = log[std::min(entry + 1 + stamp_entries_on, num_entries)].cycle;
        if (stamp < previous_stamp) fail("stamp went backwards", k, (long)stamp, (long)previous_stamp);
        const uint64_t span = stamp - previous_stamp;
        out.stage[id] += span;
        out.stage_beats[id] += beats;
        if (real_cycles && span < beats) fail(STAGE_NAME[id], k, (long)span, (long)beats);
        previous_stamp = stamp;
        entry++;
        return span;
    };

    take_stage(plalgo::MARK_OFFSET_TABLE, -1, 0);
    take_stage(plalgo::MARK_EXP_LUT, -1, 0);
    for (size_t k = 0; k < desc.size(); k++) {
        const pinrec::ChunkDesc& d = desc[k];
        const int movable_slot_beats = d.first_fixed_slot / pinrec::LANES;
        if (d.num_slot_beats > 0) take_stage(plalgo::MARK_LOAD, k, d.num_slot_beats);
        if (d.num_macro_beats > 0) take_stage(plalgo::MARK_REFRESH, k, d.num_macro_beats);
        take_stage(plalgo::MARK_GROUP_ENDS, k, pinrec::NUM_GROUP_ENDS);
        // MARK_BEAT_LOOP's write carries a constant, so HLS schedules it as report_probes starts (seen in
        // hw_emu: always 5 cycles). The first probe entry carries data read from the probes: that is the end. Meow.
        const uint64_t beat_span = take_stage(plalgo::MARK_BEAT_LOOP, k, d.num_beats, 1);
        uint64_t probe_values[9];
        for (int p = 0; p < 9; p++) {
            const uint32_t id = plalgo::PROBE_RECORDS_STARVED + p;
            if (entry >= num_entries || log[entry + 1].id != id) { fail("probe out of order", k, entry < num_entries ? (long)log[entry + 1].id : -1, id); return failures; }
            probe_values[p] = log[entry + 1].value;
            out.probe[p] += probe_values[p];
            entry++;
        }
        for (int stream = 0; stream < 3; stream++) {
            if ((long)probe_values[3 * stream + 2] != d.num_beats) fail("probe beats", k, (long)probe_values[3 * stream + 2], d.num_beats);
            const uint64_t probe_cycles = probe_values[3 * stream] + probe_values[3 * stream + 1] + probe_values[3 * stream + 2];
            if (real_cycles && (probe_cycles > beat_span || probe_cycles + BEAT_LOOP_LATENCY_MAX < beat_span))
                fail("probe cycles vs beat loop span", k, (long)probe_cycles, (long)beat_span);
        }
        if (d.num_macro_beats > 0) take_stage(plalgo::MARK_FOLD, k, d.num_macro_beats);
        if (movable_slot_beats > 0) take_stage(plalgo::MARK_DRAIN, k, movable_slot_beats);
    }
    take_stage(plalgo::MARK_DONE, -1, 0);
    if (entry != num_entries) fail("marks left over", -1, entry, num_entries);
    out.total = previous_stamp;
    uint64_t stage_sum = 0;
    for (int s = 0; s < NUM_STAGES; s++) stage_sum += out.stage[s];
    if (stage_sum != out.total) fail("stages do not sum to the total", -1, (long)stage_sum, (long)out.total);
    return failures;
}

} // namespace counters

#endif // PL_TEST_HPWL_COUNTERS_CHECK_HPP
