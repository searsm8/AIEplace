// receiver_check.cpp -- answer_receiver alone as an HLS top: its scheduling time and II, in minutes instead of
// the full kernel's hours (route 6 spent 16.7 h on one receiver). vitis_hls -f receiver_check.tcl. Meow.
#include "modules/hpwl_gradient_aie_CU.hpp"
using namespace plalgo;

extern "C" void receiver_check_top(hls::stream<PlioBeat>& from_aie, hls::stream<RowBeat>& rows, hls::stream<int64_t>& hpwl_out) {
#pragma HLS INTERFACE axis port=from_aie
#pragma HLS INTERFACE axis port=rows
#pragma HLS INTERFACE axis port=hpwl_out
    answer_receiver(from_aie, rows, hpwl_out);
}
