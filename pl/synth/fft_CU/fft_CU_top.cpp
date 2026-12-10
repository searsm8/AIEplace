// fft_CU's synthesis top for the U55C: one fft_CU<FFT_LOG2N> on AXI streams of 64-bit complex floats. Meow.
#include "modules/fft_CU.hpp"

#ifndef FFT_LOG2N
#define FFT_LOG2N 10
#endif

void fft_CU_top(hls::stream<plalgo::fft::cfloat>& in, hls::stream<plalgo::fft::cfloat>& out, int num_frames) {
#pragma HLS interface mode=axis port=in
#pragma HLS interface mode=axis port=out
#pragma HLS interface mode=s_axilite port=num_frames
#pragma HLS interface mode=s_axilite port=return
    plalgo::fft::fft_CU<FFT_LOG2N>(in, out, num_frames);
}
