// efield_check -- #45: pl/src/modules/efield_CU.hpp against sw_flat's Placer::field_solve on a real design's rho,
// at grid 1024, the AIE FFT replaced by a software FFT (pl/test/efield_aie_standin.hpp).
//
//   efield_check <config.toml> [iterations=30]
//
// Runs sw_flat_place to `iterations` at grid 1024 (the row cap lifted: Mark, 2026-11-19, grid 1024 for every design)
// with the device's deposit (fixed point, slot order, multiply bin index), deposits rho as compute_electric_fields
// does, then gives the same rho to Placer::field_solve (the golden, double FFTs) and to efield_CU. Checks, each a
// verdict:
//   [1] double  double FFT stand-in (the PL's own error): rel_rms of Ex and of Ey < BOUND_DOUBLE
//   [2] float   float FFT stand-in (roughly what a cfloat AIE adds): rel_rms < BOUND_FLOAT
//   [3] streams 6 x 128 frames per lane, TKEEP all ones, TLAST 0, nothing left on any stream
// The code mutants are pl/test's efield_mutants.sh. Meow.

#include "placer/placer.hpp"

#include "efield_aie_standin.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace sw_flat;
namespace efield = plalgo::efield;

namespace {

// Observed 2026-11-19 on mgc_fft_a, adaptec1, bigblue4 at 30 iterations: see REPORT_45_field_pl; ~10x margin. Meow.
constexpr double BOUND_DOUBLE = 1e-6;
constexpr double BOUND_FLOAT  = 2e-5;

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: efield_check <config.toml> [iterations]\n"); return 2; }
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
    if (p.bins != efield::GRID) { printf("FAIL %s: efield_CU is built for grid %d\n", tag.c_str(), efield::GRID); return 1; }
    p.run_until(argc > 2 ? atoi(argv[2]) : 30);

    // compute_electric_fields' deposit, then the golden on a copy (field_solve consumes its argument). Meow.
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
    for (int precision = 0; precision < 2; precision++) {
        std::memset(field_DDR.data(), 0, field_DDR.size() * sizeof(pinrec::SlotBeat));
        std::vector<float> column_order((size_t)p.bins * p.bins);
        for (int col = 0; col < p.bins; col++) std::memcpy(&column_order[(size_t)col * p.bins], density[col].data(), p.bins * sizeof(float));
        fieldtile::to_tiles(column_order.data(), &field_DDR[0].v[0], p.bins);   // RHO in tiles, as bin_density_CU drains it. Meow.
        efield_test::AieStandin standin;
        standin.in_double = (precision == 0);
        efield_test::run_efield(field_DDR, forward_scale, standin);
        const double rr_x = efield_test::rel_rms(field_DDR, efield::EX, golden_ex);
        const double rr_y = efield_test::rel_rms(field_DDR, efield::EY, golden_ey);
        const double bound = precision == 0 ? BOUND_DOUBLE : BOUND_FLOAT;
        const bool field_ok = rr_x < bound && rr_y < bound;
        printf("%s [%d] %s %s FFT stand-in: rel_rms Ex %.3e  Ey %.3e  (bound %.0e)\n", field_ok ? "ok  " : "FAIL",
               1 + precision, tag.c_str(), precision == 0 ? "double" : "float ", rr_x, rr_y, bound);
        ok &= field_ok;

        bool frames_ok = true;
        for (int lane = 0; lane < efield::LANES; lane++)
            frames_ok &= standin.frames[lane] == (long)efield::NUM_PASSES * efield::GRID / efield::LANES;
        const long leftover = standin.leftover_beats();
        const bool streams_ok = frames_ok && leftover == 0 && standin.protocol_errors == 0;
        if (!streams_ok)
            printf("FAIL [3] %s: frames lane0 %ld, leftover beats %ld, keep/last errors %ld\n", tag.c_str(),
                   standin.frames[0], leftover, standin.protocol_errors);
        ok &= streams_ok;
    }
    printf("%s %s\n", ok ? "PASS" : "FAIL", tag.c_str());
    return ok ? 0 : 1;
}
