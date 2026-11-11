// fixed_top.cpp -- synthesis top for one fixed-point variant of the WA beat loop. The variant is picked
// at compile time: -DWA_V=<value bits> -DWA_AMUL=<a's bits at the a*x multiply> -DWA_SPLIT=<0|1>
// (see WaCfg in wa_fixed_hw.hpp; synth.tcl passes them). Meow.

#include "wa_fixed_top.hpp"

#ifndef WA_V
#define WA_V 24
#endif
#ifndef WA_AMUL
#define WA_AMUL WA_V
#endif
#ifndef WA_SPLIT
#define WA_SPLIT 0
#endif

using Cfg = hpwlfx::WaCfg<WA_V, WA_AMUL, WA_SPLIT != 0>;

extern "C" void wa_fixed_top(hls::stream<pinrec::RecordBeat>& records, hls::stream<hpwlfx::PosBeatQ>& pos_in,
                             hls::stream<ap_uint<72>>& table_in, hls::stream<hpwlfx::GradBeatQ<Cfg>>& grad_out,
                             int num_slot_beats, int movable_slot_beats, int offset_table_size, int num_beats,
                             int first_fixed_slot, int offset_bits,
                             unsigned lut_mult_lo, int lut_shift, unsigned gamma_mult_lo, int gamma_shift,
                             int pos_frac, int lut_size, int64_t* hpwl_sum_q) {
#pragma HLS INTERFACE axis port=records
#pragma HLS INTERFACE axis port=pos_in
#pragma HLS INTERFACE axis port=table_in
#pragma HLS INTERFACE axis port=grad_out
#pragma HLS INTERFACE s_axilite port=hpwl_sum_q
#pragma HLS INTERFACE s_axilite port=return
    const hpwlfx::FixedScalars sc = {hpwlfx::mlo_t(lut_mult_lo), lut_shift, hpwlfx::mlo_t(gamma_mult_lo), gamma_shift, pos_frac, lut_size};
    int64_t hpwl;
    hpwlfx::wa_fixed_chunk<Cfg>(records, pos_in, table_in, grad_out, num_slot_beats, movable_slot_beats, offset_table_size,
                                num_beats, first_fixed_slot, offset_bits, sc, hpwl);
    *hpwl_sum_q = hpwl;
}
