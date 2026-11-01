#ifndef PL_HPWL_GRADIENT_CYCLE_COUNTERS_HPP
#define PL_HPWL_GRADIENT_CYCLE_COUNTERS_HPP

// cycle_counters -- where hpwl_gradient_CU spends its time on the card (#45). Only built with
// -DPL_HPWL_COUNTERS (the kernel takes one more port, gmem4); without it the macros below are empty
// and the design is untouched.
//
// One free-running counter, cycle_recorder, runs beside the CU in a top-level DATAFLOW region. Each
// stage's loop writes a mark on its last iteration and the recorder stamps it, so a stage's span is
// the distance between consecutive stamps and the spans add up to the total with nothing unaccounted
// for. A pipelined loop freezes whole when it stalls, so it cannot count its own stalls: the stalls
// are read from stream_probe, a non-blocking relay on each stream of the beat loop that runs every
// cycle whatever the stages around it do. Meow.

#include <cstdint>
#if defined(PL_HPWL_COUNTERS) && !defined(PL_TIER1_STUB)
#include <hls_stream.h>
#endif
#include "format/pin_record.hpp"

namespace plalgo {

enum CounterId : uint32_t {
    MARK_OFFSET_TABLE, MARK_EXP_LUT,                             // once per call
    MARK_LOAD, MARK_REFRESH, MARK_GROUP_ENDS, MARK_BEAT_LOOP,    // per chunk, in this order
    MARK_FOLD, MARK_DRAIN,
    MARK_DONE,                                                   // last: the end of the compute pass
    // After MARK_BEAT_LOOP, one (waited for input, blocked on output, beats forwarded) per stream. Meow.
    PROBE_RECORDS_STARVED, PROBE_RECORDS_BLOCKED, PROBE_RECORDS_BEATS,   // DDR -> stage A
    PROBE_PINS_STARVED, PROBE_PINS_BLOCKED, PROBE_PINS_BEATS,            // stage A -> stage B
    PROBE_SUMS_STARVED, PROBE_SUMS_BLOCKED, PROBE_SUMS_BEATS,            // stage B -> stage C
};

struct CounterMark { uint32_t id, value; };
struct CounterEntry { uint32_t cycle, id, value, pad; };   // counters_DDR[0].value = entries after it
constexpr int MAX_COUNTER_ENTRIES = 511;                   // 3 + 15 per chunk: 33 chunks, the host fails a full log

#ifdef PL_HPWL_COUNTERS

#define PL_MARKS_PARAM , hls::stream<CounterMark>& marks
#define PL_MARKS_ARG   , marks
#define PL_MARK_LAST(iteration, count, mark_id) if ((iteration) == (count) - 1) marks.write(CounterMark{mark_id, 0});

struct ProbeCounts { uint32_t starved, blocked, forwarded; };

// Pass the fifo's beats on, one per cycle at best, and say what every other cycle was spent on.
// Non-blocking on both sides, so the loop turns every cycle: starved + blocked + forwarded is the
// time from its start to the last beat. Meow.
template <typename Beat>
static void stream_probe(hls::stream<Beat>& in, hls::stream<Beat>& out, int num_beats, hls::stream<ProbeCounts>& counts) {
    uint32_t starved = 0, blocked = 0;
    int forwarded = 0;
probe_beats:
    while (forwarded < num_beats) {
#pragma HLS PIPELINE II=1
        if (in.empty()) starved++;
        else if (out.full()) blocked++;
        else { out.write(in.read()); forwarded++; }
    }
    counts.write(ProbeCounts{starved, blocked, (uint32_t)forwarded});
}

// The DDR read split from stage A, so the probe can sit between them. Meow.
static void fetch_records(const pinrec::RecordBeat* records_DDR, int num_beats, hls::stream<pinrec::RecordBeat>& record_beats) {
fetch_records:
    for (int beat = 0; beat < num_beats; beat++) {
#pragma HLS PIPELINE II=1
        record_beats.write(records_DDR[beat]);
    }
}

// Runs after the probes. MARK_BEAT_LOOP only opens the group: its write carries a constant, so HLS
// schedules it at this process's start. PROBE_RECORDS_STARVED's stamp is the beat loop's end, the last
// beat entering stage C (stage C's remaining ~60 pipeline cycles fall into the next span). Meow.
static void report_probes(hls::stream<ProbeCounts>& records_counts, hls::stream<ProbeCounts>& pins_counts,
                          hls::stream<ProbeCounts>& sums_counts, hls::stream<CounterMark>& marks) {
    const ProbeCounts records = records_counts.read(), pins = pins_counts.read(), sums = sums_counts.read();
    marks.write(CounterMark{MARK_BEAT_LOOP, 0});
    marks.write(CounterMark{PROBE_RECORDS_STARVED, records.starved});
    marks.write(CounterMark{PROBE_RECORDS_BLOCKED, records.blocked});
    marks.write(CounterMark{PROBE_RECORDS_BEATS, records.forwarded});
    marks.write(CounterMark{PROBE_PINS_STARVED, pins.starved});
    marks.write(CounterMark{PROBE_PINS_BLOCKED, pins.blocked});
    marks.write(CounterMark{PROBE_PINS_BEATS, pins.forwarded});
    marks.write(CounterMark{PROBE_SUMS_STARVED, sums.starved});
    marks.write(CounterMark{PROBE_SUMS_BLOCKED, sums.blocked});
    marks.write(CounterMark{PROBE_SUMS_BEATS, sums.forwarded});
}

// Stamps every mark with the cycle it arrived, then writes the log out, after the run it measures,
// so the write cannot disturb it. Meow.
static void cycle_recorder(hls::stream<CounterMark>& marks, CounterEntry* counters_DDR) {
    CounterEntry log_BRAM[MAX_COUNTER_ENTRIES];
    uint32_t cycle = 0;
    int num_entries = 0;
    bool done = false;
record_marks:
    while (!done) {
#pragma HLS PIPELINE II=1
        CounterMark mark;
        if (marks.read_nb(mark)) {
            if (num_entries < MAX_COUNTER_ENTRIES) log_BRAM[num_entries++] = CounterEntry{cycle, mark.id, mark.value, 0};
            done = mark.id == MARK_DONE;
        }
        cycle++;
    }
write_log:
    for (int entry = 0; entry < num_entries; entry++) {
#pragma HLS PIPELINE II=1
        counters_DDR[entry + 1] = log_BRAM[entry];
    }
    counters_DDR[0] = CounterEntry{0, 0, (uint32_t)num_entries, 0};
}

#else

#define PL_MARKS_PARAM
#define PL_MARKS_ARG
#define PL_MARK_LAST(iteration, count, mark_id)

#endif // PL_HPWL_COUNTERS

} // namespace plalgo

#endif // PL_HPWL_GRADIENT_CYCLE_COUNTERS_HPP
