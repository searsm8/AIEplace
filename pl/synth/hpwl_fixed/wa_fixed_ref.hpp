#ifndef PL_SYNTH_HPWL_FIXED_WA_FIXED_REF_HPP
#define PL_SYNTH_HPWL_FIXED_WA_FIXED_REF_HPP

// wa_fixed_ref -- host/sw_flat/placer/wa_fixed.cpp's compute_fixed_gradient, line for line, with the
// value width V and the a*x truncation as parameters, in __int128 so no width can wrap. At V = 24 with
// no truncation it must equal the model bit for bit (wa_fixed_check asserts it), which is what makes
// it the golden for the other widths. It also counts every value that would not fit the device's
// ap_int widths (wa_fixed_hw.hpp): the device wraps where this does not, so a nonzero count is a
// width bug even if the bits happened to agree. Meow.

#include "placer/placer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace hpwlfx_ref {

using i128 = __int128;
constexpr int POS_BITS = 27, IDX_FRAC = 16;

inline int pos_frac_bits(int die_w, int die_h, int value_frac)   // the model's, VAL_FRAC = value_frac
{
    int integer_bits = 0;
    while ((int64_t(1) << integer_bits) < 2 * (int64_t)std::max(die_w, die_h)) integer_bits++;
    return std::min(POS_BITS - 1 - integer_bits, value_frac);
}
inline int64_t to_fixed(float value, int frac) { return (int64_t)std::floor(std::ldexp((double)value, frac)); }

struct Scaled { int64_t mult; int shift; };
inline Scaled scaled(double value)   // the model's
{
    int exponent;
    const double fraction = std::frexp(value, &exponent);
    int64_t mult = std::llround(std::ldexp(fraction, 24));
    if (mult == (int64_t(1) << 24)) { mult >>= 1; exponent++; }
    return {mult, 24 - exponent};
}
inline i128 apply(i128 value, Scaled s) { return s.shift >= 0 ? (value * s.mult) >> s.shift : (value * s.mult) << -s.shift; }

inline bool fits_signed(i128 v, int bits) { return v >= -(i128(1) << (bits - 1)) && v < (i128(1) << (bits - 1)); }
inline bool fits_unsigned(i128 v, int bits) { return v >= 0 && v < (i128(1) << bits); }

struct WidthViolations {
    long x = 0, d = 0, t_shift = 0, B = 0, C = 0, wa = 0, diff = 0, u = 0, g = 0, lane = 0, grad = 0;
    long total() const { return x + d + t_shift + B + C + wa + diff + u + g + lane + grad; }
};

// The device's scalars and tables, built as the model builds them. Meow.
struct HostScalars {
    int pos_frac;
    Scaled lut_scale, gamma_scale;
    std::vector<int64_t> lut_lo, lut_delta;
};
inline HostScalars host_scalars(const sw_flat::Placer& p, int V)
{
    HostScalars h;
    h.pos_frac = pos_frac_bits(p.die_w, p.die_h, 24);   // the model caps P at its VAL_FRAC (24) for every V
    const float inv_lut_step = 1.0f / (sw_flat::PL_LUT_STEP_NORM * p.gamma);
    h.lut_scale = scaled((double)inv_lut_step * std::ldexp(1.0, IDX_FRAC - h.pos_frac));
    h.gamma_scale = scaled((double)p.inv_gamma);
    h.lut_lo.resize(p.exp_lut.size());
    for (size_t i = 0; i < p.exp_lut.size(); i++) h.lut_lo[i] = std::llround(std::ldexp(std::exp(-(double)i * sw_flat::PL_LUT_STEP_NORM), V));
    h.lut_delta.assign(p.exp_lut.size(), 0);
    for (size_t i = 0; i + 1 < p.exp_lut.size(); i++) h.lut_delta[i] = h.lut_lo[i] - h.lut_lo[i + 1];
    return h;
}

template <class NetFn>
void for_each_net(const sw_flat::RecordStream& rs, NetFn net_fn)   // the model's, serial
{
    for (size_t b = 0; b < rs.small_positions.size(); b++) {
        const long position = rs.small_positions[b];
        const int degree = rs.degree[position], nets_per_beat = pinrec::LANES / degree;
        const long lane0 = position * pinrec::LANES;
        for (int n = 0; n < nets_per_beat; n++) {
            long lanes[pinrec::LANES];
            int count = 0;
            for (int i = n * degree; i < (n + 1) * degree; i++)
                if (rs.lane_pin[lane0 + i] >= 0) lanes[count++] = lane0 + i;
            if (count) net_fn(lanes, count);
        }
    }
    const long num_large = (long)rs.large_first.size() - 1;
    for (long net = 0; net < num_large; net++) {
        long lanes[pinrec::MAX_LARGE_NET_DEGREE];
        int count = 0;
        for (long s = rs.large_first[net]; s < rs.large_first[net + 1]; s++)
            for (int i = 0; i < pinrec::LANES; i++) {
                const long lane = rs.large_positions[s] * pinrec::LANES + i;
                if (rs.lane_pin[lane] >= 0) lanes[count++] = lane;
            }
        if (count) net_fn(lanes, count);
    }
}

inline std::pair<float, float> lane_parts(const sw_flat::Placer& p, long lane, int axis)   // the model's
{
    const int pin = p.stream.lane_pin[lane];
    const long slot = p.stream.lane_node_slot[lane];
    const int node = p.design.pin_node[pin];
    const float node_pos = slot >= 0 ? (axis ? p.next.probe_pos[slot].y : p.next.probe_pos[slot].x)
                                     : (axis ? p.design.node_y[node] : p.design.node_x[node]);
    return {node_pos, axis ? p.design.pin_offset_y[pin] : p.design.pin_offset_x[pin]};
}

// Per global slot, one axis: the model's gradient image (chunk slots, after the macro fold), in Q.V.
// A_MUL < V truncates a at the a*x multiply exactly as wa_fixed_hw.hpp's ax_term does. Meow.
template <int V, int A_MUL>
std::vector<int64_t> reference_gradient(const sw_flat::Placer& p, int axis, WidthViolations& bad)
{
    const HostScalars h = host_scalars(p, V);
    const int P = h.pos_frac;
    const int64_t lut_last = (int64_t)h.lut_lo.size() - 1;
    auto exp_q = [&](i128 d) -> i128 {
        const i128 t = apply(d, h.lut_scale), idx = t >> IDX_FRAC, frac = t & ((1 << IDX_FRAC) - 1);
        if (idx >= lut_last) return 0;
        return h.lut_lo[(size_t)idx] - ((h.lut_delta[(size_t)idx] * frac) >> IDX_FRAC);
    };
    auto ax = [&](i128 a, i128 x) -> i128 {
        if (A_MUL < V) {
            i128 a_m = a >> (V - A_MUL);
            if (a_m >= (i128(1) << A_MUL)) a_m = (i128(1) << A_MUL) - 1;
            return ((a_m * x) << (V - A_MUL)) >> P;
        }
        return (a * x) >> P;
    };
    const sw_flat::RecordStream& rs = p.stream;
    std::vector<i128> lane_g(rs.lane_pin.size(), 0);
    for_each_net(rs, [&](const long* lanes, int count) {
        i128 x[pinrec::MAX_LARGE_NET_DEGREE], a_plus[pinrec::MAX_LARGE_NET_DEGREE], a_minus[pinrec::MAX_LARGE_NET_DEGREE];
        i128 hi = -(i128(1) << 100), lo = i128(1) << 100;
        for (int i = 0; i < count; i++) {
            const auto [node_pos, offset] = lane_parts(p, lanes[i], axis);
            x[i] = to_fixed(node_pos, P) + to_fixed(offset, P);
            bad.x += !fits_signed(x[i], POS_BITS);
            hi = std::max(hi, x[i]);
            lo = std::min(lo, x[i]);
        }
        i128 Bp = 0, Cp = 0, Bm = 0, Cm = 0;
        for (int i = 0; i < count; i++) {
            bad.d += !fits_unsigned(hi - x[i], POS_BITS) + !fits_unsigned(x[i] - lo, POS_BITS);
            a_plus[i] = exp_q(hi - x[i]);
            a_minus[i] = exp_q(x[i] - lo);
            Bp += a_plus[i];  Cp += ax(a_plus[i], x[i]);
            Bm += a_minus[i]; Cm += ax(a_minus[i], x[i]);
        }
        bad.B += !fits_unsigned(Bp, V + 8) + !fits_unsigned(Bm, V + 8);
        bad.C += !fits_signed(Cp, V + 34) + !fits_signed(Cm, V + 34);
        const i128 one2 = i128(1) << (2 * V);
        const i128 r_plus = one2 / Bp, r_minus = one2 / Bm;
        const i128 wa_plus = (Cp * r_plus) >> V, wa_minus = (Cm * r_minus) >> V;
        bad.wa += !fits_signed(wa_plus, V + 28) + !fits_signed(wa_minus, V + 28);
        for (int i = 0; i < count; i++) {
            const i128 x_v = x[i] << (V - P);
            bad.diff += !fits_signed(x_v - wa_plus, V + 28) + !fits_signed(wa_minus - x_v, V + 28);
            const i128 u_plus = apply(x_v - wa_plus, h.gamma_scale), u_minus = apply(wa_minus - x_v, h.gamma_scale);
            const i128 w_plus = (a_plus[i] * r_plus) >> V, w_minus = (a_minus[i] * r_minus) >> V;
            // u is only needed (and the device's V+8 bits only exact) where w != 0. Meow.
            bad.u += (w_plus != 0 && !fits_signed(u_plus, V + 8)) + (w_minus != 0 && !fits_signed(u_minus, V + 8));
            const i128 g_plus = w_plus + ((w_plus * u_plus) >> V), g_minus = w_minus + ((w_minus * u_minus) >> V);
            bad.g += !fits_signed(g_plus, V + 10) + !fits_signed(g_minus, V + 10);
            lane_g[lanes[i]] = g_plus - g_minus;
            bad.lane += !fits_signed(lane_g[lanes[i]], V + 11);
        }
    });
    // scatter_fold, one axis, in exact integers. Meow.
    std::vector<i128> grad(p.layout.role.size(), 0);
    std::vector<int64_t> out(p.layout.role.size(), 0);
    for (int k = 0; k < p.chunked.num_chunks; k++) {
        for (long position = rs.chunk_first_position[k]; position < rs.chunk_first_position[k + 1]; position++) {
            if (rs.degree[position] == 0) continue;
            for (long lane = position * pinrec::LANES; lane < (position + 1) * pinrec::LANES; lane++)
                if (rs.lane_pin[lane] >= 0 && rs.lane_movable[lane]) grad[rs.lane_slot[lane]] += lane_g[lane];
        }
        std::unordered_map<long, i128> running;
        for (long f = rs.chunk_first_fold[k]; f < rs.chunk_first_fold[k + 1]; f++) {
            const sw_flat::RecordStream::MacroFold& fold = rs.folds[f];
            i128& sum = running[fold.macro_slot];
            if (fold.first) sum = 0;
            for (int lane = 0; lane < pinrec::LANES; lane++)
                if (fold.pin_slot[lane] >= 0) sum += grad[fold.pin_slot[lane]];
            if (fold.last) grad[fold.macro_slot] = sum;
        }
        for (long slot = p.layout.chunk_first_slot[k]; slot < rs.chunk_movable_end[k]; slot++) {
            bad.grad += !fits_signed(grad[slot], V + 24);
            out[slot] = (int64_t)grad[slot];
        }
    }
    return out;
}

} // namespace hpwlfx_ref

#endif // PL_SYNTH_HPWL_FIXED_WA_FIXED_REF_HPP
