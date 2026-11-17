#ifndef PL_SYNTH_HPWL_FIXED_WA_GAMMA_HW_HPP
#define PL_SYNTH_HPWL_FIXED_WA_GAMMA_HW_HPP

// wa_gamma_hw -- the quality study's recommended model (REPORT_45_wa_fixed_quality_20261110.md, R24, and its
// cheaper R22) as the beat loop's stages B and C: frame=gamma, 32-bit positions, d saturated into the
// 27-bit port, a 2^10-entry reciprocal seed plus one Newton step. host/sw_flat/placer/wa_fixed.cpp with
// wa_widths = R24/R22 is the golden; wa_fixed_check asserts this C equals it bit for bit. Stage A and the
// merge/scatter are fixed_beat.hpp's, at 32-bit positions. W is the model's exp_frac = sum_frac =
// mul_frac = recip_bits. Every multiply is laid out as one DSP58 (27 signed x 24 signed) plus, where an
// operand is a few bits too wide, a small partial product in fabric; each equals the model's full product. Meow.
//
// Formats (W = 24):
//   x, hi, lo        ap_int<32>     Q.P, P = 31 - ceil(log2(2 die)), capped at W
//   d                ap_uint<32>    hi - x (plus side), x - lo (minus side)
//   t                ap_uint<28>    Q.20 LUT steps: t_last if d >= d_sat (so a = 0 exactly), else
//                                   ((d >> d_shift) * lut_mult) >> lut_shift, clamped at t_last
//   a                ap_uint<W+1>   Q.W, the (lo, delta) table
//   B = sum a        ap_uint<W+7>   <= 96 * 2^W
//   C = sum (a (t >> 5)) >> 15      ap_uint<W+16>  Q.W LUT steps, <= 96 * 241 * 2^W
//   rm               ap_uint<W>     1/B's mantissa: rm in (~2^(W-1), 2^W), r = rm 2^-(W+k), k = floor(log2 B) - W
//   m = C rm >> (W+k) ap_uint<W+8>  the side's a-weighted mean t, < 242 steps
//   w = a rm >> (W+k) ap_uint<W>    a/B < 1: rm < 2^W because Newton from below never reaches 1/B
//   u = (m - t 2^(W-20)) 0.05       ap_int<W+5>, |u| <= 12.1
//   g = w + (w u >> W)              ap_int<W+5>; lane g+ - g-
// HPWLFX_WIDTH asserts the narrowed words in the C model (0 violations is part of the check). Meow.

#include "modules/hpwl_gradient/fixed_beat.hpp"

#ifndef __SYNTHESIS__
#include <map>
namespace hpwlfx {
inline long& width_violations() { static long count = 0; return count; }
inline std::map<int, long>& width_violation_lines() { static std::map<int, long> lines; return lines; }   // by source line
}
#define HPWLFX_WIDTH(ok) do { if (!(ok)) { hpwlfx::width_violations()++; hpwlfx::width_violation_lines()[__LINE__]++; } } while (0)
#else
#define HPWLFX_WIDTH(ok)
#endif

namespace hpwlfx {

constexpr int GPOS_BITS        = 32;   // the model's pos_bits
constexpr int GIDX_FRAC        = 20;   // idx_frac
constexpr int T_BITS           = 28;   // t <= t_last = 241 * 2^20
constexpr int D_PORT_BITS      = 26;   // d_bits = 27 signed: d's unsigned bits on the multiplier
constexpr int T_PORT_SHIFT     = 5;    // ax_x_bits = 24: t >> 5 on the 24-bit port
constexpr int AX_SHIFT         = 15;   // the a*t product's fraction (W + 15) back to sum_frac (W)
constexpr int RECIP_TABLE_BITS = 10;   // recip_table_bits
// u's factor 0.05 as the model's scaled(0.05, 24): a fixed constant, asserted by the harness. Meow.
constexpr unsigned STEP_MULT_LO = 13421773u - (1u << 23);
constexpr int      STEP_SHIFT   = 28;

// GRAD_BITS_: the slot word. W + 24 never overflows; narrower (R24n36: 36, so two words pack per URAM row)
// saturates every write into the slot arrays, the model's node_bits. Meow.
template <int W_, int GRAD_BITS_ = W_ + 24>
struct GammaCfg {
    static constexpr int W = W_, V = W_;          // V: LutPairQ's value bits
    static constexpr int GRAD_BITS = GRAD_BITS_;
    static constexpr bool SATURATE = GRAD_BITS_ < W_ + 24;
    static constexpr int F = W + 4;                // the Newton step's fraction bits (model: recip_bits + 4)
    static constexpr int LEAD = W + 6;             // B shifted so its leading one sits here (B < 2^(W+7))
    static constexpr int EPS_BITS = W - 4;         // m y0 - 1 in Q.F: |eps| < 2^(F-11) + 2, checked over every cell
    static_assert(GRAD_BITS <= 72, "grad_URAM word must fit a URAM row");
};

// The host's per-iteration scalars (the model's lut_scale, d_sat, d_shift). Meow.
struct GammaScalars {
    mlo_t       lut_mult_lo; int lut_shift;
    ap_uint<34> d_sat;       int d_shift;
    int         lut_size;
};

// One seed cell: y0 = floor(2^F / mid(cell)) and cell * y0 (so m y0 needs only the cell's low bits). Meow.
template <class Cfg> struct RecipSeedQ {
    ap_uint<Cfg::F>                    y0;
    ap_uint<Cfg::F + RECIP_TABLE_BITS> cell_y0;
};
constexpr int SEED_CELL_Y0_LSB = 32;   // table_in word: y0 in bits 0.., cell_y0 from bit 32

// ---- stage B pieces ----
// t: the LUT index of d. d at or past d_sat is forced to the table's end (a = 0 exactly); otherwise d drops
// d_shift bits into the 27-bit port and multiplies the 24-bit mantissa (one DSP, the MSB in the post-adder). Meow.
static inline ap_uint<T_BITS> lut_index_g(ap_uint<GPOS_BITS> d, const GammaScalars& sc, ap_uint<T_BITS> t_last) {
#pragma HLS INLINE
    const bool saturated = d >= sc.d_sat;
    const ap_uint<GPOS_BITS> shifted = d >> sc.d_shift;
    HPWLFX_WIDTH(saturated || shifted < (ap_uint<GPOS_BITS + 1>(1) << D_PORT_BITS));
    // Branchless, with a register at every step: unregistered, HLS chained subtract, shift and select into the
    // DSP, then the DSP's post-add, the variable shift, the clamp and the LUT's BRAM address into one stage
    // (4.24 then 4.35 ns est. at a 2.5 ns target, C-synth 2026-11-12). Same value as the model's lut_index. Meow.
    const ap_uint<D_PORT_BITS> d_port = pipe_reg(ap_uint<D_PORT_BITS>(shifted));
    const bool saturated_reg = pipe_reg(saturated);
    const ap_uint<D_PORT_BITS + MULT_BITS> product = pipe_reg(scaled_mul<D_PORT_BITS>(d_port, sc.lut_mult_lo));
    const ap_uint<D_PORT_BITS + MULT_BITS> t = pipe_reg(ap_uint<D_PORT_BITS + MULT_BITS>(product >> sc.lut_shift));
    return pipe_reg(ap_uint<T_BITS>(saturated_reg || t >= t_last ? ap_uint<D_PORT_BITS + MULT_BITS>(t_last) : t));
}

// a = lo[i] - ((lo[i] - lo[i+1]) frac) >> 20, i = t >> 20: one 20x20 DSP. Meow.
template <class Cfg>
static inline ap_uint<Cfg::W + 1> lut_exp_g(const LutPairQ<Cfg> lut_BRAM[GRAD_LUT_MAX], ap_uint<T_BITS> t, int lut_size) {
#pragma HLS INLINE
    const ap_uint<T_BITS - GIDX_FRAC> idx = t >> GIDX_FRAC;
    const ap_uint<GIDX_FRAC> frac = t;
    if (idx >= (unsigned)(lut_size - 1)) return 0;
    const LutPairQ<Cfg> pair = lut_BRAM[(int)(idx & (GRAD_LUT_MAX - 1))];
    const ap_uint<Cfg::W - 4 + GIDX_FRAC> drop = pair.delta * frac;
    return pair.lo - (drop >> GIDX_FRAC);
}

// The C term (a (t >> 5)) >> 15. a <= 2^W and a = 2^W only at the side's extreme pin, where the product is a
// shift; otherwise a has W bits and fits the 27-bit port, t >> 5 the 24-bit one: one DSP. Meow.
template <class Cfg>
static inline ap_uint<Cfg::W + 8> at_term(ap_uint<Cfg::W + 1> a, ap_uint<T_BITS> t) {
#pragma HLS INLINE
    constexpr int W = Cfg::W;
    const ap_uint<T_BITS - T_PORT_SHIFT> t_port = t >> T_PORT_SHIFT;
    const ap_uint<W> a_low = a;
    const ap_uint<W + T_BITS - T_PORT_SHIFT> product =
        a[W] ? ap_uint<W + T_BITS - T_PORT_SHIFT>(ap_uint<W + T_BITS - T_PORT_SHIFT>(t_port) << W)
             : ap_uint<W + T_BITS - T_PORT_SHIFT>(a_low * t_port);
    return product >> AX_SHIFT;
}

// An exact add with its own output register, for stage B's Dhar sum trees: with plain adds HLS chained up to
// five tree levels and the degree mux into one stage (3.7-4.5 ns est. at 2.5 ns, C-synth 2026-11-12), and
// pipe_regs placed around the tree did not split it. As beat_add's BIND_OP does for the float CU. Meow.
template <class T> struct AddRegQ {
    static T apply(T a, T b) {
#pragma HLS INLINE
        const T sum = a + b;
#pragma HLS BIND_OP variable=sum op=add impl=fabric latency=1
        return sum;
    }
};

// A large net's window sum (window_tree_q's balanced tree, exact, so the same value) with a register after the
// pair adds and one on the result: unregistered, the three 40-bit adds chained into the net_sums FIFO write
// (4.04 ns est. at 2.5 ns, C-synth 2026-11-12). Meow.
template <class T>
static inline T window_sum_registered(const T window[pinrec::MAX_SPAN], int span) {
#pragma HLS INLINE
    T pair[pinrec::MAX_SPAN / 2];
#pragma HLS ARRAY_PARTITION variable=pair complete dim=0
    for (int k = 0; k < pinrec::MAX_SPAN / 2; k++)
        pair[k] = pipe_reg(T((2 * k < span ? window[2 * k] : T(0)) + (2 * k + 1 < span ? window[2 * k + 1] : T(0))));
    return pipe_reg(T(T(pair[0] + pair[1]) + T(pair[2] + pair[3])));
}

// ---- beat records between the stages ----
template <class Cfg> struct GammaSumBeat {
    ap_uint<T_BITS>     t_plus[LANES], t_minus[LANES];
    ap_uint<Cfg::W + 1> a_plus[LANES], a_minus[LANES];
    ap_uint<Cfg::W + 7> Bp[MAX_NETS_PER_BEAT], Bm[MAX_NETS_PER_BEAT];
    ap_uint<Cfg::W + 16> Cp[MAX_NETS_PER_BEAT], Cm[MAX_NETS_PER_BEAT];
    uint32_t            slot_idx[LANES];
    bool                empty[LANES];
    int                 degree;
    BeatFlags           flags;
};
template <class Cfg> struct GammaNetSum { ap_uint<Cfg::W + 7> Bp, Bm; ap_uint<Cfg::W + 16> Cp, Cm; };

// ---- stage B: LUT index, exp, sums ----
template <class Cfg>
static void stage_b_gamma(hls::stream<PinBeatQ<GPOS_BITS>>& pin_beats, hls::stream<NetBboxQ<GPOS_BITS>>& net_bboxes, int num_beats,
                          const LutPairQ<Cfg> lut_BRAM[EXP_LOOKUPS][GRAD_LUT_MAX], GammaScalars sc,
                          hls::stream<GammaSumBeat<Cfg>>& sum_beats, hls::stream<GammaNetSum<Cfg>>& net_sums) {
    using pos_t = ap_int<GPOS_BITS>;
    using d_t   = ap_uint<GPOS_BITS>;
    using B_t   = ap_uint<Cfg::W + 7>;
    using C_t   = ap_uint<Cfg::W + 16>;
    const ap_uint<T_BITS> t_last = ap_uint<T_BITS>(sc.lut_size - 1) << GIDX_FRAC;
    B_t Bp_window[pinrec::MAX_SPAN] = {}, Bm_window[pinrec::MAX_SPAN] = {};
    C_t Cp_window[pinrec::MAX_SPAN] = {}, Cm_window[pinrec::MAX_SPAN] = {};
#pragma HLS ARRAY_PARTITION variable=Bp_window complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cp_window complete dim=0
#pragma HLS ARRAY_PARTITION variable=Bm_window complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cm_window complete dim=0
    NetBboxQ<GPOS_BITS> large_bbox = {0, 0};
    // A large net's first beat that arrived before the net's bbox: held here, so no read ever blocks. Meow.
    PinBeatQ<GPOS_BITS> held;
#pragma HLS ARRAY_PARTITION variable=held.x complete dim=0
#pragma HLS ARRAY_PARTITION variable=held.net_max complete dim=0
#pragma HLS ARRAY_PARTITION variable=held.net_min complete dim=0
#pragma HLS ARRAY_PARTITION variable=held.slot_idx complete dim=0
#pragma HLS ARRAY_PARTITION variable=held.empty complete dim=0
    bool holding = false;
    int beat = 0;
    // One beat per cycle: each pin's two LUT indices and exp terms, then the four per-net sums, all exact.
    // Free-running, as the float CU's wa_sums (REPORT_45_hpwl_cu_congestion, V2): both reads are read_nb, a
    // cycle with no beat (or a first beat whose bbox is late) is a bubble, and the windows and outputs move
    // on valid beats only, so no FIFO's empty_n fans out to the pipeline's enables. Meow.
stage_b_loop:
    while (beat < num_beats) {
#pragma HLS PIPELINE II=1
        PinBeatQ<GPOS_BITS> pb;
        bool have_beat = holding;
        if (holding) pb = held;
        else         have_beat = pin_beats.read_nb(pb);
        bool valid = have_beat;
        if (have_beat && pb.flags.first) {
            NetBboxQ<GPOS_BITS> next_bbox;
            valid = net_bboxes.read_nb(next_bbox);
            if (valid) large_bbox = next_bbox;
        }
        holding = have_beat && !valid;
        if (holding) held = pb;
        if (valid) beat++;
        const BeatFlags f = pb.flags;
        const int degree_idx = pb.degree - MIN_NET_DEGREE;

        GammaSumBeat<Cfg> sb;
#pragma HLS ARRAY_PARTITION variable=sb.t_plus complete dim=0
#pragma HLS ARRAY_PARTITION variable=sb.t_minus complete dim=0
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
            // The lane's net bbox through a register: the lane->net ROM and 8:1 mux chained into the subtract
            // and the LUT index (C-synth 2.5 ns, 2026-11-12). Meow.
            const pos_t net_max = pipe_reg(pos_t(f.large ? large_bbox.hi : pb.net_max[net]));
            const pos_t net_min = pipe_reg(pos_t(f.large ? large_bbox.lo : pb.net_min[net]));
            sb.t_plus[i]  = lut_index_g(d_t(net_max - x), sc, t_last);
            sb.t_minus[i] = lut_index_g(d_t(x - net_min), sc, t_last);
            // 2 lut_BRAM copies per lane, as the float CU: both lookups in one cycle. Meow.
            // Looked up on every lane and masked after, so the BRAM read is not predicated. Meow.
            const ap_uint<Cfg::W + 1> a_plus  = lut_exp_g<Cfg>(lut_BRAM[2 * i],     sb.t_plus[i],  sc.lut_size);
            const ap_uint<Cfg::W + 1> a_minus = lut_exp_g<Cfg>(lut_BRAM[2 * i + 1], sb.t_minus[i], sc.lut_size);
            sb.a_plus[i]  = pb.empty[i] ? ap_uint<Cfg::W + 1>(0) : a_plus;
            sb.a_minus[i] = pb.empty[i] ? ap_uint<Cfg::W + 1>(0) : a_minus;
            Bp_terms[i] = sb.a_plus[i];  Cp_terms[i] = at_term<Cfg>(sb.a_plus[i], sb.t_plus[i]);
            Bm_terms[i] = sb.a_minus[i]; Cm_terms[i] = at_term<Cfg>(sb.a_minus[i], sb.t_minus[i]);
            sb.slot_idx[i] = pb.slot_idx[i]; sb.empty[i] = pb.empty[i];
        }
        sb.degree = pb.degree;
        sb.flags  = f;

        // Four exact sum trees (Dhar Fig. 6/7) in fabric. Meow.
        B_t Bp_deg[NET_DEGREES_PROCESSED][MAX_NETS_PER_BEAT], Bm_deg[NET_DEGREES_PROCESSED][MAX_NETS_PER_BEAT];
        C_t Cp_deg[NET_DEGREES_PROCESSED][MAX_NETS_PER_BEAT], Cm_deg[NET_DEGREES_PROCESSED][MAX_NETS_PER_BEAT];
#pragma HLS ARRAY_PARTITION variable=Bp_deg complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cp_deg complete dim=0
#pragma HLS ARRAY_PARTITION variable=Bm_deg complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cm_deg complete dim=0
        dhar_tree_q<B_t, AddRegQ<B_t>>(Bp_terms, Bp_deg);
        dhar_tree_q<C_t, AddRegQ<C_t>>(Cp_terms, Cp_deg);
        dhar_tree_q<B_t, AddRegQ<B_t>>(Bm_terms, Bm_deg);
        dhar_tree_q<C_t, AddRegQ<C_t>>(Cm_terms, Cm_deg);
        for (int k = 0; k < MAX_NETS_PER_BEAT; k++) {
            sb.Bp[k] = Bp_deg[degree_idx][k]; sb.Cp[k] = Cp_deg[degree_idx][k];
            sb.Bm[k] = Bm_deg[degree_idx][k]; sb.Cm[k] = Cm_deg[degree_idx][k];
        }
        // The beat's whole-beat sums pass a register before the window: unregistered, HLS chained the sum
        // tree's three adds, the degree mux and the window select into one 4.24 ns stage (C-synth at 2.5 ns,
        // 2026-11-12); the float CU's DSP adders carried their own registers. Meow.
        const B_t Bp_in = pipe_reg(B_t(Bp_deg[degree_idx][0])), Bm_in = pipe_reg(B_t(Bm_deg[degree_idx][0]));
        const C_t Cp_in = pipe_reg(C_t(Cp_deg[degree_idx][0])), Cm_in = pipe_reg(C_t(Cm_deg[degree_idx][0]));
        if (valid && !f.pad) {
            for (int w = pinrec::MAX_SPAN - 1; w > 0; w--) {
                Bp_window[w] = Bp_window[w - 1]; Cp_window[w] = Cp_window[w - 1];
                Bm_window[w] = Bm_window[w - 1]; Cm_window[w] = Cm_window[w - 1];
            }
            Bp_window[0] = Bp_in; Cp_window[0] = Cp_in;
            Bm_window[0] = Bm_in; Cm_window[0] = Cm_in;
        }
        // Through a register before the reduction, as wa_sums: with the valid-gated shift HLS otherwise chains
        // shift, span select and the first add into one stage. Meow.
        B_t Bp_tree[pinrec::MAX_SPAN], Bm_tree[pinrec::MAX_SPAN];
        C_t Cp_tree[pinrec::MAX_SPAN], Cm_tree[pinrec::MAX_SPAN];
#pragma HLS ARRAY_PARTITION variable=Bp_tree complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cp_tree complete dim=0
#pragma HLS ARRAY_PARTITION variable=Bm_tree complete dim=0
#pragma HLS ARRAY_PARTITION variable=Cm_tree complete dim=0
        for (int w = 0; w < pinrec::MAX_SPAN; w++) {
            Bp_tree[w] = pipe_reg(Bp_window[w]); Cp_tree[w] = pipe_reg(Cp_window[w]);
            Bm_tree[w] = pipe_reg(Bm_window[w]); Cm_tree[w] = pipe_reg(Cm_window[w]);
        }
        const GammaNetSum<Cfg> net_sum = {window_sum_registered(Bp_tree, f.span), window_sum_registered(Bm_tree, f.span),
                                          window_sum_registered(Cp_tree, f.span), window_sum_registered(Cm_tree, f.span)};
        if (valid) sum_beats.write(sb);
        if (valid && f.last) net_sums.write(net_sum);
    }
}

// ---- stage C pieces ----
// rm = 1/B's mantissa, the model's recip=newton: B normalized to Bn = B 2^(6-k), leading one at LEAD; the
// cell (its next 10 bits) picks y0; my = m y0 in Q.F; y1 = y0 (2 - my); rm = y1 >> 4. Two DSPs: the cell's
// own bits' share of m y0 is the stored cell_y0, so only b_frac (W-4 bits) x y0 is multiplied, and the
// Newton product is y0 x eps with eps = my - 2^F small. y0's low 5 bits multiply in fabric. Meow.
template <class Cfg>
static inline void reciprocal_g(ap_uint<Cfg::W + 7> B, const RecipSeedQ<Cfg> seed_ROM[1 << RECIP_TABLE_BITS],
                                ap_uint<Cfg::W>& rm, ap_uint<3>& k) {
#pragma HLS INLINE
    constexpr int W = Cfg::W, F = Cfg::F, LEAD = Cfg::LEAD, T = RECIP_TABLE_BITS, E = Cfg::EPS_BITS;
    // An all-EMPTY net position has B = 0; its lanes carry a = 0, so any r is harmless. Meow.
    const ap_uint<W + 7> B_live = B == 0 ? ap_uint<W + 7>(ap_uint<W + 7>(1) << W) : B;
    int lead = 0;
    for (int j = 0; j < 7; j++)
        if (B_live[W + j]) lead = j;
    k = lead;
    const ap_uint<LEAD + 1> Bn = B_live << (6 - lead);
    const ap_uint<T> cell = Bn(LEAD - 1, LEAD - T);
    const ap_uint<LEAD - T> b_frac = Bn;
    const RecipSeedQ<Cfg> seed = seed_ROM[cell];
    const ap_uint<F - 5> y_hi = seed.y0 >> 5;
    const ap_uint<5> y_lo = seed.y0;

    const ap_uint<LEAD - T + 5> by_low = b_frac * y_lo;
#pragma HLS BIND_OP variable=by_low op=mul impl=fabric
    const ap_uint<LEAD - T + F> by = (ap_uint<LEAD - T + F>(b_frac * y_hi) << 5) + by_low;
    const ap_uint<LEAD + F + 1> excess = (ap_uint<LEAD + F + 1>(seed.cell_y0) << (LEAD - T)) + by;
    const ap_int<F + 3> eps_wide = ap_int<F + 3>(seed.y0) + ap_int<F + 3>(excess >> LEAD) - (ap_int<F + 3>(1) << F);
    HPWLFX_WIDTH(eps_wide >= -(ap_int<F + 3>(1) << (E - 1)) && eps_wide < (ap_int<F + 3>(1) << (E - 1)));
    const ap_int<E> eps = eps_wide;

    // y1 = floor(y0 (2^(F+1) - my) / 2^F) = y0 + floor(-y0 eps / 2^F). Meow.
    const ap_int<E + 6> ye_low = eps * y_lo;
#pragma HLS BIND_OP variable=ye_low op=mul impl=fabric
    const ap_int<E + F + 1> y_eps = (ap_int<E + F + 1>(eps * y_hi) << 5) + ye_low;
    const ap_int<E + F + 2> neg = -y_eps;
    const ap_int<F + 2> y1 = ap_int<F + 2>(seed.y0) + ap_int<F + 2>(neg >> F);
    HPWLFX_WIDTH(y1 > 0 && y1 < (ap_int<F + 2>(1) << F));
    rm = ap_uint<F>(y1) >> (F - W);
}

// w = (a rm) >> (W+k). a <= 2^W: its top two bits (a >> (W-1), 0..2) select a shifted rm, the rest (W-1
// bits) goes on the 24-bit port and rm on the 27-bit one: one DSP. Meow.
template <class Cfg>
static inline ap_uint<Cfg::W> weight_g(ap_uint<Cfg::W + 1> a, ap_uint<Cfg::W> rm, ap_uint<3> k) {
#pragma HLS INLINE
    constexpr int W = Cfg::W;
    const ap_uint<2> a_top = a >> (W - 1);
    const ap_uint<W - 1> a_low = a;
    const ap_uint<2 * W + 1> top = a_top == 2 ? ap_uint<2 * W + 1>(ap_uint<2 * W + 1>(rm) << W)
                                 : a_top == 1 ? ap_uint<2 * W + 1>(ap_uint<2 * W + 1>(rm) << (W - 1)) : ap_uint<2 * W + 1>(0);
    const ap_uint<2 * W + 1> shifted = (top + a_low * rm) >> (W + k);
    HPWLFX_WIDTH(shifted < (ap_uint<2 * W + 2>(1) << W));
    return shifted;
}

// u = ((m - t 2^(W-20)) STEP_MULT) >> 28, STEP_MULT = 2^23 + lo: the 2^23 part is a shift; diff's low 26 bits
// times lo is one DSP; its high bits (W-17) times the constant lo are fabric. Meow.
template <class Cfg>
static inline ap_int<Cfg::W + 5> lse_u_g(ap_uint<Cfg::W + 8> m, ap_uint<T_BITS> t) {
#pragma HLS INLINE
    constexpr int W = Cfg::W, DIFF = W + 9, PROD = DIFF + 25;
    const ap_int<DIFF> diff = ap_int<DIFF>(m) - ap_int<DIFF>(ap_uint<W + 8>(t) << (W - GIDX_FRAC));
    const ap_uint<26> d_low = diff;
    const ap_int<DIFF - 26> d_high = diff >> 26;
    const ap_uint<23> step_lo = STEP_MULT_LO;
    const ap_uint<49> low_product = d_low * step_lo;
#pragma HLS BIND_OP variable=low_product op=mul impl=dsp
    const ap_int<DIFF - 26 + 23> high_product = d_high * step_lo;
#pragma HLS BIND_OP variable=high_product op=mul impl=fabric
    const ap_int<PROD> product = (ap_int<PROD>(diff) << 23) + (ap_int<PROD>(high_product) << 26) + ap_int<PROD>(low_product);
    const ap_int<PROD> u = product >> STEP_SHIFT;
    HPWLFX_WIDTH(u >= -(ap_int<PROD>(1) << (W + 4)) && u < (ap_int<PROD>(1) << (W + 4)));
    return u;
}

// ---- stage C: reciprocal, mean, combiner, merge, scatter ----
template <class Cfg>
static void stage_c_gamma(hls::stream<GammaSumBeat<Cfg>>& sum_beats, hls::stream<GammaNetSum<Cfg>>& net_sums, int num_beats,
                          const RecipSeedQ<Cfg> seed_ROM[2 * MAX_NETS_PER_BEAT][1 << RECIP_TABLE_BITS],
                          ap_int<Cfg::GRAD_BITS> grad_URAM[pinrec::BANKS][ROWS_PER_BANK], int first_fixed_slot) {
    constexpr int W = Cfg::W;
    using rm_t = ap_uint<W>;
    using m_t  = ap_uint<W + 8>;
    using g_t  = ap_int<W + 6>;
    GammaNetSum<Cfg> large_sum = {0, 0, 0, 0};
    // A large net's first beat that arrived before the net's sums: held here, so no read ever blocks. Meow.
    GammaSumBeat<Cfg> held;
#pragma HLS ARRAY_PARTITION variable=held.t_plus complete dim=0
#pragma HLS ARRAY_PARTITION variable=held.t_minus complete dim=0
#pragma HLS ARRAY_PARTITION variable=held.a_plus complete dim=0
#pragma HLS ARRAY_PARTITION variable=held.a_minus complete dim=0
#pragma HLS ARRAY_PARTITION variable=held.Bp complete dim=0
#pragma HLS ARRAY_PARTITION variable=held.Cp complete dim=0
#pragma HLS ARRAY_PARTITION variable=held.Bm complete dim=0
#pragma HLS ARRAY_PARTITION variable=held.Cm complete dim=0
#pragma HLS ARRAY_PARTITION variable=held.slot_idx complete dim=0
#pragma HLS ARRAY_PARTITION variable=held.empty complete dim=0
    bool holding = false;
    int beat = 0;
    // One beat per cycle: each pin's WA partial, merged per node, added into grad_URAM. Free-running like
    // stage B (and the float CU's wa_gradient): a bubble's scatter is masked by `valid`, and bubbles only
    // widen the gap between two updates of one node, so HAZARD_DISTANCE still holds. Meow.
stage_c_loop:
    while (beat < num_beats) {
#pragma HLS PIPELINE II=1
#pragma HLS DEPENDENCE variable=grad_URAM type=inter direction=RAW distance=pinrec::HAZARD_DISTANCE dependent=true
        GammaSumBeat<Cfg> sb;
        bool have_beat = holding;
        if (holding) sb = held;
        else         have_beat = sum_beats.read_nb(sb);
        bool valid = have_beat;
        if (have_beat && sb.flags.first) {
            GammaNetSum<Cfg> next_sum;
            valid = net_sums.read_nb(next_sum);
            if (valid) large_sum = next_sum;
        }
        holding = have_beat && !valid;
        if (holding) held = sb;
        if (valid) beat++;
        if (sb.flags.large) { sb.Bp[0] = large_sum.Bp; sb.Cp[0] = large_sum.Cp; sb.Bm[0] = large_sum.Bm; sb.Cm[0] = large_sum.Cm; }

        // Per net (8) and side: 1/B and the mean index m = C/B (2 DSPs for the 40x24 C rm). Meow.
        rm_t rm_plus[MAX_NETS_PER_BEAT], rm_minus[MAX_NETS_PER_BEAT];
        ap_uint<3> k_plus[MAX_NETS_PER_BEAT], k_minus[MAX_NETS_PER_BEAT];
        m_t m_plus[MAX_NETS_PER_BEAT], m_minus[MAX_NETS_PER_BEAT];
#pragma HLS ARRAY_PARTITION variable=rm_plus complete dim=0
#pragma HLS ARRAY_PARTITION variable=rm_minus complete dim=0
#pragma HLS ARRAY_PARTITION variable=k_plus complete dim=0
#pragma HLS ARRAY_PARTITION variable=k_minus complete dim=0
#pragma HLS ARRAY_PARTITION variable=m_plus complete dim=0
#pragma HLS ARRAY_PARTITION variable=m_minus complete dim=0
        for (int n = 0; n < MAX_NETS_PER_BEAT; n++) {
            reciprocal_g<Cfg>(sb.Bp[n], seed_ROM[2 * n],     rm_plus[n],  k_plus[n]);
            reciprocal_g<Cfg>(sb.Bm[n], seed_ROM[2 * n + 1], rm_minus[n], k_minus[n]);
            const ap_uint<2 * W + 16> mp = (sb.Cp[n] * rm_plus[n]) >> (W + k_plus[n]);
            const ap_uint<2 * W + 16> mm = (sb.Cm[n] * rm_minus[n]) >> (W + k_minus[n]);
            // Net positions past the beat's nets carry don't-care sums: no lane reads their m. Meow.
            const bool live = sb.flags.large ? n == 0 : n < LANES / sb.degree;
            HPWLFX_WIDTH(!live || (mp < (ap_uint<2 * W + 17>(1) << (W + 8)) && mm < (ap_uint<2 * W + 17>(1) << (W + 8))));
            m_plus[n] = mp;
            m_minus[n] = mm;
        }

        g_t g[LANES];
#pragma HLS ARRAY_PARTITION variable=g complete dim=0
        for (int i = 0; i < LANES; i++) {
            const int n = LANE_NET.of[sb.degree - MIN_NET_DEGREE][i];
            const ap_uint<W> w_plus  = weight_g<Cfg>(sb.a_plus[i],  rm_plus[n],  k_plus[n]);
            const ap_uint<W> w_minus = weight_g<Cfg>(sb.a_minus[i], rm_minus[n], k_minus[n]);
            const ap_int<W + 5> u_plus  = lse_u_g<Cfg>(m_plus[n],  sb.t_plus[i]);
            const ap_int<W + 5> u_minus = lse_u_g<Cfg>(m_minus[n], sb.t_minus[i]);
            const ap_int<W + 5> g_plus  = w_plus  + ((w_plus  * u_plus)  >> W);
            const ap_int<W + 5> g_minus = w_minus + ((w_minus * u_minus) >> W);
            g[i] = g_plus - g_minus;
        }

        merge_scatter<Cfg::GRAD_BITS, g_t, Cfg::SATURATE>(g, sb.slot_idx, sb.empty, grad_URAM, first_fixed_slot, valid);
    }
}

template <class Cfg>
static void beat_loop_gamma(hls::stream<pinrec::RecordBeat>& record_beats, int num_beats,
                            const int group_end_REG[pinrec::NUM_GROUP_ENDS],
                            const ap_int<GPOS_BITS> pos_URAM[pinrec::BANKS][ROWS_PER_BANK],
                            const ap_int<GPOS_BITS> offset_BRAM[LANES][OFFSET_TABLE_MAX], int offset_bits,
                            const LutPairQ<Cfg> lut_BRAM[EXP_LOOKUPS][GRAD_LUT_MAX],
                            const RecipSeedQ<Cfg> seed_ROM[2 * MAX_NETS_PER_BEAT][1 << RECIP_TABLE_BITS], GammaScalars sc,
                            ap_int<Cfg::GRAD_BITS> grad_URAM[pinrec::BANKS][ROWS_PER_BANK], int first_fixed_slot,
                            int64_t& hpwl_sum_q) {
#pragma HLS DATAFLOW
    // The float CU's FIFO depths (hpwl_gradient_CU.hpp): a large net's bbox and sums arrive on its last beat. Meow.
    hls::stream<PinBeatQ<GPOS_BITS>> pin_beats;
    hls::stream<GammaSumBeat<Cfg>> sum_beats;
    hls::stream<NetBboxQ<GPOS_BITS>> net_bboxes;
    hls::stream<GammaNetSum<Cfg>> net_sums;
#pragma HLS STREAM variable=pin_beats depth=2*pinrec::MAX_NET_EXTENT
#pragma HLS STREAM variable=sum_beats depth=2*pinrec::MAX_NET_EXTENT
#pragma HLS STREAM variable=net_bboxes depth=16
#pragma HLS STREAM variable=net_sums depth=16
    stage_a_fixed<GPOS_BITS>(record_beats, num_beats, group_end_REG, pos_URAM, offset_BRAM, offset_bits, pin_beats, net_bboxes, hpwl_sum_q);
    stage_b_gamma<Cfg>(pin_beats, net_bboxes, num_beats, lut_BRAM, sc, sum_beats, net_sums);
    stage_c_gamma<Cfg>(sum_beats, net_sums, num_beats, seed_ROM, grad_URAM, first_fixed_slot);
}

} // namespace hpwlfx

#endif // PL_SYNTH_HPWL_FIXED_WA_GAMMA_HW_HPP
