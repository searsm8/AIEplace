// hpwl_gradient_aie_CU_top.cpp -- standalone kernel top of the AIE WA-gradient pump (#45): the
// m_axi bundles of hpwl_gradient_CU_top, plus four 128-bit AXI-stream pairs to the wa_group graph
// (aie/wa_group). Meow.

#include "modules/hpwl_gradient_aie_CU.hpp"

using namespace plalgo;

extern "C" void hpwl_gradient_aie_CU_top(
        const pinrec::ChunkDesc*        chunks,
        const int32_t*                  group_ends,
        int                             num_chunks,
        const pinrec::RecordBeat*       records,
        const pinrec::SlotBeat*         pos,             // borrowed rows already sent by iteration_update_CU
        const pinrec::MacroBeat*        macro_beats,
        const pinrec::SlotBeat*         macro_offsets,
        const float*                    offset_table,
        int                             offset_table_size,
        const float*                    exp_lut,
        int                             lut_size,
        pinrec::SlotBeat*               grad,
        int                             offset_bits,
        float                           inv_gamma,
        float                           inv_lut_step,
        int64_t*                        hpwl_total_fixed,
        // separate parameters, not arrays: see hpwl_gradient_aie_CU (XRT arg ids). Port names as link.ini. Meow.
        hls::stream<PlioBeat>& to_aie_0, hls::stream<PlioBeat>& to_aie_1,
        hls::stream<PlioBeat>& to_aie_2, hls::stream<PlioBeat>& to_aie_3,
        hls::stream<PlioBeat>& from_aie_0, hls::stream<PlioBeat>& from_aie_1,
        hls::stream<PlioBeat>& from_aie_2, hls::stream<PlioBeat>& from_aie_3) {
#pragma HLS INTERFACE m_axi port=chunks         bundle=gmem0 offset=slave
#pragma HLS INTERFACE m_axi port=group_ends     bundle=gmem9 offset=slave max_widen_bitwidth=32
#pragma HLS INTERFACE m_axi port=records        bundle=gmem1 offset=slave
#pragma HLS INTERFACE m_axi port=pos            bundle=gmem2 offset=slave
#pragma HLS INTERFACE m_axi port=macro_beats    bundle=gmem3 offset=slave
#pragma HLS INTERFACE m_axi port=macro_offsets  bundle=gmem2 offset=slave
#pragma HLS INTERFACE m_axi port=offset_table   bundle=gmem9 offset=slave max_widen_bitwidth=32
#pragma HLS INTERFACE m_axi port=exp_lut        bundle=gmem9 offset=slave max_widen_bitwidth=32
#pragma HLS INTERFACE m_axi port=hpwl_total_fixed bundle=gmem5 offset=slave
#pragma HLS INTERFACE m_axi port=grad           bundle=gmem8 offset=slave
#pragma HLS INTERFACE axis port=to_aie_0
#pragma HLS INTERFACE axis port=to_aie_1
#pragma HLS INTERFACE axis port=to_aie_2
#pragma HLS INTERFACE axis port=to_aie_3
#pragma HLS INTERFACE axis port=from_aie_0
#pragma HLS INTERFACE axis port=from_aie_1
#pragma HLS INTERFACE axis port=from_aie_2
#pragma HLS INTERFACE axis port=from_aie_3

    hpwl_gradient_aie_CU(chunks, group_ends, num_chunks, records, pos, macro_beats, macro_offsets, offset_table, offset_table_size,
                         exp_lut, lut_size, grad, offset_bits, inv_gamma, inv_lut_step, *hpwl_total_fixed,
                         to_aie_0, to_aie_1, to_aie_2, to_aie_3, from_aie_0, from_aie_1, from_aie_2, from_aie_3);
}
