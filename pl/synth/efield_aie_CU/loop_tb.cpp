// loop_tb.cpp -- drives loop_top.cpp under co-simulation. Verdicts: the RTL finishes (cosim's deadlock detector), and
// both write memories equal the same loop_top run in C here (efield_aie_loop_model), on regions of distinct values,
// so a lane-link piece in the wrong bank or word shows up. Cosim gives every pointer argument its own memory, so passes
// 2..6 read regions their predecessors never wrote back; the model gets four separate memories too, so it sees the
// same stale data and the comparison holds for every pass. Meow.
#define efield_aie_loop_top efield_aie_loop_model
#include "loop_top.cpp"
#undef efield_aie_loop_top

#include <cstdio>
#include <cstring>
#include <vector>

extern "C" void efield_aie_loop_top(const pinrec::SlotBeat* field_rd0, const pinrec::SlotBeat* field_rd1,
                                    hls::burst_maxi<pinrec::SlotBeat> field_wr0,
                                    hls::burst_maxi<pinrec::SlotBeat> field_wr1, float forward_scale);

typedef std::vector<pinrec::SlotBeat> Memory;

static long beats_differ(const Memory& a, const Memory& b) {
    long differ = 0;
    for (size_t beat = 0; beat < a.size(); beat++) differ += std::memcmp(&a[beat], &b[beat], sizeof(pinrec::SlotBeat)) != 0;
    return differ;
}

int main() {
    using namespace plalgo::efield;
    Memory read_memory((size_t)NUM_REGIONS * MATRIX_BEATS), write_memory(read_memory.size());
    for (size_t beat = 0; beat < read_memory.size(); beat++)
        for (int j = 0; j < pinrec::LANES; j++) {
            read_memory[beat].v[j] = (float)(beat * pinrec::LANES + j);   // every region distinct: each pass moves its own source. Meow.
            write_memory[beat].v[j] = -1.0f;
        }
    const float forward_scale = 1.0f / (GRID * GRID);
    Memory model_rd0 = read_memory, model_rd1 = read_memory, model_wr0 = write_memory, model_wr1 = write_memory;
    Memory rtl_rd0 = read_memory, rtl_rd1 = read_memory, rtl_wr0 = write_memory, rtl_wr1 = write_memory;
    efield_aie_loop_model(model_rd0.data(), model_rd1.data(), model_wr0.data(), model_wr1.data(), forward_scale);
    efield_aie_loop_top(rtl_rd0.data(), rtl_rd1.data(), rtl_wr0.data(), rtl_wr1.data(), forward_scale);
    const long differ = beats_differ(model_wr0, rtl_wr0) + beats_differ(model_wr1, rtl_wr1);
    const long written = beats_differ(model_wr0, write_memory) + beats_differ(model_wr1, write_memory);
    const bool ok = differ == 0 && written > 0;
    printf("%s efield_aie loop_tb: %ld of %zu write beats differ from the C model (%ld written)\n",
           ok ? "PASS" : "FAIL", differ, write_memory.size() * 2, written);
    return ok ? 0 : 1;
}
