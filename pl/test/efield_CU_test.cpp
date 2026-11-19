// efield_CU_test -- tier 1 for pl/src/modules/efield_CU.hpp: the field solve on the PL, the AIE FFT replaced by
// a software FFT (efield_aie_standin.hpp). Checks, each a verdict:
//   [1] ROMs     every twiddle / omega table entry equals the golden's expression rounded to float, bit for bit
//   [2] field    Ex and Ey vs field_solve's sequence of sw_only's own DCT_fft / IDCT_fft / IDXST_fft (DCT.cpp, the
//                golden's 1D transforms, linked), double FFT stand-in, on two synthetic rho maps: rel_rms < BOUND_DOUBLE
//   [3] float    the same with a float FFT stand-in (what a cfloat AIE roughly adds): rel_rms < BOUND_FLOAT
//   [4] protocol every lane carried 6 x 128 frames, TKEEP all ones, TLAST 0, nothing left on any stream
// Real designs against Placer::field_solve itself are host/sw_flat's `make check-efield`. The code mutants (twiddle
// sign, IDXST sign flip, transpose offset) are efield_mutants.sh, which rebuilds this harness on each and expects a
// FAIL. Meow.

#include "efield_aie_standin.hpp"

#include "DCT.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

using namespace plalgo;
using efield_test::AieStandin;

namespace {

// Observed 2026-11-19, double stand-in: 7.0e-08 .. 1.08e-07; the bound keeps ~10x margin. A genuine defect is
// order 1 or more (the three mutants read 0.48 .. 780). Meow.
constexpr double BOUND_DOUBLE = 1e-6;
// Float stand-in, observed 2026-11-19: 2.2e-07 .. 1.67e-06 (the FFT's own float rounding); ~10x margin. Meow.
constexpr double BOUND_FLOAT  = 2e-5;

int failures = 0;
void verdict(bool ok, const char* what) {
    if (!ok) { std::printf("FAIL %s\n", what); failures++; }
}

bool same_bits(float a, float b) { return std::memcmp(&a, &b, sizeof a) == 0; }

// field_solve (host/sw_flat/placer/density.cpp), the same calls in the same order, on density[col][row]. Meow.
void field_solve_reference(std::vector<std::vector<float>> density, std::vector<float>& ex, std::vector<float>& ey) {
    const int n = efield::GRID;
    std::vector<std::vector<float>> temp(n, std::vector<float>(n)), a_uv(n, std::vector<float>(n));
    for (int r = 0; r < n; r++) AIEplace::DCT_fft(density[r].data(), temp[r].data(), n, true);
    temp = AIEplace::transpose(temp);
    for (int c = 0; c < n; c++) AIEplace::DCT_fft(temp[c].data(), a_uv[c].data(), n, true);
    a_uv = AIEplace::transpose(a_uv);
    std::vector<std::vector<float>> Ex(n, std::vector<float>(n)), Ey(n, std::vector<float>(n));
    for (int u = 0; u < n; u++)
        for (int v = 0; v < n; v++) {
            if (u == 0 && v == 0) continue;
            float w_u = 2 * M_PI * u / n;
            float w_v = 2 * M_PI * v / n;
            float denom = w_u * w_u + w_v * w_v;
            Ex[u][v] = a_uv[u][v] * w_u / denom;
            Ey[u][v] = a_uv[u][v] * w_v / denom;
        }
    for (int r = 0; r < n; r++) {
        AIEplace::IDCT_fft(Ex[r].data(), Ex[r].data(), n);
        AIEplace::IDXST_fft(Ey[r].data(), Ey[r].data(), n);
    }
    Ex = AIEplace::transpose(Ex); Ey = AIEplace::transpose(Ey);
    for (int r = 0; r < n; r++) {
        AIEplace::IDXST_fft(Ex[r].data(), Ex[r].data(), n);
        AIEplace::IDCT_fft(Ey[r].data(), Ey[r].data(), n);
    }
    Ex = AIEplace::transpose(Ex); Ey = AIEplace::transpose(Ey);
    ex.resize((size_t)n * n); ey.resize((size_t)n * n);
    for (int c = 0; c < n; c++)
        for (int r = 0; r < n; r++) { ex[(size_t)c * n + r] = Ex[c][r]; ey[(size_t)c * n + r] = Ey[c][r]; }
}

// Two maps: uniform noise (every frequency excited), and placement-like (a floor plus dense blocks, a hot spot,
// an empty strip), whose spectrum is dominated by a few low frequencies, as a real rho is. Meow.
std::vector<std::vector<float>> synthetic_rho(int kind) {
    const int n = efield::GRID;
    std::mt19937 rng(20261119 + kind);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    std::vector<std::vector<float>> rho(n, std::vector<float>(n));
    for (int c = 0; c < n; c++)
        for (int r = 0; r < n; r++) {
            if (kind == 0) { rho[c][r] = uni(rng); continue; }
            float value = 0.3f + 0.2f * uni(rng);
            if (c > 100 && c < 300 && r > 600 && r < 900) value = 1.0f;          // a macro
            if ((c - 700) * (c - 700) + (r - 300) * (r - 300) < 80 * 80) value += 2.5f * uni(rng);   // a hot spot
            if (c > 900) value = 0.0f;                                           // an empty strip
            rho[c][r] = value;
        }
    return rho;
}

void load_rho(std::vector<pinrec::SlotBeat>& field_DDR, const std::vector<std::vector<float>>& rho) {
    float* dst = &field_DDR[0].v[0];
    for (int c = 0; c < efield::GRID; c++) std::memcpy(dst + (size_t)c * efield::GRID, rho[c].data(), efield::GRID * sizeof(float));
}

void check_tables() {
    const int n = efield::GRID;
    int bad = 0;
    for (int k = 0; k < n; k++) {
        const float w = 2 * M_PI * k / n;
        bad += !same_bits(twiddle_cos_ROM[k], (float)std::cos(M_PI * k / (2.0 * n)));
        bad += !same_bits(twiddle_sin_ROM[k], (float)std::sin(M_PI * k / (2.0 * n)));
        bad += !same_bits(omega_ROM[k], w);
        bad += !same_bits(omega_sq_ROM[k], w * w);
    }
    std::printf("[1] ROMs: %d of %d entries differ\n", bad, 4 * n);
    verdict(bad == 0, "[1] ROM entries differ from the golden's expressions");
}

void check_protocol(AieStandin& standin, const char* what) {
    bool frames_ok = true;
    for (int lane = 0; lane < efield::LANES; lane++)
        frames_ok &= standin.frames[lane] == (long)efield::NUM_PASSES * efield::GRID / efield::LANES;
    const long leftover = standin.leftover_beats();
    if (!frames_ok || leftover != 0 || standin.protocol_errors != 0) {
        std::printf("[4] %s: frames lane0 %ld, leftover beats %ld, keep/last errors %ld\n", what, standin.frames[0],
                    leftover, standin.protocol_errors);
        verdict(false, "[4] stream protocol");
    }
}

} // namespace

int main() {
    check_tables();
    const float forward_scale = 1.0f / ((float)efield::GRID * efield::GRID);   // dct_normalize: 1/N per forward DCT
    std::vector<pinrec::SlotBeat> field_DDR((size_t)efield::NUM_REGIONS * efield::MATRIX_BEATS);
    for (int kind = 0; kind < 2; kind++) {
        const auto rho = synthetic_rho(kind);
        std::vector<float> ex, ey;
        field_solve_reference(rho, ex, ey);
        for (int precision = 0; precision < 2; precision++) {
            std::memset(field_DDR.data(), 0, field_DDR.size() * sizeof(pinrec::SlotBeat));
            load_rho(field_DDR, rho);
            AieStandin standin;
            standin.in_double = (precision == 0);
            efield_test::run_efield(field_DDR, forward_scale, standin);
            const double rr_x = efield_test::rel_rms(field_DDR, efield::EX, ex);
            const double rr_y = efield_test::rel_rms(field_DDR, efield::EY, ey);
            const double bound = precision == 0 ? BOUND_DOUBLE : BOUND_FLOAT;
            std::printf("[%d] rho %s, %s FFT stand-in: rel_rms Ex %.3e  Ey %.3e  (bound %.0e)\n", 2 + precision,
                        kind == 0 ? "noise    " : "placement", precision == 0 ? "double" : "float ", rr_x, rr_y, bound);
            verdict(rr_x < bound && rr_y < bound, precision == 0 ? "[2] field vs reference, double FFT"
                                                                 : "[3] field vs reference, float FFT");
            check_protocol(standin, precision == 0 ? "double" : "float");
        }
    }
    if (failures) { std::printf("FAIL: %d check(s)\n", failures); return 1; }
    std::printf("PASS efield_CU\n");
    return 0;
}
