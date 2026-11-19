// fft_loopback.cpp -- stand-in for the AIE in efield_CU's standalone routed link: v++ refuses a stream_connect from a
// kernel instance back to itself (CFGEN 83-2202), so each lane's to-AIE stream comes back through this free-running
// kernel. It carries no FFT; it exists so the routed size and timing are efield_CU's own. Not counted in efield_CU's
// utilization (analyze.tcl reports efield_CU_top_1 only). Meow.

#include "modules/efield_CU.hpp"

using plalgo::efield::FftBeat;

static void pass_lane(hls::stream<FftBeat>& in, hls::stream<FftBeat>& out) {
#pragma HLS INLINE
    FftBeat beat;
    if (in.read_nb(beat)) out.write(beat);
}

extern "C" void fft_loopback(hls::stream<FftBeat>& in0, hls::stream<FftBeat>& in1, hls::stream<FftBeat>& in2,
                             hls::stream<FftBeat>& in3, hls::stream<FftBeat>& in4, hls::stream<FftBeat>& in5,
                             hls::stream<FftBeat>& in6, hls::stream<FftBeat>& in7,
                             hls::stream<FftBeat>& out0, hls::stream<FftBeat>& out1, hls::stream<FftBeat>& out2,
                             hls::stream<FftBeat>& out3, hls::stream<FftBeat>& out4, hls::stream<FftBeat>& out5,
                             hls::stream<FftBeat>& out6, hls::stream<FftBeat>& out7) {
#pragma HLS INTERFACE axis port=in0
#pragma HLS INTERFACE axis port=in1
#pragma HLS INTERFACE axis port=in2
#pragma HLS INTERFACE axis port=in3
#pragma HLS INTERFACE axis port=in4
#pragma HLS INTERFACE axis port=in5
#pragma HLS INTERFACE axis port=in6
#pragma HLS INTERFACE axis port=in7
#pragma HLS INTERFACE axis port=out0
#pragma HLS INTERFACE axis port=out1
#pragma HLS INTERFACE axis port=out2
#pragma HLS INTERFACE axis port=out3
#pragma HLS INTERFACE axis port=out4
#pragma HLS INTERFACE axis port=out5
#pragma HLS INTERFACE axis port=out6
#pragma HLS INTERFACE axis port=out7
#pragma HLS INTERFACE ap_ctrl_none port=return
#pragma HLS PIPELINE II=1
    pass_lane(in0, out0); pass_lane(in1, out1); pass_lane(in2, out2); pass_lane(in3, out3);
    pass_lane(in4, out4); pass_lane(in5, out5); pass_lane(in6, out6); pass_lane(in7, out7);
}
