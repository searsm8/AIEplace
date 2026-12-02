// micro_fixed.cpp -- compile-only cost probe: the small-block passes of wa_group_kernel.cpp redone in
// int32 vector arithmetic with the R24 fixed-point recipe (pl_algo wa_gamma_hw.hpp), to measure how many
// cycles a pin-vector costs on AIE1's integer datapath (test/micro_pipe.sh GRAPH=micro_fixed_graph.cpp).
// Not bit-exact with R24: C's per-term >> 15 is taken to an int32 lane (R24 keeps 40 bits), and the
// constants are placeholders. It measures op cost and pipelining, not values. Meow.
#include <adf.h>
#include "aie_api/aie.hpp"

namespace {
constexpr int VEC = 8, MAX_VECTORS = 16, MAX_GROUPS = 8;
using ivec = aie::vector<int32, VEC>;
using fvec = aie::vector<float, VEC>;

inline __attribute__((always_inline)) ivec splat_i(int32 value) { return aie::broadcast<int32, VEC>(value); }
inline __attribute__((always_inline)) ivec restart(bool first, ivec running, ivec reset) {
    return aie::select(running, reset, aie::mask<VEC>(first ? 0xFFu : 0u));
}

// One side's t, a for a pin-vector: d -> saturate -> t = (d >> d_shift) * lut_mult >> lut_shift, clamped ->
// table entry {lo, delta} at index t >> 20 (same 128-bit-per-lane gather as the float kernel) ->
// a = lo - (delta * frac) >> 20. Meow.
inline __attribute__((always_inline))
void lut_exp_fixed(ivec d, ivec d_sat, int d_shift, ivec lut_mult, int lut_shift, ivec t_last,
                   const float* __restrict pair_table, int32* __restrict offsets, ivec& t_out, ivec& a_out) {
    const auto saturated = aie::ge(d, d_sat);
    const ivec d_port = aie::downshift(d, d_shift);
    ivec t = aie::mul(d_port, lut_mult).to_vector<int32>(lut_shift);
    t = aie::select(aie::min(t, t_last), t_last, saturated);
    const ivec index = aie::downshift(t, 20);
    const ivec frac = aie::sub(t, aie::upshift(index, 20));
    aie::store_v(offsets, aie::upshift(index, 4));
    v32float entries = undef_v32float();
#define WA_GATHER_LANE(lane) entries = upd_v(entries, lane, *(const v4float*)((const char*)pair_table + offsets[lane]));
    WA_GATHER_LANE(0) WA_GATHER_LANE(1) WA_GATHER_LANE(2) WA_GATHER_LANE(3)
    WA_GATHER_LANE(4) WA_GATHER_LANE(5) WA_GATHER_LANE(6) WA_GATHER_LANE(7)
#undef WA_GATHER_LANE
    const v16float split = fpselect16(0xF0F0, entries, 0, 0x0000C840, 0x0000D951, 16, 0xC8400000, 0xD9510000);
    const ivec lo    = fvec(ext_w(split, 0)).cast_to<int32>();
    const ivec delta = fvec(ext_w(split, 1)).cast_to<int32>();
    a_out = aie::sub(lo, aie::mul(delta, frac).to_vector<int32>(20));
    t_out = t;
}
}

alignas(32) static int32 x_buf[MAX_VECTORS * VEC], t_buf[2][MAX_VECTORS * VEC], a_buf[2][MAX_VECTORS * VEC];
alignas(32) static int32 grad_buf[MAX_VECTORS * VEC], offset_buf[MAX_VECTORS][2 * VEC];
alignas(32) static int32 g_max[MAX_GROUPS * VEC], g_min[MAX_GROUPS * VEC];
alignas(32) static int32 g_bp[MAX_GROUPS * VEC], g_bm[MAX_GROUPS * VEC], g_cp[MAX_GROUPS * VEC], g_cm[MAX_GROUPS * VEC];
alignas(32) static int32 g_rp[MAX_GROUPS * VEC], g_rm[MAX_GROUPS * VEC], g_mp[MAX_GROUPS * VEC], g_mm[MAX_GROUPS * VEC];
alignas(32) static float pair_table[257 * 4];
alignas(32) static int32 seed_table[1024];

// pass A: per-group max / min, restarting on each group's first vector (the float kernel's pass A). Meow.
void fixed_pass_a(int vectors, int degree) {
    const ivec* __restrict x_vec = (const ivec*)x_buf;
    ivec* __restrict hi = (ivec*)g_max;
    ivec* __restrict lo = (ivec*)g_min;
    int pin = 0, group = 0;
    ivec run_max = splat_i(0), run_min = splat_i(0);
    for (int p = 0; p < vectors; p++) chess_loop_range(2, MAX_VECTORS) chess_prepare_for_pipelining {
        const ivec x = x_vec[p];
        const bool first = pin == 0;
        run_max = aie::max(restart(first, run_max, x), x);
        run_min = aie::min(restart(first, run_min, x), x);
        hi[group] = run_max;
        lo[group] = run_min;
        const bool wrap = pin + 1 == degree;
        group += wrap;
        pin = wrap ? 0 : pin + 1;
    }
}

// pass B: both sides' t and a, and the four sums B = sum a, C = sum (a (t >> 5)) >> 15. Meow.
void fixed_pass_b(int vectors, int degree, int d_shift, int lut_shift) {
    const ivec* __restrict x_vec = (const ivec*)x_buf;
    const ivec* __restrict hi = (const ivec*)g_max;
    const ivec* __restrict lo = (const ivec*)g_min;
    ivec* __restrict tp = (ivec*)t_buf[0]; ivec* __restrict tm = (ivec*)t_buf[1];
    ivec* __restrict ap = (ivec*)a_buf[0]; ivec* __restrict am = (ivec*)a_buf[1];
    ivec* __restrict bp = (ivec*)g_bp; ivec* __restrict bm = (ivec*)g_bm;
    ivec* __restrict cp = (ivec*)g_cp; ivec* __restrict cm = (ivec*)g_cm;
    int32* __restrict offsets = &offset_buf[0][0];
    const float* __restrict table = pair_table;
    const ivec zeros = splat_i(0), d_sat = splat_i(123456789), lut_mult = splat_i(9876543), t_last = splat_i(241 << 20);
    int pin = 0, group = 0;
    ivec sum_bp = zeros, sum_bm = zeros, sum_cp = zeros, sum_cm = zeros;
    for (int p = 0; p < vectors; p++) chess_loop_range(2, MAX_VECTORS) chess_prepare_for_pipelining {
        const ivec x = x_vec[p];
        ivec t_plus, a_plus, t_minus, a_minus;
        lut_exp_fixed(aie::sub(hi[group], x), d_sat, d_shift, lut_mult, lut_shift, t_last, table, offsets + p * 2 * VEC, t_plus, a_plus);
        lut_exp_fixed(aie::sub(x, lo[group]), d_sat, d_shift, lut_mult, lut_shift, t_last, table, offsets + p * 2 * VEC + VEC, t_minus, a_minus);
        tp[p] = t_plus; tm[p] = t_minus; ap[p] = a_plus; am[p] = a_minus;
        const bool first = pin == 0;
        sum_bp = aie::add(restart(first, sum_bp, zeros), a_plus);
        sum_bm = aie::add(restart(first, sum_bm, zeros), a_minus);
        sum_cp = aie::add(restart(first, sum_cp, zeros), aie::mul(a_plus,  aie::downshift(t_plus,  5)).to_vector<int32>(15));
        sum_cm = aie::add(restart(first, sum_cm, zeros), aie::mul(a_minus, aie::downshift(t_minus, 5)).to_vector<int32>(15));
        bp[group] = sum_bp; bm[group] = sum_bm; cp[group] = sum_cp; cm[group] = sum_cm;
        const bool wrap = pin + 1 == degree;
        group += wrap;
        pin = wrap ? 0 : pin + 1;
    }
}

// pass R, per group and side: k = floor(log2 B) - 24 by a compare ladder (B < 2^31, so k in 0..6; AIE1 has
// no per-lane shift or count-leading-zeros), B normalized by a multiply with 2^(6-k), a 2^10 seed table
// (scalar gather), one Newton step, then rm pre-scaled by 2^(6-k) so pass C shifts every lane alike, and
// the side's mean m = C rm >> const. Meow.
inline __attribute__((always_inline)) void reciprocal_side(ivec b, ivec c, ivec& rm_scaled, ivec& mean) {
    ivec scale = splat_i(64);
    for (int j = 1; j <= 6; j++) chess_flatten_loop
        scale = aie::select(scale, splat_i(64 >> j), aie::ge(b, splat_i(1 << (24 + j))));
    const ivec m = aie::mul(b, scale).to_vector<int32>(6);              // leading one at bit 24
    const ivec cell = aie::downshift(aie::sub(m, splat_i(1 << 24)), 14);
    alignas(32) int32 cells[VEC];
    aie::store_v(cells, cell);
    ivec y0;
    for (int lane = 0; lane < VEC; lane++) chess_flatten_loop y0[lane] = seed_table[cells[lane]];
    const ivec e = aie::sub(splat_i(1 << 28), aie::mul(m, y0).to_vector<int32>(24));
    const ivec rm = aie::mul(y0, e).to_vector<int32>(28);
    rm_scaled = aie::mul(rm, scale).to_vector<int32>(0);
    mean = aie::mul(c, rm_scaled).to_vector<int32>(30);
}
void fixed_pass_r(int groups) {
    const ivec* __restrict bp = (const ivec*)g_bp; const ivec* __restrict bm = (const ivec*)g_bm;
    const ivec* __restrict cp = (const ivec*)g_cp; const ivec* __restrict cm = (const ivec*)g_cm;
    ivec* __restrict rp = (ivec*)g_rp; ivec* __restrict rmv = (ivec*)g_rm;
    ivec* __restrict mp = (ivec*)g_mp; ivec* __restrict mm = (ivec*)g_mm;
    ivec* __restrict hpwl = (ivec*)g_max;
    const ivec* __restrict lo = (const ivec*)g_min;
    for (int g = 0; g < groups; g++) chess_loop_range(1, MAX_GROUPS) chess_prepare_for_pipelining {
        ivec r, m;
        reciprocal_side(bp[g], cp[g], r, m); rp[g] = r; mp[g] = m;
        reciprocal_side(bm[g], cm[g], r, m); rmv[g] = r; mm[g] = m;
        hpwl[g] = aie::sub(hpwl[g], lo[g]);
    }
}

// pass C: per side w = a rm >> S, u = (m - t 2^4) 0.05 >> 28, g = w + (w u) >> 24; the lane gradient g+ - g-. Meow.
void fixed_pass_c(int vectors, int degree) {
    const ivec* __restrict tp = (const ivec*)t_buf[0]; const ivec* __restrict tm = (const ivec*)t_buf[1];
    const ivec* __restrict ap = (const ivec*)a_buf[0]; const ivec* __restrict am = (const ivec*)a_buf[1];
    const ivec* __restrict rp = (const ivec*)g_rp; const ivec* __restrict rmv = (const ivec*)g_rm;
    const ivec* __restrict mp = (const ivec*)g_mp; const ivec* __restrict mm = (const ivec*)g_mm;
    ivec* __restrict grad = (ivec*)grad_buf;
    const ivec step = splat_i(13421773);
    int pin = 0, group = 0;
    for (int p = 0; p < vectors; p++) chess_loop_range(2, MAX_VECTORS) chess_prepare_for_pipelining {
        const ivec w_plus  = aie::mul(ap[p], rp[group]).to_vector<int32>(30);
        const ivec w_minus = aie::mul(am[p], rmv[group]).to_vector<int32>(30);
        const ivec u_plus  = aie::mul(aie::sub(mp[group], aie::upshift(tp[p], 4)), step).to_vector<int32>(28);
        const ivec u_minus = aie::mul(aie::sub(mm[group], aie::upshift(tm[p], 4)), step).to_vector<int32>(28);
        const ivec g_plus  = aie::add(w_plus,  aie::mul(w_plus,  u_plus ).to_vector<int32>(24));
        const ivec g_minus = aie::add(w_minus, aie::mul(w_minus, u_minus).to_vector<int32>(24));
        grad[p] = aie::sub(g_plus, g_minus);
        const bool wrap = pin + 1 == degree;
        group += wrap;
        pin = wrap ? 0 : pin + 1;
    }
}

// v2 pass B: one side per loop (v1 ran out of registers and spilled, unpipelined). Meow.
void fixed_pass_b_side(int vectors, int degree, int d_shift, int lut_shift, int side) {
    const ivec* __restrict x_vec = (const ivec*)x_buf;
    const ivec* __restrict extreme = (const ivec*)(side ? g_min : g_max);
    ivec* __restrict t_out = (ivec*)t_buf[side];
    ivec* __restrict a_out = (ivec*)a_buf[side];
    ivec* __restrict b_sum = (ivec*)(side ? g_bm : g_bp);
    ivec* __restrict c_sum = (ivec*)(side ? g_cm : g_cp);
    int32* __restrict offsets = &offset_buf[0][0];
    const float* __restrict table = pair_table;
    const ivec zeros = splat_i(0), d_sat = splat_i(123456789), lut_mult = splat_i(9876543), t_last = splat_i(241 << 20);
    int pin = 0, group = 0;
    ivec sum_b = zeros, sum_c = zeros;
    for (int p = 0; p < vectors; p++) chess_loop_range(2, MAX_VECTORS) chess_prepare_for_pipelining {
        const ivec x = x_vec[p];
        const ivec d = side ? aie::sub(x, extreme[group]) : aie::sub(extreme[group], x);
        ivec t, a;
        lut_exp_fixed(d, d_sat, d_shift, lut_mult, lut_shift, t_last, table, offsets + p * VEC, t, a);
        t_out[p] = t; a_out[p] = a;
        const bool first = pin == 0;
        sum_b = aie::add(restart(first, sum_b, zeros), a);
        sum_c = aie::add(restart(first, sum_c, zeros), aie::mul(a, aie::downshift(t, 5)).to_vector<int32>(15));
        b_sum[group] = sum_b; c_sum[group] = sum_c;
        const bool wrap = pin + 1 == degree;
        group += wrap;
        pin = wrap ? 0 : pin + 1;
    }
}

// v2 pass R: no seed table. Linear seed y0 = 48/17 - 32/17 m on m in [1, 2) (~4 bits), three Newton steps,
// all vector multiplies (v1's per-lane seed gather cost ~400 cycles a group). Not R24's seed: would need
// the quality check redone. Meow.
inline __attribute__((always_inline)) void reciprocal_side_poly(ivec b, ivec c, ivec& rm_scaled, ivec& mean) {
    ivec scale = splat_i(64);
    for (int j = 1; j <= 6; j++) chess_flatten_loop
        scale = aie::select(scale, splat_i(64 >> j), aie::ge(b, splat_i(1 << (24 + j))));
    const ivec m = aie::mul(b, scale).to_vector<int32>(6);
    ivec y = aie::sub(splat_i(47372255), aie::mul(m, splat_i(31581503)).to_vector<int32>(24));
    for (int step = 0; step < 3; step++) chess_flatten_loop {
        const ivec e = aie::sub(splat_i(1 << 25), aie::mul(m, y).to_vector<int32>(24));
        y = aie::mul(y, e).to_vector<int32>(24);
    }
    rm_scaled = aie::mul(y, scale).to_vector<int32>(0);
    mean = aie::mul(c, rm_scaled).to_vector<int32>(30);
}
void fixed_pass_r2(int groups) {
    const ivec* __restrict bp = (const ivec*)g_bp; const ivec* __restrict bm = (const ivec*)g_bm;
    const ivec* __restrict cp = (const ivec*)g_cp; const ivec* __restrict cm = (const ivec*)g_cm;
    ivec* __restrict rp = (ivec*)g_rp; ivec* __restrict rmv = (ivec*)g_rm;
    ivec* __restrict mp = (ivec*)g_mp; ivec* __restrict mm = (ivec*)g_mm;
    ivec* __restrict hpwl = (ivec*)g_max;
    const ivec* __restrict lo = (const ivec*)g_min;
    for (int g = 0; g < groups; g++) chess_loop_range(1, MAX_GROUPS) chess_prepare_for_pipelining {
        ivec r, m;
        reciprocal_side_poly(bp[g], cp[g], r, m); rp[g] = r; mp[g] = m;
        reciprocal_side_poly(bm[g], cm[g], r, m); rmv[g] = r; mm[g] = m;
        hpwl[g] = aie::sub(hpwl[g], lo[g]);
    }
}

// v3: the exp work split out of the sum loop. d -> t -> a per pin-vector carries nothing between
// iterations, so the compiler may overlap them; x2 hands it two independent pin-vectors an iteration
// (separate offset slots, so their scalar loads do not wait on each other's stores). The sums then
// run in their own short loop (sum_side). Int (R24 recipe) and float (wa_group_kernel's exp_pair, one
// side) side by side. Meow.
alignas(32) static int32 d_buf[MAX_VECTORS * VEC];
alignas(32) static float fd_buf[MAX_VECTORS * VEC], fa_buf[MAX_VECTORS * VEC];

void int_exp_x1(int vectors, int d_shift, int lut_shift) {
    const ivec* __restrict d_vec = (const ivec*)d_buf;
    ivec* __restrict t_out = (ivec*)t_buf[0];
    ivec* __restrict a_out = (ivec*)a_buf[0];
    int32* __restrict offsets = &offset_buf[0][0];
    const float* __restrict table = pair_table;
    const ivec d_sat = splat_i(123456789), lut_mult = splat_i(9876543), t_last = splat_i(241 << 20);
    for (int p = 0; p < vectors; p++) chess_loop_range(2, MAX_VECTORS) chess_prepare_for_pipelining {
        ivec t, a;
        lut_exp_fixed(d_vec[p], d_sat, d_shift, lut_mult, lut_shift, t_last, table, offsets + p * VEC, t, a);
        t_out[p] = t; a_out[p] = a;
    }
}
void int_exp_x2(int vectors, int d_shift, int lut_shift) {
    const ivec* __restrict d_vec = (const ivec*)d_buf;
    ivec* __restrict t_out = (ivec*)t_buf[0];
    ivec* __restrict a_out = (ivec*)a_buf[0];
    int32* __restrict offsets = &offset_buf[0][0];
    const float* __restrict table = pair_table;
    const ivec d_sat = splat_i(123456789), lut_mult = splat_i(9876543), t_last = splat_i(241 << 20);
    for (int p = 0; p < vectors; p += 2) chess_loop_range(1, MAX_VECTORS / 2) chess_prepare_for_pipelining {
        ivec t0, a0, t1, a1;
        lut_exp_fixed(d_vec[p],     d_sat, d_shift, lut_mult, lut_shift, t_last, table, offsets + p * VEC,       t0, a0);
        lut_exp_fixed(d_vec[p + 1], d_sat, d_shift, lut_mult, lut_shift, t_last, table, offsets + (p + 1) * VEC, t1, a1);
        t_out[p] = t0; a_out[p] = a0; t_out[p + 1] = t1; a_out[p + 1] = a1;
    }
}

// The float kernel's exp_pair, one side. Meow.
inline __attribute__((always_inline))
v8float float_exp(v8float d, v8float inv_lut_step, v8float last_index, const float* __restrict table, int32* __restrict offsets) {
    const v8float half = aie::broadcast<float, VEC>(0.5f), round_magic = aie::broadcast<float, VEC>(8388608.0f);
    const v8float index_magic = aie::broadcast<float, VEC>(8388609.0f), offset_shift = aie::broadcast<float, VEC>(8388608.0f - 524288.0f);
    const ivec magic_bits = splat_i((int32)0x49000000u);
    const v8float c = fpmin(fpmul(d, inv_lut_step), last_index);
    const v8float t = fpadd(fpadd(c, half), round_magic);
    const v8float f = fpsub(c, fpsub(t, index_magic));
    aie::store_v(offsets, aie::sub(fvec(fpsub(t, offset_shift)).cast_to<int32>(), magic_bits));
    v32float entries = undef_v32float();
#define WA_GATHER_LANE(lane) entries = upd_v(entries, lane, *(const v4float*)((const char*)table + offsets[lane]));
    WA_GATHER_LANE(0) WA_GATHER_LANE(1) WA_GATHER_LANE(2) WA_GATHER_LANE(3)
    WA_GATHER_LANE(4) WA_GATHER_LANE(5) WA_GATHER_LANE(6) WA_GATHER_LANE(7)
#undef WA_GATHER_LANE
    const v16float split = fpselect16(0xF0F0, entries, 0, 0x0000C840, 0x0000D951, 16, 0xC8400000, 0xD9510000);
    return fpmac(ext_w(split, 0), ext_w(split, 1), f);
}
void float_exp_x1(int vectors) {
    const v8float* __restrict d_vec = (const v8float*)fd_buf;
    v8float* __restrict a_out = (v8float*)fa_buf;
    int32* __restrict offsets = &offset_buf[0][0];
    const float* __restrict table = pair_table;
    const v8float inv_step = aie::broadcast<float, VEC>(20.0f), last = aie::broadcast<float, VEC>(240.0f);
    for (int p = 0; p < vectors; p++) chess_loop_range(2, MAX_VECTORS) chess_prepare_for_pipelining
        a_out[p] = float_exp(d_vec[p], inv_step, last, table, offsets + p * VEC);
}
void float_exp_x2(int vectors) {
    const v8float* __restrict d_vec = (const v8float*)fd_buf;
    v8float* __restrict a_out = (v8float*)fa_buf;
    int32* __restrict offsets = &offset_buf[0][0];
    const float* __restrict table = pair_table;
    const v8float inv_step = aie::broadcast<float, VEC>(20.0f), last = aie::broadcast<float, VEC>(240.0f);
    for (int p = 0; p < vectors; p += 2) chess_loop_range(1, MAX_VECTORS / 2) chess_prepare_for_pipelining {
        const v8float a0 = float_exp(d_vec[p],     inv_step, last, table, offsets + p * VEC);
        const v8float a1 = float_exp(d_vec[p + 1], inv_step, last, table, offsets + (p + 1) * VEC);
        a_out[p] = a0; a_out[p + 1] = a1;
    }
}

// The sums alone, after the exp loop: B and C per group with the restart select (int). Meow.
void int_sum_side(int vectors, int degree) {
    const ivec* __restrict t_in = (const ivec*)t_buf[0];
    const ivec* __restrict a_in = (const ivec*)a_buf[0];
    ivec* __restrict b_sum = (ivec*)g_bp;
    ivec* __restrict c_sum = (ivec*)g_cp;
    const ivec zeros = splat_i(0);
    int pin = 0, group = 0;
    ivec sum_b = zeros, sum_c = zeros;
    for (int p = 0; p < vectors; p++) chess_loop_range(2, MAX_VECTORS) chess_prepare_for_pipelining {
        const ivec a = a_in[p];
        const bool first = pin == 0;
        sum_b = aie::add(restart(first, sum_b, zeros), a);
        sum_c = aie::add(restart(first, sum_c, zeros), aie::mul(a, aie::downshift(t_in[p], 5)).to_vector<int32>(15));
        b_sum[group] = sum_b; c_sum[group] = sum_c;
        const bool wrap = pin + 1 == degree;
        group += wrap;
        pin = wrap ? 0 : pin + 1;
    }
}

// v4: the table offsets go vector -> scalar register by ext_elem, not through a store and 8 scalar loads,
// to test whether that memory round trip is what keeps the x1 loops at 51 / 71 cycles with mostly NOPs. Meow.
void float_exp_reg_x1(int vectors) {
    const v8float* __restrict d_vec = (const v8float*)fd_buf;
    v8float* __restrict a_out = (v8float*)fa_buf;
    const float* __restrict table = pair_table;
    const v8float inv_step = aie::broadcast<float, VEC>(20.0f), last = aie::broadcast<float, VEC>(240.0f);
    const v8float half = aie::broadcast<float, VEC>(0.5f), round_magic = aie::broadcast<float, VEC>(8388608.0f);
    const v8float index_magic = aie::broadcast<float, VEC>(8388609.0f), offset_shift = aie::broadcast<float, VEC>(8388608.0f - 524288.0f);
    const ivec magic_bits = splat_i((int32)0x49000000u);
    for (int p = 0; p < vectors; p++) chess_loop_range(2, MAX_VECTORS) chess_prepare_for_pipelining {
        const v8float c = fpmin(fpmul(d_vec[p], inv_step), last);
        const v8float t = fpadd(fpadd(c, half), round_magic);
        const v8float f = fpsub(c, fpsub(t, index_magic));
        const v8int32 off = aie::sub(fvec(fpsub(t, offset_shift)).cast_to<int32>(), magic_bits);
        v32float entries = undef_v32float();
#define WA_GATHER_LANE(lane) entries = upd_v(entries, lane, *(const v4float*)((const char*)table + ext_elem(off, lane)));
        WA_GATHER_LANE(0) WA_GATHER_LANE(1) WA_GATHER_LANE(2) WA_GATHER_LANE(3)
        WA_GATHER_LANE(4) WA_GATHER_LANE(5) WA_GATHER_LANE(6) WA_GATHER_LANE(7)
#undef WA_GATHER_LANE
        const v16float split = fpselect16(0xF0F0, entries, 0, 0x0000C840, 0x0000D951, 16, 0xC8400000, 0xD9510000);
        a_out[p] = fpmac(ext_w(split, 0), ext_w(split, 1), f);
    }
}
void int_exp_reg_x1(int vectors, int d_shift, int lut_shift) {
    const ivec* __restrict d_vec = (const ivec*)d_buf;
    ivec* __restrict t_out = (ivec*)t_buf[0];
    ivec* __restrict a_out = (ivec*)a_buf[0];
    const float* __restrict table = pair_table;
    const ivec d_sat = splat_i(123456789), lut_mult = splat_i(9876543), t_last = splat_i(241 << 20);
    for (int p = 0; p < vectors; p++) chess_loop_range(2, MAX_VECTORS) chess_prepare_for_pipelining {
        const ivec d = d_vec[p];
        const auto saturated = aie::ge(d, d_sat);
        ivec t = aie::mul(aie::downshift(d, d_shift), lut_mult).to_vector<int32>(lut_shift);
        t = aie::select(aie::min(t, t_last), t_last, saturated);
        const ivec index = aie::downshift(t, 20);
        const ivec frac = aie::sub(t, aie::upshift(index, 20));
        const v8int32 off = aie::upshift(index, 4);
        v32float entries = undef_v32float();
#define WA_GATHER_LANE(lane) entries = upd_v(entries, lane, *(const v4float*)((const char*)table + ext_elem(off, lane)));
        WA_GATHER_LANE(0) WA_GATHER_LANE(1) WA_GATHER_LANE(2) WA_GATHER_LANE(3)
        WA_GATHER_LANE(4) WA_GATHER_LANE(5) WA_GATHER_LANE(6) WA_GATHER_LANE(7)
#undef WA_GATHER_LANE
        const v16float split = fpselect16(0xF0F0, entries, 0, 0x0000C840, 0x0000D951, 16, 0xC8400000, 0xD9510000);
        const ivec lo = fvec(ext_w(split, 0)).cast_to<int32>(), delta = fvec(ext_w(split, 1)).cast_to<int32>();
        a_out[p] = aie::sub(lo, aie::mul(delta, frac).to_vector<int32>(20));
        t_out[p] = t;
    }
}

// v5: exp with no table. exp(-d/gamma) = 2^-s, s = d log2(e) / gamma clamped at 24 (below that a is 0 for
// the sums). n = floor(s) by the 2^23 magic, f = s - n in [0, 1), 2^-f by a degree-5 Horner polynomial,
// 2^-n built straight into the exponent bits: (127 - n) << 23. Coefficients are Taylor placeholders: this
// measures cost; a minimax fit and its error bound come after. Meow.
void float_poly_x1(int vectors) {
    const v8float* __restrict d_vec = (const v8float*)fd_buf;
    v8float* __restrict a_out = (v8float*)fa_buf;
    const v8float scale = aie::broadcast<float, VEC>(28.85f), s_max = aie::broadcast<float, VEC>(24.0f);
    const v8float floor_magic = aie::broadcast<float, VEC>(8388608.0f - 0.5f), magic = aie::broadcast<float, VEC>(8388608.0f);
    const v8float c5 = aie::broadcast<float, VEC>(-0.0013333558f), c4 = aie::broadcast<float, VEC>(0.0096181291f);
    const v8float c3 = aie::broadcast<float, VEC>(-0.0555041087f), c2 = aie::broadcast<float, VEC>(0.2402265070f);
    const v8float c1 = aie::broadcast<float, VEC>(-0.6931471806f), c0 = aie::broadcast<float, VEC>(1.0f);
    const ivec magic_bits = splat_i((int32)0x4B000000u), one_bits = splat_i(127);
    for (int p = 0; p < vectors; p++) chess_loop_range(2, MAX_VECTORS) chess_prepare_for_pipelining {
        const v8float s = fpmin(fpmul(d_vec[p], scale), s_max);
        const v8float t = fpadd(s, floor_magic);
        const v8float f = fpsub(s, fpsub(t, magic));
        v8float poly = fpmac(c4, c5, f);
        poly = fpmac(c3, poly, f);
        poly = fpmac(c2, poly, f);
        poly = fpmac(c1, poly, f);
        poly = fpmac(c0, poly, f);
        const ivec n = aie::sub(fvec(t).cast_to<int32>(), magic_bits);
        const ivec pow_bits = aie::upshift(aie::sub(one_bits, n), 23);
        a_out[p] = fpmul(poly, pow_bits.cast_to<float>());
    }
}

void micro_kernel(input_stream<int32>* __restrict in, output_stream<int32>* __restrict out) {
    const int degree = readincr(in), vectors = readincr(in), d_shift = readincr(in), lut_shift = readincr(in);
    fixed_pass_a(vectors, degree);
    fixed_pass_b(vectors, degree, d_shift, lut_shift);
    fixed_pass_r((vectors + degree - 1) / degree);
    fixed_pass_c(vectors, degree);
    fixed_pass_b_side(vectors, degree, d_shift, lut_shift, 0);
    fixed_pass_b_side(vectors, degree, d_shift, lut_shift, 1);
    fixed_pass_r2((vectors + degree - 1) / degree);
    int_exp_x1(vectors, d_shift, lut_shift);
    int_exp_x2(vectors, d_shift, lut_shift);
    float_exp_x1(vectors);
    float_exp_x2(vectors);
    int_sum_side(vectors, degree);
    float_exp_reg_x1(vectors);
    int_exp_reg_x1(vectors, d_shift, lut_shift);
    float_poly_x1(vectors);
    writeincr(out, grad_buf[0]);
}
