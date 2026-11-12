// gamma_top.cpp -- synthesis top for the gamma-frame model (R24, R22): -DWA_W=<word bits> (synth.tcl
// passes it). Meow.

#include "wa_gamma_top.hpp"

#ifndef WA_W
#define WA_W 24
#endif

using Cfg = hpwlfx::GammaCfg<WA_W>;

extern "C" void wa_gamma_top(hls::stream<pinrec::RecordBeat>& records, hls::stream<hpwlfx::PosBeatG>& pos_in,
                             hls::stream<ap_uint<72>>& table_in, hls::stream<hpwlfx::GradBeatQ<Cfg>>& grad_out,
                             int num_slot_beats, int movable_slot_beats, int offset_table_size, int num_beats,
                             int first_fixed_slot, int offset_bits,
                             unsigned lut_mult_lo, int lut_shift, unsigned long long d_sat, int d_shift,
                             int lut_size, int64_t* hpwl_sum_q) {
#pragma HLS INTERFACE axis port=records
#pragma HLS INTERFACE axis port=pos_in
#pragma HLS INTERFACE axis port=table_in
#pragma HLS INTERFACE axis port=grad_out
#pragma HLS INTERFACE s_axilite port=hpwl_sum_q
#pragma HLS INTERFACE s_axilite port=return
    const hpwlfx::GammaScalars sc = {hpwlfx::mlo_t(lut_mult_lo), lut_shift, ap_uint<34>(d_sat), d_shift, lut_size};
    int64_t hpwl;
    hpwlfx::wa_gamma_chunk<Cfg>(records, pos_in, table_in, grad_out, num_slot_beats, movable_slot_beats, offset_table_size,
                                num_beats, first_fixed_slot, offset_bits, sc, hpwl);
    *hpwl_sum_q = hpwl;
}
