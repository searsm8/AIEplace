// wa_group_kernel.cpp -- the WA-wirelength gradient of 8 nets at a time on one AIE1 tile.
//
// Packet contract: wa_group_format.hpp. Op order is wa_group_model.hpp's, so the output is checked
// bit for bit against it. Float throughout: the AIE1 vector unit does 8 fp32 lanes per cycle.
//
// Per group (8 nets of degree d, pin j of every net in vector j):
//   pass 1  copy the d * 8 words from the stream into x_buf (the stream is 32 bits per cycle either
//           way, so word reads cost nothing over vector reads, and packet streams only have words)
//   pass 2  elementwise max / min over the d vectors -> net bbox
//   pass 3  a+ = exp(max - x), a- = exp(x - min) by the table; the four sums B+ C+ B- C-
//   pass 4  1 / B^2 once per net, then each pin's gradient (eq. 4), out a word at a time
// Meow.

#include "wa_group_kernel.h"

using namespace wagroup;

namespace {

// pl_algo's LUT exp on 8 lanes, in wa_group_model.hpp lut_exp_index's arithmetic: c = d / (step gamma)
// clamped, k = round(c + 0.5) by the 2^23 magic, the table entry {value, slope} at byte offset 16 k
// (scalar loads: AIE1 has no vector gather), value + f * slope. Each of the two exps of a pin gets its own
// scratch so they do not serialise on the same buffers. Meow.
inline __attribute__((always_inline))
v8float lut_exp8(v8float distance, v8float inv_lut_step, v8float last_index, const float* pair_table,
                 int32* offset_scratch, float* pair_scratch) {
    const v8float half = aie::broadcast<float, VEC>(0.5f);
    const v8float round_magic  = aie::broadcast<float, VEC>(ROUND_MAGIC);
    const v8float index_magic  = aie::broadcast<float, VEC>(ROUND_MAGIC + 1.0f);
    const v8float offset_shift = aie::broadcast<float, VEC>(OFFSET_SHIFT);

    const v8float c = fpmin(fpmul(distance, inv_lut_step), last_index);
    const v8float t = fpadd(fpadd(c, half), round_magic);
    const v8float f = fpsub(c, fpsub(t, index_magic));
    *(v8int32*)offset_scratch = as_v8int32(fpsub(t, offset_shift));   // OFFSET_MAGIC_BITS + 16 k

    // per lane: one 128-bit load of the entry, one 128-bit store into lane n's quarter of the scratch
    for (int lane = 0; lane < VEC; lane++) chess_flatten_loop {
        const unsigned offset_bytes = (unsigned)offset_scratch[lane] - OFFSET_MAGIC_BITS;
        *(v4float*)(pair_scratch + lane * PAIR_FLOATS) =
            *(const v4float*)((const char*)pair_table + offset_bytes);
    }
    // One select-shuffle gathers values (lanes 0-7) and slopes (8-15) out of the 32 scratch floats:
    // lane n's pair sits at 4n; lanes 0-3 from offsets 0,4,8,12 (x side), lanes 4-7 from 16 + the same (y side).
    const v32float pairs = *(const v32float*)pair_scratch;
    const v16float value_slope = fpselect16(0xF0F0, pairs, 0, 0x0000C840, 0x0000D951, 16, 0xC8400000, 0xD9510000);
    return fpmac(ext_w(value_slope, 0), ext_w(value_slope, 1), f);
}

// 1 / x by wa_group_format.hpp's integer seed and Newton steps (same ops as the model's reciprocal).
inline __attribute__((always_inline)) v8float reciprocal(v8float value) {
    const aie::vector<int32, VEC> seed_bits =
        aie::sub(aie::broadcast<int32, VEC>((int32)RECIP_MAGIC), aie::vector<float, VEC>(value).cast_to<int32>());
    v8float estimate = seed_bits.cast_to<float>();
    const v8float two = aie::broadcast<float, VEC>(2.0f);
    for (int step = 0; step < RECIP_STEPS; step++) chess_flatten_loop
        estimate = fpmul(estimate, fpmsc(two, value, estimate));
    return estimate;
}

inline float word_float(int32 word) { return as_float(word); }

} // namespace

void WaGroupTile::run(input_pktstream* __restrict in, output_pktstream* __restrict out) {
    const int out_id = getPacketid(out, 0);
    v8float inv_gamma = aie::zeros<float, VEC>(), inv_lut_step = inv_gamma, last_index = inv_gamma;
    const v8float ones = aie::broadcast<float, VEC>(1.0f);
    const v8float zeros = aie::zeros<float, VEC>();

    for (;;) {
        readincr(in);                       // packet header: routing only
        const int command = readincr(in);
        const int tag     = readincr(in);
        const int extra   = readincr(in);
        if (command == CMD_END) break;

        if (command == CMD_CONFIG) {
            const int lut_size = extra;
            inv_gamma    = aie::broadcast<float, VEC>(word_float(readincr(in)));
            inv_lut_step = aie::broadcast<float, VEC>(word_float(readincr(in)));
            readincr(in); readincr(in);
            last_index   = aie::broadcast<float, VEC>((float)(lut_size - 1));
            // entry k = {lut[k-1], lut[k] - lut[k-1]}: values first, then slopes from neighbouring values
            for (int i = 0; i < lut_words(lut_size); i++) {
                const float value = word_float(readincr(in));
                if (i < lut_size) pair_table[(i + 1) * PAIR_FLOATS] = value;
            }
            pair_table[0] = 1.0f; pair_table[1] = 0.0f;
            for (int k = 1; k < lut_size; k++)
                pair_table[k * PAIR_FLOATS + 1] = pair_table[(k + 1) * PAIR_FLOATS] - pair_table[k * PAIR_FLOATS];
            pair_table[lut_size * PAIR_FLOATS] = 0.0f; pair_table[lut_size * PAIR_FLOATS + 1] = 0.0f;
            continue;
        }

        const int degree = command;
        for (int w = 0; w < degree * VEC; w++) chess_loop_range(VEC, MAX_DEGREE * VEC) chess_prepare_for_pipelining
            x_buf[w] = word_float(readincr(in));

        v8float net_max = *(const v8float*)x_buf, net_min = net_max;
        for (int j = 1; j < degree; j++) chess_loop_range(1, MAX_DEGREE) chess_prepare_for_pipelining {
            const v8float x = *(const v8float*)(x_buf + j * VEC);
            net_max = fpmax(net_max, x);
            net_min = fpmin(net_min, x);
        }

        v8float sum_bp = zeros, sum_cp = zeros, sum_bm = zeros, sum_cm = zeros;
        for (int j = 0; j < degree; j++) chess_loop_range(1, MAX_DEGREE) chess_prepare_for_pipelining {
            const v8float x  = *(const v8float*)(x_buf + j * VEC);
            const v8float ap = lut_exp8(fpsub(net_max, x), inv_lut_step, last_index, pair_table, offset_scratch[0], pair_scratch[0]);
            const v8float am = lut_exp8(fpsub(x, net_min), inv_lut_step, last_index, pair_table, offset_scratch[1], pair_scratch[1]);
            *(v8float*)(ap_buf + j * VEC) = ap;
            *(v8float*)(am_buf + j * VEC) = am;
            sum_bp = fpadd(sum_bp, ap);  sum_cp = fpmac(sum_cp, ap, x);
            sum_bm = fpadd(sum_bm, am);  sum_cm = fpmac(sum_cm, am, x);
        }

        const v8float inv_bp2 = reciprocal(fpmul(sum_bp, sum_bp));
        const v8float inv_bm2 = reciprocal(fpmul(sum_bm, sum_bm));
        const v8float neg_cp_over_gamma = fpmsc(zeros, sum_cp, inv_gamma);   // 0 - cp/g: exact negation
        const v8float cm_over_gamma     = fpmul(sum_cm, inv_gamma);

        for (int j = 0; j < degree; j++) chess_loop_range(1, MAX_DEGREE) chess_prepare_for_pipelining {
            const v8float x  = *(const v8float*)(x_buf + j * VEC);
            const v8float ap = *(const v8float*)(ap_buf + j * VEC);
            const v8float am = *(const v8float*)(am_buf + j * VEC);
            const v8float x_over_gamma = fpmul(x, inv_gamma);
            const v8float plus_term = fpmul(fpmac(neg_cp_over_gamma, fpadd(ones, x_over_gamma), sum_bp),
                                            fpmul(ap, inv_bp2));
            const v8float minus_factor = fpmac(cm_over_gamma, fpsub(ones, x_over_gamma), sum_bm);
            *(v8float*)(grad_buf + j * VEC) = fpmsc(plus_term, minus_factor, fpmul(am, inv_bm2));
        }

        writeHeader(out, 0, out_id);
        writeincr(out, degree); writeincr(out, tag); writeincr(out, 0);
        for (int w = 0; w < degree * VEC; w++) chess_loop_range(VEC, MAX_DEGREE * VEC) chess_prepare_for_pipelining
            writeincr(out, grad_buf[w]);
        const v8float hpwl = fpsub(net_max, net_min);
        for (int lane = 0; lane < VEC; lane++) chess_flatten_loop
            writeincr(out, as_int32(ext_elem(hpwl, lane)), lane == VEC - 1);
    }
}
