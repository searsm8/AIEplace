#ifndef PL_HPWL_GRADIENT_WA_SUMS_HPP
#define PL_HPWL_GRADIENT_WA_SUMS_HPP

// wa_sums -- stage B of the WA-gradient beat loop (#41): pin positions + net bbox -> per-pin exp
// terms (Dhar Fig. 5) and per-net WA sums B+, C+, B-, C- (four dhar_tree<AddOp>, Fig. 6/7).
// Exponents are shifted by the net's bbox, so every a is in [0, 1]; exp comes from the host LUT
// exp(-d/gamma) with linear interpolation -- same arithmetic as sw_only computeHpwlPartials_CPU.
//
// Large nets: the net's bbox arrives from stage A on net_bboxes, popped on the net's first real
// beat (the beat is held until it arrives: the wait for A to finish the net). Its sums cover all its beats, so each
// beat's degree-16 sums go into a window of the last MAX_SPAN beats, as A's bbox does; the net's
// last real beat reduces the newest `span` entries and pushes them to stage C on net_sums.
//
// Owns lut_BRAM inside the beat-loop DATAFLOW region (read only). Meow.
// From vck5000/bring_up/hpwl_gradient_computer/src/modules/wa_sums.hpp @ 41f2193 (#45). Meow.

#include <cstdio>
#include <cstdlib>
#include "modules/hpwl_gradient/hpwl_CU.hpp"

namespace plalgo {

// Production LUT is 242 entries (GAMMA_MULT / PLACE_STEP_NORM + 2, compile-time constants on every host).
// 256 fits each 64-bit copy in one RAMB36; at 1024 the 32 copies took 64 (2026-11-11). Meow.
constexpr int GRAD_LUT_MAX = 256;
constexpr int EXP_LOOKUPS  = 2 * pinrec::LANES;   // a+ and a- per lane

// (lut[i], lut[i+1]) in one word: an interpolated lookup is ONE read (D8). Meow.
struct LutPair { float lo; float hi; };

// The beat loop's float ops (wa_sums, wa_gradient) at the DSP's full pipeline depth: IP latency 2
// for add/sub, 3 for mul, the most primitivedsp offers. At the default depth (1 and 2) the 250 MHz
// route failed into the DSP's first internal register (DSP_FPM_PIPEREG, build G). The extra stage
// is inside the DSP, so the arithmetic is unchanged; these loops have no float recurrence, so II
// stays 1. Not for a read-add-write inside a hazard distance (grad_URAM's +=). Meow.
static inline float beat_add(float a, float b) {
#pragma HLS INLINE
    const float sum = a + b;
#pragma HLS BIND_OP variable=sum op=fadd impl=primitivedsp latency=2
    return sum;
}
static inline float beat_sub(float a, float b) {
#pragma HLS INLINE
    const float difference = a - b;
#pragma HLS BIND_OP variable=difference op=fsub impl=primitivedsp latency=2
    return difference;
}
static inline float beat_mul(float a, float b) {
#pragma HLS INLINE
    const float product = a * b;
#pragma HLS BIND_OP variable=product op=fmul impl=primitivedsp latency=3
    return product;
}

struct AddOp {
    static inline float apply(float a, float b) { return beat_add(a, b); }
    static inline float identity() { return 0.0f; }
};

// Same arithmetic as hpwl_lut_exp, so the result is bit-identical to the pl_algo module's. Meow.
static inline float lut_exp_pair(const LutPair lut_BRAM[GRAD_LUT_MAX], int lut_size, float inv_lut_step, float d) {
#pragma HLS INLINE
    const float idx_f = beat_mul(d, inv_lut_step);
    const int   idx   = (int)idx_f;
    if (idx >= lut_size - 1) return 0.0f;
    const float frac  = beat_sub(idx_f, (float)idx);
    const LutPair pair = lut_BRAM[idx];
    return beat_add(beat_mul(pair.lo, beat_sub(1.0f, frac)), beat_mul(pair.hi, frac));
}

// One copy per concurrent lookup: 32 lookups per beat, one read each. Meow.
static void load_exp_lut(const float* exp_lut_DDR, int lut_size, LutPair lut_BRAM[EXP_LOOKUPS][GRAD_LUT_MAX] PL_MARKS_PARAM) {
#ifndef __SYNTHESIS__
    if (lut_size > GRAD_LUT_MAX) { std::fprintf(stderr, "load_exp_lut: lut_size %d > GRAD_LUT_MAX %d\n", lut_size, GRAD_LUT_MAX); std::abort(); }   // every g++ check stops here. Meow.
#endif
    float prev = 0.0f;
    // Copy the exp table DDR -> BRAM, storing each entry with its neighbour so one read gives both
    // points the interpolation needs. Meow.
load_lut:
    for (int i = 0; i < lut_size; i++) {
#pragma HLS PIPELINE II=1
        PL_MARK_LAST(i, lut_size, MARK_EXP_LUT)
        const float value = exp_lut_DDR[i];
        if (i > 0)
            for (int copy = 0; copy < EXP_LOOKUPS; copy++) lut_BRAM[copy][i - 1] = LutPair{prev, value};
        prev = value;
    }
    for (int copy = 0; copy < EXP_LOOKUPS; copy++) lut_BRAM[copy][lut_size - 1] = LutPair{prev, 0.0f};   // never read: idx < lut_size-1
}

// LANE_NET.of[degree_idx][i] = i / degree, lane i's net in a beat: a 15-entry ROM per lane, so stage B
// builds no per-lane divider to read PinBeat's per-net bbox (a runtime i / degree cost +34 K LUT). Meow.
struct LaneNetTable {
    unsigned char of[pinrec::NET_DEGREES_PROCESSED][pinrec::LANES];
    constexpr LaneNetTable() : of() {
        for (int d = 0; d < pinrec::NET_DEGREES_PROCESSED; d++)
            for (int i = 0; i < pinrec::LANES; i++) of[d][i] = (unsigned char)(i / (d + pinrec::MIN_NET_DEGREE));
    }
};
static constexpr LaneNetTable LANE_NET{};

struct NetSums {
    float Bp[pinrec::MAX_NETS_PER_BEAT], Cp[pinrec::MAX_NETS_PER_BEAT];
    float Bm[pinrec::MAX_NETS_PER_BEAT], Cm[pinrec::MAX_NETS_PER_BEAT];
};

// What one beat leaves stage B with: what the combiner needs per pin, plus the per-net sums. Meow.
struct SumBeat {
    float    x[pinrec::LANES];
    float    a_plus[pinrec::LANES];
    float    a_minus[pinrec::LANES];
    NetSums  s;
    uint32_t slot_idx[pinrec::LANES];
    bool     empty[pinrec::LANES];
    int      degree;
    BeatFlags flags;
};

struct NetSum { float Bp, Cp, Bm, Cm; };   // one large net's sums over all its beats

static void wa_sums(hls::stream<PinBeat>& pin_beats, hls::stream<NetBbox>& net_bboxes, int num_beats,
                    const LutPair lut_BRAM[EXP_LOOKUPS][GRAD_LUT_MAX], int lut_size, float inv_lut_step,
                    hls::stream<SumBeat>& sum_beats, hls::stream<NetSum>& net_sums) {
    float Bp_window[pinrec::MAX_SPAN] = {}, Cp_window[pinrec::MAX_SPAN] = {};   // newest first
    float Bm_window[pinrec::MAX_SPAN] = {}, Cm_window[pinrec::MAX_SPAN] = {};
#pragma HLS ARRAY_PARTITION variable=Bp_window complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cp_window complete dim=0
#pragma HLS ARRAY_PARTITION variable=Bm_window complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cm_window complete dim=0
    NetBbox large_bbox = {0.0f, 0.0f};   // the current large net's: only assigned, never computed on
    // A large net's first beat that arrived before the net's bbox: held here, so no read ever blocks. Meow.
    PinBeat held;
#pragma HLS ARRAY_PARTITION variable=held.x complete dim=0
#pragma HLS ARRAY_PARTITION variable=held.net_max complete dim=0
#pragma HLS ARRAY_PARTITION variable=held.net_min complete dim=0
#pragma HLS ARRAY_PARTITION variable=held.slot_idx complete dim=0
#pragma HLS ARRAY_PARTITION variable=held.empty complete dim=0
    bool holding = false;
    int beat = 0;
    // One beat of pins per cycle: compute each pin's exp terms and add them up per net, giving the
    // four per-net sums the WA gradient needs.
    // Both reads are read_nb, so a cycle with no beat (or a first beat whose bbox is not there yet) is a
    // bubble (`valid` false) and only a full output FIFO stalls the pipeline. The blocking bbox read,
    // predicated on the beat's `first` flag, was the largest group of near-critical endpoints in build L
    // (`first` & empty_n -> the enable of every stage). Bubbles change no state: the windows shift and
    // the outputs are written on valid beats only. Meow.
wa_sums_loop:
    while (beat < num_beats) {
#pragma HLS PIPELINE II=1
        PinBeat pb;
        bool have_beat = holding;
        if (holding) pb = held;
        else         have_beat = pin_beats.read_nb(pb);
        bool valid = have_beat;
        if (have_beat && pb.flags.first) {
            NetBbox next_bbox;
            valid = net_bboxes.read_nb(next_bbox);
            if (valid) large_bbox = next_bbox;
        }
        holding = have_beat && !valid;
        if (holding) held = pb;
        if (valid) beat++;
        const BeatFlags f = pb.flags;
        const int degree_idx = pb.degree - pinrec::MIN_NET_DEGREE;

        // ---- term generators (Fig. 5) ----
        SumBeat sb;
#pragma HLS ARRAY_PARTITION variable=sb.x complete dim=0
#pragma HLS ARRAY_PARTITION variable=sb.a_plus complete dim=0
#pragma HLS ARRAY_PARTITION variable=sb.a_minus complete dim=0
#pragma HLS ARRAY_PARTITION variable=sb.s.Bp complete dim=0
#pragma HLS ARRAY_PARTITION variable=sb.s.Cp complete dim=0
#pragma HLS ARRAY_PARTITION variable=sb.s.Bm complete dim=0
#pragma HLS ARRAY_PARTITION variable=sb.s.Cm complete dim=0
#pragma HLS ARRAY_PARTITION variable=sb.slot_idx complete dim=0
#pragma HLS ARRAY_PARTITION variable=sb.empty complete dim=0
        float Bp_terms[pinrec::LANES], Cp_terms[pinrec::LANES], Bm_terms[pinrec::LANES], Cm_terms[pinrec::LANES];
#pragma HLS ARRAY_PARTITION variable=Bp_terms complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cp_terms complete dim=0
#pragma HLS ARRAY_PARTITION variable=Bm_terms complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cm_terms complete dim=0
        for (int i = 0; i < pinrec::LANES; i++) {
            const float x = pb.x[i];
            // Each lane uses two lut_BRAM copies, one for a+ and one for a-, so the two reads can happen in one cycle.
            // Therefore, 32 lut_BRAM copies required to service 16 lanes at once.
            const int   net     = LANE_NET.of[degree_idx][i];
            const float net_max = f.large ? large_bbox.hi : pb.net_max[net];
            const float net_min = f.large ? large_bbox.lo : pb.net_min[net];
            sb.a_plus[i]  = pb.empty[i] ? 0.0f : lut_exp_pair(lut_BRAM[2 * i],     lut_size, inv_lut_step, beat_sub(net_max, x));
            sb.a_minus[i] = pb.empty[i] ? 0.0f : lut_exp_pair(lut_BRAM[2 * i + 1], lut_size, inv_lut_step, beat_sub(x, net_min));
            Bp_terms[i] = sb.a_plus[i];  Cp_terms[i] = beat_mul(sb.a_plus[i], x);
            Bm_terms[i] = sb.a_minus[i]; Cm_terms[i] = beat_mul(sb.a_minus[i], x);
            sb.x[i]        = x;
            sb.slot_idx[i] = pb.slot_idx[i];
            sb.empty[i]    = pb.empty[i];
        }
        sb.degree = pb.degree;
        sb.flags  = f;

        // ---- four sum trees (Fig. 6/7): every contiguous-segment sum for every degree ----
        float Bp_deg[pinrec::NET_DEGREES_PROCESSED][pinrec::MAX_NETS_PER_BEAT];
        float Cp_deg[pinrec::NET_DEGREES_PROCESSED][pinrec::MAX_NETS_PER_BEAT];
        float Bm_deg[pinrec::NET_DEGREES_PROCESSED][pinrec::MAX_NETS_PER_BEAT];
        float Cm_deg[pinrec::NET_DEGREES_PROCESSED][pinrec::MAX_NETS_PER_BEAT];
#pragma HLS ARRAY_PARTITION variable=Bp_deg complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cp_deg complete dim=0
#pragma HLS ARRAY_PARTITION variable=Bm_deg complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cm_deg complete dim=0
        dhar_tree<AddOp>(Bp_terms, Bp_deg);
        dhar_tree<AddOp>(Cp_terms, Cp_deg);
        dhar_tree<AddOp>(Bm_terms, Bm_deg);
        dhar_tree<AddOp>(Cm_terms, Cm_deg);

        // ---- per net position: this degree's sums ----
        for (int k = 0; k < pinrec::MAX_NETS_PER_BEAT; k++) {
            sb.s.Bp[k] = Bp_deg[degree_idx][k]; sb.s.Cp[k] = Cp_deg[degree_idx][k];
            sb.s.Bm[k] = Bm_deg[degree_idx][k]; sb.s.Cm[k] = Cm_deg[degree_idx][k];
        }

        // ---- large nets: each beat's whole-beat sums (degree 16) into the window, reduced on the last ----
        if (valid && !f.pad) {
            for (int w = pinrec::MAX_SPAN - 1; w > 0; w--) {
                Bp_window[w] = Bp_window[w - 1]; Cp_window[w] = Cp_window[w - 1];
                Bm_window[w] = Bm_window[w - 1]; Cm_window[w] = Cm_window[w - 1];
            }
            Bp_window[0] = Bp_deg[degree_idx][0]; Cp_window[0] = Cp_deg[degree_idx][0];
            Bm_window[0] = Bm_deg[degree_idx][0]; Cm_window[0] = Cm_deg[degree_idx][0];
        }
        // The windows are copied through a register before the reduction: with the valid-gated shift,
        // HLS chained shift, span select and the first add into one 4.0 ns stage (C-synth, 2026-11-11). Meow.
        float Bp_tree[pinrec::MAX_SPAN], Cp_tree[pinrec::MAX_SPAN], Bm_tree[pinrec::MAX_SPAN], Cm_tree[pinrec::MAX_SPAN];
#pragma HLS ARRAY_PARTITION variable=Bp_tree complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cp_tree complete dim=0
#pragma HLS ARRAY_PARTITION variable=Bm_tree complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cm_tree complete dim=0
        for (int w = 0; w < pinrec::MAX_SPAN; w++) {
            Bp_tree[w] = pipe_reg(Bp_window[w]); Cp_tree[w] = pipe_reg(Cp_window[w]);
            Bm_tree[w] = pipe_reg(Bm_window[w]); Cm_tree[w] = pipe_reg(Cm_window[w]);
        }
        const NetSum net_sum = {balanced_tree<AddOp>(Bp_tree, f.span), balanced_tree<AddOp>(Cp_tree, f.span),
                                balanced_tree<AddOp>(Bm_tree, f.span), balanced_tree<AddOp>(Cm_tree, f.span)};

        if (valid) sum_beats.write(sb);
        if (valid && f.last) net_sums.write(net_sum);
    }
}

} // namespace plalgo

#endif // PL_HPWL_GRADIENT_WA_SUMS_HPP
