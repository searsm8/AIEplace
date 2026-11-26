// loop_top.cpp -- efield_CU with the AIE replaced by an in-kernel loopback on short FIFOs, for RTL co-simulation
// (cosim_loop.tcl). cosim.tcl's testbench pre-fills every from-AIE beat and drains to-AIE without limit, so send and
// recv never wait on each other; on the card they do, through the AIE or fft_loopback, and the card hangs. Meow.

#include "modules/efield_CU.hpp"

using namespace plalgo;
using efield::FftBeat;

constexpr int TOTAL_BEATS = efield::NUM_PASSES * efield::NUM_BANDS * efield::FRAMES_PER_LANE * efield::BEATS_PER_FRAME;

#ifndef __SYNTHESIS__
// C simulation runs dataflow processes one after another, so recv_band_from_AIE would wait on a loopback that has not run:
// there the stand-in hook moves each band's beats across instead, and loopback() is empty. Meow.
static hls::stream<FftBeat>* sim_to;
static hls::stream<FftBeat>* sim_from;
static void sim_loopback() {
    for (int lane = 0; lane < efield::LANES; lane++)
        while (!sim_to[lane].empty()) sim_from[lane].write(sim_to[lane].read());
}
#endif

static void loopback(hls::stream<FftBeat> to[efield::LANES], hls::stream<FftBeat> from[efield::LANES]) {
#ifndef __SYNTHESIS__
    return;
#endif
loop_beats:
    for (int i = 0; i < TOTAL_BEATS; i++) {
#pragma HLS PIPELINE II=1
        for (int lane = 0; lane < efield::LANES; lane++) from[lane].write(to[lane].read());
    }
}

extern "C" void efield_loop_top(const pinrec::SlotBeat* field_rd0, const pinrec::SlotBeat* field_rd1,
                                hls::burst_maxi<pinrec::SlotBeat> field_wr0,
                                hls::burst_maxi<pinrec::SlotBeat> field_wr1, float forward_scale) {
#pragma HLS INTERFACE m_axi port=field_rd0 bundle=gmem0 offset=slave depth=262144 max_read_burst_length=64 num_read_outstanding=16
#pragma HLS INTERFACE m_axi port=field_rd1 bundle=gmem2 offset=slave depth=262144 max_read_burst_length=64 num_read_outstanding=16
#pragma HLS INTERFACE m_axi port=field_wr0 bundle=gmem1 offset=slave depth=262144 max_write_burst_length=64 num_write_outstanding=32
#pragma HLS INTERFACE m_axi port=field_wr1 bundle=gmem3 offset=slave depth=262144 max_write_burst_length=64 num_write_outstanding=32
#pragma HLS DATAFLOW
    hls::stream<FftBeat> to[efield::LANES], from[efield::LANES];
#pragma HLS STREAM variable=to depth=4
#pragma HLS STREAM variable=from depth=4
#ifndef __SYNTHESIS__
    sim_to = to;
    sim_from = from;
    efield::aie_standin = sim_loopback;
#endif
    efield_CU(field_rd0, field_rd1, field_wr0, field_wr1, forward_scale, to[0], to[1], to[2], to[3], to[4], to[5], to[6], to[7],
              from[0], from[1], from[2], from[3], from[4], from[5], from[6], from[7]);
    loopback(to, from);
}
