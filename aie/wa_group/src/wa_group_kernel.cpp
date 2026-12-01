// wa_group_kernel.cpp -- the WA-wirelength gradient of 8 nets at a time on one AIE1 tile.
//
// Stream contract: wa_group_format.hpp. Op order is wa_group_model.hpp's, so the output is checked
// bit for bit against it. Float throughout: the AIE1 vector unit does 8 fp32 lanes per cycle.
//
// Per group (8 nets of degree d, pin j of every net in vector j):
//   pass 1  read the d vectors; elementwise max / min across them -> net bbox (the early kernel
//           had the host presort max and min first; positions change every iteration, so here
//           the tile buffers the group instead: d * 32 B, 3 KB at degree 96)
//   pass 2  a+ = exp(max - x), a- = exp(x - min) by the LUT; the four sums B+ C+ B- C-
//   pass 3  1 / B^2 once per net, then each pin's gradient (eq. 4)
// Meow.

#include "wa_group_kernel.h"

using namespace wagroup;

namespace {

using vec_f = aie::vector<float, VEC>;
using vec_i = aie::vector<int32, VEC>;

alignas(32) float x_buf [MAX_DEGREE * VEC];
alignas(32) float ap_buf[MAX_DEGREE * VEC];
alignas(32) float am_buf[MAX_DEGREE * VEC];
alignas(32) float lut_table[LUT_MAX + VEC];
alignas(32) int32 index_scratch[VEC];
alignas(32) float lo_scratch[VEC];
alignas(32) float hi_scratch[VEC];

// float multiply that rounds once, like the PL's fmul
inline vec_f mul_f(vec_f a, vec_f b) { return aie::mul(a, b).to_vector<float>(); }

// pl_algo's lut_exp_pair on 8 lanes: d >= 0 -> exp(-d / (step * gamma)) interpolated, 0 past the table.
// The two table reads per lane are scalar loads: AIE1 has no vector gather.
inline vec_f lut_exp8(vec_f distance, vec_f inv_lut_step, int lut_size) {
    const vec_f index_float = mul_f(distance, inv_lut_step);
    // to_fixed rounds to nearest here; step back one where it rounded up, giving floor (= (int) for d >= 0).
    const vec_i index_near  = aie::to_fixed<int32>(index_float, 0);
    const aie::mask<VEC> rounded_up = aie::lt(index_float, aie::to_float(index_near, 0));
    const vec_i index_int   = aie::select(index_near, aie::sub(index_near, aie::broadcast<int32, VEC>(1)), rounded_up);
    const aie::mask<VEC> past_table = aie::ge(index_int, aie::broadcast<int32, VEC>(lut_size - 1));
    const vec_i index_safe  = aie::select(index_int, aie::broadcast<int32, VEC>(0), past_table);
    const vec_f fraction    = aie::sub(index_float, aie::to_float(index_int, 0));

    aie::store_v(index_scratch, index_safe);
    for (int lane = 0; lane < VEC; lane++) chess_prepare_for_pipelining {
        const int32 index = index_scratch[lane];
        lo_scratch[lane] = lut_table[index];
        hi_scratch[lane] = lut_table[index + 1];
    }
    const vec_f lo = aie::load_v<VEC>(lo_scratch), hi = aie::load_v<VEC>(hi_scratch);
    const vec_f ones = aie::broadcast<float, VEC>(1.0f);
    const vec_f value = aie::add(mul_f(lo, aie::sub(ones, fraction)), mul_f(hi, fraction));
    return aie::select(value, aie::zeros<float, VEC>(), past_table);
}

// 1 / x by wa_group_format.hpp's integer seed and Newton steps (same ops as the model's reciprocal).
inline vec_f reciprocal(vec_f value) {
    const vec_i seed_bits = aie::sub(aie::broadcast<int32, VEC>((int32)RECIP_MAGIC), value.cast_to<int32>());
    vec_f estimate = seed_bits.cast_to<float>();
    const vec_f two = aie::broadcast<float, VEC>(2.0f);
    for (int step = 0; step < RECIP_STEPS; step++)
        estimate = mul_f(estimate, aie::sub(two, mul_f(value, estimate)));
    return estimate;
}

} // namespace

void wa_group_kernel(input_stream<float>* __restrict in, output_stream<float>* __restrict out) {

    const vec_f config = readincr_v<VEC>(in);
    const vec_f inv_gamma    = aie::broadcast<float, VEC>(config.get(CONFIG_INV_GAMMA));
    const vec_f inv_lut_step = aie::broadcast<float, VEC>(config.get(CONFIG_INV_LUT_STEP));
    const int   lut_size     = (int)config.get(CONFIG_LUT_SIZE);
    for (int v = 0; v < lut_vectors(lut_size); v++) aie::store_v(lut_table + v * VEC, readincr_v<VEC>(in));

    const vec_f ones = aie::broadcast<float, VEC>(1.0f);
    for (;;) {
        const int degree = (int)readincr_v<VEC>(in).get(0);
        if (degree == 0) break;

        vec_f net_max, net_min;
        for (int j = 0; j < degree; j++) chess_loop_range(1, MAX_DEGREE) chess_prepare_for_pipelining {
            const vec_f x = readincr_v<VEC>(in);
            aie::store_v(x_buf + j * VEC, x);
            if (j == 0) { net_max = x; net_min = x; }
            else        { net_max = aie::max(net_max, x); net_min = aie::min(net_min, x); }
        }

        vec_f sum_bp = aie::zeros<float, VEC>(), sum_cp = sum_bp, sum_bm = sum_bp, sum_cm = sum_bp;
        for (int j = 0; j < degree; j++) chess_loop_range(1, MAX_DEGREE) chess_prepare_for_pipelining {
            const vec_f x  = aie::load_v<VEC>(x_buf + j * VEC);
            const vec_f ap = lut_exp8(aie::sub(net_max, x), inv_lut_step, lut_size);
            const vec_f am = lut_exp8(aie::sub(x, net_min), inv_lut_step, lut_size);
            aie::store_v(ap_buf + j * VEC, ap);
            aie::store_v(am_buf + j * VEC, am);
            sum_bp = aie::add(sum_bp, ap);  sum_cp = aie::add(sum_cp, mul_f(ap, x));
            sum_bm = aie::add(sum_bm, am);  sum_cm = aie::add(sum_cm, mul_f(am, x));
        }

        const vec_f inv_bp2 = reciprocal(mul_f(sum_bp, sum_bp));
        const vec_f inv_bm2 = reciprocal(mul_f(sum_bm, sum_bm));
        const vec_f cp_over_gamma = mul_f(sum_cp, inv_gamma), cm_over_gamma = mul_f(sum_cm, inv_gamma);

        for (int j = 0; j < degree; j++) chess_loop_range(1, MAX_DEGREE) chess_prepare_for_pipelining {
            const vec_f x  = aie::load_v<VEC>(x_buf + j * VEC);
            const vec_f ap = aie::load_v<VEC>(ap_buf + j * VEC);
            const vec_f am = aie::load_v<VEC>(am_buf + j * VEC);
            const vec_f x_over_gamma = mul_f(x, inv_gamma);
            const vec_f plus_term  = mul_f(aie::sub(mul_f(aie::add(ones, x_over_gamma), sum_bp), cp_over_gamma),
                                           mul_f(ap, inv_bp2));
            const vec_f minus_term = mul_f(aie::add(mul_f(aie::sub(ones, x_over_gamma), sum_bm), cm_over_gamma),
                                           mul_f(am, inv_bm2));
            writeincr(out, aie::sub(plus_term, minus_term));
        }
        writeincr(out, aie::sub(net_max, net_min));
    }
}
