// loop_tb.cpp -- drives loop_top.cpp: the verdict is that the RTL finishes (cosim's deadlock detector), so it checks
// only that every region was written. Meow.
#include "modules/efield_CU.hpp"
#include <cstdio>
#include <vector>

extern "C" void efield_loop_top(const pinrec::SlotBeat* field_rd0, const pinrec::SlotBeat* field_rd1,
                                hls::burst_maxi<pinrec::SlotBeat> field_wr0,
                                hls::burst_maxi<pinrec::SlotBeat> field_wr1, float forward_scale);

int main() {
    using namespace plalgo::efield;
    std::vector<pinrec::SlotBeat> field_DDR((size_t)NUM_REGIONS * MATRIX_BEATS);
    for (auto& beat : field_DDR)
        for (int j = 0; j < pinrec::LANES; j++) beat.v[j] = -1.0f;
    for (int i = 0; i < MATRIX_BEATS; i++)
        for (int j = 0; j < pinrec::LANES; j++) field_DDR[i].v[j] = 0.5f;
    efield_loop_top(field_DDR.data(), field_DDR.data(), field_DDR.data(), field_DDR.data(), 1.0f / (GRID * GRID));
    int untouched = 0;
    for (int region = SCRATCH; region < NUM_REGIONS; region++)
        if (field_DDR[(size_t)region * MATRIX_BEATS].v[0] == -1.0f) untouched++;
    printf("%s loop_tb (%d regions unwritten)\n", untouched ? "FAIL" : "PASS", untouched);
    return untouched ? 1 : 0;
}
