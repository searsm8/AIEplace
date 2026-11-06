// wa_fixed.cpp -- [sw_flat] wa_arith = "fixed": a fixed-point model of hpwl_gradient_CU's WA gradient
// and HPWL (REPORT_45_hpwl_fixed_point_20261106.md), proposed to free the CU's float DSPs. NOT what the
// CU computes today; a candidate golden, measured against the float path first (Mark, 2026-11-06).
//
// Every value is an integer count of 2^-F units, every shift floors (ap_fixed's AP_TRN), so the model
// is exact and its sums are order-free. P = pos_frac_bits(die): the most fraction bits that keep a
// position in 27 signed bits (one DSP58 input) for up to twice the die, as #48 sizes per design. Meow.
//   pin position x     Q.P    node position and pin offset each floored, then added
//   d = hi - x, x - lo  Q.P    >= 0
//   LUT index t        Q.16   (d * lut_mult) >> lut_shift: 1/(0.05 gamma) as a 24-bit mantissa + shift
//   a = exp(-d/gamma)   Q.24   lo[i] - ((lo[i] - lo[i+1]) * frac) >> 16, lo[i] = round(exp(-0.05 i) 2^24)
//   B = sum a           Q.24   exact (>= 1: the extreme pin has a = 1)
//   C = sum (a x) >> P   Q.24
//   r = 2^48 / B        Q.24   one reciprocal per net and sign
//   wa = C r >> 24      Q.24   the net's a-weighted average position
//   g = w + (w u >> 24), w = a r >> 24, u = (x - wa) / gamma   Q.24 (minus side: u = (wa - x) / gamma)
//   node gradient      Q.24   exact sum over its lanes, then the macro fold, then one conversion to float
// g is eq. 4 rearranged: ((1 + x/g)B - C/g) a/B^2 = (a/B)(1 + (x - C/B)/g). The rearrangement removes
// the cancellation of two ~x/gamma*B terms the float form has. Meow.
//
// wa_arith = "compare" runs the float path as usual, then this model and a double-precision
// reference (the same table exp, every other step in double) on the same positions, and writes
// both errors per iteration to <output_dir>/wa_fixed_compare.csv. Meow.

#include "placer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <unordered_map>
#include <vector>

namespace sw_flat {

namespace {

constexpr int POS_BITS = 27, IDX_FRAC = 16, VAL_FRAC = 24;
using wide = __int128;

int pos_frac_bits(int die_w, int die_h)
{
    int integer_bits = 0;
    while ((int64_t(1) << integer_bits) < 2 * (int64_t)std::max(die_w, die_h)) integer_bits++;
    return std::min(POS_BITS - 1 - integer_bits, VAL_FRAC);
}

int64_t to_fixed(float value, int frac) { return (int64_t)std::floor(std::ldexp((double)value, frac)); }

// value as mantissa * 2^-shift, mantissa in [2^23, 2^24): a host scalar the device multiplies by. Meow.
struct Scaled { int64_t mult; int shift; };
Scaled scaled(double value)
{
    int exponent;
    const double fraction = std::frexp(value, &exponent);   // value = fraction * 2^exponent, fraction in [0.5, 1)
    int64_t mult = std::llround(std::ldexp(fraction, 24));
    if (mult == (int64_t(1) << 24)) { mult >>= 1; exponent++; }
    return {mult, 24 - exponent};
}

int64_t apply(wide value, Scaled s) { return (int64_t)(s.shift >= 0 ? (value * s.mult) >> s.shift : (value * s.mult) << -s.shift); }

// Every net of the stream as its non-EMPTY lanes, small nets per beat, large nets over their beats. Meow.
template <class NetFn>
void for_each_net(const RecordStream& rs, NetFn net_fn)
{
    #pragma omp parallel for schedule(dynamic, 256)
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
    #pragma omp parallel for schedule(dynamic, 16)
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

// Scatter, fold, drain, per chunk: every movable lane into its slot (the merge scan's result when
// the sums are exact), each macro the sum of its pins, then one float per slot. Meow.
template <class T, class ToFloat>
void scatter_fold(const Placer& p, const std::vector<T> lane_g[2], std::vector<Gradient>& out, ToFloat to_float)
{
    const RecordStream& rs = p.stream;
    std::vector<T> grad[2];
    grad[0].assign(out.size(), T(0));
    grad[1].assign(out.size(), T(0));
    #pragma omp parallel for schedule(dynamic, 1)
    for (int k = 0; k < p.chunked.num_chunks; k++) {
        for (long position = rs.chunk_first_position[k]; position < rs.chunk_first_position[k + 1]; position++) {
            if (rs.degree[position] == 0) continue;
            for (long lane = position * pinrec::LANES; lane < (position + 1) * pinrec::LANES; lane++)
                if (rs.lane_pin[lane] >= 0 && rs.lane_movable[lane])
                    for (int axis = 0; axis < 2; axis++) grad[axis][rs.lane_slot[lane]] += lane_g[axis][lane];
        }
        std::unordered_map<long, std::array<T, 2>> running;
        for (long f = rs.chunk_first_fold[k]; f < rs.chunk_first_fold[k + 1]; f++) {
            const RecordStream::MacroFold& fold = rs.folds[f];
            std::array<T, 2>& sum = running[fold.macro_slot];
            if (fold.first) sum = {T(0), T(0)};
            for (int lane = 0; lane < pinrec::LANES; lane++)
                if (fold.pin_slot[lane] >= 0)
                    for (int axis = 0; axis < 2; axis++) sum[axis] += grad[axis][fold.pin_slot[lane]];
            if (fold.last) { grad[0][fold.macro_slot] = sum[0]; grad[1][fold.macro_slot] = sum[1]; }
        }
        for (long slot = p.layout.chunk_first_slot[k]; slot < rs.chunk_movable_end[k]; slot++)
            out[slot] = Gradient(to_float(grad[0][slot]), to_float(grad[1][slot]));
    }
}

// A lane's node position and pin offset, the two values the device adds. Meow.
std::pair<float, float> lane_parts(const Placer& p, long lane, int axis)
{
    const int pin = p.stream.lane_pin[lane];
    const long slot = p.stream.lane_node_slot[lane];
    const int node = p.design.pin_node[pin];
    const float node_pos = slot >= 0 ? (axis ? p.next.probe_pos[slot].y : p.next.probe_pos[slot].x)
                                     : (axis ? p.design.node_y[node] : p.design.node_x[node]);
    return {node_pos, axis ? p.design.pin_offset_y[pin] : p.design.pin_offset_x[pin]};
}

}   // namespace

void Placer::compute_fixed_gradient(std::vector<Gradient>& out)
{
    static std::vector<int64_t> lut_lo, lut_delta;   // the exp table, fixed: host data, built once. Meow.
    if (lut_lo.size() != exp_lut.size()) {
        lut_lo.resize(exp_lut.size());
        for (size_t i = 0; i < exp_lut.size(); i++) lut_lo[i] = std::llround(std::ldexp(std::exp(-(double)i * PL_LUT_STEP_NORM), VAL_FRAC));
        lut_delta.assign(exp_lut.size(), 0);
        for (size_t i = 0; i + 1 < exp_lut.size(); i++) lut_delta[i] = lut_lo[i] - lut_lo[i + 1];
    }
    const int pos_frac = pos_frac_bits(die_w, die_h);
    const float inv_lut_step = 1.0f / (PL_LUT_STEP_NORM * gamma);   // the float path's, so both see the same gamma
    const Scaled lut_scale = scaled((double)inv_lut_step * std::ldexp(1.0, IDX_FRAC - pos_frac));
    const Scaled gamma_scale = scaled((double)inv_gamma);
    const int64_t lut_last = (int64_t)lut_lo.size() - 1;
    auto exp_q = [&](int64_t d) -> int64_t {
        const int64_t t = apply(d, lut_scale), idx = t >> IDX_FRAC, frac = t & ((1 << IDX_FRAC) - 1);
        if (idx >= lut_last) return 0;
        return lut_lo[idx] - ((lut_delta[idx] * frac) >> IDX_FRAC);
    };

    std::vector<int64_t> lane_g[2];
    lane_g[0].assign(stream.lane_pin.size(), 0);
    lane_g[1].assign(stream.lane_pin.size(), 0);
    for_each_net(stream, [&](const long* lanes, int count) {
        for (int axis = 0; axis < 2; axis++) {
            int64_t x[pinrec::MAX_LARGE_NET_DEGREE], a_plus[pinrec::MAX_LARGE_NET_DEGREE], a_minus[pinrec::MAX_LARGE_NET_DEGREE];
            int64_t hi = INT64_MIN, lo = INT64_MAX;
            for (int i = 0; i < count; i++) {
                const auto [node_pos, offset] = lane_parts(*this, lanes[i], axis);
                x[i] = to_fixed(node_pos, pos_frac) + to_fixed(offset, pos_frac);
                hi = std::max(hi, x[i]);
                lo = std::min(lo, x[i]);
            }
            int64_t Bp = 0, Cp = 0, Bm = 0, Cm = 0;
            for (int i = 0; i < count; i++) {
                a_plus[i] = exp_q(hi - x[i]);
                a_minus[i] = exp_q(x[i] - lo);
                Bp += a_plus[i];  Cp += (a_plus[i] * x[i]) >> pos_frac;
                Bm += a_minus[i]; Cm += (a_minus[i] * x[i]) >> pos_frac;
            }
            const int64_t one2 = int64_t(1) << (2 * VAL_FRAC);
            const int64_t r_plus = one2 / Bp, r_minus = one2 / Bm;
            const int64_t wa_plus = (int64_t)(((wide)Cp * r_plus) >> VAL_FRAC), wa_minus = (int64_t)(((wide)Cm * r_minus) >> VAL_FRAC);
            for (int i = 0; i < count; i++) {
                const int64_t x24 = x[i] << (VAL_FRAC - pos_frac);
                const int64_t u_plus = apply(x24 - wa_plus, gamma_scale), u_minus = apply(wa_minus - x24, gamma_scale);
                const int64_t w_plus = (a_plus[i] * r_plus) >> VAL_FRAC, w_minus = (a_minus[i] * r_minus) >> VAL_FRAC;
                const int64_t g_plus  = w_plus  + (int64_t)(((wide)w_plus  * u_plus)  >> VAL_FRAC);
                const int64_t g_minus = w_minus + (int64_t)(((wide)w_minus * u_minus) >> VAL_FRAC);
                lane_g[axis][lanes[i]] = g_plus - g_minus;
            }
        }
    });
    scatter_fold(*this, lane_g, out, [](int64_t q) { return (float)std::ldexp((double)q, -VAL_FRAC); });
}

void Placer::stream_hpwl_fixed_point(bool at_probe, int64_t totals[2]) const
{
    const int pos_frac = pos_frac_bits(die_w, die_h);
    auto pin_q = [&](int pin, int axis) {
        const long slot = pin_slot[pin];
        const int node = design.pin_node[pin];
        const float node_pos = slot < 0 ? (axis ? design.node_y[node] : design.node_x[node])
                             : at_probe ? (axis ? next.probe_pos[slot].y : next.probe_pos[slot].x)
                                        : (axis ? next.node_pos[slot].y : next.node_pos[slot].x);
        return to_fixed(node_pos, pos_frac) + to_fixed(axis ? design.pin_offset_y[pin] : design.pin_offset_x[pin], pos_frac);
    };
    int64_t total_x = 0, total_y = 0;
    #pragma omp parallel for schedule(static) reduction(+ : total_x, total_y)
    for (size_t n = 0; n < stream.nets.size(); n++) {
        const int net = stream.nets[n], first = design.net_first_pin[net];
        int64_t lo[2] = {INT64_MAX, INT64_MAX}, hi[2] = {INT64_MIN, INT64_MIN};
        for (int i = 0; i < design.net_degree(net); i++)
            for (int axis = 0; axis < 2; axis++) {
                const int64_t v = pin_q(first + i, axis);
                lo[axis] = std::min(lo[axis], v);
                hi[axis] = std::max(hi[axis], v);
            }
        total_x += (hi[0] - lo[0]) << (pinrec::HPWL_FRAC_BITS - pos_frac);
        total_y += (hi[1] - lo[1]) << (pinrec::HPWL_FRAC_BITS - pos_frac);
    }
    totals[0] = total_x;
    totals[1] = total_y;
}

// compare: the float path's gradient (already in probe_grad), the fixed model's and a double reference,
// at the same positions; per axis, rel_rms of each against the double. Meow.
void Placer::compare_fixed_gradient()
{
    std::vector<Gradient> fixed = next.probe_grad;
    compute_fixed_gradient(fixed);

    const double inv_lut_step = 1.0 / ((double)PL_LUT_STEP_NORM * gamma), gamma_d = 1.0 / (double)inv_gamma;
    std::vector<double> lane_g[2];
    lane_g[0].assign(stream.lane_pin.size(), 0.0);
    lane_g[1].assign(stream.lane_pin.size(), 0.0);
    for_each_net(stream, [&](const long* lanes, int count) {
        for (int axis = 0; axis < 2; axis++) {
            double x[pinrec::MAX_LARGE_NET_DEGREE], a_plus[pinrec::MAX_LARGE_NET_DEGREE], a_minus[pinrec::MAX_LARGE_NET_DEGREE];
            double hi = -INFINITY, lo = INFINITY;
            for (int i = 0; i < count; i++) {
                const auto [node_pos, offset] = lane_parts(*this, lanes[i], axis);
                x[i] = (double)node_pos + (double)offset;
                hi = std::max(hi, x[i]);
                lo = std::min(lo, x[i]);
            }
            auto exp_d = [&](double d) {
                const double t = d * inv_lut_step;
                const long idx = (long)t;
                if (idx >= (long)exp_lut.size() - 1) return 0.0;
                const double frac = t - idx;
                return exp_lut[idx] * (1.0 - frac) + exp_lut[idx + 1] * frac;
            };
            double Bp = 0, Cp = 0, Bm = 0, Cm = 0;
            for (int i = 0; i < count; i++) {
                a_plus[i] = exp_d(hi - x[i]);  Bp += a_plus[i];  Cp += a_plus[i] * x[i];
                a_minus[i] = exp_d(x[i] - lo); Bm += a_minus[i]; Cm += a_minus[i] * x[i];
            }
            for (int i = 0; i < count; i++)
                lane_g[axis][lanes[i]] = a_plus[i] / Bp * (1.0 + (x[i] - Cp / Bp) / gamma_d)
                                       - a_minus[i] / Bm * (1.0 + (Cm / Bm - x[i]) / gamma_d);
        }
    });
    // scatter_fold's sums, kept in double (scatter_fold ends in float). Meow.
    std::vector<std::array<double, 2>> exact_d(fixed.size(), {0.0, 0.0});
    {
        const RecordStream& rs = stream;
        for (int k = 0; k < chunked.num_chunks; k++) {
            for (long position = rs.chunk_first_position[k]; position < rs.chunk_first_position[k + 1]; position++) {
                if (rs.degree[position] == 0) continue;
                for (long lane = position * pinrec::LANES; lane < (position + 1) * pinrec::LANES; lane++)
                    if (rs.lane_pin[lane] >= 0 && rs.lane_movable[lane])
                        for (int axis = 0; axis < 2; axis++) exact_d[rs.lane_slot[lane]][axis] += lane_g[axis][lane];
            }
            std::unordered_map<long, std::array<double, 2>> running;
            for (long f = rs.chunk_first_fold[k]; f < rs.chunk_first_fold[k + 1]; f++) {
                const RecordStream::MacroFold& fold = rs.folds[f];
                std::array<double, 2>& sum = running[fold.macro_slot];
                if (fold.first) sum = {0.0, 0.0};
                for (int lane = 0; lane < pinrec::LANES; lane++)
                    if (fold.pin_slot[lane] >= 0)
                        for (int axis = 0; axis < 2; axis++) sum[axis] += exact_d[fold.pin_slot[lane]][axis];
                if (fold.last) exact_d[fold.macro_slot] = sum;
            }
        }
    }

    double ref2[2] = {0, 0}, float_err2[2] = {0, 0}, fixed_err2[2] = {0, 0};
    for (long slot : movable_slots)
        for (int axis = 0; axis < 2; axis++) {
            const double ref = exact_d[slot][axis];
            const double f = axis ? next.probe_grad[slot].y : next.probe_grad[slot].x;
            const double q = axis ? fixed[slot].y : fixed[slot].x;
            ref2[axis] += ref * ref;
            float_err2[axis] += (f - ref) * (f - ref);
            fixed_err2[axis] += (q - ref) * (q - ref);
        }
    static FILE* csv = nullptr;
    if (!csv) {
        csv = std::fopen((cfg.output_dir + "/wa_fixed_compare.csv").c_str(), "w");
        std::fprintf(csv, "iteration,gamma,pos_frac,float_rel_rms_x,float_rel_rms_y,fixed_rel_rms_x,fixed_rel_rms_y\n");
    }
    std::fprintf(csv, "%d,%.6g,%d,%.4e,%.4e,%.4e,%.4e\n", iteration, gamma, pos_frac_bits(die_w, die_h),
                 std::sqrt(float_err2[0] / ref2[0]), std::sqrt(float_err2[1] / ref2[1]),
                 std::sqrt(fixed_err2[0] / ref2[0]), std::sqrt(fixed_err2[1] / ref2[1]));
    std::fflush(csv);
}

}   // namespace sw_flat
