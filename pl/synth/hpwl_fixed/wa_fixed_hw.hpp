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

#include "modules/hpwl_gradient/fixed_beat.hpp"

namespace hpwlfx {

using namespace plalgo;

constexpr int POS_BITS  = 27;   // the model's POS_BITS
constexpr int IDX_FRAC  = 16;   // the model's IDX_FRAC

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


// The host's per-call scalars, already in the device's formats. Meow.
struct FixedScalars {
    mlo_t lut_mult_lo;   int lut_shift;     // the LUT index scale 1/(0.05 gamma) * 2^(16-P)
    mlo_t gamma_mult_lo; int gamma_shift;   // inv_gamma
    int   pos_frac;                         // P
    int   lut_size;
};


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
