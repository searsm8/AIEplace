// dct_pre -- efield_CU's frame_slot reorder and send_beat twiddle (pl/src/modules/efield_CU.hpp), on one AIE tile,
// 8 frame points a step. Frame point n gets:
//   TF_DCT    x[shuffle(n)], imag 0: x[2n] for n < 512, x[2N - 1 - 2n] above (Makhoul)
//   TF_IDCT   c_n x[n] (cos - i sin)(pi n / 2N), c_0 = 1/2 (the conjugate of IDCT_fft's input; the forward FFT then
//             gives the conjugate of its inverse FFT, whose real part is all dct_post keeps)
//   TF_IDXST  the same on the reversed line r[0] = x[0], r[n] = x[N - n] (IDXST_fft)
// One loop per transform, block 0 (c_0) peeled: a branch inside the loop body keeps it from pipelining. Meow.

#include "kernels.h"
#include "efield_math_tables.h"
#include "format/field_frame.hpp"

#include <aie_api/aie.hpp>
#include <aie_api/aie_adf.hpp>

using fieldframe::POINTS;
using vfloat = aie::vector<float, 8>;

// Frame points n .. n + 7 as cfloat: re and im interleaved, 16 floats. Meow.
static inline void store_complex(float* frame, int n, vfloat re, vfloat im) {
    const auto zipped = aie::interleave_zip(re, im, 1);
    aie::store_v(frame + 2 * n, zipped.first);
    aie::store_v(frame + 2 * n + 8, zipped.second);
}

// re = x cos, im = -(x sin): negmul rounds as the PL's negated product (round to nearest is sign-symmetric). Meow.
static inline void store_twiddled(float* frame, int n, vfloat x) {
    store_complex(frame, n, aie::mul(x, aie::load_v<8>(efm_cos + n)).to_vector<float>(),
                  aie::negmul(x, aie::load_v<8>(efm_sin + n)).to_vector<float>());
}

// x[N - 8 - k .. N - 1 - k] reversed: points k .. k + 7 of the line read backwards from x[N - 1]. Meow.
static inline vfloat reversed_block(const float* line, int k) {
    return aie::reverse(aie::load_v<8>(line + POINTS - 8 - k));
}

void dct_pre(input_window<int32>* frame_in, output_window<cfloat>* to_fft, output_stream<int32>* mode_out) {
    const float* line = (const float*)frame_in->ptr;
    float* frame = (float*)to_fft->ptr;
    const int32 mode = ((const int32*)frame_in->ptr)[fieldframe::MODE_WORD];
    writeincr(mode_out, mode);
    const int transform = fieldframe::transform_of((unsigned)mode);
    if (transform == fieldframe::TF_DCT) {
        const vfloat zero = aie::zeros<float, 8>();
        for (int n = 0; n < POINTS / 2; n += 8)
            chess_prepare_for_pipelining
            store_complex(frame, n, aie::filter_even(aie::load_v<16>(line + 2 * n), 1), zero);
        // Frame point 512 + m holds x[1023 - 2m]: the odd points of x[1008 - 2m .. 1023 - 2m], backwards. Meow.
        for (int m = 0; m < POINTS / 2; m += 8)
            chess_prepare_for_pipelining
            store_complex(frame, POINTS / 2 + m,
                          aie::reverse(aie::filter_odd(aie::load_v<16>(line + POINTS - 16 - 2 * m), 1)), zero);
        return;
    }
    // c_n: 1/2 at n = 0 (a power of two, exact), else 1. Meow.
    vfloat c = aie::broadcast<float, 8>(1.0f);
    c.set(0.5f, 0);
    if (transform == fieldframe::TF_IDCT) {
        store_twiddled(frame, 0, aie::mul(aie::load_v<8>(line), c).to_vector<float>());
        for (int n = 8; n < POINTS; n += 8)
            chess_prepare_for_pipelining
            store_twiddled(frame, n, aie::load_v<8>(line + n));
        return;
    }
    // IDXST: r[n] = x[(N - n) mod N] = rev[(n - 1) mod N] with rev[k] = x[N - 1 - k], so block n is rev's block n
    // shifted up one point, its first point the last of rev's block n - 8 (rev[N - 1] = x[0] for n = 0). Meow.
    store_twiddled(frame, 0, aie::mul(aie::shuffle_up_fill(reversed_block(line, 0), reversed_block(line, POINTS - 8), 1), c)
                                 .to_vector<float>());
    for (int n = 8; n < POINTS; n += 8)
        chess_prepare_for_pipelining
        store_twiddled(frame, n, aie::shuffle_up_fill(reversed_block(line, n), reversed_block(line, n - 8), 1));
}
