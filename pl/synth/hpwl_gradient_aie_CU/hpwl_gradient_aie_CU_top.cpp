// hpwl_gradient_aie_CU_top.cpp -- standalone kernel top of the AIE WA-gradient pump (#45): the
// m_axi bundles of hpwl_gradient_CU_top, plus PL_AIE_PLIOS 128-bit AXI-stream pairs to the wa_group graph
// (aie/wa_group). Meow.

#include "modules/hpwl_gradient_aie_CU.hpp"

using namespace plalgo;

extern "C" void hpwl_gradient_aie_CU_top(
        const pinrec::ChunkDesc*        chunks,
        const int32_t*                  group_ends,
        int                             num_chunks,
        hls::burst_maxi<pinrec::RecordBeat> records,     // the records buffer on two ports (record_fetch.hpp)
        hls::burst_maxi<pinrec::RecordBeat> records_b,   // the host passes the records buffer here too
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
        int64_t*                        hpwl_total_fixed
        // separate parameters, not arrays: see hpwl_gradient_aie_CU (XRT arg ids). Port names as the link file
        // build_route.sh writes. Meow.
        AIE_STREAM_PARAMS) {
#pragma HLS INTERFACE m_axi port=chunks         bundle=gmem0 offset=slave
#pragma HLS INTERFACE m_axi port=group_ends     bundle=gmem9 offset=slave max_widen_bitwidth=32
#pragma HLS INTERFACE m_axi port=records        bundle=gmem1 offset=slave
#pragma HLS INTERFACE m_axi port=records_b      bundle=gmem4 offset=slave
#pragma HLS INTERFACE m_axi port=pos            bundle=gmem2 offset=slave
#pragma HLS INTERFACE m_axi port=macro_beats    bundle=gmem3 offset=slave
#pragma HLS INTERFACE m_axi port=macro_offsets  bundle=gmem2 offset=slave
#pragma HLS INTERFACE m_axi port=offset_table   bundle=gmem9 offset=slave max_widen_bitwidth=32
#pragma HLS INTERFACE m_axi port=exp_lut        bundle=gmem9 offset=slave max_widen_bitwidth=32
#pragma HLS INTERFACE m_axi port=hpwl_total_fixed bundle=gmem5 offset=slave
#pragma HLS INTERFACE m_axi port=grad           bundle=gmem8 offset=slave
#define AIE_PRAGMA(text) _Pragma(#text)
#define AIE_AXIS_PORTS(p) AIE_PRAGMA(HLS INTERFACE axis port=to_aie_##p) AIE_PRAGMA(HLS INTERFACE axis port=from_aie_##p)
    AIE_FOR_EACH_PLIO(AIE_AXIS_PORTS)

    hpwl_gradient_aie_CU(chunks, group_ends, num_chunks, records, records_b, pos, macro_beats, macro_offsets, offset_table, offset_table_size,
                         exp_lut, lut_size, grad, offset_bits, inv_gamma, inv_lut_step, *hpwl_total_fixed
                         AIE_STREAM_ARGS);
}
