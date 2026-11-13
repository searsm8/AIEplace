// wa_fixed.cpp -- [sw_flat] wa_arith = "fixed": a fixed-point model of hpwl_gradient_CU's WA gradient
// and HPWL (REPORT_45_hpwl_fixed_point_20261106.md, REPORT_45_wa_fixed_quality_20261110.md), proposed to
// free the CU's float DSPs. NOT what the CU computes today; a candidate golden, measured against the
// float path first (Mark, 2026-11-06).
//
// Every value is an integer count of 2^-F units and every shift floors (ap_fixed's AP_TRN), so the
// model is exact and its sums are order-free. The widths are WaWidths (below), set by
// [sw_flat] wa_widths = "key=value,..."; the order of operations, per net and axis:
//   x      = floor(node 2^P) + floor(offset 2^O) 2^(P-O)       Q.P, P from pos_bits and the die (pos_frac_bits)
//   d      = hi - x  or  x - lo                               Q.P, >= 0
//   t      = (d * lut_mult) >> lut_shift                      Q.idx_frac; lut_mult: 1/(0.05 gamma), gamma_bits mantissa
//   a      = lo[i] - ((lo[i] - lo[i+1]) * frac) >> idx_frac   Q.exp_frac, lo[i] = round(exp(-0.05 i) 2^exp_frac); 0 past the table
//   B      = sum a                                            Q.exp_frac, exact (>= 1: the extreme pin has a = 1)
//   C      = sum (a' * x') >> (to sum_frac)                   a', x': a and x cut to the a*x multiplier's ports (ax_a_bits, ax_x_bits)
//   r      = 1/B as a normalized mantissa: rm in (2^(recip_bits-1), 2^recip_bits], r = rm 2^-(recip_bits + k), k = floor(log2 B)
//            recip = divide (exact floor), newton (recip_table_bits seed + one Newton step), float (IEEE fdiv, then floor)
//   wa     = (C rm) >> (sum_frac + recip_bits + k - mul_frac)  Q.mul_frac: the net's a-weighted mean position
//   w      = (a rm) >> (exp_frac + recip_bits + k - mul_frac)  Q.mul_frac
//   u      = (x 2^(mul_frac-P) - wa) * (1/gamma)               Q.mul_frac; minus side (wa - x)/gamma
//   g      = w + (w u) >> mul_frac                            Q.mul_frac; lane gradient g+ - g-
//   node   = exact sum of its lanes, the macro fold, then one conversion to float
// d_bits (either frame) saturates d at the table's end before t = d * lut_mult and shifts it into the
// multiplier's port, so x and d can be wider than the DSP's 27 bits (fabric adds and compares only). Meow.
// frame=gamma changes C, wa and u (the operation order C1 must follow; the default is the die frame):
//   t      = the LUT index of d, clamped at the table's end   Q.idx_frac, in steps of 0.05 gamma
//   C      = sum (a' * t') >> (to sum_frac)                    per side, t from that side's extreme pin
//   m      = (C rm) >> (...)                                  Q.mul_frac: the side's a-weighted mean t
//   u      = (m - t 2^(mul_frac-idx_frac)) * 0.05             Q.mul_frac, both sides; no 1/gamma, no position
// It is the die frame's maths exactly (x = hi - d+ = lo + d-), net-local as #15 asks, with C and the
// (x - wa) term shifted together. Meow.
// g is eq. 4 rearranged: ((1 + x/g)B - C/g) a/B^2 = (a/B)(1 + (x - C/B)/g), which removes the
// cancellation of two ~x/gamma*B terms the float form has. Meow.
//
// Every intermediate's largest magnitude is tracked against the word the format table gives it
// (declared_bits); a value that does not fit exits the run (fixed) or is reported (compare), and the
// per-run headroom goes to <output_dir>/wa_fixed_headroom.csv. Meow.
//
// wa_arith = "compare" runs the float path as usual, then, every wa_compare_every iterations, a double
// reference (the same table exp, every other step in double) and the fixed model at each width set
// of wa_compare (plus wa_widths), on the same positions; errors to <output_dir>/wa_fixed_compare.csv. Meow.

#include "placer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <omp.h>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace sw_flat {

namespace {

using wide = __int128;

enum class Recip { DIVIDE, NEWTON, FLOAT };

struct WaWidths {
    std::string name = "fixed";
    int pos_bits = 27;          // signed pin position word (the DSP58's 27-bit port)
    int off_frac = 24;          // pin offset fraction bits, at most P
    int idx_frac = 16;          // LUT index fraction
    int exp_frac = 24;          // a and B
    int sum_frac = 24;          // C
    int ax_a_bits = 0;          // a's signed port width in a*x (a clamped to 1 - 2^-(ax_a_bits-1)); 0 = full
    int ax_x_bits = 0;          // x's signed port width in a*x (x truncated); 0 = full pos_bits
    Recip recip = Recip::DIVIDE;
    int recip_bits = 24;        // r's mantissa
    int recip_table_bits = 10;  // newton: seed table address bits
    int mul_frac = 24;          // wa, w, u, g and the node sum
    int gamma_bits = 24;        // mantissa of 1/gamma and of the LUT index scalar
    bool gamma_frame = false;   // frame=gamma: C, wa and u in the net's own frame, in LUT steps (below)
    int d_bits = 0;             // d's signed port width in t = d * lut_mult: d saturated at the table's end
                                // and shifted to fit (a per-iteration shift); 0 = d at full width
    int node_bits = 0;          // the per-slot gradient word (Q.mul_frac, the CU's slot arrays): each slot's sum
                                // saturated at its signed limits; 0 = unbounded (R24). R24n36 = R24 + node_bits=36
};

WaWidths parse_widths(const std::string& spec)
{
    WaWidths w;
    std::string separated = spec;   // ';' too, so a spec passes through dse.py --set, which splits on ','. Meow.
    std::replace(separated.begin(), separated.end(), ';', ',');
    std::stringstream items(separated);
    std::string item;
    while (std::getline(items, item, ',')) {
        if (item.empty()) continue;
        const size_t eq = item.find('=');
        const std::string key = item.substr(0, eq), value = eq == std::string::npos ? "" : item.substr(eq + 1);
        auto number = [&] { return std::atoi(value.c_str()); };
        if (key == "name") w.name = value;
        else if (key == "pos_bits") w.pos_bits = number();
        else if (key == "off_frac") w.off_frac = number();
        else if (key == "idx_frac") w.idx_frac = number();
        else if (key == "exp_frac") w.exp_frac = number();
        else if (key == "sum_frac") w.sum_frac = number();
        else if (key == "ax_a_bits") w.ax_a_bits = number();
        else if (key == "ax_x_bits") w.ax_x_bits = number();
        else if (key == "recip") {
            if (value == "divide") w.recip = Recip::DIVIDE;
            else if (value == "newton") w.recip = Recip::NEWTON;
            else if (value == "float") w.recip = Recip::FLOAT;
            else { fprintf(stderr, "sw_flat: wa widths: recip must be divide, newton or float\n"); exit(1); }
        }
        else if (key == "recip_bits") w.recip_bits = number();
        else if (key == "recip_table_bits") w.recip_table_bits = number();
        else if (key == "mul_frac") w.mul_frac = number();
        else if (key == "gamma_bits") w.gamma_bits = number();
        else if (key == "d_bits") w.d_bits = number();
        else if (key == "node_bits") w.node_bits = number();
        else if (key == "frame") {
            if (value != "die" && value != "gamma") { fprintf(stderr, "sw_flat: wa widths: frame must be die or gamma\n"); exit(1); }
            w.gamma_frame = value == "gamma";
        }
        else { fprintf(stderr, "sw_flat: wa widths: unknown key \"%s\"\n", key.c_str()); exit(1); }
    }
    const bool ok = w.pos_bits >= 16 && w.pos_bits <= 40 && w.idx_frac >= 4 && w.idx_frac <= 30 && w.exp_frac >= 8 &&
                    w.exp_frac <= 32 && w.sum_frac >= 8 && w.sum_frac <= 32 && w.recip_bits >= 8 && w.recip_bits <= 32 &&
                    w.recip_table_bits >= 2 && w.recip_table_bits <= 16 && w.mul_frac >= 8 && w.mul_frac <= 32 &&
                    w.gamma_bits >= 8 && w.gamma_bits <= 32 && (w.ax_a_bits == 0 || w.ax_a_bits >= 8) &&
                    (w.ax_x_bits == 0 || (w.ax_x_bits >= 8 && w.ax_x_bits <= w.pos_bits)) && (w.d_bits == 0 || w.d_bits >= 12) &&
                    (w.node_bits == 0 || (w.node_bits >= w.mul_frac + 2 && w.node_bits <= 64));
    if (!ok) { fprintf(stderr, "sw_flat: wa widths \"%s\": a width out of range\n", spec.c_str()); exit(1); }
    return w;
}

// The most fraction bits that keep a position in pos_bits signed bits for up to twice the die,
// as #48 sizes per design; never more than mul_frac (x is shifted up to it). Meow.
int pos_frac_bits(const WaWidths& w, int die_w, int die_h)
{
    int integer_bits = 0;
    while ((int64_t(1) << integer_bits) < 2 * (int64_t)std::max(die_w, die_h)) integer_bits++;
    return std::max(0, std::min(w.pos_bits - 1 - integer_bits, w.mul_frac));
}

int64_t to_fixed(float value, int frac) { return (int64_t)std::floor(std::ldexp((double)value, frac)); }
wide shift_right(wide value, int shift) { return shift >= 0 ? value >> shift : value << -shift; }

// value as mantissa * 2^-shift, mantissa in [2^(bits-1), 2^bits): a host scalar the device multiplies by. Meow.
struct Scaled { int64_t mult; int shift; };
Scaled scaled(double value, int bits)
{
    int exponent;
    const double fraction = std::frexp(value, &exponent);   // value = fraction * 2^exponent, fraction in [0.5, 1)
    int64_t mult = std::llround(std::ldexp(fraction, bits));
    if (mult == (int64_t(1) << bits)) { mult >>= 1; exponent++; }
    return {mult, bits - exponent};
}
wide apply(wide value, Scaled s) { return shift_right(value * s.mult, s.shift); }

// The intermediates whose words the format table sizes, with the bits each is given. Meow.
// node_abs: a slot's sum of |lane gradient| (a macro's over its pins): no partial sum, in any order, exceeds it. Meow.
enum Quantity { Q_X, Q_D, Q_D_PORT, Q_A, Q_A_PORT, Q_X_PORT, Q_AX, Q_B, Q_C, Q_RM, Q_WA, Q_U, Q_W, Q_WU, Q_G, Q_NODE, Q_NODE_ABS, NUM_Q };
const char* QUANTITY_NAMES[NUM_Q] = {"x", "d", "d_port", "a", "a_port", "x_port", "a_x", "B", "C", "rm", "wa", "u", "w", "w_u", "g", "node", "node_abs"};

std::array<int, NUM_Q> declared_bits(const WaWidths& w, int pos_frac)
{
    const int pos_int = w.pos_bits - 1 - pos_frac;   // integer bits of a position
    const int a_port = w.ax_a_bits ? w.ax_a_bits : w.exp_frac + 2;
    const int t_bits = w.idx_frac + 9;               // frame=gamma: t < 242 LUT steps, signed
    const int x_port = w.ax_x_bits ? w.ax_x_bits : w.gamma_frame ? t_bits : w.pos_bits;
    std::array<int, NUM_Q> bits{};
    bits[Q_X] = w.pos_bits;
    bits[Q_D] = w.pos_bits;
    bits[Q_D_PORT] = w.d_bits ? w.d_bits : w.pos_bits;
    bits[Q_A] = w.exp_frac + 2;                      // signed: a = 1.0 exactly needs exp_frac + 1 magnitude bits
    bits[Q_A_PORT] = a_port;
    bits[Q_X_PORT] = x_port;
    bits[Q_AX] = a_port + x_port;
    bits[Q_B] = w.exp_frac + 8;                      // <= 96 pins at a <= 1: 7 integer bits, signed
    bits[Q_C] = w.gamma_frame ? w.sum_frac + 16 : w.sum_frac + pos_int + 8;   // gamma: <= 96 * 242 steps
    bits[Q_RM] = w.recip_bits + 2;
    bits[Q_WA] = w.gamma_frame ? w.mul_frac + 9 : w.mul_frac + pos_int + 1;
    bits[Q_U] = w.gamma_frame ? w.mul_frac + 5 : w.mul_frac + 12;   // gamma: |u| <= 0.05 * 242; die: |x - wa| / gamma <= die / gamma_min ~ 2^10
    bits[Q_W] = w.mul_frac + 2;
    bits[Q_WU] = bits[Q_W] + bits[Q_U];
    bits[Q_G] = w.mul_frac + 3;
    bits[Q_NODE] = w.node_bits ? w.node_bits : w.mul_frac + 16;
    bits[Q_NODE_ABS] = bits[Q_NODE];
    return bits;
}

int bits_needed(wide magnitude)   // signed bits that hold +-magnitude
{
    int bits = 1;
    while (magnitude > 0) { magnitude >>= 1; bits++; }
    return bits;
}

// Largest magnitude per quantity, per thread, merged after the pass. Meow.
struct Headroom {
    long saturated = 0, at_risk = 0;   // node_bits: slot words saturated, and slots whose |lane| sum reaches the limit
    std::vector<std::array<wide, NUM_Q>> per_thread;
    Headroom() : per_thread(omp_get_max_threads()) { for (auto& t : per_thread) t.fill(0); }
    void note(Quantity q, wide value)
    {
        wide& slot = per_thread[omp_get_thread_num()][q];
        const wide magnitude = value < 0 ? -value : value;
        if (magnitude > slot) slot = magnitude;
    }
    std::array<wide, NUM_Q> merged() const
    {
        std::array<wide, NUM_Q> m{};
        for (const auto& t : per_thread)
            for (int q = 0; q < NUM_Q; q++) m[q] = std::max(m[q], t[q]);
        return m;
    }
};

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

// Scatter and fold per chunk: every movable lane into its slot (the merge scan's result when the sums
// are exact), each macro the sum of its pins. Leaves the per-slot sums in `grad`. Meow.
template <class T>
void scatter_fold(const Placer& p, const std::vector<T> lane_g[2], std::vector<T> grad[2])
{
    const RecordStream& rs = p.stream;
    grad[0].assign(p.next.probe_grad.size(), T(0));
    grad[1].assign(p.next.probe_grad.size(), T(0));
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

// 1/B as rm with r = rm 2^-(recip_bits + k), B in Q.exp_frac, B >= 1. Meow.
std::pair<int64_t, int> reciprocal(const WaWidths& w, int64_t B)
{
    int k = 0;
    while ((B >> (w.exp_frac + k + 1)) > 0) k++;   // leading one: B in [2^(exp_frac+k), 2^(exp_frac+k+1))
    const int R = w.recip_bits, M = 40;            // M: the mantissa m = B / 2^(exp_frac+k) in Q1.M
    const int64_t m = (int64_t)shift_right(B, w.exp_frac + k - M);
    switch (w.recip) {
    case Recip::DIVIDE:
        return {(int64_t)((wide(1) << (M + R)) / m), k};
    case Recip::NEWTON: {
        // seed: 1/m at the middle of the table cell, R+4 fraction bits; one step y1 = y0 (2 - m y0). Meow.
        const int T = w.recip_table_bits, F = R + 4;
        const int64_t cell = (m >> (M - T)) & ((int64_t(1) << T) - 1);
        const double mid = 1.0 + (cell + 0.5) / (double)(int64_t(1) << T);
        const int64_t y0 = (int64_t)std::floor(std::ldexp(1.0 / mid, F));
        const wide my = (wide)m * y0 >> M;                       // Q.F
        const wide y1 = (wide)y0 * ((wide(2) << F) - my) >> F;   // Q.F
        return {(int64_t)(y1 >> (F - R)), k};
    }
    case Recip::FLOAT: {
        const float b = (float)std::ldexp((double)B, -w.exp_frac);   // the fixed-to-float conversion rounds
        const float r = 1.0f / b;
        return {(int64_t)std::floor(std::ldexp((double)r, R + k)), k};
    }
    }
    return {0, 0};
}

// The fixed WA gradient at the probe positions, per slot in Q.mul_frac. Meow.
void fixed_gradient(const Placer& p, const WaWidths& w, std::vector<wide> grad[2], Headroom& headroom)
{
    const int pos_frac = pos_frac_bits(w, p.die_w, p.die_h), off_frac = std::min(w.off_frac, pos_frac);
    const int E = w.exp_frac, V = w.mul_frac, S = w.sum_frac, I = w.idx_frac;
    std::vector<int64_t> lut_lo(p.exp_lut.size()), lut_delta(p.exp_lut.size(), 0);
    for (size_t i = 0; i < lut_lo.size(); i++) lut_lo[i] = std::llround(std::ldexp(std::exp(-(double)i * PL_LUT_STEP_NORM), E));
    for (size_t i = 0; i + 1 < lut_lo.size(); i++) lut_delta[i] = lut_lo[i] - lut_lo[i + 1];
    const float inv_lut_step = 1.0f / (PL_LUT_STEP_NORM * p.gamma);   // the float path's, so both see the same gamma
    const int64_t lut_last = (int64_t)lut_lo.size() - 1;
    // d_bits: past d_sat (the table's end, 12.1 gamma) a = 0, so d saturates there and drops d_shift bits
    // to fit the multiplier; the host sends d_sat and d_shift with lut_mult each iteration. Meow.
    const int64_t d_sat = (int64_t)std::ceil((double)lut_last * PL_LUT_STEP_NORM * p.gamma * std::ldexp(1.0, pos_frac));
    const int d_shift = w.d_bits ? std::max(0, bits_needed(d_sat) - w.d_bits) : 0;
    const Scaled lut_scale = scaled((double)inv_lut_step * std::ldexp(1.0, I - pos_frac + d_shift), w.gamma_bits);
    const Scaled gamma_scale = scaled((double)p.inv_gamma, w.gamma_bits);
    const int a_shift = w.ax_a_bits ? std::max(0, E - (w.ax_a_bits - 1)) : 0;
    const int64_t a_port_max = w.ax_a_bits ? (int64_t(1) << (w.ax_a_bits - 1)) - 1 : INT64_MAX;
    const int x_shift = !w.ax_x_bits ? 0 : w.gamma_frame ? std::max(0, I + 9 - w.ax_x_bits) : w.pos_bits - w.ax_x_bits;
    const int ax_frac = (E - a_shift) + ((w.gamma_frame ? I : pos_frac) - x_shift);
    const int64_t t_last = lut_last << I;            // past it a = 0, so t is clamped there
    const Scaled step_scale = scaled((double)PL_LUT_STEP_NORM, w.gamma_bits);   // frame=gamma: u = 0.05 (m - t)

    // At or past d_sat the index is forced to the table's end, so a = 0 exactly: a saturated d that the
    // shift truncates to just under the end gives a ~ 6e-6, and the far pin's (1 + u) ~ -11 turns that
    // into a 1e-4 gradient error on 2-pin nets (found in round 2, REPORT_45_wa_fixed_quality). Meow.
    auto lut_index = [&](int64_t d) {
        if (w.d_bits && d >= d_sat) return t_last;
        const int64_t d_port = d >> d_shift;
        headroom.note(Q_D_PORT, d_port);
        return std::min((int64_t)apply(d_port, lut_scale), t_last);
    };
    auto exp_t = [&](int64_t t) -> int64_t {
        const int64_t idx = t >> I, frac = t & ((int64_t(1) << I) - 1);
        if (idx >= lut_last) return 0;
        return lut_lo[idx] - ((lut_delta[idx] * frac) >> I);
    };

    std::vector<wide> lane_g[2];
    lane_g[0].assign(p.stream.lane_pin.size(), 0);
    lane_g[1].assign(p.stream.lane_pin.size(), 0);
    for_each_net(p.stream, [&](const long* lanes, int count) {
        for (int axis = 0; axis < 2; axis++) {
            int64_t x[pinrec::MAX_LARGE_NET_DEGREE], a_plus[pinrec::MAX_LARGE_NET_DEGREE], a_minus[pinrec::MAX_LARGE_NET_DEGREE];
            int64_t t_plus[pinrec::MAX_LARGE_NET_DEGREE], t_minus[pinrec::MAX_LARGE_NET_DEGREE];
            int64_t hi = INT64_MIN, lo = INT64_MAX;
            for (int i = 0; i < count; i++) {
                const auto [node_pos, offset] = lane_parts(p, lanes[i], axis);
                x[i] = to_fixed(node_pos, pos_frac) + (to_fixed(offset, off_frac) << (pos_frac - off_frac));
                headroom.note(Q_X, x[i]);
                hi = std::max(hi, x[i]);
                lo = std::min(lo, x[i]);
            }
            headroom.note(Q_D, hi - lo);
            wide Bp = 0, Cp = 0, Bm = 0, Cm = 0;
            for (int i = 0; i < count; i++) {
                t_plus[i] = lut_index(hi - x[i]);
                t_minus[i] = lut_index(x[i] - lo);
                a_plus[i] = exp_t(t_plus[i]);
                a_minus[i] = exp_t(t_minus[i]);
                headroom.note(Q_A, std::max(a_plus[i], a_minus[i]));
                // die frame: C = sum a x. gamma frame: C = sum a t, each side from its own extreme pin. Meow.
                const int64_t xp_plus = (w.gamma_frame ? t_plus[i] : x[i]) >> x_shift;
                const int64_t xp_minus = (w.gamma_frame ? t_minus[i] : x[i]) >> x_shift;
                const int64_t ap = std::min(a_plus[i] >> a_shift, a_port_max), am = std::min(a_minus[i] >> a_shift, a_port_max);
                headroom.note(Q_A_PORT, std::max(ap, am));
                headroom.note(Q_X_PORT, std::max(xp_plus, xp_minus));
                const wide ax_plus = (wide)ap * xp_plus, ax_minus = (wide)am * xp_minus;
                headroom.note(Q_AX, ax_plus);
                headroom.note(Q_AX, ax_minus);
                Bp += a_plus[i];  Cp += shift_right(ax_plus, ax_frac - S);
                Bm += a_minus[i]; Cm += shift_right(ax_minus, ax_frac - S);
            }
            headroom.note(Q_B, std::max(Bp, Bm));
            headroom.note(Q_C, Cp);
            headroom.note(Q_C, Cm);
            const auto [rm_plus, k_plus] = reciprocal(w, (int64_t)Bp);
            const auto [rm_minus, k_minus] = reciprocal(w, (int64_t)Bm);
            headroom.note(Q_RM, std::max(rm_plus, rm_minus));
            const wide wa_plus = shift_right(Cp * rm_plus, S + w.recip_bits + k_plus - V);
            const wide wa_minus = shift_right(Cm * rm_minus, S + w.recip_bits + k_minus - V);
            headroom.note(Q_WA, wa_plus);
            headroom.note(Q_WA, wa_minus);
            for (int i = 0; i < count; i++) {
                // die frame: u+ = (x - wa+) / gamma, u- = (wa- - x) / gamma. gamma frame, with x = hi - d+ =
                // lo + d- and wa+ = hi - 0.05 gamma m+, wa- = lo + 0.05 gamma m-: u = 0.05 (m - t) on both sides. Meow.
                wide u_plus, u_minus;
                if (w.gamma_frame) {
                    u_plus = apply(wa_plus - shift_right(t_plus[i], I - V), step_scale);
                    u_minus = apply(wa_minus - shift_right(t_minus[i], I - V), step_scale);
                } else {
                    const wide x_v = shift_right(x[i], pos_frac - V);
                    u_plus = apply(x_v - wa_plus, gamma_scale);
                    u_minus = apply(wa_minus - x_v, gamma_scale);
                }
                const wide w_plus = shift_right((wide)a_plus[i] * rm_plus, E + w.recip_bits + k_plus - V);
                const wide w_minus = shift_right((wide)a_minus[i] * rm_minus, E + w.recip_bits + k_minus - V);
                headroom.note(Q_U, u_plus);
                headroom.note(Q_U, u_minus);
                headroom.note(Q_W, std::max(w_plus, w_minus));
                headroom.note(Q_WU, w_plus * u_plus);
                headroom.note(Q_WU, w_minus * u_minus);
                const wide g_plus = w_plus + ((w_plus * u_plus) >> V);
                const wide g_minus = w_minus + ((w_minus * u_minus) >> V);
                headroom.note(Q_G, g_plus);
                headroom.note(Q_G, g_minus);
                lane_g[axis][lanes[i]] = g_plus - g_minus;
            }
        }
    });
    scatter_fold(p, lane_g, grad);
    for (long slot : p.movable_slots)
        for (int axis = 0; axis < 2; axis++) headroom.note(Q_NODE, grad[axis][slot]);
    if (!w.node_bits) return;

    // node_bits: every slot word saturates at its signed limits, as the CU's slot arrays do on each write. The CU
    // saturates partial sums in its own order, so it equals this only while no partial reaches a limit: a slot is
    // "at risk" when its sum of |lane| does, which bounds every partial in every order. Gates assert both
    // counts are 0. Meow.
    std::vector<wide> abs_lane[2], abs_grad[2];
    for (int axis = 0; axis < 2; axis++) {
        abs_lane[axis].resize(lane_g[axis].size());
        for (size_t lane = 0; lane < lane_g[axis].size(); lane++) abs_lane[axis][lane] = lane_g[axis][lane] < 0 ? -lane_g[axis][lane] : lane_g[axis][lane];
    }
    scatter_fold(p, abs_lane, abs_grad);
    const wide word_max = (wide(1) << (w.node_bits - 1)) - 1, word_min = -(wide(1) << (w.node_bits - 1));
    for (int axis = 0; axis < 2; axis++)
        for (size_t slot = 0; slot < grad[axis].size(); slot++) {
            headroom.note(Q_NODE_ABS, abs_grad[axis][slot]);
            headroom.at_risk += abs_grad[axis][slot] > word_max;
            wide& g = grad[axis][slot];
            if (g > word_max || g < word_min) { headroom.saturated++; g = g > word_max ? word_max : word_min; }
        }
}

// Checks every quantity against its word and writes each width set's largest-so-far needed bits and
// headroom over the run. Returns false (and names it) if any value did not fit. Meow.
bool check_headroom(const Placer& p, const WaWidths& w, const Headroom& headroom, const std::string& path)
{
    struct RunHeadroom { int pos_frac; std::array<int, NUM_Q> declared, needed; };
    static std::vector<std::pair<std::string, RunHeadroom>> runs;   // per width set, in first-seen order
    auto it = std::find_if(runs.begin(), runs.end(), [&](const auto& r) { return r.first == w.name; });
    if (it == runs.end()) {
        const int pos_frac = pos_frac_bits(w, p.die_w, p.die_h);
        runs.push_back({w.name, {pos_frac, declared_bits(w, pos_frac), {}}});
        it = runs.end() - 1;
    }
    RunHeadroom& run = it->second;
    const std::array<wide, NUM_Q> largest = headroom.merged();
    bool fits = true;
    for (int q = 0; q < NUM_Q; q++) {
        run.needed[q] = std::max(run.needed[q], bits_needed(largest[q]));
        const bool saturates = w.node_bits && (q == Q_NODE || q == Q_NODE_ABS);   // defined: counted, not fatal. Meow.
        if (run.needed[q] > run.declared[q] && !saturates) {
            fprintf(stderr, "sw_flat: wa_fixed [%s] iteration %d: %s needs %d bits, its word has %d\n",
                    w.name.c_str(), p.iteration, QUANTITY_NAMES[q], run.needed[q], run.declared[q]);
            fits = false;
        }
    }
    FILE* csv = std::fopen(path.c_str(), "w");
    std::fprintf(csv, "widths,pos_frac,quantity,needed_bits,declared_bits,headroom_bits\n");
    for (const auto& [name, r] : runs)
        for (int q = 0; q < NUM_Q; q++)
            std::fprintf(csv, "%s,%d,%s,%d,%d,%d\n", name.c_str(), r.pos_frac, QUANTITY_NAMES[q], r.needed[q],
                         r.declared[q], r.declared[q] - r.needed[q]);
    std::fclose(csv);
    return fits;
}

}   // namespace

void validate_wa_widths(const std::string& spec) { parse_widths(spec); }

void Placer::compute_fixed_gradient(std::vector<Gradient>& out)
{
    static const WaWidths widths = parse_widths(cfg.wa_widths);
    Headroom headroom;
    std::vector<wide> grad[2];
    fixed_gradient(*this, widths, grad, headroom);
    if (!check_headroom(*this, widths, headroom, cfg.output_dir + "/wa_fixed_headroom.csv")) exit(1);
    wa_saturated_words += headroom.saturated;
    wa_at_risk_words += headroom.at_risk;
    if (widths.node_bits) {
        FILE* sat = std::fopen((cfg.output_dir + "/wa_fixed_saturation.txt").c_str(), "w");
        std::fprintf(sat, "node_bits %d iteration %d saturated_words %ld at_risk_words %ld\n", widths.node_bits, iteration,
                     wa_saturated_words, wa_at_risk_words);
        std::fclose(sat);
    }
    for (int k = 0; k < chunked.num_chunks; k++)
        for (long slot = layout.chunk_first_slot[k]; slot < stream.chunk_movable_end[k]; slot++)
            out[slot] = Gradient((float)std::ldexp((double)grad[0][slot], -widths.mul_frac),
                                 (float)std::ldexp((double)grad[1][slot], -widths.mul_frac));
}

void Placer::stream_hpwl_fixed_point(bool at_probe, int64_t totals[2]) const
{
    static const WaWidths widths = parse_widths(cfg.wa_widths);
    const int pos_frac = pos_frac_bits(widths, die_w, die_h), off_frac = std::min(widths.off_frac, pos_frac);
    auto pin_q = [&](int pin, int axis) {
        const long slot = pin_slot[pin];
        const int node = design.pin_node[pin];
        const float node_pos = slot < 0 ? (axis ? design.node_y[node] : design.node_x[node])
                             : at_probe ? (axis ? next.probe_pos[slot].y : next.probe_pos[slot].x)
                                        : (axis ? next.node_pos[slot].y : next.node_pos[slot].x);
        return to_fixed(node_pos, pos_frac) +
               (to_fixed(axis ? design.pin_offset_y[pin] : design.pin_offset_x[pin], off_frac) << (pos_frac - off_frac));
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

// compare: the float path's gradient (already in probe_grad), a double reference and the fixed model
// at every width set, on the same positions. Per axis: rel_rms = ||err|| / ||ref|| over the movable
// slots, and max_err = max |err| / rms(ref), which stays finite where a slot's own gradient is ~0. Meow.
void Placer::compare_fixed_gradient()
{
    if (cfg.wa_compare_every > 1 && iteration % cfg.wa_compare_every != 1) return;
    static std::vector<WaWidths> width_sets;
    if (width_sets.empty()) {
        width_sets.push_back(parse_widths(cfg.wa_widths));
        for (const std::string& spec : cfg.wa_compare) width_sets.push_back(parse_widths(spec));
    }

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
    std::vector<double> ref[2];
    scatter_fold(*this, lane_g, ref);

    static FILE* csv = nullptr;
    if (!csv) {
        csv = std::fopen((cfg.output_dir + "/wa_fixed_compare.csv").c_str(), "w");
        std::fprintf(csv, "iteration,gamma,die_over_gamma,arith,pos_frac,rel_rms_x,rel_rms_y,max_err_x,max_err_y\n");
    }
    auto report = [&](const char* name, int pos_frac, auto value_of) {
        double rel_rms[2], max_err[2];
        for (int axis = 0; axis < 2; axis++) {
            double ref2 = 0, err2 = 0, err_max = 0;
            for (long slot : movable_slots) {
                const double e = value_of(axis, slot) - ref[axis][slot];
                ref2 += ref[axis][slot] * ref[axis][slot];
                err2 += e * e;
                err_max = std::max(err_max, std::fabs(e));
            }
            rel_rms[axis] = std::sqrt(err2 / ref2);
            max_err[axis] = err_max / std::sqrt(ref2 / movable_slots.size());
        }
        std::fprintf(csv, "%d,%.6g,%.6g,%s,%d,%.4e,%.4e,%.4e,%.4e\n", iteration, gamma, std::max(die_w, die_h) / gamma,
                     name, pos_frac, rel_rms[0], rel_rms[1], max_err[0], max_err[1]);
    };
    report("float", -1, [&](int axis, long slot) { return (double)(axis ? next.probe_grad[slot].y : next.probe_grad[slot].x); });
    for (const WaWidths& widths : width_sets) {
        Headroom headroom;
        std::vector<wide> grad[2];
        fixed_gradient(*this, widths, grad, headroom);
        check_headroom(*this, widths, headroom, cfg.output_dir + "/wa_fixed_headroom.csv");
        report(widths.name.c_str(), pos_frac_bits(widths, die_w, die_h),
               [&](int axis, long slot) { return std::ldexp((double)grad[axis][slot], -widths.mul_frac); });
    }
    std::fflush(csv);
}

}   // namespace sw_flat
