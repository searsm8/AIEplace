// field_loopback.cpp -- stand-in for the AIE in efield_aie_CU's standalone routed link: v++ refuses a stream_connect from a
// kernel instance back to itself (CFGEN 83-2202), so each lane's to-AIE stream comes back through this free-running
// kernel. It does no math; it exists so the routed size and timing are efield_aie_CU's own. Not counted in efield_aie_CU's
// utilization (analyze_efield.tcl reports efield_aie_CU_top_1 only). As synth/efield_CU/fft_loopback.cpp, 64-bit. Meow.

#include "modules/efield_aie_CU.hpp"

using plalgo::efield_aie::FieldBeat;

static void pass_lane(hls::stream<FieldBeat>& in, hls::stream<FieldBeat>& out) {
#pragma HLS INLINE
    FieldBeat beat;
    if (in.read_nb(beat)) out.write(beat);
}

extern "C" void field_loopback(hls::stream<FieldBeat>& in0, hls::stream<FieldBeat>& in1, hls::stream<FieldBeat>& in2,
                             hls::stream<FieldBeat>& in3, hls::stream<FieldBeat>& in4, hls::stream<FieldBeat>& in5,
                             hls::stream<FieldBeat>& in6, hls::stream<FieldBeat>& in7,
                             hls::stream<FieldBeat>& out0, hls::stream<FieldBeat>& out1, hls::stream<FieldBeat>& out2,
                             hls::stream<FieldBeat>& out3, hls::stream<FieldBeat>& out4, hls::stream<FieldBeat>& out5,
                             hls::stream<FieldBeat>& out6, hls::stream<FieldBeat>& out7) {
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
