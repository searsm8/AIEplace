// float_top.cpp -- the float baseline: hpwl_gradient_CU's beat loop (stages hpwl_CU, wa_sums,
// wa_gradient, #included unchanged from pl/src/modules/hpwl_gradient/) in the same stream-fed shell as
// fixed_top.cpp, so the two compare like with like. The CU's record fetch (two DDR ports and their
// merge) is replaced by an axis stream in both. Meow.

#include "modules/hpwl_gradient/wa_gradient.hpp"

using namespace plalgo;

struct GradBeatF { float v[pinrec::LANES]; };

// gradient_beat_loop (hpwl_gradient_CU.hpp) with the records arriving on a stream: same three stages,
// same FIFO depths. Meow.
static void float_beat_loop(hls::stream<pinrec::RecordBeat>& record_beats, int num_beats,
                            const int group_end_REG[pinrec::NUM_GROUP_ENDS],
                            const float pos_URAM[pinrec::BANKS][ROWS_PER_BANK],
                            const float offset_BRAM[pinrec::LANES][OFFSET_TABLE_MAX],
                            const LutPair lut_BRAM[EXP_LOOKUPS][GRAD_LUT_MAX], int lut_size,
                            float inv_lut_step, float inv_gamma,
                            float grad_URAM[pinrec::BANKS][ROWS_PER_BANK], int first_fixed_slot,
                            int offset_bits, int64_t& chunk_hpwl_fixed) {
#pragma HLS DATAFLOW
    hls::stream<PinBeat> pin_beats;
    hls::stream<SumBeat> sum_beats;
    hls::stream<NetBbox> net_bboxes;
    hls::stream<NetSum>  net_sums;
#pragma HLS STREAM variable=pin_beats depth=2*pinrec::MAX_NET_EXTENT
#pragma HLS STREAM variable=sum_beats depth=2*pinrec::MAX_NET_EXTENT
#pragma HLS STREAM variable=net_bboxes depth=16
#pragma HLS STREAM variable=net_sums depth=16
    hpwl_CU(record_beats, num_beats, group_end_REG, pos_URAM, offset_BRAM, offset_bits, pin_beats, net_bboxes, chunk_hpwl_fixed);
    wa_sums(pin_beats, net_bboxes, num_beats, lut_BRAM, lut_size, inv_lut_step, sum_beats, net_sums);
    wa_gradient(sum_beats, net_sums, num_beats, inv_gamma, grad_URAM, first_fixed_slot);
}

extern "C" void wa_float_top(hls::stream<pinrec::RecordBeat>& records, hls::stream<pinrec::SlotBeat>& pos_in,
                             hls::stream<float>& table_in, hls::stream<GradBeatF>& grad_out,
                             int num_slot_beats, int movable_slot_beats, int offset_table_size, int num_beats,
                             int first_fixed_slot, int offset_bits, float inv_gamma, float inv_lut_step,
                             int lut_size, int64_t* hpwl_total_fixed) {
#pragma HLS INTERFACE axis port=records
#pragma HLS INTERFACE axis port=pos_in
#pragma HLS INTERFACE axis port=table_in
#pragma HLS INTERFACE axis port=grad_out
#pragma HLS INTERFACE s_axilite port=hpwl_total_fixed
#pragma HLS INTERFACE s_axilite port=return
    ONCHIP_ARRAY float pos_URAM[pinrec::BANKS][ROWS_PER_BANK];
#pragma HLS ARRAY_PARTITION variable=pos_URAM complete dim=1
#pragma HLS BIND_STORAGE variable=pos_URAM type=ram_2p impl=uram
    ONCHIP_ARRAY float grad_URAM[pinrec::BANKS][ROWS_PER_BANK];
#pragma HLS ARRAY_PARTITION variable=grad_URAM complete dim=1
#pragma HLS BIND_STORAGE variable=grad_URAM type=ram_2p impl=uram
    ONCHIP_ARRAY float offset_BRAM[pinrec::LANES][OFFSET_TABLE_MAX];
#pragma HLS ARRAY_PARTITION variable=offset_BRAM complete dim=1
    ONCHIP_ARRAY LutPair lut_BRAM[EXP_LOOKUPS][GRAD_LUT_MAX];
#pragma HLS ARRAY_PARTITION variable=lut_BRAM complete dim=1
    int group_end_REG[pinrec::NUM_GROUP_ENDS];
#pragma HLS ARRAY_PARTITION variable=group_end_REG complete dim=0

    // The same loads as fixed_top.cpp, in float; the exp table as (lut[i], lut[i+1]) pairs. Meow.
load_offsets:
    for (int i = 0; i < offset_table_size; i++) {
#pragma HLS PIPELINE II=1
        const float value = table_in.read();
        for (int lane = 0; lane < pinrec::LANES; lane++) offset_BRAM[lane][i] = value;
    }
    float prev = 0.0f;
load_lut:
    for (int i = 0; i < lut_size; i++) {
#pragma HLS PIPELINE II=1
        const float value = table_in.read();
        if (i > 0)
            for (int copy = 0; copy < EXP_LOOKUPS; copy++) lut_BRAM[copy][i - 1] = LutPair{prev, value};
        prev = value;
    }
load_group_ends:
    for (int k = 0; k < pinrec::NUM_GROUP_ENDS; k++) {
#pragma HLS PIPELINE II=1
        group_end_REG[k] = (int)table_in.read();
    }
load_pos_zero_grad:
    for (int b = 0; b < num_slot_beats; b++) {
#pragma HLS PIPELINE II=1
        const pinrec::SlotBeat beat = pos_in.read();
        for (int j = 0; j < pinrec::LANES; j++) {
            const int bank = (b & 1) ? j + pinrec::LANES : j;
            pos_URAM[bank][b >> 1] = beat.v[j];
            if (b < movable_slot_beats) grad_URAM[bank][b >> 1] = 0.0f;
        }
    }
    int64_t hpwl;
    float_beat_loop(records, num_beats, group_end_REG, pos_URAM, offset_BRAM, lut_BRAM, lut_size, inv_lut_step, inv_gamma,
                    grad_URAM, first_fixed_slot, offset_bits, hpwl);
    *hpwl_total_fixed = hpwl;
drain_grad:
    for (int b = 0; b < movable_slot_beats; b++) {
#pragma HLS PIPELINE II=1
        GradBeatF beat;
        for (int j = 0; j < pinrec::LANES; j++) beat.v[j] = (b & 1) ? grad_URAM[j + pinrec::LANES][b >> 1] : grad_URAM[j][b >> 1];
        grad_out.write(beat);
    }
}
