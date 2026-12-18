// loop_tb.cpp -- drives loop_top.cpp under co-simulation. Verdicts: the RTL finishes (cosim's deadlock detector), and
// every word of all four regions equals the same loop_top run in C here (efield_aie_loop_model), on a tiled rho of
// distinct values, so a lane-link piece in the wrong bank or word shows up. Meow.
#define efield_aie_loop_top efield_aie_loop_model
#include "loop_top.cpp"
#undef efield_aie_loop_top

#include <cstdio>
#include <cstring>
#include <vector>

extern "C" void efield_aie_loop_top(const pinrec::SlotBeat* field_rd0, const pinrec::SlotBeat* field_rd1,
                                    hls::burst_maxi<pinrec::SlotBeat> field_wr0,
                                    hls::burst_maxi<pinrec::SlotBeat> field_wr1, float forward_scale);

int main() {
    using namespace plalgo::efield;
    std::vector<pinrec::SlotBeat> model((size_t)NUM_REGIONS * MATRIX_BEATS), rtl;
    for (size_t beat = 0; beat < model.size(); beat++)
        for (int j = 0; j < pinrec::LANES; j++) model[beat].v[j] = beat < (size_t)MATRIX_BEATS ? (float)(beat * pinrec::LANES + j) : -1.0f;
    rtl = model;
    const float forward_scale = 1.0f / (GRID * GRID);
    efield_aie_loop_model(model.data(), model.data(), model.data(), model.data(), forward_scale);
    efield_aie_loop_top(rtl.data(), rtl.data(), rtl.data(), rtl.data(), forward_scale);
    long differ = 0;
    for (size_t beat = 0; beat < model.size(); beat++)
        differ += std::memcmp(&model[beat], &rtl[beat], sizeof(pinrec::SlotBeat)) != 0;
    printf("%s efield_aie loop_tb: %ld of %zu beats differ from the C model\n", differ ? "FAIL" : "PASS", differ, model.size());
    return differ ? 1 : 0;
}
