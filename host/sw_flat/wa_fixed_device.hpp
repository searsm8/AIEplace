#ifndef SW_FLAT_WA_FIXED_DEVICE_HPP
#define SW_FLAT_WA_FIXED_DEVICE_HPP

// What the host gives hpwl_gradient_CU built with PL_WA_FIXED (the R24 model; boundaries in
// REPORT_45_cu_r24_20261112.md section 1): the per-iteration scalars, and the static tables in fixed point --
// the exp table, the pin offsets, the macro-pin offsets and the fixed-pin slots. Each is computed as the model
// (placer/wa_fixed.cpp fixed_gradient) computes it at R24's widths; record_stream_check and top_check hold the
// device to the model bit for bit, which is what keeps these formulas equal to the model's. Header-only, so
// pl/test can use it without the placer. Meow.

#include "format/wa_fixed_scalars.hpp"
#include "packer/beat_packer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace sw_flat {

// The R24 widths the device is built for (wa_gamma_hw.hpp's constants). Meow.
constexpr int WA_FIXED_POS_BITS = 32, WA_FIXED_FRAC = 24, WA_FIXED_IDX_FRAC = 20, WA_FIXED_D_BITS = 27, WA_FIXED_MANT_BITS = 24;

// The model's pos_frac_bits: the most fraction bits that keep twice the die in a signed 32-bit word, <= 24. Meow.
inline int wa_fixed_pos_frac(int die_w, int die_h) {
    int integer_bits = 0;
    while ((int64_t(1) << integer_bits) < 2 * (int64_t)std::max(die_w, die_h)) integer_bits++;
    return std::max(0, std::min(WA_FIXED_POS_BITS - 1 - integer_bits, WA_FIXED_FRAC));
}

// The model's to_fixed: floor(value 2^frac). Meow.
inline int64_t wa_fixed_q(float value, int frac) { return (int64_t)std::floor(std::ldexp((double)value, frac)); }

// The model's scaled(): value = mult 2^-shift, mult in [2^(bits-1), 2^bits). Meow.
inline void wa_fixed_scaled(double value, int64_t& mult, int& shift) {
    int exponent;
    const double fraction = std::frexp(value, &exponent);
    mult = std::llround(std::ldexp(fraction, WA_FIXED_MANT_BITS));
    if (mult == (int64_t(1) << WA_FIXED_MANT_BITS)) { mult >>= 1; exponent++; }
    shift = WA_FIXED_MANT_BITS - exponent;
}

// One iteration's scalars at the schedule's gamma. lut_step_norm: PL_LUT_STEP_NORM. Exits if a scalar falls
// outside what the device takes (it right-shifts only; d_sat is 34 bits). Meow.
inline pinrec::WaFixedScalars wa_fixed_scalars(float gamma, float lut_step_norm, int die_w, int die_h, size_t lut_size) {
    pinrec::WaFixedScalars s;
    s.pos_frac = wa_fixed_pos_frac(die_w, die_h);
    const float inv_lut_step = 1.0f / (lut_step_norm * gamma);
    const int64_t lut_last = (int64_t)lut_size - 1;
    const int64_t d_sat = (int64_t)std::ceil((double)lut_last * lut_step_norm * gamma * std::ldexp(1.0, s.pos_frac));
    int d_bits = 1;
    for (int64_t m = d_sat; m > 0; m >>= 1) d_bits++;
    s.d_shift = std::max(0, d_bits - WA_FIXED_D_BITS);
    s.d_sat = (uint64_t)d_sat;
    int64_t mult;
    int shift;
    wa_fixed_scaled((double)inv_lut_step * std::ldexp(1.0, WA_FIXED_IDX_FRAC - s.pos_frac + s.d_shift), mult, shift);
    s.lut_mult_lo = (uint32_t)(mult - (int64_t(1) << (WA_FIXED_MANT_BITS - 1)));
    s.lut_shift = shift;
    if (shift < 0 || d_sat >= (int64_t(1) << 34)) {
        fprintf(stderr, "wa_fixed_scalars: outside the device's range (lut shift %d, d_sat %lld)\n", shift, (long long)d_sat);
        exit(2);
    }
    return s;
}

// The model's lut_lo: round(exp(-i step) 2^24), from double exp (not the float table). Meow.
inline std::vector<int32_t> wa_fixed_exp_lut(size_t lut_size, float lut_step_norm) {
    std::vector<int32_t> lo(lut_size);
    for (size_t i = 0; i < lut_size; i++) lo[i] = (int32_t)std::llround(std::ldexp(std::exp(-(double)i * lut_step_norm), WA_FIXED_FRAC));
    return lo;
}

inline float wa_fixed_word(int64_t q) {   // a Q.P integer in a 32-bit DDR word typed float. Meow.
    const int32_t word = (int32_t)q;
    float out;
    std::memcpy(&out, &word, sizeof out);
    return out;
}

// One axis's static tables in fixed point, from the float ones chunked_device_arrays built.
//   offset_table   floor(offset 2^P)
//   macro_offsets  floor(offset 2^P) per lane, in place
//   slot_images    every FIXED_PIN slot rewritten as floor(node 2^P) + floor(offset 2^P), the model's order;
//                  the float image's fl(node + offset) floors differently on a few slots (REPORT_45_wa_fixed_hardware)
// node_pos: the design's position of every parsed node, this axis (a fixed pin's node). fixed_pins_from_image:
// the mutant that keeps the float image's sum, which the fixed gate must catch. Meow.
inline std::vector<int32_t> wa_fixed_device_tables(const packer::Chunked& ch, int axis, const std::vector<float>& node_pos, int pos_frac,
                                                   packer::ChunkedDevice& dev, bool fixed_pins_from_image = false) {
    std::vector<int32_t> offset_table(dev.offset_table.size());
    for (size_t i = 0; i < offset_table.size(); i++) offset_table[i] = (int32_t)wa_fixed_q(dev.offset_table[i], pos_frac);
    for (pinrec::SlotBeat& beat : dev.macro_offsets)
        for (float& lane : beat.v) lane = wa_fixed_word(wa_fixed_q(lane, pos_frac));
    for (int k = 0; k < ch.num_chunks; k++) {
        const packer::Encoded& enc = ch.chunks[k].enc;
        const long base = (long)dev.desc[k].slot_beat_offset * pinrec::LANES;
        for (size_t node = 0; node < enc.kind.size(); node++) {
            if (enc.kind[node] != packer::FIXED_PIN || enc.node_slot[node] < 0) continue;
            float& slot = dev.slot_images[base + enc.node_slot[node]];
            slot = fixed_pins_from_image ? wa_fixed_word(wa_fixed_q(slot, pos_frac))
                                         : wa_fixed_word(wa_fixed_q(node_pos[enc.base_node[node]], pos_frac)
                                                         + wa_fixed_q(enc.pinned_offset[node][axis], pos_frac));
        }
    }
    return offset_table;
}

} // namespace sw_flat

#endif // SW_FLAT_WA_FIXED_DEVICE_HPP
