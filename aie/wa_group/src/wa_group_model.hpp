#ifndef AIE_WA_GROUP_MODEL_HPP
#define AIE_WA_GROUP_MODEL_HPP

// wa_group_model.hpp -- scalar float model of the wa_group tile kernel: what a group of 8 nets (one
// per lane) of degree d comes out as, op for op in the kernel's order. The AIE output is compared
// against this bit for bit; this model is compared against a double reference within a tolerance
// (the sums run in pin order here, not in the PL's Dhar trees, so it is not bit-equal to the PL).
//
// Same math as the PL's wa_sums / wa_gradient (pl/src/modules/hpwl_gradient/), float V5 build:
//   a+ = exp(max - x), a- = exp(x - min), by the LUT with linear interpolation (lut_exp_pair)
//   B = sum a, C = sum a*x                       (a*x then +: two roundings, no fma)
//   g = ((1 + x/g)B+ - C+/g) (a+ / B+^2) - ((1 - x/g)B- + C-/g) (a- / B-^2),   g = gamma
// Build with -ffp-contract=off so the compiler does not fuse what the kernel does in two steps. Meow.

#include "wa_group_format.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

namespace wagroup {

struct Config {
    float inv_gamma    = 0.0f;
    float inv_lut_step = 0.0f;
    int   lut_size     = 0;
    std::vector<float> lut;   // lut_size entries
};

// pl_algo's lut_exp_pair arithmetic, one lane. d >= 0. Meow.
inline float lut_exp(const Config& config, float d) {
    const float index_float = d * config.inv_lut_step;
    const int   index       = (int)index_float;
    if (index >= config.lut_size - 1) return 0.0f;
    const float fraction = index_float - (float)index;
    return config.lut[index] * (1.0f - fraction) + config.lut[index + 1] * fraction;
}

inline float reciprocal(float value) {
    unsigned bits;
    std::memcpy(&bits, &value, sizeof bits);
    bits = RECIP_MAGIC - bits;
    float estimate;
    std::memcpy(&estimate, &bits, sizeof estimate);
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
        for (int j = 0; j < degree; j++) {
            const float pos = x[j * VEC + lane];
            const float x_over_gamma = pos * config.inv_gamma;
            const float plus_term  = ((1.0f + x_over_gamma) * bp - cp * config.inv_gamma) * (ap[j][lane] * inv_bp2);
            const float minus_term = ((1.0f - x_over_gamma) * bm + cm * config.inv_gamma) * (am[j][lane] * inv_bm2);
            grad[j * VEC + lane] = plus_term - minus_term;
        }
    }
}

} // namespace wagroup

#endif // AIE_WA_GROUP_MODEL_HPP
