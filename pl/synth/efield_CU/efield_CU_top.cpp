// efield_CU_top.cpp -- standalone kernel top for efield_CU (#45): C-synthesis, Vivado out-of-context synthesis and a
// routed link ALONE, to size the field solve before it goes near top.cpp. Two m_axi ports read field_DDR, two write
// it (the host binds all four, arguments 0-3, to the same 16 MB buffer); the 16 AIE FFT lanes are kernel AXI streams, named as the legacy
// dct_fft_aie top named them. HLS cannot put an array of hls::stream on an AXIS interface, hence 16 arguments. Meow.

#include "modules/efield_CU.hpp"

using namespace plalgo;
using efield::FftBeat;

extern "C" void efield_CU_top(
        const pinrec::SlotBeat* field_rd0,
        const pinrec::SlotBeat* field_rd1,
        hls::burst_maxi<pinrec::SlotBeat> field_wr0,
        hls::burst_maxi<pinrec::SlotBeat> field_wr1,
        float                   forward_scale,
        hls::stream<FftBeat>& fft_to_aie_0, hls::stream<FftBeat>& fft_to_aie_1,
        hls::stream<FftBeat>& fft_to_aie_2, hls::stream<FftBeat>& fft_to_aie_3,
        hls::stream<FftBeat>& fft_to_aie_4, hls::stream<FftBeat>& fft_to_aie_5,
        hls::stream<FftBeat>& fft_to_aie_6, hls::stream<FftBeat>& fft_to_aie_7,
        hls::stream<FftBeat>& fft_from_aie_0, hls::stream<FftBeat>& fft_from_aie_1,
        hls::stream<FftBeat>& fft_from_aie_2, hls::stream<FftBeat>& fft_from_aie_3,
        hls::stream<FftBeat>& fft_from_aie_4, hls::stream<FftBeat>& fft_from_aie_5,
        hls::stream<FftBeat>& fft_from_aie_6, hls::stream<FftBeat>& fft_from_aie_7) {
    // 8 read / 16 write bursts in flight, not 16 / 32: half the read buffers (29 -> ~15 BRAM18 a port) and, on the card,
    // faster: efield_ddr_probe2's two-pair traffic 1.69 ms vs 1.96 (REPORT_45_field_compare). Why is unmeasured. Meow.
#pragma HLS INTERFACE m_axi port=field_rd0 bundle=gmem0 offset=slave depth=262144 max_read_burst_length=64 num_read_outstanding=8
#pragma HLS INTERFACE m_axi port=field_wr0 bundle=gmem1 offset=slave depth=262144 max_write_burst_length=64 num_write_outstanding=16
#pragma HLS INTERFACE m_axi port=field_rd1 bundle=gmem2 offset=slave depth=262144 max_read_burst_length=64 num_read_outstanding=8
#pragma HLS INTERFACE m_axi port=field_wr1 bundle=gmem3 offset=slave depth=262144 max_write_burst_length=64 num_write_outstanding=16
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
    efield_CU(field_rd0, field_rd1, field_wr0, field_wr1, forward_scale,
              fft_to_aie_0, fft_to_aie_1, fft_to_aie_2, fft_to_aie_3,
              fft_to_aie_4, fft_to_aie_5, fft_to_aie_6, fft_to_aie_7,
              fft_from_aie_0, fft_from_aie_1, fft_from_aie_2, fft_from_aie_3,
              fft_from_aie_4, fft_from_aie_5, fft_from_aie_6, fft_from_aie_7);
}
