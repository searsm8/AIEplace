#ifndef PL_ITERATION_UPDATE_STREAMS_HPP
#define PL_ITERATION_UPDATE_STREAMS_HPP

// update_streams -- what update_combine_CU and update_step_CU share: the scalars and the norms buffer, the
// segment walk (each chunk's OWNED beats [slot_beat_offset, + first_borrowed_slot / 16), then the filler tail),
// and the DDR readers and writer that stream one array per process. Meow.

#include "format/slot_constants.hpp"
#include "modules/iteration_update/bb_step.hpp"
#include "modules/iteration_update/borrowed_exchange.hpp"
#include "modules/iteration_update/slot_reduce.hpp"
#include "modules/hpwl_gradient/slot_arrays.hpp"   // ONCHIP_ARRAY

#include <cmath>
#ifndef PL_TIER1_STUB   // tier-1 harnesses supply an hls::stream stand-in (test/tier1_stub.hpp)
#include <hls_stream.h>
#endif

// Cycles per beat of the math loops (Mark, 2026-11-01). HLS shares every float unit over this many cycles:
// 640 -> 408 DSP at 2, and the three CUs fit the chip's 1,968 at 1,923. The arithmetic is unchanged. Meow.
#ifndef PL_UPDATE_BEAT_II
#define PL_UPDATE_BEAT_II 2
#endif

namespace plalgo {

// Host -> device, UPDATE_STEP only. lambda_area_coef = precond_coef * density_weight, as sw_flat forms it.
// step_length is read only when step_from_norms is 0: initialization's steps, whose length the host estimates. Meow.
struct UpdateScalars {
    float step_length, momentum_coeff, lambda_area_coef;
    int   precond_enabled;
    int   step_from_norms;
};

// The norms buffer: COMBINE x writes [0, 3), COMBINE y [3, 6), STEP [6, 10). Meow.
constexpr int COMBINE_NORMS = 0, COMBINE_AXIS_NORMS = 3, STEP_NORMS = 6, NUM_NORMS = 10;
constexpr int NORM_GRAD = 0, NORM_GWL = 1, NORM_GDEN = 2;   // within one axis's COMBINE block
constexpr int NORM_POS = STEP_NORMS + 2;             // |v_next - v|^2
constexpr int NORM_STEP_LENGTH = STEP_NORMS + 3;     // the step STEP took

// A COMBINE norm over both axes: the x call's sum, then the y call's, as sw_flat adds them. The ONE place
// that order lives, for STEP and the host alike. Meow.
static float combine_norm(const float norms[NUM_NORMS], int k) {
    return norms[COMBINE_NORMS + k] + norms[COMBINE_NORMS + COMBINE_AXIS_NORMS + k];
}

// std::max(a, b) and std::clamp(v, lo, hi) as libstdc++ writes them, so a NaN goes where sw_flat's goes. Meow.
static float std_max(float a, float b) { return a < b ? b : a; }
static float std_clamp(float v, float lo, float hi) { return v < lo ? lo : (hi < v ? hi : v); }

struct Segment { int base, owned_beats, shared_beats, num_ops, op_offset; bool filler; };

static Segment segment_of(int seg, int num_chunks, const pinrec::ChunkDesc* chunks_DDR, const pinrec::FusedOwnerDesc& own,
                          int filler_beat_offset, int num_filler_beats, bool send) {
#pragma HLS INLINE
    Segment g;
    g.filler = seg == num_chunks;
    if (g.filler) { g.base = filler_beat_offset; g.owned_beats = num_filler_beats; g.shared_beats = 0; g.num_ops = 0; g.op_offset = 0; return g; }
    const pinrec::ChunkDesc desc = chunks_DDR[seg];
    g.base = desc.slot_beat_offset;
    g.owned_beats = desc.first_borrowed_slot / pinrec::LANES;
    g.shared_beats = desc.first_private_slot / pinrec::LANES;
    g.num_ops = send ? own.num_send_ops : own.num_merge_ops;
    g.op_offset = send ? own.send_op_offset : own.merge_op_offset;
    return g;
}

// One segment for the process that walks its op list. Meow.
struct OwnedSegment { Segment g; pinrec::FusedOwnerDesc own; };

// The beats one reader streams for a segment. Meow.
struct BeatRange { int base, num_beats; };

constexpr int READ_FIFO_DEPTH = 16;
constexpr int COMBINE_READERS = 6;   // movable, force, cur_grad, inv_precond, combine_stage, the combined writer
constexpr int STEP_READERS    = 12;  // movable, cur_node x/y, cur_probe x/y, cur_grad x/y, slot_words, step_stage,
                                     // the next_node x/y and inv_precond writers

// Every process needs the segments, and chunks_DDR and owners_DDR have one reader in a dataflow region, so
// this reads them and hands each process its copy. Meow.
template <int NUM_READERS>
static void segment_source(int num_chunks, const pinrec::ChunkDesc* chunks_DDR, const pinrec::FusedOwnerDesc* owners_DDR,
                           int filler_beat_offset, int num_filler_beats, bool send,
                           hls::stream<OwnedSegment>& segments, hls::stream<BeatRange> ranges[NUM_READERS]) {
segment_source_loop:
    for (int seg = 0; seg <= num_chunks; seg++) {
        OwnedSegment out;
        out.own = seg < num_chunks ? owners_DDR[seg] : pinrec::FusedOwnerDesc{};
        out.g = segment_of(seg, num_chunks, chunks_DDR, out.own, filler_beat_offset, num_filler_beats, send);
        segments.write(out);
        const BeatRange range = {out.g.base, out.g.owned_beats};
        for (int r = 0; r < NUM_READERS; r++) {
#pragma HLS UNROLL
            ranges[r].write(range);
        }
    }
}

// A plain sequential loop in its own function is what lets HLS infer the burst (pl/synth/update_ports). Meow.
template <class T>
static void read_beat_range(const T* a_DDR, int base, int num_beats, hls::stream<T>& a_out) {
read_beat_range_loop:
    for (int b = 0; b < num_beats; b++) {
#pragma HLS LOOP_TRIPCOUNT max=65536
#pragma HLS PIPELINE II=1
        a_out.write(a_DDR[base + b]);
    }
}

// One array, in owned-beat order, ahead of the math: no array read here is written in the same call. Meow.
template <class T>
static void read_owned_beats(const T* a_DDR, int num_chunks, hls::stream<BeatRange>& ranges, hls::stream<T>& a_out) {
read_owned_beats_loop:
    for (int seg = 0; seg <= num_chunks; seg++) {
        const BeatRange range = ranges.read();
        read_beat_range(a_DDR, range.base, range.num_beats, a_out);
    }
}

// One axis's array: two plain loops, never a selected pointer, as hpwl_gradient_CU picks its axis. Meow.
template <class T>
static void read_axis_owned_beats(int axis, const T* x_DDR, const T* y_DDR, int num_chunks, hls::stream<BeatRange>& ranges,
                                  hls::stream<T>& a_out) {
    if (axis) read_owned_beats(y_DDR, num_chunks, ranges, a_out);
    else      read_owned_beats(x_DDR, num_chunks, ranges, a_out);
}

// The writer's mirror of read_beat_range: a sequential loop of its own, so the write bursts. Meow.
template <class T>
static void write_beat_range(T* a_DDR, int base, int num_beats, hls::stream<T>& a_in) {
write_beat_range_loop:
    for (int b = 0; b < num_beats; b++) {
#pragma HLS LOOP_TRIPCOUNT max=65536
#pragma HLS PIPELINE II=1
        a_DDR[base + b] = a_in.read();
    }
}

// One array's owned beats back to DDR, in the order the math produced them. Meow.
template <class T>
static void write_owned_beats(T* a_DDR, int num_chunks, hls::stream<BeatRange>& ranges, hls::stream<T>& a_in) {
write_owned_beats_segments:
    for (int seg = 0; seg <= num_chunks; seg++) {
        const BeatRange range = ranges.read();
        write_beat_range(a_DDR, range.base, range.num_beats, a_in);
    }
}

// One axis's owned beats back to DDR, in the order combine_stage produced them. Meow.
template <class T>
static void write_axis_owned_beats(int axis, T* x_DDR, T* y_DDR, int num_chunks, hls::stream<BeatRange>& ranges, hls::stream<T>& a_in) {
write_owned_beats_loop:
    for (int seg = 0; seg <= num_chunks; seg++) {
        const BeatRange range = ranges.read();
        if (axis) write_beat_range(y_DDR, range.base, range.num_beats, a_in);
        else      write_beat_range(x_DDR, range.base, range.num_beats, a_in);
    }
}

static void reset_exchange(int next_row_REG[MAX_BORROWERS][pinrec::BANKS], int beat_count_REG[MAX_BORROWERS],
                           bool held_REG[MAX_BORROWERS][pinrec::LANES]) {
#pragma HLS INLINE
    for (int s = 0; s < MAX_BORROWERS; s++) {
        beat_count_REG[s] = 0;
        for (int b = 0; b < pinrec::BANKS; b++) next_row_REG[s][b] = 0;
        for (int j = 0; j < pinrec::LANES; j++) held_REG[s][j] = false;
    }
}

} // namespace plalgo

#endif // PL_ITERATION_UPDATE_STREAMS_HPP
