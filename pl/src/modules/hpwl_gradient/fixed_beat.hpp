#ifndef PL_HPWL_GRADIENT_FIXED_BEAT_HPP
#define PL_HPWL_GRADIENT_FIXED_BEAT_HPP

// fixed_beat -- the integer pieces of the beat loop that every fixed-point variant shares: generic Dhar and
// window trees, the host-scalar multiply, the stage-A gather/bbox/HPWL in Q.P integers, and the exact merge +
// scatter-add. Moved here from pl/synth/hpwl_fixed/wa_fixed_hw.hpp (the prototype, #45) so the R24
// hpwl_gradient_CU (PL_WA_FIXED) and the prototype run the same code. Every right shift floors. Meow.

#include <ap_int.h>
#include "modules/hpwl_gradient/wa_sums.hpp"   // LANE_NET, BeatFlags, decode_lanes, resolve_group, pinrec

namespace hpwlfx {

using namespace plalgo;
constexpr int MULT_BITS = 24;   // a host scalar's mantissa, in [2^23, 2^24) (the model's Scaled)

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

// ---- stage A: gather + bbox + HPWL (hpwl_CU.hpp, in Q.P integers) ----
// HPWL: the model shifts each net's (hi - lo) by 24 - P and sums in int64; a left shift distributes
// over an exact sum, so this sums (hi - lo) in Q.P and the caller shifts once.
// PosWord: pos_URAM's word. The R24 CU stores positions in 48-bit words (its fold reuses the array for
// sums), and each bank's read is cut to PB bits before the lane mux. Meow.
template <int PB, class PosWord = ap_int<PB>>
static void stage_a_fixed(hls::stream<pinrec::RecordBeat>& record_beats, int num_beats,
                          const int group_end_REG[pinrec::NUM_GROUP_ENDS],
                          const PosWord pos_URAM[pinrec::BANKS][ROWS_PER_BANK],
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
            bank_pos[b] = pos_t(pos_URAM[b][row]);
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

// a + b clamped to a signed BITS-bit word, the model's node_bits saturation. Meow.
template <int BITS, int AB, int BB>
static inline ap_int<BITS> saturate_add(ap_int<AB> a, ap_int<BB> b) {
#pragma HLS INLINE
    constexpr int SUM_BITS = (AB > BB ? AB : BB) + 1;
    const ap_int<SUM_BITS> sum = ap_int<SUM_BITS>(a) + ap_int<SUM_BITS>(b);
    const ap_int<SUM_BITS> word_max = (ap_int<SUM_BITS>(1) << (BITS - 1)) - 1, word_min = -(ap_int<SUM_BITS>(1) << (BITS - 1));
    return sum > word_max ? ap_int<BITS>(word_max) : sum < word_min ? ap_int<BITS>(word_min) : ap_int<BITS>(sum);
}

// ---- merge + scatter (wa_gradient.hpp), shared by every variant's stage C ----
// valid: false on a free-running stage's bubble cycle, which must write nothing. SATURATE: the slot word is
// narrower than a sum can grow (R24n36), so each read-add-write clamps at the word's signed limits. Meow.
template <int GRAD_BITS, class G, bool SATURATE = false>
static inline void merge_scatter(const G g[LANES], const uint32_t slot_idx[LANES], const bool empty[LANES],
                                 ap_int<GRAD_BITS> grad_URAM[pinrec::BANKS][ROWS_PER_BANK], int first_fixed_slot,
                                 bool valid = true) {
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
        if (valid && hit) grad_URAM[b][row] = SATURATE ? saturate_add<GRAD_BITS>(grad_URAM[b][row], add) : grad_t(grad_URAM[b][row] + add);
    }
}

} // namespace hpwlfx

#endif // PL_HPWL_GRADIENT_FIXED_BEAT_HPP
