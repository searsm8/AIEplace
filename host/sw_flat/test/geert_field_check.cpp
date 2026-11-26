// geert_field_check -- Geert's 96-lane field solve (origin/geert, vck5000/pl/src/v4_density_accelerator_96lanes: his
// PL code, compiled unchanged) against sw_flat's Placer::field_solve on a real design's rho at grid 1024, the AIE FFT
// replaced by a software FFT (geert_model.hpp).
//
//   geert_field_check <config.toml> [iterations=30]
//
// His top `density_accelerator` runs as written (8 passes: 2D DCT, potential, Ex, Ey). Frames are matrix columns, so
// his M[r][c] holds the golden's density[c][r]; his FIELD_X/Y[r][c] is the golden's efield[c*N + r].
// His DCT carries no 1/N and the golden's does (dct_normalize), so the fields differ by a constant: fitted per field
// by least squares, then rel_rms after that scale. Verdicts:
//   [1] double  double FFT stand-in (his PL's own error): scaled rel_rms of Ex and Ey < BOUND_DOUBLE
//   [2] float   float FFT stand-in (roughly what a cfloat AIE adds): < BOUND_FLOAT
//   [3] scale   Ex's and Ey's fitted scales equal to 1e-4, and equal to EXPECTED_SCALE to 1e-4
//   [4] streams 8 passes x (11 or 10) frames per lane, TKEEP/TSTRB all ones, TLAST on point 1023 only, nothing left
// Meow.

#include "placer/placer.hpp"

#include "geert_model.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

using geert_model::N;
using geert_model::REGION_FLOATS;

// Observed 2026-11-20 on mgc_fft_a: scaled rel_rms 1.2e-7 (double), 1.8e-7 (float); bounds as efield_check's.
// golden = his / 4: his inverse passes are Makhoul's ifft form, (2/N) x DCT-III each, his forward DCT unnormalized,
// against the golden's 1/N per forward pass and plain inverses. A power of two, so exact to fold into his scaling. Meow.
constexpr double BOUND_DOUBLE = 1e-6;
constexpr double BOUND_FLOAT = 2e-5;
constexpr double EXPECTED_SCALE = 0.25;

struct FieldFit { double scale, rel_rms; };

// Least-squares scale s minimizing |s*got - want|, and the rel_rms left after it. Meow.
FieldFit fit(const std::vector<double>& got, const std::vector<double>& want) {
    double got_want = 0, got_got = 0, want_want = 0;
    for (size_t i = 0; i < got.size(); i++) {
        got_want += got[i] * want[i];
        got_got += got[i] * got[i];
        want_want += want[i] * want[i];
    }
    const double scale = got_want / got_got;
    double err = 0;
    for (size_t i = 0; i < got.size(); i++) err += (scale * got[i] - want[i]) * (scale * got[i] - want[i]);
    return {scale, std::sqrt(err / want_want)};
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: geert_field_check <config.toml> [iterations]\n"); return 2; }
    sw_flat::PlacerConfig cfg = sw_flat::read_placer_config(argv[1]);
    cfg.dump_schedule_trace = false;
    cfg.slot_order_deposit = true;
    cfg.overflow_snapshot = true;
    cfg.fixed_base_exact = true;
    cfg.deposit_fixed = true;
    cfg.bin_index_multiply = true;
    cfg.bins_per_row = N;
    cfg.grid_row_cap = false;
    sw_flat::Placer p;
    p.setup(cfg);
    const std::string tag = p.design.name + " (grid " + std::to_string(p.bins) + ")";
    if (p.bins != N) { printf("FAIL %s: Geert's design is built for grid %d\n", tag.c_str(), N); return 1; }
    p.run_until(argc > 2 ? atoi(argv[2]) : 30);

    std::vector<std::vector<float>> density(N, std::vector<float>(N));
    p.deposit_fixed_point(density);
    std::vector<std::vector<float>> golden_input = density;
    p.field_solve(golden_input);
    std::vector<double> golden_ex(p.efield.size()), golden_ey(p.efield.size());
    for (size_t bin = 0; bin < p.efield.size(); bin++) { golden_ex[bin] = p.efield[bin].x; golden_ey[bin] = p.efield[bin].y; }

    std::vector<float> memory(geert_model::NUM_REGIONS * REGION_FLOATS);
    bool ok = true;
    for (int precision = 0; precision < 2; precision++) {
        std::fill(memory.begin(), memory.end(), 0.0f);
        for (int r = 0; r < N; r++)
            for (int c = 0; c < N; c++) memory[(size_t)r * N + c] = density[c][r];
        const geert_model::StreamCheck streams = geert_model::run(memory, precision == 0);

        std::vector<double> got_ex(golden_ex.size()), got_ey(golden_ey.size());
        for (int r = 0; r < N; r++)
            for (int c = 0; c < N; c++) {
                got_ex[(size_t)c * N + r] = memory[4 * REGION_FLOATS + (size_t)r * N + c];
                got_ey[(size_t)c * N + r] = memory[5 * REGION_FLOATS + (size_t)r * N + c];
            }
        const FieldFit fx = fit(got_ex, golden_ex), fy = fit(got_ey, golden_ey);
        const double bound = precision == 0 ? BOUND_DOUBLE : BOUND_FLOAT;
        const bool field_ok = fx.rel_rms < bound && fy.rel_rms < bound;
        printf("%s [%d] %s %s FFT stand-in: scaled rel_rms Ex %.3e  Ey %.3e  (bound %.0e); scale Ex %.9g  Ey %.9g\n",
               field_ok ? "ok  " : "FAIL", 1 + precision, tag.c_str(), precision == 0 ? "double" : "float ",
               fx.rel_rms, fy.rel_rms, bound, fx.scale, fy.scale);
        ok &= field_ok;

        const bool scale_ok = std::fabs(fx.scale / fy.scale - 1) < 1e-4 && std::fabs(fx.scale / EXPECTED_SCALE - 1) < 1e-4;
        printf("%s [3] %s scale Ex/Ey %.9g, Ex/expected %.9g (expected %.9g)\n", scale_ok ? "ok  " : "FAIL", tag.c_str(),
               fx.scale / fy.scale, fx.scale / EXPECTED_SCALE, EXPECTED_SCALE);
        ok &= scale_ok;

        printf("%s [4] %s frames lane0 %ld lane95 %ld, leftover beats %ld, keep/strb/last errors %ld\n",
               streams.ok ? "ok  " : "FAIL", tag.c_str(), streams.frames_lane0, streams.frames_lane95, streams.leftover,
               streams.protocol_errors);
        ok &= streams.ok;
    }
    printf("%s %s\n", ok ? "PASS" : "FAIL", tag.c_str());
    return ok ? 0 : 1;
}
