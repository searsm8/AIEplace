#ifndef EFIELD_MATH_KERNELS_H
#define EFIELD_MATH_KERNELS_H

// The field solve's math around the FFT, one kernel a tile (#45). A lane is
//   spectral_scale x SCALE_PARTS -> dct_pre -> DSPLib FFT (cascade 3) -> dct_post
// on one line (frame) per invocation; the frame format is pl/src/format/field_frame.hpp. The math is efield_CU's
// (pl/src/modules/efield_CU.hpp), the same float operations in the same order, so the PL that feeds this lane only
// moves data. Meow.

#include <adf.h>

// Passes 3 and 5's E = A * forward_scale * w / (w_u^2 + w_v^2), 0 at u = v = 0; other frames pass through. Part p
// of SCALE_PARTS (tiles in series) scales points p * N / SCALE_PARTS onward and copies the rest. Meow.
constexpr int SCALE_PARTS = 4;
template <int PART>
void spectral_scale(input_window<int32>* frame_in, output_window<int32>* frame_out);

// The DCT pre-processing: the line reordered (Makhoul's even/odd shuffle, or IDXST's reversal) and, for the inverse
// transforms, the c_n e^{-i pi n / 2N} twiddle, as 1024 cfloat for the FFT. The mode word goes to dct_post. Meow.
void dct_pre(input_window<int32>* frame_in, output_window<cfloat>* to_fft, output_stream<int32>* mode_out);

// The post-processing: Re(F_k e^{-i pi k / 2N}) for the DCT, else Re(F_k) unshuffled (IDXST: odd positions
// negated), 1024 floats in row order. Meow.
void dct_post(input_window<cfloat>* from_fft, input_stream<int32>* mode_in, output_window<int32>* line_out);

#endif
