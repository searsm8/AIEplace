#ifndef PL_TEST_EFIELD_AIE_MODEL_HPP
#define PL_TEST_EFIELD_AIE_MODEL_HPP

// The AIE field-math lane (aie/efield_math: spectral_scale -> dct_pre -> FFT -> dct_post) in plain C++, one frame
// (pl/src/format/field_frame.hpp) at a time. Every float expression is efield_CU's own (load_beat, send_beat,
// recv_beat in pl/src/modules/efield_CU.hpp), so efield_aie_CU with this model is bit-identical to efield_CU with
// its AIE stand-in, and the AIE kernels are bit-identical to this model around any FFT. Uses:
//   pl/test/efield_aie_CU_test.cpp       the slim PL vs today's efield_CU, bit for bit
//   aie/efield_math/test/kernel_check    the AIE kernels in x86sim vs scale -> pre -> post, bit for bit
//   host/sw_flat/test/efield_aie_check   real designs vs Placer::field_solve
// Meow.

#include "format/field_frame.hpp"
#include "modules/efield_CU.hpp"

#include <complex>
#include <cstdint>
#include <cstring>

namespace efield_aie_model {

using fieldframe::POINTS;
using cfloat_t = std::complex<float>;

inline float word_float(uint32_t word) { float value; std::memcpy(&value, &word, 4); return value; }
inline uint32_t float_word(float value) { uint32_t word; std::memcpy(&word, &value, 4); return word; }

// spectral_scale: the line of a frame, scaled on passes 3 and 5 (efield_CU's load_beat). Meow.
inline void scale_line(const uint32_t* frame, float* line) {
    const unsigned mode = frame[fieldframe::MODE_WORD];
    const int scale = fieldframe::scale_of(mode), u = fieldframe::row_of(mode);
    const float forward_scale = word_float(frame[fieldframe::SCALE_WORD]);
    for (int v = 0; v < POINTS; v++) {
        const float a = word_float(frame[v]);
        if (scale == fieldframe::SCALE_NONE) { line[v] = a; continue; }
        const float w_scaled = (scale == fieldframe::SCALE_X) ? omega_ROM[u] : omega_ROM[v];
        const float denom = omega_sq_ROM[u] + omega_sq_ROM[v];
        const float scaled = ((a * forward_scale) * w_scaled) * plalgo::efield::reciprocal_dsp(denom);
        line[v] = (u == 0 && v == 0) ? 0.0f : scaled;
    }
}

// dct_pre: frame point n from the line (efield_CU's frame_slot reorder, then send_beat). Meow.
inline void pre(const float* line, unsigned mode, cfloat_t* frame) {
    const int transform = fieldframe::transform_of(mode);
    for (int n = 0; n < POINTS; n++) {
        if (transform == fieldframe::TF_DCT) { frame[n] = {line[plalgo::efield::shuffle_index(n)], 0.0f}; continue; }
        const float x = line[transform == fieldframe::TF_IDXST ? (POINTS - n) & (POINTS - 1) : n];
        const float c = (n == 0) ? 0.5f * x : x;
        frame[n] = {c * twiddle_cos_ROM[n], -(c * twiddle_sin_ROM[n])};
    }
}

// dct_post: the line in row order from the FFT's outputs (efield_CU's recv_beat). Meow.
inline void post(const cfloat_t* spectrum, unsigned mode, float* line) {
    const int transform = fieldframe::transform_of(mode);
    const bool flip = (transform == fieldframe::TF_IDXST);
    for (int k = 0; k < POINTS; k++) {
        const float re = spectrum[k].real(), im = spectrum[k].imag();
        if (transform == fieldframe::TF_DCT) { line[k] = re * twiddle_cos_ROM[k] + im * twiddle_sin_ROM[k]; continue; }
        const int dst = plalgo::efield::shuffle_index(k);
        line[dst] = (flip && (dst & 1)) ? -re : re;
    }
}

} // namespace efield_aie_model

#endif
