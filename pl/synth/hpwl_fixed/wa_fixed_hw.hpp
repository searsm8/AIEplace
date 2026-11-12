#ifndef PL_SYNTH_HPWL_FIXED_WA_FIXED_HW_HPP
#define PL_SYNTH_HPWL_FIXED_WA_FIXED_HW_HPP

// wa_fixed_hw -- a PROTOTYPE fixed-point version of hpwl_gradient_CU's beat loop (stages A, B, C:
// gather through scatter-add), the arithmetic of host/sw_flat/placer/wa_fixed.cpp (wa_arith = "fixed")
// with the value width V as a template parameter. Not the CU: a synthesis probe for the cost/benefit
// study (REPORT_45_wa_fixed_hardware_20261110.md). The structure (Dhar trees, large-net windows, LANE_NET,
// merge scan, bank-major scatter, HAZARD_DISTANCE) is the float CU's, copied from
// pl/src/modules/hpwl_gradient/{hpwl_CU,wa_sums,wa_gradient}.hpp; only the number format changes. Meow.
//
// Formats (the model's names; V = WaCfg::V, the model's VAL_FRAC, is 24 there):
//   x, bbox            ap_int<27>    Q.P, P = pos_frac (runtime, per design)
//   d = hi - x, x - lo ap_uint<27>
//   t                  Q.16          (d * lut_mult) >> lut_shift
//   a                  ap_uint<V+1>  Q.V, lo[idx] - ((delta[idx] * frac) >> 16)
//   B = sum a          ap_uint<V+8>  (<= 96 * 2^V)
//   C = sum (a x) >> P ap_int<V+34>
//   r = 2^2V / B       ap_uint<V+1>  one exact integer divider per net and sign
//   wa = (C r) >> V    ap_int<V+28>
//   u                  ap_int<V+8>   ((x << (V-P)) - wa) * inv_gamma; only needed where w != 0, where |u| < 13
//   w = (a r) >> V     ap_uint<V+1>
//   g = w + (w u >> V) ap_int<V+10>, lane = g+ - g-
//   grad_URAM          ap_int<V+24>  exact sums
// Every right shift floors (ap_int's >> on a signed value is arithmetic), as the model's do. Meow.

#include <ap_int.h>
#include "modules/hpwl_gradient/wa_sums.hpp"   // LANE_NET, BeatFlags, decode_lanes, resolve_group, pinrec

namespace hpwlfx {

using namespace plalgo;

constexpr int POS_BITS  = 27;   // the model's POS_BITS
constexpr int IDX_FRAC  = 16;   // the model's IDX_FRAC
constexpr int MULT_BITS = 24;   // a host scalar's mantissa, in [2^23, 2^24) (the model's Scaled)

// V: value fraction bits. A_MUL < V: a is truncated (and 1.0 saturated) to A_MUL fraction bits at the
// a*x multiply only, so it fits a DSP58's 24-bit B port; B, w and everything else keep V bits.
// SPLIT_AX: a*x as one DSP (a on the 27-bit port, x's top 24 bits) plus a 3-bit partial product in
// fabric -- exact, no truncation. Meow.
template <int V_, int A_MUL_ = V_, bool SPLIT_AX_ = false>
struct WaCfg {
    static constexpr int  V        = V_;
    static constexpr int  A_MUL    = A_MUL_;
    static constexpr bool SPLIT_AX = SPLIT_AX_;
    static constexpr int  GRAD_BITS = V + 24;   // grad_URAM word: 2^23 lanes' worth of headroom, <= 72 (one URAM word)
    static_assert(GRAD_BITS <= 72, "grad_URAM word must fit a URAM row");
    static_assert(A_MUL <= V, "truncation only");
};

using pos_t  = ap_int<POS_BITS>;
using d_t    = ap_uint<POS_BITS>;
using mlo_t  = ap_uint<MULT_BITS - 1>;   // mantissa minus its always-set MSB (see scaled_mul)

// value * mant where mant = 2^23 + mant_lo: the MSB's product is a shift, so the multiplier sees a
// 23-bit operand (fits the DSP58's 24-bit signed port) and the post-adder adds the shifted value.
// Bit-identical to the model's value * mult. Meow.
template <int W>
static inline ap_int<W + MULT_BITS + 1> scaled_mul(ap_int<W> value, mlo_t mant_lo) {
#pragma HLS INLINE
    return (ap_int<W + MULT_BITS + 1>(value) << (MULT_BITS - 1)) + value * mant_lo;
}
template <int W>
static inline ap_uint<W + MULT_BITS> scaled_mul(ap_uint<W> value, mlo_t mant_lo) {
#pragma HLS INLINE
    return (ap_uint<W + MULT_BITS>(value) << (MULT_BITS - 1)) + value * mant_lo;
}

// The host's per-call scalars, already in the device's formats. Meow.
struct FixedScalars {
    mlo_t lut_mult_lo;   int lut_shift;     // the LUT index scale 1/(0.05 gamma) * 2^(16-P)
    mlo_t gamma_mult_lo; int gamma_shift;   // inv_gamma
    int   pos_frac;                         // P
    int   lut_size;
};

template <class Cfg> struct LutPairQ {
    ap_uint<Cfg::V + 1> lo;      // round(exp(-0.05 i) 2^V), <= 2^V
    ap_uint<Cfg::V - 4> delta;   // lo[i] - lo[i+1] < 0.049 * 2^V
};

// ---- generic trees: the float CU's dhar_tree / balanced_tree, over any type ----
template <class T> struct MaxQ { static T apply(T a, T b) { return a > b ? a : b; } };
template <class T> struct MinQ { static T apply(T a, T b) { return a < b ? a : b; } };
template <class T> struct AddQ { static T apply(T a, T b) { return a + b; } };

// Same 49-node network as dhar_tree.hpp (Dhar Fig. 6/7); in integers its sums are exact, so the
// grouping is free. Meow.
template <class T, class Op>
static void dhar_tree_q(const T in[LANES], T out_deg[NET_DEGREES_PROCESSED][MAX_NETS_PER_BEAT]) {
#pragma HLS INLINE
    T v_0_1 = Op::apply(in[0], in[1]),   v_2_3 = Op::apply(in[2], in[3]);
    T v_4_5 = Op::apply(in[4], in[5]),   v_6_7 = Op::apply(in[6], in[7]);
    T v_8_9 = Op::apply(in[8], in[9]),   v_10_11 = Op::apply(in[10], in[11]);
    T v_12_13 = Op::apply(in[12], in[13]), v_14_15 = Op::apply(in[14], in[15]);
    T v_0_3 = Op::apply(v_0_1, v_2_3),   v_4_7 = Op::apply(v_4_5, v_6_7);
    T v_8_11 = Op::apply(v_8_9, v_10_11), v_12_15 = Op::apply(v_12_13, v_14_15);
    T v_0_7 = Op::apply(v_0_3, v_4_7),   v_8_15 = Op::apply(v_8_11, v_12_15);
    T v_0_15 = Op::apply(v_0_7, v_8_15);
    T v_6_9 = Op::apply(v_6_7, v_8_9),   v_10_13 = Op::apply(v_10_11, v_12_13);
    T v_4_6 = Op::apply(v_4_5, in[6]),   v_8_13 = Op::apply(v_8_11, v_12_13);
    T v_8_10 = Op::apply(v_8_9, in[10]), v_8_12 = Op::apply(v_8_11, in[12]);
    T v_12_14 = Op::apply(v_12_13, in[14]);
    T v_8_14 = Op::apply(v_8_11, v_12_14);
    out_deg[0][0] = v_0_1; out_deg[0][1] = v_2_3; out_deg[0][2] = v_4_5; out_deg[0][3] = v_6_7;
    out_deg[0][4] = v_8_9; out_deg[0][5] = v_10_11; out_deg[0][6] = v_12_13; out_deg[0][7] = v_14_15;
    out_deg[1][0] = Op::apply(v_0_1, in[2]); out_deg[1][1] = Op::apply(in[3], v_4_5);
    out_deg[1][2] = Op::apply(v_6_7, in[8]); out_deg[1][3] = Op::apply(in[9], v_10_11);
    out_deg[1][4] = v_12_14;
    out_deg[2][0] = v_0_3; out_deg[2][1] = v_4_7; out_deg[2][2] = v_8_11; out_deg[2][3] = v_12_15;
    out_deg[3][0] = Op::apply(v_0_3, in[4]); out_deg[3][1] = Op::apply(in[5], v_6_9);
    out_deg[3][2] = Op::apply(v_10_13, in[14]);
    out_deg[4][0] = Op::apply(v_0_3, v_4_5); out_deg[4][1] = Op::apply(v_6_7, v_8_11);
    out_deg[5][0] = Op::apply(v_0_3, v_4_6); out_deg[5][1] = Op::apply(in[7], v_8_13);
    out_deg[6][0] = v_0_7; out_deg[6][1] = v_8_15;
    out_deg[7][0] = Op::apply(v_0_7, in[8]);   out_deg[8][0] = Op::apply(v_0_7, v_8_9);
    out_deg[9][0] = Op::apply(v_0_7, v_8_10);  out_deg[10][0] = Op::apply(v_0_7, v_8_11);
    out_deg[11][0] = Op::apply(v_0_7, v_8_12); out_deg[12][0] = Op::apply(v_0_7, v_8_13);
    out_deg[13][0] = Op::apply(v_0_7, v_8_14); out_deg[14][0] = v_0_15;
}

template <class T, class Op>
static T window_tree_q(const T window[pinrec::MAX_SPAN], int span, T identity) {
#pragma HLS INLINE
    T v[pinrec::MAX_SPAN];
#pragma HLS ARRAY_PARTITION variable=v complete dim=0
    for (int w = 0; w < pinrec::MAX_SPAN; w++) v[w] = w < span ? window[w] : identity;
    return Op::apply(Op::apply(Op::apply(v[0], v[1]), Op::apply(v[2], v[3])),
                     Op::apply(Op::apply(v[4], v[5]), Op::apply(v[6], v[7])));
}

// ---- beat records between the stages ----
template <int PB> struct PinBeatQ {   // PB: position bits (27 here, 32 in the gamma-frame variants). Meow.
    ap_int<PB> x[LANES];
    ap_int<PB> net_max[MAX_NETS_PER_BEAT], net_min[MAX_NETS_PER_BEAT];
    uint32_t  slot_idx[LANES];
    bool      empty[LANES];
    int       degree;
    BeatFlags flags;
};
template <int PB> struct NetBboxQ { ap_int<PB> hi, lo; };

template <class Cfg> struct SumBeatQ {
    pos_t               x[LANES];
    ap_uint<Cfg::V + 1> a_plus[LANES], a_minus[LANES];
    ap_uint<Cfg::V + 8> Bp[MAX_NETS_PER_BEAT], Bm[MAX_NETS_PER_BEAT];
    ap_int<Cfg::V + 34> Cp[MAX_NETS_PER_BEAT], Cm[MAX_NETS_PER_BEAT];
    uint32_t            slot_idx[LANES];
    bool                empty[LANES];
    int                 degree;
    BeatFlags           flags;
};
template <class Cfg> struct NetSumQ { ap_uint<Cfg::V + 8> Bp, Bm; ap_int<Cfg::V + 34> Cp, Cm; };

// ---- stage A: gather + bbox + HPWL (hpwl_CU.hpp, in Q.P integers) ----
// HPWL: the model shifts each net's (hi - lo) by 24 - P and sums in int64; a left shift distributes
// over an exact sum, so this sums (hi - lo) in Q.P and the caller shifts once. Meow.
template <int PB>
static void stage_a_fixed(hls::stream<pinrec::RecordBeat>& record_beats, int num_beats,
                          const int group_end_REG[pinrec::NUM_GROUP_ENDS],
                          const ap_int<PB> pos_URAM[pinrec::BANKS][ROWS_PER_BANK],
                          const ap_int<PB> offset_BRAM[LANES][OFFSET_TABLE_MAX], int offset_bits,
                          hls::stream<PinBeatQ<PB>>& pin_beats, hls::stream<NetBboxQ<PB>>& net_bboxes,
                          int64_t& hpwl_sum_q) {
    using pos_t = ap_int<PB>;
    constexpr int POS_BITS = PB;
    pos_t hi_window[pinrec::MAX_SPAN] = {}, lo_window[pinrec::MAX_SPAN] = {};
#pragma HLS ARRAY_PARTITION variable=hi_window complete dim=0
#pragma HLS ARRAY_PARTITION variable=lo_window complete dim=0
    const pos_t POS_MIN = pos_t(1) << (POS_BITS - 1), POS_MAX = ~POS_MIN;
    int beat_in_net = 0;
    int64_t hpwl_sum = 0;
    // One beat per cycle: gather 16 pin positions, find each net's bbox, sum the beat's HPWL. Meow.
stage_a_loop:
    for (int beat = 0; beat < num_beats; beat++) {
#pragma HLS PIPELINE II=1
        const int  group      = resolve_group(beat, group_end_REG);
        const bool large      = group >= NET_DEGREES_PROCESSED;
        const int  degree     = large ? LANES : group + MIN_NET_DEGREE;
        const int  span       = large ? group - NET_DEGREES_PROCESSED + 2 : 1;
        const int  degree_idx = degree - MIN_NET_DEGREE;
        const int  nets_per_beat = LANES / degree;
        const DecodedLanes d = decode_lanes(record_beats.read(), offset_bits);
        const bool pad        = large && d.empty[0];
        const bool first_beat = large && !pad && beat_in_net == 0;
        const bool last_beat  = large && !pad && beat_in_net == span - 1;

        PinBeatQ<PB> pb;
#pragma HLS ARRAY_PARTITION variable=pb.x complete dim=0
#pragma HLS ARRAY_PARTITION variable=pb.net_max complete dim=0
#pragma HLS ARRAY_PARTITION variable=pb.net_min complete dim=0
#pragma HLS ARRAY_PARTITION variable=pb.slot_idx complete dim=0
#pragma HLS ARRAY_PARTITION variable=pb.empty complete dim=0
        // Bank-major gather (record_gather.hpp's gather_pin_positions), then a 27-bit integer add per
        // lane in fabric where the float CU spends a DSP: x = floor(node 2^P) + floor(offset 2^P). Meow.
        pos_t bank_pos[pinrec::BANKS];
#pragma HLS ARRAY_PARTITION variable=bank_pos complete dim=0
        for (int b = 0; b < pinrec::BANKS; b++) {
            uint32_t row = 0;
            for (int i = 0; i < LANES; i++)
                if (!d.empty[i] && d.slot_idx[i] % pinrec::BANKS == (uint32_t)b) row = d.slot_idx[i] / pinrec::BANKS;
            bank_pos[b] = pos_URAM[b][row];
        }
        for (int i = 0; i < LANES; i++) {
            pos_t value = 0;
            for (int b = 0; b < pinrec::BANKS; b++)
                if (d.slot_idx[i] % pinrec::BANKS == (uint32_t)b) value = bank_pos[b];
            pb.x[i] = value + offset_BRAM[i][d.offset_idx[i]];
        }
        for (int i = 1; i < LANES; i++)
            if (large && d.empty[i]) pb.x[i] = pb.x[0];

        // Bbox trees: 27-bit integer compares, which are fabric in the float CU too. Meow.
        pos_t net_max[NET_DEGREES_PROCESSED][MAX_NETS_PER_BEAT], net_min[NET_DEGREES_PROCESSED][MAX_NETS_PER_BEAT];
#pragma HLS ARRAY_PARTITION variable=net_max complete dim=0
#pragma HLS ARRAY_PARTITION variable=net_min complete dim=0
        dhar_tree_q<pos_t, MaxQ<pos_t>>(pb.x, net_max);
        dhar_tree_q<pos_t, MinQ<pos_t>>(pb.x, net_min);
        for (int k = 0; k < MAX_NETS_PER_BEAT; k++) { pb.net_max[k] = net_max[degree_idx][k]; pb.net_min[k] = net_min[degree_idx][k]; }
        for (int i = 0; i < LANES; i++) { pb.slot_idx[i] = d.slot_idx[i]; pb.empty[i] = d.empty[i]; }
        pb.degree = degree;
        pb.flags  = BeatFlags{large, pad, first_beat, last_beat, span};

        if (!pad) {
            for (int w = pinrec::MAX_SPAN - 1; w > 0; w--) { hi_window[w] = hi_window[w - 1]; lo_window[w] = lo_window[w - 1]; }
            hi_window[0] = net_max[degree_idx][0];
            lo_window[0] = net_min[degree_idx][0];
        }
        const pos_t net_hi = window_tree_q<pos_t, MaxQ<pos_t>>(hi_window, span, POS_MIN);
        const pos_t net_lo = window_tree_q<pos_t, MinQ<pos_t>>(lo_window, span, POS_MAX);
        if (large && !pad) beat_in_net = last_beat ? 0 : beat_in_net + 1;
        pin_beats.write(pb);
        if (last_beat) net_bboxes.write(NetBboxQ<PB>{net_hi, net_lo});

        // Up to 8 net spans per beat, a 28-bit adder tree (the float CU: 9 fsub + float->int64). Meow.
        ap_uint<POS_BITS + 4> beat_hpwl = 0;
        for (int k = 0; k < MAX_NETS_PER_BEAT; k++) {
            const bool live = k < nets_per_beat && !d.empty[k * degree];
            ap_uint<POS_BITS> span_q = 0;
            if (large) span_q = (k == 0 && last_beat) ? ap_uint<POS_BITS>(net_hi - net_lo) : ap_uint<POS_BITS>(0);
            else       span_q = live ? ap_uint<POS_BITS>(net_max[degree_idx][k] - net_min[degree_idx][k]) : ap_uint<POS_BITS>(0);
            beat_hpwl += span_q;
        }
        hpwl_sum += (int64_t)beat_hpwl;
    }
    hpwl_sum_q = hpwl_sum;
}

// ---- stage B: exp terms + sums (wa_sums.hpp) ----
// a = exp(-d/gamma) from the (lo, delta) table: t's integer part indexes, its 16 fraction bits
// interpolate with ONE multiply (the float CU: 2 fmul + 2 fsub + 1 fadd). Meow.
template <class Cfg>
static inline ap_uint<Cfg::V + 1> lut_exp_q(const LutPairQ<Cfg> lut_BRAM[GRAD_LUT_MAX], const FixedScalars& sc, d_t d) {
#pragma HLS INLINE
    const ap_uint<POS_BITS + MULT_BITS> t = scaled_mul<POS_BITS>(d, sc.lut_mult_lo) >> sc.lut_shift;
    const ap_uint<POS_BITS + MULT_BITS - IDX_FRAC> idx = t >> IDX_FRAC;
    const ap_uint<IDX_FRAC> frac = t;   // the low 16 bits
    if (idx >= (unsigned)(sc.lut_size - 1)) return 0;
    const LutPairQ<Cfg> pair = lut_BRAM[(int)(idx & (GRAD_LUT_MAX - 1))];
    const ap_uint<Cfg::V - 4 + IDX_FRAC> drop = pair.delta * frac;   // one DSP
    return pair.lo - (drop >> IDX_FRAC);
}

// (a * x) >> P, the C term, in the three multiply schemes WaCfg names. Meow.
template <class Cfg>
static inline ap_int<Cfg::V + 30> ax_term(ap_uint<Cfg::V + 1> a, pos_t x, int pos_frac) {
#pragma HLS INLINE
    constexpr int V = Cfg::V;
    ap_int<V + POS_BITS + 2> product;
    if (Cfg::A_MUL < V) {
        // Truncate a to A_MUL fraction bits and saturate 1.0, so it is an A_MUL-bit unsigned operand. Meow.
        ap_uint<Cfg::A_MUL + 1> a_m = a >> (V - Cfg::A_MUL);
        if (a_m[Cfg::A_MUL]) a_m = (ap_uint<Cfg::A_MUL + 1>(1) << Cfg::A_MUL) - 1;
        const ap_uint<Cfg::A_MUL> a_mul = a_m;
        product = ap_int<V + POS_BITS + 2>(a_mul * x) << (V - Cfg::A_MUL);
    } else if (Cfg::SPLIT_AX) {
        // a <= 2^V and a == 2^V only at the extreme pin: then a x = x << V. Otherwise a has V bits and
        // goes on the 27-bit port; x's top 24 bits on the 24-bit port (one DSP), its low 3 bits in fabric. Meow.
        const ap_uint<V> a_low = a;
        const ap_int<POS_BITS - 3> x_hi = x >> 3;
        const ap_uint<3> x_lo = x;
        // Without the binding HLS puts this 26x3 product on a second DSP as a multiply-add (2026-11-11). Meow.
        const ap_uint<V + 3> low_product = a_low * x_lo;
#pragma HLS BIND_OP variable=low_product op=mul impl=fabric
        const ap_int<V + POS_BITS + 2> split = (ap_int<V + POS_BITS + 2>(a_low * x_hi) << 3) + low_product;
        product = a[V] ? ap_int<V + POS_BITS + 2>(ap_int<V + POS_BITS + 2>(x) << V) : split;
    } else {
        product = a * x;
    }
    return product >> pos_frac;
}

template <class Cfg>
static void stage_b_fixed(hls::stream<PinBeatQ<POS_BITS>>& pin_beats, hls::stream<NetBboxQ<POS_BITS>>& net_bboxes, int num_beats,
                          const LutPairQ<Cfg> lut_BRAM[EXP_LOOKUPS][GRAD_LUT_MAX], FixedScalars sc,
                          hls::stream<SumBeatQ<Cfg>>& sum_beats, hls::stream<NetSumQ<Cfg>>& net_sums) {
    using B_t = ap_uint<Cfg::V + 8>;
    using C_t = ap_int<Cfg::V + 34>;
    B_t Bp_window[pinrec::MAX_SPAN] = {}, Bm_window[pinrec::MAX_SPAN] = {};
    C_t Cp_window[pinrec::MAX_SPAN] = {}, Cm_window[pinrec::MAX_SPAN] = {};
#pragma HLS ARRAY_PARTITION variable=Bp_window complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cp_window complete dim=0
#pragma HLS ARRAY_PARTITION variable=Bm_window complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cm_window complete dim=0
    NetBboxQ<POS_BITS> large_bbox = {0, 0};
    // One beat per cycle: each pin's two exp terms, then the four per-net sums, all exact. Meow.
stage_b_loop:
    for (int beat = 0; beat < num_beats; beat++) {
#pragma HLS PIPELINE II=1
        const PinBeatQ<POS_BITS> pb = pin_beats.read();
        const BeatFlags f = pb.flags;
        const int degree_idx = pb.degree - MIN_NET_DEGREE;
        if (f.first) large_bbox = net_bboxes.read();

        SumBeatQ<Cfg> sb;
#pragma HLS ARRAY_PARTITION variable=sb.x complete dim=0
#pragma HLS ARRAY_PARTITION variable=sb.a_plus complete dim=0
#pragma HLS ARRAY_PARTITION variable=sb.a_minus complete dim=0
#pragma HLS ARRAY_PARTITION variable=sb.Bp complete dim=0
#pragma HLS ARRAY_PARTITION variable=sb.Cp complete dim=0
#pragma HLS ARRAY_PARTITION variable=sb.Bm complete dim=0
#pragma HLS ARRAY_PARTITION variable=sb.Cm complete dim=0
#pragma HLS ARRAY_PARTITION variable=sb.slot_idx complete dim=0
#pragma HLS ARRAY_PARTITION variable=sb.empty complete dim=0
        B_t Bp_terms[LANES], Bm_terms[LANES];
        C_t Cp_terms[LANES], Cm_terms[LANES];
#pragma HLS ARRAY_PARTITION variable=Bp_terms complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cp_terms complete dim=0
#pragma HLS ARRAY_PARTITION variable=Bm_terms complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cm_terms complete dim=0
        for (int i = 0; i < LANES; i++) {
            const pos_t x = pb.x[i];
            const int   net = LANE_NET.of[degree_idx][i];
            const pos_t net_max = f.large ? large_bbox.hi : pb.net_max[net];
            const pos_t net_min = f.large ? large_bbox.lo : pb.net_min[net];
            // 2 lut_BRAM copies per lane, as the float CU: both lookups in one cycle. Meow.
            sb.a_plus[i]  = pb.empty[i] ? ap_uint<Cfg::V + 1>(0) : lut_exp_q<Cfg>(lut_BRAM[2 * i],     sc, d_t(net_max - x));
            sb.a_minus[i] = pb.empty[i] ? ap_uint<Cfg::V + 1>(0) : lut_exp_q<Cfg>(lut_BRAM[2 * i + 1], sc, d_t(x - net_min));
            Bp_terms[i] = sb.a_plus[i];  Cp_terms[i] = ax_term<Cfg>(sb.a_plus[i], x, sc.pos_frac);
            Bm_terms[i] = sb.a_minus[i]; Cm_terms[i] = ax_term<Cfg>(sb.a_minus[i], x, sc.pos_frac);
            sb.x[i] = x; sb.slot_idx[i] = pb.slot_idx[i]; sb.empty[i] = pb.empty[i];
        }
        sb.degree = pb.degree;
        sb.flags  = f;

        // Four exact sum trees (Dhar Fig. 6/7): fabric adders where the float CU spends 164 DSP. Meow.
        B_t Bp_deg[NET_DEGREES_PROCESSED][MAX_NETS_PER_BEAT], Bm_deg[NET_DEGREES_PROCESSED][MAX_NETS_PER_BEAT];
        C_t Cp_deg[NET_DEGREES_PROCESSED][MAX_NETS_PER_BEAT], Cm_deg[NET_DEGREES_PROCESSED][MAX_NETS_PER_BEAT];
#pragma HLS ARRAY_PARTITION variable=Bp_deg complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cp_deg complete dim=0
#pragma HLS ARRAY_PARTITION variable=Bm_deg complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cm_deg complete dim=0
        dhar_tree_q<B_t, AddQ<B_t>>(Bp_terms, Bp_deg);
        dhar_tree_q<C_t, AddQ<C_t>>(Cp_terms, Cp_deg);
        dhar_tree_q<B_t, AddQ<B_t>>(Bm_terms, Bm_deg);
        dhar_tree_q<C_t, AddQ<C_t>>(Cm_terms, Cm_deg);
        for (int k = 0; k < MAX_NETS_PER_BEAT; k++) {
            sb.Bp[k] = Bp_deg[degree_idx][k]; sb.Cp[k] = Cp_deg[degree_idx][k];
            sb.Bm[k] = Bm_deg[degree_idx][k]; sb.Cm[k] = Cm_deg[degree_idx][k];
        }
        if (!f.pad) {
            for (int w = pinrec::MAX_SPAN - 1; w > 0; w--) {
                Bp_window[w] = Bp_window[w - 1]; Cp_window[w] = Cp_window[w - 1];
                Bm_window[w] = Bm_window[w - 1]; Cm_window[w] = Cm_window[w - 1];
            }
            Bp_window[0] = Bp_deg[degree_idx][0]; Cp_window[0] = Cp_deg[degree_idx][0];
            Bm_window[0] = Bm_deg[degree_idx][0]; Cm_window[0] = Cm_deg[degree_idx][0];
        }
        const NetSumQ<Cfg> net_sum = {window_tree_q<B_t, AddQ<B_t>>(Bp_window, f.span, 0), window_tree_q<B_t, AddQ<B_t>>(Bm_window, f.span, 0),
                                      window_tree_q<C_t, AddQ<C_t>>(Cp_window, f.span, 0), window_tree_q<C_t, AddQ<C_t>>(Cm_window, f.span, 0)};
        sum_beats.write(sb);
        if (f.last) net_sums.write(net_sum);
    }
}

// ---- merge + scatter (wa_gradient.hpp), shared by every variant's stage C ----
template <int GRAD_BITS, class G>
static inline void merge_scatter(const G g[LANES], const uint32_t slot_idx[LANES], const bool empty[LANES],
                                 ap_int<GRAD_BITS> grad_URAM[pinrec::BANKS][ROWS_PER_BANK], int first_fixed_slot) {
#pragma HLS INLINE
    using grad_t = ap_int<GRAD_BITS>;
    // Merge (Hillis-Steele segmented suffix scan): exact, so its grouping cannot change a bit. Meow.
    bool same_as_next[LANES];
#pragma HLS ARRAY_PARTITION variable=same_as_next complete dim=0
    for (int i = 0; i < LANES; i++)
        same_as_next[i] = i + 1 < LANES && !empty[i] && slot_idx[i] == slot_idx[i + 1];
    grad_t merged[LANES];
#pragma HLS ARRAY_PARTITION variable=merged complete dim=0
    for (int i = 0; i < LANES; i++) merged[i] = g[i];
    for (int step = 1; step < LANES; step *= 2) {
        grad_t next_g[LANES];
#pragma HLS ARRAY_PARTITION variable=next_g complete dim=0
        for (int i = 0; i < LANES; i++) {
            const bool joined = i + step < LANES && !empty[i] && slot_idx[i] == slot_idx[i + step];
            next_g[i] = joined ? grad_t(merged[i] + merged[i + step]) : merged[i];
        }
        for (int i = 0; i < LANES; i++) merged[i] = next_g[i];
    }

    // Bank-major scatter-add: an integer read-add-write, one cycle of add inside HAZARD_DISTANCE. Meow.
    for (int b = 0; b < pinrec::BANKS; b++) {
        bool hit = false;
        uint32_t row = 0;
        grad_t add = 0;
        for (int i = 0; i < LANES; i++) {
            const bool head = i == 0 || !same_as_next[i - 1];
            if (head && !empty[i] && slot_idx[i] < (uint32_t)first_fixed_slot && slot_idx[i] % pinrec::BANKS == (uint32_t)b) {
                hit = true; row = slot_idx[i] / pinrec::BANKS; add = merged[i];
            }
        }
        if (hit) grad_URAM[b][row] = grad_URAM[b][row] + add;
    }
}

// ---- stage C: combiner + merge + scatter (wa_gradient.hpp) ----
// g = (a/B)(1 + (x - C/B)/gamma), the model's rearranged eq. 4: per net r = 2^2V / B (exact divider,
// fabric, as the float CU's 1/B^2 fdiv is) and wa = C r >> V; per pin w = a r >> V, u, and w + w u. Meow.
template <class Cfg>
static void stage_c_fixed(hls::stream<SumBeatQ<Cfg>>& sum_beats, hls::stream<NetSumQ<Cfg>>& net_sums, int num_beats,
                          FixedScalars sc, ap_int<Cfg::GRAD_BITS> grad_URAM[pinrec::BANKS][ROWS_PER_BANK], int first_fixed_slot) {
    constexpr int V = Cfg::V;
    using B_t  = ap_uint<V + 8>;
    using r_t  = ap_uint<V + 1>;
    using wa_t = ap_int<V + 28>;
    using u_t  = ap_int<V + 8>;
    using g_t  = ap_int<V + 11>;
    NetSumQ<Cfg> large_sum = {0, 0, 0, 0};
    // One beat per cycle: each pin's WA partial, merged per node, added into grad_URAM. Meow.
stage_c_loop:
    for (int beat = 0; beat < num_beats; beat++) {
#pragma HLS PIPELINE II=1
#pragma HLS DEPENDENCE variable=grad_URAM type=inter direction=RAW distance=pinrec::HAZARD_DISTANCE dependent=true
        SumBeatQ<Cfg> sb = sum_beats.read();
        if (sb.flags.first) large_sum = net_sums.read();
        if (sb.flags.large) { sb.Bp[0] = large_sum.Bp; sb.Cp[0] = large_sum.Cp; sb.Bm[0] = large_sum.Bm; sb.Cm[0] = large_sum.Cm; }

        // Per net (8) and sign: the reciprocal and the weighted-average position. Meow.
        r_t r_plus[MAX_NETS_PER_BEAT], r_minus[MAX_NETS_PER_BEAT];
        wa_t wa_plus[MAX_NETS_PER_BEAT], wa_minus[MAX_NETS_PER_BEAT];
#pragma HLS ARRAY_PARTITION variable=r_plus complete dim=0
#pragma HLS ARRAY_PARTITION variable=r_minus complete dim=0
#pragma HLS ARRAY_PARTITION variable=wa_plus complete dim=0
#pragma HLS ARRAY_PARTITION variable=wa_minus complete dim=0
        const ap_uint<2 * V + 1> ONE2 = ap_uint<2 * V + 1>(1) << (2 * V);
        for (int k = 0; k < MAX_NETS_PER_BEAT; k++) {
            // An all-EMPTY net position has B = 0; its lanes carry a = 0, so any r is harmless. Meow.
            const B_t Bp = sb.Bp[k] == 0 ? B_t(1) : sb.Bp[k], Bm = sb.Bm[k] == 0 ? B_t(1) : sb.Bm[k];
            r_plus[k]  = ONE2 / Bp;
            r_minus[k] = ONE2 / Bm;
            wa_plus[k]  = (sb.Cp[k] * r_plus[k]) >> V;
            wa_minus[k] = (sb.Cm[k] * r_minus[k]) >> V;
        }

        g_t g[LANES];
#pragma HLS ARRAY_PARTITION variable=g complete dim=0
        for (int i = 0; i < LANES; i++) {
            const int k = LANE_NET.of[sb.degree - MIN_NET_DEGREE][i];
            const wa_t x_v = wa_t(sb.x[i]) << (V - sc.pos_frac);
            // u is truncated to V+8 bits: exact wherever w != 0 (|u| < 13 there; the harness checks it),
            // and where w = 0 the model's g is 0 whatever u is. Meow.
            const u_t u_plus  = scaled_mul<V + 28>(wa_t(x_v - wa_plus[k]), sc.gamma_mult_lo) >> sc.gamma_shift;
            const u_t u_minus = scaled_mul<V + 28>(wa_t(wa_minus[k] - x_v), sc.gamma_mult_lo) >> sc.gamma_shift;
            const r_t w_plus  = (sb.a_plus[i] * r_plus[k]) >> V;
            const r_t w_minus = (sb.a_minus[i] * r_minus[k]) >> V;
            const ap_int<V + 10> g_plus  = w_plus  + ((w_plus  * u_plus)  >> V);
            const ap_int<V + 10> g_minus = w_minus + ((w_minus * u_minus) >> V);
            g[i] = g_plus - g_minus;
        }

        merge_scatter<Cfg::GRAD_BITS>(g, sb.slot_idx, sb.empty, grad_URAM, first_fixed_slot);
    }
}

template <class Cfg>
static void beat_loop_fixed(hls::stream<pinrec::RecordBeat>& record_beats, int num_beats,
                            const int group_end_REG[pinrec::NUM_GROUP_ENDS],
                            const pos_t pos_URAM[pinrec::BANKS][ROWS_PER_BANK],
                            const pos_t offset_BRAM[LANES][OFFSET_TABLE_MAX], int offset_bits,
                            const LutPairQ<Cfg> lut_BRAM[EXP_LOOKUPS][GRAD_LUT_MAX], FixedScalars sc,
                            ap_int<Cfg::GRAD_BITS> grad_URAM[pinrec::BANKS][ROWS_PER_BANK], int first_fixed_slot,
                            int64_t& hpwl_sum_q) {
#pragma HLS DATAFLOW
    // The float CU's depths (hpwl_gradient_CU.hpp): a large net's bbox and sums arrive only on its
    // last beat, so the beat FIFOs must hold a whole net's skew or the region deadlocks. Meow.
    hls::stream<PinBeatQ<POS_BITS>> pin_beats;
    hls::stream<SumBeatQ<Cfg>> sum_beats;
    hls::stream<NetBboxQ<POS_BITS>> net_bboxes;
    hls::stream<NetSumQ<Cfg>> net_sums;
#pragma HLS STREAM variable=pin_beats depth=2*pinrec::MAX_NET_EXTENT
#pragma HLS STREAM variable=sum_beats depth=2*pinrec::MAX_NET_EXTENT
#pragma HLS STREAM variable=net_bboxes depth=16
#pragma HLS STREAM variable=net_sums depth=16
    stage_a_fixed<POS_BITS>(record_beats, num_beats, group_end_REG, pos_URAM, offset_BRAM, offset_bits, pin_beats, net_bboxes, hpwl_sum_q);
    stage_b_fixed<Cfg>(pin_beats, net_bboxes, num_beats, lut_BRAM, sc, sum_beats, net_sums);
    stage_c_fixed<Cfg>(sum_beats, net_sums, num_beats, sc, grad_URAM, first_fixed_slot);
}

} // namespace hpwlfx

#endif // PL_SYNTH_HPWL_FIXED_WA_FIXED_HW_HPP
