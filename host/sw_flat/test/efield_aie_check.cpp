// efield_aie_check -- #45: pl/src/modules/efield_aie_CU.hpp (the PL as a data mover) with the AIE field-math graph
// (aie/efield_math) against sw_flat's Placer::field_solve on a real design's rho at grid 1024. The rho is
// efield_check's (sw_flat_place to `iterations`, the device's deposit).
//
//   efield_aie_check <config.toml> [iterations=30]      EFIELD_MATH_X86SIM=<dir> to run the AIE in x86sim
//
// Verdicts:
//   [1] model double  the AIE lane in C++ (efield_aie_lane_standin.hpp) with a double FFT: rel_rms Ex, Ey < BOUND_DOUBLE
//   [2] model float   the same with a float FFT: rel_rms < BOUND_FLOAT (efield_check's bounds for today's efield_CU,
//                     to which these two are bit-identical: pl/test/efield_aie_CU_test)
//   [3] x86sim        with EFIELD_MATH_X86SIM set: the AIE graph itself (build_graph.sh x86sim: the kernels and the
//                     DSPLib FFT) in x86sim, one simulator run per pass of 128 frames a lane: rel_rms < BOUND_AIE, and
//                     every run gave 128 x 1024 floats a lane
// Meow.

#include "placer/placer.hpp"

#include "efield_aie_lane_standin.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>

using namespace sw_flat;
namespace efield = plalgo::efield;
namespace efield_aie = plalgo::efield_aie;

namespace {

constexpr double BOUND_DOUBLE = 1e-6, BOUND_FLOAT = 2e-5;
// The AIE path (DSPLib cfloat FFT, x86sim). Observed 2026-12-01: 2.2e-07 .. 2.97e-07 on mgc_fft_a, adaptec1,
// bigblue4 (REPORT_45_aie_field_math_20261201); ~10x margin. Tighter than efield_check's float-FFT bound for today's
// efield_CU (2e-5); a wiring or framing defect is order 1. Meow.
constexpr double BOUND_AIE = 3e-6;

// The 8 lanes as the x86sim graph: each pass's frames go to <dir>/pass<p>/data/in<lane>.txt, x86simulator runs the
// graph package <pkg> (FRAMES = 128 frames a lane), and the lanes' outputs come back from out<lane>.txt. Meow.
struct X86simLanes {
    hls::stream<efield_aie::FieldBeat> to[efield::LANES], from[efield::LANES];
    std::string pkg, dir;
    int runs = 0;
    long bad_runs = 0;

    void transform_waiting() {
        if (to[0].empty()) return;
        const int frames = efield::GRID / efield::LANES;
        const std::string run_dir = dir + "/pass" + std::to_string(runs++);
        if (std::system(("mkdir -p " + run_dir + "/data").c_str()) != 0) { bad_runs++; return; }
        for (int lane = 0; lane < efield::LANES; lane++) {
            if ((int)to[lane].size() != frames * efield_aie::SEND_BEATS_PER_FRAME) bad_runs++;
            FILE* out = std::fopen((run_dir + "/data/in" + std::to_string(lane) + ".txt").c_str(), "w");
            while (!to[lane].empty()) {
                const efield_aie::FieldBeat beat = to[lane].read();
                std::fprintf(out, "%d %d\n", (int32_t)(uint32_t)beat.data.range(31, 0), (int32_t)(uint32_t)beat.data.range(63, 32));
            }
            std::fclose(out);
        }
        const std::string cmd = "cd " + run_dir + " && x86simulator --pkg-dir=" + pkg + " --input-dir=" + run_dir +
                                " --output-dir=" + run_dir + "/out > sim.log 2>&1";
        if (std::system(cmd.c_str()) != 0) { std::printf("x86simulator failed: %s/sim.log\n", run_dir.c_str()); bad_runs++; }
        for (int lane = 0; lane < efield::LANES; lane++) {
            std::ifstream in(run_dir + "/out/data/out" + std::to_string(lane) + ".txt");
            std::vector<uint32_t> words;
            std::string line;
            while (std::getline(in, line)) {
                if (line.empty() || line[0] == 'T') continue;
                std::istringstream fields(line);
                long long value;
                while (fields >> value) words.push_back((uint32_t)value);
            }
            if ((int)words.size() != frames * efield::GRID) { bad_runs++; words.resize((size_t)frames * efield::GRID); }
            for (size_t i = 0; i < words.size(); i += 2) from[lane].write(efield_aie::field_beat(words[i], words[i + 1]));
        }
    }
};

X86simLanes* active_x86sim = nullptr;
void run_active_x86sim() { active_x86sim->transform_waiting(); }

void fill_rho(std::vector<pinrec::SlotBeat>& field_DDR, const std::vector<std::vector<float>>& density) {
    std::memset(field_DDR.data(), 0, field_DDR.size() * sizeof(pinrec::SlotBeat));
    std::vector<float> column_order((size_t)efield::GRID * efield::GRID);
    for (int col = 0; col < efield::GRID; col++) std::memcpy(&column_order[(size_t)col * efield::GRID], density[col].data(), efield::GRID * sizeof(float));
    fieldtile::to_tiles(column_order.data(), &field_DDR[0].v[0], efield::GRID);   // RHO in tiles, as bin_density_CU drains it. Meow.
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: efield_aie_check <config.toml> [iterations]\n"); return 2; }
    PlacerConfig cfg = read_placer_config(argv[1]);
    cfg.dump_schedule_trace = false;
    cfg.slot_order_deposit = true;
    cfg.overflow_snapshot = true;
    cfg.fixed_base_exact = true;
    cfg.deposit_fixed = true;
    cfg.bin_index_multiply = true;
    cfg.bins_per_row = efield::GRID;
    cfg.grid_row_cap = false;
    Placer p;
    p.setup(cfg);
    const std::string tag = p.design.name + " (grid " + std::to_string(p.bins) + ")";
    if (p.bins != efield::GRID) { printf("FAIL %s: efield_aie_CU is built for grid %d\n", tag.c_str(), efield::GRID); return 1; }
    p.run_until(argc > 2 ? atoi(argv[2]) : 30);

    std::vector<std::vector<float>> density(p.bins, std::vector<float>(p.bins));
    p.deposit_fixed_point(density);
    std::vector<std::vector<float>> golden_input = density;
    p.field_solve(golden_input);
    std::vector<float> golden_ex(p.efield.size()), golden_ey(p.efield.size());
    for (size_t bin = 0; bin < p.efield.size(); bin++) { golden_ex[bin] = p.efield[bin].x; golden_ey[bin] = p.efield[bin].y; }

    const float n = (float)efield::GRID;
    const float forward_scale = cfg.dct_normalize ? 1.0f / (n * n) : 1.0f;
    std::vector<pinrec::SlotBeat> field_DDR((size_t)efield::NUM_REGIONS * efield::MATRIX_BEATS);
    bool ok = true;
    auto judge = [&](const char* what, int index, double bound) {
        const double rr_x = efield_test::rel_rms(field_DDR, efield::EX, golden_ex);
        const double rr_y = efield_test::rel_rms(field_DDR, efield::EY, golden_ey);
        const bool field_ok = rr_x < bound && rr_y < bound;
        printf("%s [%d] %s %s: rel_rms Ex %.3e  Ey %.3e  (bound %.0e)\n", field_ok ? "ok  " : "FAIL", index, tag.c_str(),
               what, rr_x, rr_y, bound);
        ok &= field_ok;
    };

    for (int precision = 0; precision < 2; precision++) {
        fill_rho(field_DDR, density);
        efield_test::AieLaneStandin standin;
        standin.in_double = (precision == 0);
        efield_test::run_efield_aie(field_DDR, forward_scale, standin);
        judge(precision == 0 ? "model, double FFT" : "model, float FFT ", 1 + precision, precision == 0 ? BOUND_DOUBLE : BOUND_FLOAT);
        bool frames_ok = true;
        for (int lane = 0; lane < efield::LANES; lane++)
            frames_ok &= standin.frames[lane] == (long)efield::NUM_PASSES * efield::GRID / efield::LANES;
        if (!frames_ok || standin.leftover_beats() || standin.protocol_errors || standin.header_errors) {
            printf("FAIL %s: frames lane0 %ld, leftover %ld, keep/last errors %ld, header errors %ld\n", tag.c_str(),
                   standin.frames[0], standin.leftover_beats(), standin.protocol_errors, standin.header_errors);
            ok = false;
        }
    }

    if (const char* x86sim_dir = std::getenv("EFIELD_MATH_X86SIM")) {
        fill_rho(field_DDR, density);
        X86simLanes lanes;
        lanes.pkg = std::string(x86sim_dir) + "/Work";
        lanes.dir = std::string(x86sim_dir) + "/runs_" + std::to_string(getpid());
        active_x86sim = &lanes;
        efield_aie::aie_standin = run_active_x86sim;
        auto& s = lanes;
        plalgo::efield_aie_CU(field_DDR.data(), field_DDR.data(), field_DDR.data(), field_DDR.data(), forward_scale,
                              s.to[0], s.to[1], s.to[2], s.to[3], s.to[4], s.to[5], s.to[6], s.to[7],
                              s.from[0], s.from[1], s.from[2], s.from[3], s.from[4], s.from[5], s.from[6], s.from[7]);
        efield_aie::aie_standin = nullptr;
        judge("x86sim AIE graph ", 3, BOUND_AIE);
        if (lanes.runs != efield::NUM_PASSES || lanes.bad_runs) {
            printf("FAIL %s: %d x86sim runs (want %d), %ld bad\n", tag.c_str(), lanes.runs, efield::NUM_PASSES, lanes.bad_runs);
            ok = false;
        }
    }
    printf("%s %s\n", ok ? "PASS" : "FAIL", tag.c_str());
    return ok ? 0 : 1;
}
