#ifndef AIE_WA_GROUP_MODEL_HPP
#define AIE_WA_GROUP_MODEL_HPP

// wa_group_model.hpp -- scalar float model of the wa_group tile kernel: what a group of 8 nets (one
// per lane) of degree d comes out as, op for op in the kernel's order. The AIE output is compared
// against this bit for bit; this model is compared against a double reference within a tolerance
// (the sums run in pin order here, not in the PL's Dhar trees, so it is not bit-equal to the PL).
//
// Same math as the PL's wa_sums / wa_gradient (pl/src/modules/hpwl_gradient/), float V5 build:
//   a+ = exp(max - x), a- = exp(x - min), by the LUT with linear interpolation
//   B = sum a, C = sum a*x                       (a*x then +: two roundings, no fma)
//   g = ((1 + x/g)B+ - C+/g) (a+ / B+^2) - ((1 - x/g)B- + C-/g) (a- / B-^2),   g = gamma
// One deliberate difference from the PL: the interpolation is value + f * slope from a packed
// (value, slope) table, not lo (1 - f) + hi f (see lut_exp_index). Every multiply-add here is two
// roundings, as the AIE1 fpmac. Build with -ffp-contract=off so the compiler fuses nothing. Meow.

#include "format/wa_group_format.hpp"

#include <algorithm>
#include <cfloat>
#include <cstdint>
#include <cstring>
#include <vector>

namespace wagroup {

inline unsigned float_bits(float value) { unsigned bits; std::memcpy(&bits, &value, sizeof bits); return bits; }
inline float bits_float(unsigned bits) { float value; std::memcpy(&value, &bits, sizeof value); return value; }

struct Config {
    float inv_gamma    = 0.0f;
    float inv_lut_step = 0.0f;
    int   lut_size     = 0;
    std::vector<float> pairs;   // the tile's table, (lut_size + 1) entries of PAIR_FLOATS

    void set_lut(const std::vector<float>& lut) {
        lut_size = (int)lut.size();
        pairs.assign((size_t)(lut_size + 1) * PAIR_FLOATS, 0.0f);
        pairs[0] = 1.0f;
        for (int k = 1; k < lut_size; k++) {
            pairs[k * PAIR_FLOATS]     = lut[k - 1];
            pairs[k * PAIR_FLOATS + 1] = lut[k] - lut[k - 1];
        }
    }
};

// exp by the table at index_float c = d / (step * gamma) >= 0, in the tile's arithmetic.
// The PL's rule is i = floor(c), 0 when i >= lut_size - 1, else lut[i] + f (lut[i+1] - lut[i]), f = c - i.
// The tile has no float -> int, so it rounds h = c + 0.5 to an integer k by adding 2^23 and takes
// i = k - 1. That is floor(c) except where c is an integer and the tie rounds down, giving i = c - 1
// and f = 1; the value is then lut[c-1] + (lut[c] - lut[c-1]), which is lut[c] exactly because the
// slope is exact (Sterbenz: neighbouring entries are within 2x) -- the same value as the floor rule.
// Clamping c to lut_size - 1 sends every lookup past the table to entry lut_size = {0, 0} (c = 241
// is odd, so its tie rounds up), and c = 0 lands on entry 0 = {1, 0} with f = 1. The harness checks
// all of this against the floor rule. Meow.
inline float lut_exp_index(const Config& config, float index_float) {
    const float c      = std::min(index_float, (float)(config.lut_size - 1));   // distances are >= 0 by construction
    const float t      = (c + 0.5f) + ROUND_MAGIC;
    const float f      = c - (t - (ROUND_MAGIC + 1.0f));
    const unsigned offset_bytes = float_bits(t - OFFSET_SHIFT) - OFFSET_MAGIC_BITS;
    const float* entry = &config.pairs[offset_bytes / sizeof(float)];
    return entry[0] + entry[1] * f;
}

inline float lut_exp(const Config& config, float d) { return lut_exp_index(config, d * config.inv_lut_step); }

inline float reciprocal(float value) {
    float estimate = bits_float(RECIP_MAGIC - float_bits(value));
    for (int step = 0; step < RECIP_STEPS; step++) estimate = estimate * (2.0f - value * estimate);
    return estimate;
}

// x, grad: [degree][VEC], pin j of lane n at [j * VEC + n]. hpwl: [VEC].
inline void wa_group_model(const Config& config, int degree, const float* x, float* grad, float* hpwl) {
    float ap[MAX_DEGREE][VEC], am[MAX_DEGREE][VEC];
    for (int lane = 0; lane < VEC; lane++) {
        float net_max = x[lane], net_min = x[lane];
        for (int j = 1; j < degree; j++) {
            net_max = std::max(net_max, x[j * VEC + lane]);
            net_min = std::min(net_min, x[j * VEC + lane]);
        }
        hpwl[lane] = net_max - net_min;
        float bp = 0.0f, cp = 0.0f, bm = 0.0f, cm = 0.0f;
        for (int j = 0; j < degree; j++) {
            const float pos = x[j * VEC + lane];
            ap[j][lane] = lut_exp(config, net_max - pos);
            am[j][lane] = lut_exp(config, pos - net_min);
            bp += ap[j][lane]; cp += ap[j][lane] * pos;
            bm += am[j][lane]; cm += am[j][lane] * pos;
        }
        const float inv_bp2 = reciprocal(bp * bp), inv_bm2 = reciprocal(bm * bm);
        const float cp_over_gamma = cp * config.inv_gamma, cm_over_gamma = cm * config.inv_gamma;
        for (int j = 0; j < degree; j++) {
            const float pos = x[j * VEC + lane];
            const float x_over_gamma = pos * config.inv_gamma;
            const float plus_term  = ((1.0f + x_over_gamma) * bp - cp_over_gamma) * (ap[j][lane] * inv_bp2);
            const float minus_term = ((1.0f - x_over_gamma) * bm + cm_over_gamma) * (am[j][lane] * inv_bm2);
            grad[j * VEC + lane] = plus_term - minus_term;
        }
    }
}

// The tile's horizontal sum of 8 lanes: three butterfly levels, so every lane ends with the same
// ((l0 + l4) + (l2 + l6)) + ((l1 + l5) + (l3 + l7)) (float add commutes, so the lanes agree). Meow.
inline float lane_sum(const float v[VEC]) {
    return ((v[0] + v[4]) + (v[2] + v[6])) + ((v[1] + v[5]) + (v[3] + v[7]));
}

// One CMD_SMALL packet: `beats` record beats of degree `degree` -> the same beats of gradients
// (record order, lanes with no net 0) and 8 HPWL words per group the beats reach. Meow.
inline void small_block_model(const Config& config, int degree, int beats, const float* words,
                              std::vector<float>& grad_words, std::vector<float>& hpwl_words) {
    const int groups = (beats * nets_per_beat(degree) + VEC - 1) / VEC;
    const int dump   = MAX_BLOCK_WORDS;   // the tile's DUMP slot
    std::vector<float> x((size_t)dump + 1, 0.0f), grad(x.size(), 0.0f);
    for (int w = 0; w < beats * LANES; w++) x[small_word_index(degree, w, dump)] = words[w];
    x[dump] = 0.0f;
    hpwl_words.assign((size_t)groups * VEC, 0.0f);
    for (int g = 0; g < groups; g++)
        wa_group_model(config, degree, &x[(size_t)g * VEC * degree], &grad[(size_t)g * VEC * degree], &hpwl_words[(size_t)g * VEC]);
    grad[dump] = 0.0f;
    grad_words.resize((size_t)beats * LANES);
    for (int w = 0; w < beats * LANES; w++) grad_words[w] = grad[small_word_index(degree, w, dump)];
}

// One CMD_LARGE packet: one net over `span` record beats, pin per lane (vector v = beat v / 2, lanes
// (v % 2) * 8 ..), lanes at or past the beat's count masked: they are left out of max / min (as
// -/+FLT_MAX), take the net's max as position (so every lookup distance stays >= 0) and 0 as exp
// term. Per-lane partial sums over the vectors, then lane_sum. Answer: span beats of gradients, HPWL. Meow.
inline void large_net_model(const Config& config, int span, const int* counts, const float* words,
                            std::vector<float>& grad_words, float& hpwl) {
    const int vectors = 2 * span;
    auto valid = [&](int v, int lane) { return (v % 2) * VEC + lane < counts[v / 2]; };
    float lane_max[VEC], lane_min[VEC];
    for (int lane = 0; lane < VEC; lane++) { lane_max[lane] = -FLT_MAX; lane_min[lane] = FLT_MAX; }
    for (int v = 0; v < vectors; v++)
        for (int lane = 0; lane < VEC; lane++) {
            const float pos = words[v * VEC + lane];
            lane_max[lane] = std::max(lane_max[lane], valid(v, lane) ? pos : -FLT_MAX);
            lane_min[lane] = std::min(lane_min[lane], valid(v, lane) ? pos : FLT_MAX);
        }
    const float net_max = *std::max_element(lane_max, lane_max + VEC), net_min = *std::min_element(lane_min, lane_min + VEC);
    hpwl = net_max - net_min;

    std::vector<float> x((size_t)vectors * VEC), ap(x.size()), am(x.size());
    float bp[VEC] = {}, cp[VEC] = {}, bm[VEC] = {}, cm[VEC] = {};
    for (int v = 0; v < vectors; v++)
        for (int lane = 0; lane < VEC; lane++) {
            const size_t i = (size_t)v * VEC + lane;
            const bool live = valid(v, lane);
            x[i]  = live ? words[i] : net_max;
            ap[i] = live ? lut_exp(config, net_max - x[i]) : 0.0f;
            am[i] = live ? lut_exp(config, x[i] - net_min) : 0.0f;
            bp[lane] += ap[i]; cp[lane] += ap[i] * x[i];
            bm[lane] += am[i]; cm[lane] += am[i] * x[i];
        }
    const float sum_bp = lane_sum(bp), sum_cp = lane_sum(cp), sum_bm = lane_sum(bm), sum_cm = lane_sum(cm);
    const float inv_bp2 = reciprocal(sum_bp * sum_bp), inv_bm2 = reciprocal(sum_bm * sum_bm);
    const float cp_over_gamma = sum_cp * config.inv_gamma, cm_over_gamma = sum_cm * config.inv_gamma;
    grad_words.resize(x.size());
    for (size_t i = 0; i < x.size(); i++) {
        const float x_over_gamma = x[i] * config.inv_gamma;
        const float plus_term  = ((1.0f + x_over_gamma) * sum_bp - cp_over_gamma) * (ap[i] * inv_bp2);
        const float minus_term = ((1.0f - x_over_gamma) * sum_bm + cm_over_gamma) * (am[i] * inv_bm2);
        grad_words[i] = plus_term - minus_term;
    }
}

} // namespace wagroup

#endif // AIE_WA_GROUP_MODEL_HPP
