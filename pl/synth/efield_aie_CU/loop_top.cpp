// loop_top.cpp -- efield_aie_CU with the AIE replaced by an in-kernel loopback on short FIFOs, for RTL co-simulation
// (cosim_loop.tcl), as pl/synth/efield_CU/loop_top.cpp. The loopback passes each frame's 512 data beats back and drops
// its header beat, so every pass writes the transpose of its source: no math, but every beat through the lane links,
// rows_BRAM and the transposed write. Meow.

#include "modules/efield_aie_CU.hpp"

using namespace plalgo;
using efield_aie::FieldBeat;

constexpr int FRAMES_PER_LANE_RUN = efield::NUM_PASSES * efield::NUM_BANDS * efield::FRAMES_PER_LANE;

#ifndef __SYNTHESIS__
// C simulation runs dataflow processes one after another: the stand-in hook moves each band's beats across before
// recv_band_from_AIE reads them, and loopback() is empty. Meow.
static hls::stream<FieldBeat>* sim_to;
static hls::stream<FieldBeat>* sim_from;
static void sim_loopback() {
    for (int lane = 0; lane < efield::LANES; lane++)
        for (int beat = 0; !sim_to[lane].empty(); beat = (beat + 1) % efield_aie::SEND_BEATS_PER_FRAME) {
            const FieldBeat in = sim_to[lane].read();
            if (beat < efield_aie::DATA_BEATS_PER_FRAME) sim_from[lane].write(in);
        }
}
#endif

static void loopback(hls::stream<FieldBeat> to[efield::LANES], hls::stream<FieldBeat> from[efield::LANES]) {
#ifndef __SYNTHESIS__
    return;
#endif
loop_beats:
    for (int i = 0; i < FRAMES_PER_LANE_RUN * efield_aie::SEND_BEATS_PER_FRAME; i++) {
#pragma HLS PIPELINE II=1
        // A frame is 512 data beats then its header: the header stays here, as the AIE consumes it. Meow.
        const bool header = i % efield_aie::SEND_BEATS_PER_FRAME == efield_aie::DATA_BEATS_PER_FRAME;
        for (int lane = 0; lane < efield::LANES; lane++) {
            const FieldBeat in = to[lane].read();
            if (!header) from[lane].write(in);
        }
    }
}

extern "C" void efield_aie_loop_top(const pinrec::SlotBeat* field_rd0, const pinrec::SlotBeat* field_rd1,
                                    hls::burst_maxi<pinrec::SlotBeat> field_wr0,
                                    hls::burst_maxi<pinrec::SlotBeat> field_wr1, float forward_scale) {
#pragma HLS INTERFACE m_axi port=field_rd0 bundle=gmem0 offset=slave depth=262144 max_read_burst_length=64 num_read_outstanding=16
#pragma HLS INTERFACE m_axi port=field_rd1 bundle=gmem2 offset=slave depth=262144 max_read_burst_length=64 num_read_outstanding=16
#pragma HLS INTERFACE m_axi port=field_wr0 bundle=gmem1 offset=slave depth=262144 max_write_burst_length=64 num_write_outstanding=32
#pragma HLS INTERFACE m_axi port=field_wr1 bundle=gmem3 offset=slave depth=262144 max_write_burst_length=64 num_write_outstanding=32
#pragma HLS DATAFLOW
    hls::stream<FieldBeat> to[efield::LANES], from[efield::LANES];
#pragma HLS STREAM variable=to depth=4
#pragma HLS STREAM variable=from depth=4
#ifndef __SYNTHESIS__
    sim_to = to;
    sim_from = from;
    efield_aie::aie_standin = sim_loopback;
#endif
    efield_aie_CU(field_rd0, field_rd1, field_wr0, field_wr1, forward_scale, to[0], to[1], to[2], to[3], to[4], to[5], to[6],
                  to[7], from[0], from[1], from[2], from[3], from[4], from[5], from[6], from[7]);
    loopback(to, from);
}
