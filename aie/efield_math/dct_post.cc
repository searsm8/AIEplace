// dct_post -- efield_CU's recv_beat (pl/src/modules/efield_CU.hpp), on one AIE tile: FFT outputs F_k -> the line in
// row order, 16 outputs a step.
//   TF_DCT    out[k] = Re(F_k e^{-i pi k / 2N}) = re cos + im sin   (DCT_fft's twiddle; its 1/N is in the scaling)
//   TF_IDCT   out[shuffle(k)] = Re(F_k): out[2k] = re_k (k < 512), out[2N - 1 - 2k] = re_k (k >= 512)
//   TF_IDXST  as TF_IDCT, odd positions negated
// Meow.

#include "kernels.h"
#include "efield_math_tables.h"
#include "format/field_frame.hpp"

#include <aie_api/aie.hpp>
#include <aie_api/aie_adf.hpp>

using fieldframe::POINTS;
using vfloat = aie::vector<float, 8>;

// Real parts of F_k .. F_k+7 (complex k at floats 2k, 2k + 1). Meow.
static inline vfloat real_parts(const float* spectrum, int k) { return aie::filter_even(aie::load_v<16>(spectrum + 2 * k), 1); }

void dct_post(input_window<cfloat>* from_fft, input_stream<int32>* mode_in, output_window<int32>* line_out) {
    const float* spectrum = (const float*)from_fft->ptr;
    float* line = (float*)line_out->ptr;
    const int transform = fieldframe::transform_of((unsigned)readincr(mode_in));
    if (transform == fieldframe::TF_DCT) {
        for (int k = 0; k < POINTS; k += 8)
            chess_prepare_for_pipelining
        {
            const aie::vector<float, 16> pair = aie::load_v<16>(spectrum + 2 * k);
            // A mac rounds its product before the add, so this rounds as efield_CU's re0 * cos0 + im0 * sin0. Meow.
            const auto re_cos = aie::mul(aie::filter_even(pair, 1), aie::load_v<8>(efm_cos + k));
            aie::store_v(line + k, aie::mac(re_cos, aie::filter_odd(pair, 1), aie::load_v<8>(efm_sin + k)).to_vector<float>());
        }
        return;
    }
    const bool flip = (transform == fieldframe::TF_IDXST);
    // Outputs 16q .. 16q + 15: even positions re_{8q .. 8q+7}, odd positions re_{1023 - 8q - i}. Meow.
    for (int q = 0; q < POINTS / 16; q++)
        chess_prepare_for_pipelining
    {
        const vfloat even = real_parts(spectrum, 8 * q);
        const vfloat odd_backwards = aie::reverse(real_parts(spectrum, POINTS - 8 - 8 * q));
        vfloat odd = odd_backwards;
        if (flip) odd = aie::neg(odd_backwards);
        const auto zipped = aie::interleave_zip(even, odd, 1);
        aie::store_v(line + 16 * q, zipped.first);
        aie::store_v(line + 16 * q + 8, zipped.second);
    }
}
