// efield_aie_CU_top.cpp -- standalone kernel top for efield_aie_CU (#45), the field solve with its math on the AIE
// (aie/efield_math): C-synthesis, Vivado out-of-context synthesis, a routed link ALONE and the card build. Ports as
// efield_CU_top's (synth/efield_CU), the 16 AIE lanes 64-bit instead of 128-bit. Meow.

#include "modules/efield_aie_CU.hpp"

using namespace plalgo;
using efield_aie::FieldBeat;

extern "C" void efield_aie_CU_top(
        const pinrec::SlotBeat* field_rd0,
        const pinrec::SlotBeat* field_rd1,
        hls::burst_maxi<pinrec::SlotBeat> field_wr0,
        hls::burst_maxi<pinrec::SlotBeat> field_wr1,
        float                   forward_scale,
        hls::stream<FieldBeat>& field_to_aie_0, hls::stream<FieldBeat>& field_to_aie_1,
        hls::stream<FieldBeat>& field_to_aie_2, hls::stream<FieldBeat>& field_to_aie_3,
        hls::stream<FieldBeat>& field_to_aie_4, hls::stream<FieldBeat>& field_to_aie_5,
        hls::stream<FieldBeat>& field_to_aie_6, hls::stream<FieldBeat>& field_to_aie_7,
        hls::stream<FieldBeat>& field_from_aie_0, hls::stream<FieldBeat>& field_from_aie_1,
        hls::stream<FieldBeat>& field_from_aie_2, hls::stream<FieldBeat>& field_from_aie_3,
        hls::stream<FieldBeat>& field_from_aie_4, hls::stream<FieldBeat>& field_from_aie_5,
        hls::stream<FieldBeat>& field_from_aie_6, hls::stream<FieldBeat>& field_from_aie_7) {
    // 8 read / 16 write bursts in flight, not 16 / 32: half the read buffers (29 -> ~15 BRAM18 a port) and, on the card,
    // faster: efield_ddr_probe2's two-pair traffic 1.69 ms vs 1.96 (REPORT_45_field_compare). Why is unmeasured. Meow.
#pragma HLS INTERFACE m_axi port=field_rd0 bundle=gmem0 offset=slave depth=262144 max_read_burst_length=64 num_read_outstanding=8
#pragma HLS INTERFACE m_axi port=field_wr0 bundle=gmem1 offset=slave depth=262144 max_write_burst_length=64 num_write_outstanding=16
#pragma HLS INTERFACE m_axi port=field_rd1 bundle=gmem2 offset=slave depth=262144 max_read_burst_length=64 num_read_outstanding=8
#pragma HLS INTERFACE m_axi port=field_wr1 bundle=gmem3 offset=slave depth=262144 max_write_burst_length=64 num_write_outstanding=16
#pragma HLS INTERFACE axis port=field_to_aie_0
#pragma HLS INTERFACE axis port=field_to_aie_1
#pragma HLS INTERFACE axis port=field_to_aie_2
#pragma HLS INTERFACE axis port=field_to_aie_3
#pragma HLS INTERFACE axis port=field_to_aie_4
#pragma HLS INTERFACE axis port=field_to_aie_5
#pragma HLS INTERFACE axis port=field_to_aie_6
#pragma HLS INTERFACE axis port=field_to_aie_7
#pragma HLS INTERFACE axis port=field_from_aie_0
#pragma HLS INTERFACE axis port=field_from_aie_1
#pragma HLS INTERFACE axis port=field_from_aie_2
#pragma HLS INTERFACE axis port=field_from_aie_3
#pragma HLS INTERFACE axis port=field_from_aie_4
#pragma HLS INTERFACE axis port=field_from_aie_5
#pragma HLS INTERFACE axis port=field_from_aie_6
#pragma HLS INTERFACE axis port=field_from_aie_7
    efield_aie_CU(field_rd0, field_rd1, field_wr0, field_wr1, forward_scale,
              field_to_aie_0, field_to_aie_1, field_to_aie_2, field_to_aie_3,
              field_to_aie_4, field_to_aie_5, field_to_aie_6, field_to_aie_7,
              field_from_aie_0, field_from_aie_1, field_from_aie_2, field_from_aie_3,
              field_from_aie_4, field_from_aie_5, field_from_aie_6, field_from_aie_7);
}
