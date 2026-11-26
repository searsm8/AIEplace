// cosim_tb.cpp -- RTL co-simulation testbench for efield_CU_top (#45), to localize the card hang: efield_CU stalls in
// pass 1 before its first write, with the real AIE and with fft_loopback alike. C-sim runs the kernel with the
// float FFT stand-in (efield_aie_standin.hpp), which records every from-AIE beat; cosim replays them into the RTL with
// deadlock detection. Cosim gives field_rd and field_wr separate memories, so passes 2..6 read stale data: this checks
// that the RTL completes, not its values. Meow.

#include "efield_aie_standin.hpp"

#include <cmath>
#include <cstdio>
#include <vector>

extern "C" void efield_CU_top(const pinrec::SlotBeat* field_rd0, const pinrec::SlotBeat* field_rd1,
                              hls::burst_maxi<pinrec::SlotBeat> field_wr0,
                                hls::burst_maxi<pinrec::SlotBeat> field_wr1, float forward_scale,
                              hls::stream<plalgo::efield::FftBeat>& t0, hls::stream<plalgo::efield::FftBeat>& t1,
                              hls::stream<plalgo::efield::FftBeat>& t2, hls::stream<plalgo::efield::FftBeat>& t3,
                              hls::stream<plalgo::efield::FftBeat>& t4, hls::stream<plalgo::efield::FftBeat>& t5,
                              hls::stream<plalgo::efield::FftBeat>& t6, hls::stream<plalgo::efield::FftBeat>& t7,
                              hls::stream<plalgo::efield::FftBeat>& f0, hls::stream<plalgo::efield::FftBeat>& f1,
                              hls::stream<plalgo::efield::FftBeat>& f2, hls::stream<plalgo::efield::FftBeat>& f3,
                              hls::stream<plalgo::efield::FftBeat>& f4, hls::stream<plalgo::efield::FftBeat>& f5,
                              hls::stream<plalgo::efield::FftBeat>& f6, hls::stream<plalgo::efield::FftBeat>& f7);

using namespace plalgo::efield;

static efield_test::AieStandin standin;
static hls::stream<FftBeat> reference_from[LANES];
static std::vector<FftBeat> recorded[LANES];

// The stand-in fills standin.from; this moves each beat on to the reference run and keeps a copy. Meow.
static void recording_standin() {
    standin.transform_waiting();
    for (int lane = 0; lane < LANES; lane++)
        while (!standin.from[lane].empty()) {
            const FftBeat beat = standin.from[lane].read();
            recorded[lane].push_back(beat);
            reference_from[lane].write(beat);
        }
}

static void run_efield(std::vector<pinrec::SlotBeat>& memory, float forward_scale) {
    standin.in_double = false;
    aie_standin = recording_standin;
    auto& s = standin;
    auto& r = reference_from;
    plalgo::efield_CU(memory.data(), memory.data(), memory.data(), memory.data(), forward_scale, s.to[0], s.to[1], s.to[2], s.to[3], s.to[4],
                      s.to[5], s.to[6], s.to[7], r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
    aie_standin = nullptr;
}

int main() {
    std::vector<pinrec::SlotBeat> field_DDR((size_t)NUM_REGIONS * MATRIX_BEATS);
    float* all = &field_DDR[0].v[0];
    for (size_t i = 0; i < field_DDR.size() * pinrec::LANES; i++) all[i] = 0.0f;
    for (size_t i = 0; i < (size_t)GRID * GRID; i++) all[i] = 0.5f + 0.25f * std::sin(0.001f * i);

    const float forward_scale = 1.0f / ((float)GRID * GRID);

    // The stand-in hook is a header static, one per translation unit: efield_CU_top.cpp never sees this file's. So
    // first run efield_CU here, in this unit, and record every from-AIE beat; then feed the recording to the DUT. Meow.
    std::vector<pinrec::SlotBeat> reference_DDR = field_DDR;
    run_efield(reference_DDR, forward_scale);

    static hls::stream<FftBeat> to[LANES], from[LANES];
    for (int lane = 0; lane < LANES; lane++)
        for (const FftBeat& beat : recorded[lane]) from[lane].write(beat);
    efield_CU_top(field_DDR.data(), field_DDR.data(), field_DDR.data(), field_DDR.data(), forward_scale, to[0], to[1], to[2], to[3], to[4], to[5], to[6],
                  to[7], from[0], from[1], from[2], from[3], from[4], from[5], from[6], from[7]);

    bool ok = true;
    for (int lane = 0; lane < LANES; lane++) {
        const size_t sent = to[lane].size(), unread = from[lane].size();
        if (sent != recorded[lane].size() || unread != 0) ok = false;
        while (!to[lane].empty()) to[lane].read();
        if (lane == 0) printf("lane 0: sent %zu beats (want %zu), unread %zu\n", sent, recorded[lane].size(), unread);
    }
    printf("%s cosim_tb\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
