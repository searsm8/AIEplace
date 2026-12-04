// part_check.cpp -- one DATAFLOW process of the pump as its own HLS top, for its II and scheduling time in a
// minute instead of the full kernel's (route 6 spent 16.7 h on one receiver; route 7's serializers sat at II=12).
// TOP=receiver_check_top|serializer_check_top|issue_check_top vitis_hls -f part_check.tcl. Meow.
#include "modules/hpwl_gradient_aie_CU.hpp"
using namespace plalgo;

extern "C" void receiver_check_top(hls::stream<PlioBeat>& from_aie, hls::stream<uint8_t>& lengths, hls::stream<RowBeat>& rows,
                                   hls::stream<int64_t>& hpwl_out) {
#pragma HLS INTERFACE axis port=from_aie
#pragma HLS INTERFACE axis port=lengths
#pragma HLS INTERFACE axis port=rows
#pragma HLS INTERFACE axis port=hpwl_out
    answer_receiver(from_aie, lengths, rows, hpwl_out);
}

extern "C" void issue_check_top(hls::stream<GatheredBeat>& gathered, int num_beats, hls::stream<SendEntry> send[AIE_PLIOS],
                                hls::stream<uint8_t> lengths[AIE_PLIOS], hls::stream<RingEntry>& ring) {
    issue_loop(gathered, num_beats, send, lengths, ring);
}

extern "C" void serializer_check_top(hls::stream<SendEntry>& entries, hls::stream<PlioBeat>& to_aie) {
#pragma HLS INTERFACE axis port=entries
#pragma HLS INTERFACE axis port=to_aie
    plio_serializer(entries, to_aie);
}
