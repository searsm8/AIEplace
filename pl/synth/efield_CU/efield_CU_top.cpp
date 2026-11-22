// efield_CU_top.cpp -- standalone kernel top for efield_CU (#45): C-synthesis, Vivado out-of-context synthesis and a
// routed link ALONE, to size the field solve before it goes near top.cpp. One m_axi port reads field_DDR, one writes
// it (the host binds both to the same 16 MB buffer); the 16 AIE FFT lanes are kernel AXI streams, named as the legacy
// dct_fft_aie top named them. HLS cannot put an array of hls::stream on an AXIS interface, hence 16 arguments. Meow.

#include "modules/efield_CU.hpp"

using namespace plalgo;
using efield::FftBeat;

extern "C" void efield_CU_top(
        const pinrec::SlotBeat* field_rd,
        pinrec::SlotBeat*       field_wr,
        float                   forward_scale,
        hls::stream<FftBeat>& fft_to_aie_0, hls::stream<FftBeat>& fft_to_aie_1,
        hls::stream<FftBeat>& fft_to_aie_2, hls::stream<FftBeat>& fft_to_aie_3,
        hls::stream<FftBeat>& fft_to_aie_4, hls::stream<FftBeat>& fft_to_aie_5,
        hls::stream<FftBeat>& fft_to_aie_6, hls::stream<FftBeat>& fft_to_aie_7,
        hls::stream<FftBeat>& fft_from_aie_0, hls::stream<FftBeat>& fft_from_aie_1,
        hls::stream<FftBeat>& fft_from_aie_2, hls::stream<FftBeat>& fft_from_aie_3,
        hls::stream<FftBeat>& fft_from_aie_4, hls::stream<FftBeat>& fft_from_aie_5,
        hls::stream<FftBeat>& fft_from_aie_6, hls::stream<FftBeat>& fft_from_aie_7) {
#pragma HLS INTERFACE m_axi port=field_rd bundle=gmem0 offset=slave depth=262144 max_read_burst_length=64 num_read_outstanding=16
#pragma HLS INTERFACE m_axi port=field_wr bundle=gmem1 offset=slave depth=262144 max_write_burst_length=64 num_write_outstanding=32
#pragma HLS INTERFACE axis port=fft_to_aie_0
#pragma HLS INTERFACE axis port=fft_to_aie_1
#pragma HLS INTERFACE axis port=fft_to_aie_2
#pragma HLS INTERFACE axis port=fft_to_aie_3
#pragma HLS INTERFACE axis port=fft_to_aie_4
#pragma HLS INTERFACE axis port=fft_to_aie_5
#pragma HLS INTERFACE axis port=fft_to_aie_6
#pragma HLS INTERFACE axis port=fft_to_aie_7
#pragma HLS INTERFACE axis port=fft_from_aie_0
#pragma HLS INTERFACE axis port=fft_from_aie_1
#pragma HLS INTERFACE axis port=fft_from_aie_2
#pragma HLS INTERFACE axis port=fft_from_aie_3
#pragma HLS INTERFACE axis port=fft_from_aie_4
#pragma HLS INTERFACE axis port=fft_from_aie_5
#pragma HLS INTERFACE axis port=fft_from_aie_6
#pragma HLS INTERFACE axis port=fft_from_aie_7
    efield_CU(field_rd, field_wr, forward_scale,
              fft_to_aie_0, fft_to_aie_1, fft_to_aie_2, fft_to_aie_3,
              fft_to_aie_4, fft_to_aie_5, fft_to_aie_6, fft_to_aie_7,
              fft_from_aie_0, fft_from_aie_1, fft_from_aie_2, fft_from_aie_3,
              fft_from_aie_4, fft_from_aie_5, fft_from_aie_6, fft_from_aie_7);
}
