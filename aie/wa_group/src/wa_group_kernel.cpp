// wa_group_kernel.cpp -- the WA-wirelength gradient on one AIE1 tile, 8 fp32 lanes at a time.
//
// Packet contract: wa_group_format.hpp. Op order is wa_group_model.hpp's, so the output is checked
// bit for bit against it.
//
// Every loop runs flat over a whole packet (up to 16 pin-vectors), not per net group: groups are
// 2..16 vectors long, too short for the compiler to software-pipeline, and the first version spent
// 371 cycles per pin-vector in an unpipelined exp loop. A group's reductions restart by selects on
// a scalar "first pin" flag instead of by a loop boundary. Per small-net block:
//   read    the record words into x_buf, each to its net-per-lane slot (word_index)
//   pass A  per-group max / min
//   pass B  a+ = exp(max - x), a- = exp(x - min) by the table; the four sums
//   pass R  per group: 1 / B^2 and the combiner's net terms; HPWL
//   pass C  each pin's gradient (eq. 4)
//   write   the gradients back in record order, then the HPWLs
// A large net is one net over up to 16 vectors, pin per lane: the same passes, masked lanes, and
// a horizontal reduction for the bbox and sums. Meow.

#include "wa_group_kernel.h"

using namespace wagroup;

namespace {

constexpr float BIG = 3.0e38f;   // stands in for +-inf in masked max / min

inline v8float splat(float value) { return aie::broadcast<float, VEC>(value); }

// select_if(cond, a, b): b in every lane when cond, else a (one VSEL with a scalar mask). Meow.
inline __attribute__((always_inline)) v8float select_if(bool cond, v8float if_false, v8float if_true) {
    return aie::select(aie::vector<float, VEC>(if_false), aie::vector<float, VEC>(if_true),
                       aie::mask<VEC>(cond ? 0xFFu : 0u));
}
inline __attribute__((always_inline)) v8float select_lanes(unsigned lane_bits, v8float if_clear, v8float if_set) {
    return aie::select(aie::vector<float, VEC>(if_clear), aie::vector<float, VEC>(if_set), aie::mask<VEC>(lane_bits));
}

// a+ and a- of one pin-vector by pl_algo's LUT, in wa_group_model.hpp lut_exp_index's arithmetic:
// c = d / (step gamma) clamped, k = round(c + 0.5) by the 2^23 magic, the table entry {value, slope}
// at byte offset 16 k, value + f slope. Each entry is one 128-bit load straight into a quarter of a
// 1024-bit register (AIE1 has no vector gather); one select-shuffle then splits values (lanes 0-7)
// from slopes (8-15): lane n's pair sits at 4n, lanes 0-3 from offsets 0,4,8,12 (x side), lanes 4-7
// from 16 + the same (y side). Offsets go through `offsets` (this vector's 16 slots, so iterations do
// not share memory): the scalar loads need them in registers. Meow.
inline __attribute__((always_inline))
void exp_pair(v8float d_plus, v8float d_minus, v8float inv_lut_step, v8float last_index, const float* __restrict pair_table,
              int32* __restrict offsets, v8float& a_plus, v8float& a_minus) {
    const v8float half = splat(0.5f), round_magic = splat(ROUND_MAGIC);
    const v8float index_magic = splat(ROUND_MAGIC + 1.0f), offset_shift = splat(OFFSET_SHIFT);
    const aie::vector<int32, VEC> magic_bits = aie::broadcast<int32, VEC>((int32)OFFSET_MAGIC_BITS);

    const v8float c_plus  = fpmin(fpmul(d_plus,  inv_lut_step), last_index);
    const v8float c_minus = fpmin(fpmul(d_minus, inv_lut_step), last_index);
    const v8float t_plus  = fpadd(fpadd(c_plus,  half), round_magic);
    const v8float t_minus = fpadd(fpadd(c_minus, half), round_magic);
    const v8float f_plus  = fpsub(c_plus,  fpsub(t_plus,  index_magic));
    const v8float f_minus = fpsub(c_minus, fpsub(t_minus, index_magic));
    // The magic's bits come off in the vector unit: left to the scalar side, the compiler folded
    // pair_table - OFFSET_MAGIC_BITS into one address constant, past AIE1's 20-bit addresses. Meow.
    aie::store_v(offsets,       aie::sub(aie::vector<float, VEC>(fpsub(t_plus,  offset_shift)).cast_to<int32>(), magic_bits));
    aie::store_v(offsets + VEC, aie::sub(aie::vector<float, VEC>(fpsub(t_minus, offset_shift)).cast_to<int32>(), magic_bits));

    // written out: upd_v's lane must be an immediate, and the hw compiler does not see through an unrolled loop
    v32float entries_plus = undef_v32float(), entries_minus = undef_v32float();
#define WA_GATHER_LANE(lane)                                                                                    \
    entries_plus  = upd_v(entries_plus,  lane, *(const v4float*)((const char*)pair_table + offsets[lane]));     \
    entries_minus = upd_v(entries_minus, lane, *(const v4float*)((const char*)pair_table + offsets[VEC + lane]));
    WA_GATHER_LANE(0) WA_GATHER_LANE(1) WA_GATHER_LANE(2) WA_GATHER_LANE(3)
    WA_GATHER_LANE(4) WA_GATHER_LANE(5) WA_GATHER_LANE(6) WA_GATHER_LANE(7)
#undef WA_GATHER_LANE
    const v16float vs_plus  = fpselect16(0xF0F0, entries_plus,  0, 0x0000C840, 0x0000D951, 16, 0xC8400000, 0xD9510000);
    const v16float vs_minus = fpselect16(0xF0F0, entries_minus, 0, 0x0000C840, 0x0000D951, 16, 0xC8400000, 0xD9510000);
    a_plus  = fpmac(ext_w(vs_plus,  0), ext_w(vs_plus,  1), f_plus);
    a_minus = fpmac(ext_w(vs_minus, 0), ext_w(vs_minus, 1), f_minus);
}

// 1 / x by wa_group_format.hpp's integer seed and Newton steps (same ops as the model's reciprocal).
inline __attribute__((always_inline)) v8float reciprocal(v8float value) {
    const aie::vector<int32, VEC> seed_bits =
        aie::sub(aie::broadcast<int32, VEC>((int32)RECIP_MAGIC), aie::vector<float, VEC>(value).cast_to<int32>());
    v8float estimate = seed_bits.cast_to<float>();
    const v8float two = splat(2.0f);
    for (int step = 0; step < RECIP_STEPS; step++) chess_flatten_loop
        estimate = fpmul(estimate, fpmsc(two, value, estimate));
    return estimate;
}

// The model's lane_sum order: butterflies across 4, 2, 1 lanes, so every lane holds
// ((l0 + l4) + (l2 + l6)) + ((l1 + l5) + (l3 + l7)). Max / min are exact in any order. Meow.
inline __attribute__((always_inline)) v8float lane_sum(v8float v) {
    v = fpadd(v, fpshuffle(v, 0, 0x32107654));
    v = fpadd(v, fpshuffle(v, 0, 0x54761032));
    return fpadd(v, fpshuffle(v, 0, 0x67452301));
}
inline __attribute__((always_inline)) v8float lane_max(v8float v) {
    v = fpmax(v, fpshuffle(v, 0, 0x32107654));
    v = fpmax(v, fpshuffle(v, 0, 0x54761032));
    return fpmax(v, fpshuffle(v, 0, 0x67452301));
}
inline __attribute__((always_inline)) v8float lane_min(v8float v) {
    v = fpmin(v, fpshuffle(v, 0, 0x32107654));
    v = fpmin(v, fpshuffle(v, 0, 0x54761032));
    return fpmin(v, fpshuffle(v, 0, 0x67452301));
}

// Each pin's gradient from its net's terms (eq. 4), in the model's rounding order. Meow.
inline __attribute__((always_inline))
v8float pin_gradient(v8float x, v8float a_plus, v8float a_minus, v8float inv_gamma, v8float sum_bp, v8float sum_bm,
                     v8float inv_bp2, v8float inv_bm2, v8float neg_cp_over_gamma, v8float cm_over_gamma) {
    const v8float ones = splat(1.0f);
    const v8float x_over_gamma = fpmul(x, inv_gamma);
    const v8float plus_term = fpmul(fpmac(neg_cp_over_gamma, fpadd(ones, x_over_gamma), sum_bp), fpmul(a_plus, inv_bp2));
    const v8float minus_factor = fpmac(cm_over_gamma, fpsub(ones, x_over_gamma), sum_bm);
    return fpmsc(plus_term, minus_factor, fpmul(a_minus, inv_bm2));
}

inline float word_float(int32 word) { return as_float(word); }

} // namespace

WaGroupTile::WaGroupTile() {
    for (int degree = 0; degree <= MAX_SMALL; degree++) nets_per_beat_table[degree] = degree >= MIN_DEGREE ? nets_per_beat(degree) : 0;
    for (int degree = 0; degree <= MAX_SMALL; degree++)
        for (int w = 0; w < MAX_BLOCK_WORDS; w++)
            word_index[degree][w] = (int16)(degree >= MIN_DEGREE ? small_word_index(degree, w, DUMP) : DUMP);
}

void WaGroupTile::configure(input_pktstream* in, int lut_size) {
    inv_gamma    = word_float(readincr(in));
    inv_lut_step = word_float(readincr(in));
    readincr(in); readincr(in);
    last_index   = (float)(lut_size - 1);
    // entry k = {lut[k-1], lut[k] - lut[k-1]}: values first, then slopes from neighbouring values
    for (int i = 0; i < lut_words(lut_size); i++) {
        const float value = word_float(readincr(in));
        if (i < lut_size) pair_table[(i + 1) * PAIR_FLOATS] = value;
    }
    pair_table[0] = 1.0f; pair_table[1] = 0.0f;
    for (int k = 1; k < lut_size; k++)
        pair_table[k * PAIR_FLOATS + 1] = pair_table[(k + 1) * PAIR_FLOATS] - pair_table[k * PAIR_FLOATS];
    pair_table[lut_size * PAIR_FLOATS] = 0.0f; pair_table[lut_size * PAIR_FLOATS + 1] = 0.0f;
}

// Every buffer goes through a local __restrict pointer: reached through `this`, the compiler could not
// prove a store does not feed the next iteration's loads and pipelined none of these loops (348 cycles
// a pin-vector, aiesim 2026-12-01). Meow.
void WaGroupTile::small_block(input_pktstream* in, output_pktstream* out, int degree, int beats, int tag, int out_id) {
    const int groups  = (beats * nets_per_beat_table[degree] + VEC - 1) >> 3;   // no division: AIE1 has only a software one
    const int vectors = groups * degree;
    const int words   = beats * LANES;
    const int16* __restrict index = word_index[degree];
    const v8float zeros = aie::zeros<float, VEC>();
    const v8float inv_gamma_v = splat(inv_gamma), inv_lut_step_v = splat(inv_lut_step), last_index_v = splat(last_index);

    float*   __restrict x_words = x_buf;
    v8float* __restrict x_vec   = (v8float*)x_buf;
    v8float* __restrict ap_vec  = (v8float*)ap_buf;
    v8float* __restrict am_vec  = (v8float*)am_buf;
    v8float* __restrict grad_vec = (v8float*)grad_buf;
    v8float* __restrict g_max = (v8float*)group_max;     v8float* __restrict g_min = (v8float*)group_min;
    v8float* __restrict g_bp  = (v8float*)group_bp;      v8float* __restrict g_cp  = (v8float*)group_cp;
    v8float* __restrict g_bm  = (v8float*)group_bm;      v8float* __restrict g_cm  = (v8float*)group_cm;
    v8float* __restrict g_ibp = (v8float*)group_inv_bp2; v8float* __restrict g_ibm = (v8float*)group_inv_bm2;
    v8float* __restrict g_ncp = (v8float*)group_neg_cpg; v8float* __restrict g_cmg = (v8float*)group_cmg;
    int32*   __restrict offsets = &offset_buf[0][0];
    const float* __restrict table = pair_table;

    if (beats < MAX_BLOCK_BEATS)   // a short block leaves part of its last group unwritten: those nets are dead
        for (int p = 0; p < vectors; p++) chess_loop_range(1, MAX_VECTORS) chess_prepare_for_pipelining
            x_vec[p] = zeros;
    for (int w = 0; w < words; w++) chess_loop_range(LANES, MAX_BLOCK_WORDS) chess_prepare_for_pipelining chess_unroll_loop(2)
        x_words[index[w]] = word_float(readincr(in));

    // pass A: per-group bbox; the running max / min restart on each group's first vector
    {
        int pin = 0, group = 0;
        v8float run_max = zeros, run_min = zeros;
        for (int p = 0; p < vectors; p++) chess_loop_range(2, MAX_VECTORS) chess_prepare_for_pipelining {
            const v8float x = x_vec[p];
            const bool first = pin == 0;
            run_max = fpmax(select_if(first, run_max, x), x);
            run_min = fpmin(select_if(first, run_min, x), x);
            g_max[group] = run_max;
            g_min[group] = run_min;
            const bool wrap = pin + 1 == degree;
            group += wrap;
            pin = wrap ? 0 : pin + 1;
        }
    }
    // pass B: exp terms and the four sums, which restart from +0 on each group's first vector
    {
        int pin = 0, group = 0;
        v8float sum_bp = zeros, sum_cp = zeros, sum_bm = zeros, sum_cm = zeros;
        for (int p = 0; p < vectors; p++) chess_loop_range(2, MAX_VECTORS) chess_prepare_for_pipelining {
            const v8float x = x_vec[p];
            v8float a_plus, a_minus;
            exp_pair(fpsub(g_max[group], x), fpsub(x, g_min[group]), inv_lut_step_v, last_index_v, table,
                     offsets + p * 2 * VEC, a_plus, a_minus);
            ap_vec[p] = a_plus;
            am_vec[p] = a_minus;
            const bool first = pin == 0;
            sum_bp = fpadd(select_if(first, sum_bp, zeros), a_plus);
            sum_cp = fpmac(select_if(first, sum_cp, zeros), a_plus, x);
            sum_bm = fpadd(select_if(first, sum_bm, zeros), a_minus);
            sum_cm = fpmac(select_if(first, sum_cm, zeros), a_minus, x);
            g_bp[group] = sum_bp; g_cp[group] = sum_cp;
            g_bm[group] = sum_bm; g_cm[group] = sum_cm;
            const bool wrap = pin + 1 == degree;
            group += wrap;
            pin = wrap ? 0 : pin + 1;
        }
    }
    // pass R: per group, 1 / B^2 and C / gamma once; the HPWL overwrites group_max (no longer needed)
    for (int g = 0; g < groups; g++) chess_loop_range(1, MAX_GROUPS) chess_prepare_for_pipelining {
        const v8float bp = g_bp[g], bm = g_bm[g];
        g_ibp[g] = reciprocal(fpmul(bp, bp));
        g_ibm[g] = reciprocal(fpmul(bm, bm));
        g_ncp[g] = fpmsc(zeros, g_cp[g], inv_gamma_v);   // 0 - cp/g: exact negation
        g_cmg[g] = fpmul(g_cm[g], inv_gamma_v);
        g_max[g] = fpsub(g_max[g], g_min[g]);
    }
    // pass C: each pin's gradient
    {
        int pin = 0, group = 0;
        for (int p = 0; p < vectors; p++) chess_loop_range(2, MAX_VECTORS) chess_prepare_for_pipelining {
            grad_vec[p] = pin_gradient(x_vec[p], ap_vec[p], am_vec[p], inv_gamma_v, g_bp[group], g_bm[group],
                                       g_ibp[group], g_ibm[group], g_ncp[group], g_cmg[group]);
            const bool wrap = pin + 1 == degree;
            group += wrap;
            pin = wrap ? 0 : pin + 1;
        }
    }

    float* __restrict grad_words = grad_buf;
    grad_words[DUMP] = 0.0f;
    writeHeader(out, 0, out_id);
    writeincr(out, CMD_SMALL); writeincr(out, tag); writeincr(out, degree | beats << 8);
    for (int w = 0; w < words; w++) chess_loop_range(LANES, MAX_BLOCK_WORDS) chess_prepare_for_pipelining chess_unroll_loop(2)
        writeincr(out, grad_words[index[w]]);
    const float* __restrict hpwl = group_max[0];
    for (int w = 0; w < groups * VEC; w++) chess_loop_range(VEC, MAX_GROUPS * VEC) chess_prepare_for_pipelining chess_unroll_loop(2)
        writeincr(out, hpwl[w], w == groups * VEC - 1);
}

void WaGroupTile::large_net(input_pktstream* in, output_pktstream* out, int span, int tag, int out_id) {
    const int vectors = 2 * span, words = span * LANES;
    const v8float zeros = aie::zeros<float, VEC>();
    const v8float inv_gamma_v = splat(inv_gamma), inv_lut_step_v = splat(inv_lut_step), last_index_v = splat(last_index);
    float*   __restrict x_words  = x_buf;
    v8float* __restrict x_vec    = (v8float*)x_buf;
    v8float* __restrict ap_vec   = (v8float*)ap_buf;
    v8float* __restrict am_vec   = (v8float*)am_buf;
    v8float* __restrict grad_vec = (v8float*)grad_buf;
    int32*   __restrict mask     = large_mask;
    int32*   __restrict offsets  = &offset_buf[0][0];
    const float* __restrict table = pair_table;

    for (int w = 0; w < words; w++) chess_loop_range(2 * LANES, MAX_BLOCK_WORDS) chess_prepare_for_pipelining chess_unroll_loop(2)
        x_words[w] = word_float(readincr(in));
    const int counts_low = readincr(in), counts_high = readincr(in);   // the counts beat follows the body
    readincr(in); readincr(in);
    // live lanes of each vector: the beat's count, minus 8 for its upper half, clipped to [0, 8]
    for (int v = 0; v < vectors; v++) chess_loop_range(4, MAX_VECTORS) {
        const int beat = v >> 1;
        const int count = ((beat < 4 ? counts_low >> (8 * beat) : counts_high >> (8 * (beat - 4))) & 0xFF) - (v & 1) * VEC;
        mask[v] = count >= VEC ? 0xFF : count <= 0 ? 0 : (1 << count) - 1;
    }

    v8float run_max = splat(-BIG), run_min = splat(BIG);
    for (int v = 0; v < vectors; v++) chess_loop_range(4, MAX_VECTORS) chess_prepare_for_pipelining {
        const v8float x = x_vec[v];
        run_max = fpmax(run_max, select_lanes(mask[v], splat(-BIG), x));
        run_min = fpmin(run_min, select_lanes(mask[v], splat(BIG), x));
    }
    const v8float net_max = lane_max(run_max), net_min = lane_min(run_min);

    v8float sum_bp = zeros, sum_cp = zeros, sum_bm = zeros, sum_cm = zeros;
    for (int v = 0; v < vectors; v++) chess_loop_range(4, MAX_VECTORS) chess_prepare_for_pipelining {
        const unsigned live = mask[v];
        const v8float x = select_lanes(live, net_max, x_vec[v]);   // dead lanes sit at the max
        v8float a_plus, a_minus;
        exp_pair(fpsub(net_max, x), fpsub(x, net_min), inv_lut_step_v, last_index_v, table, offsets + v * 2 * VEC, a_plus, a_minus);
        a_plus  = select_lanes(live, zeros, a_plus);
        a_minus = select_lanes(live, zeros, a_minus);
        x_vec[v]  = x;
        ap_vec[v] = a_plus;
        am_vec[v] = a_minus;
        sum_bp = fpadd(sum_bp, a_plus);  sum_cp = fpmac(sum_cp, a_plus, x);
        sum_bm = fpadd(sum_bm, a_minus); sum_cm = fpmac(sum_cm, a_minus, x);
    }
    const v8float bp = lane_sum(sum_bp), cp = lane_sum(sum_cp), bm = lane_sum(sum_bm), cm = lane_sum(sum_cm);
    const v8float inv_bp2 = reciprocal(fpmul(bp, bp)), inv_bm2 = reciprocal(fpmul(bm, bm));
    const v8float neg_cpg = fpmsc(zeros, cp, inv_gamma_v), cmg = fpmul(cm, inv_gamma_v);
    for (int v = 0; v < vectors; v++) chess_loop_range(4, MAX_VECTORS) chess_prepare_for_pipelining
        grad_vec[v] = pin_gradient(x_vec[v], ap_vec[v], am_vec[v], inv_gamma_v, bp, bm, inv_bp2, inv_bm2, neg_cpg, cmg);

    float* __restrict grad_words = grad_buf;
    writeHeader(out, 0, out_id);
    writeincr(out, CMD_LARGE); writeincr(out, tag); writeincr(out, span);
    for (int w = 0; w < words; w++) chess_loop_range(2 * LANES, MAX_BLOCK_WORDS) chess_prepare_for_pipelining chess_unroll_loop(2)
        writeincr(out, grad_words[w]);
    writeincr(out, ext_elem(fpsub(net_max, net_min), 0));
    writeincr(out, 0); writeincr(out, 0); writeincr(out, 0, true);
}

void WaGroupTile::run(input_pktstream* __restrict in, output_pktstream* __restrict out) {
    const int out_id = getPacketid(out, 0);
    for (;;) {
        readincr(in);                       // packet header: routing only
        const int command  = readincr(in);
        const int tag      = readincr(in);
        const int argument = readincr(in);
        if (command == CMD_END) break;
        if (command == CMD_CONFIG)     configure(in, argument);
        else if (command == CMD_FLUSH) {   // the answer is the head beat alone, in order behind this tile's other answers
            writeHeader(out, 0, out_id);
            writeincr(out, CMD_FLUSH); writeincr(out, tag); writeincr(out, 0, true);
        }
        else if (command == CMD_SMALL) small_block(in, out, argument & 0xFF, argument >> 8, tag, out_id);
        else                           large_net(in, out, argument, tag, out_id);
    }
}
