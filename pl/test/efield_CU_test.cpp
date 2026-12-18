// efield_CU_test -- tier 1 for pl/src/modules/efield_CU.hpp: the field solve on the PL, the AIE FFT replaced by
// a software FFT (efield_aie_standin.hpp). Checks, each a verdict:
//   [1] ROMs     every twiddle / omega table entry equals the golden's expression rounded to float, bit for bit
//   [2] field    Ex and Ey vs field_solve's sequence of sw_only's own DCT_fft / IDCT_fft / IDXST_fft (DCT.cpp, the
//                golden's 1D transforms, linked), double FFT stand-in, on two synthetic rho maps: rel_rms < BOUND_DOUBLE
//   [3] float    the same with a float FFT stand-in (what a cfloat AIE roughly adds): rel_rms < BOUND_FLOAT
//   [4] protocol every lane carried 6 x 128 frames, TKEEP all ones, TLAST 0, nothing left on any stream
//   [5] recip    the DSP reciprocal of the scaling passes vs the float divide, every denominator: worst ulp bounded
// Real designs against Placer::field_solve itself are host/sw_flat's `make check-efield`. The code mutants (twiddle
// sign, IDXST sign flip, transpose offset) are efield_mutants.sh, which rebuilds this harness on each and expects a
// FAIL. Meow.

#include "efield_aie_standin.hpp"

#include "field_solve_reference.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

using namespace plalgo;
using efield_test::AieStandin;
using field_reference::field_solve_reference;
using field_reference::synthetic_rho;

namespace {

// Observed 2026-11-19, double stand-in: 7.0e-08 .. 1.08e-07; the bound keeps ~10x margin. A genuine defect is
// order 1 or more (the three mutants read 0.48 .. 780). Meow.
constexpr double BOUND_DOUBLE = 1e-6;
// Float stand-in, observed 2026-11-19: 2.2e-07 .. 1.67e-06 (the FFT's own float rounding); ~10x margin. Meow.
constexpr double BOUND_FLOAT  = 2e-5;
// DSP reciprocal vs the golden's divide (Mark accepted ~1 ulp, 2026-11-25). Observed 2026-11-25 over every
// denominator: worst 2 ulp (1/d), 3 ulp (n/d). The check is exhaustive and deterministic, so the bound is the
// observation itself; a lost Newton step is thousands of ulp. Meow.
constexpr int MAX_RECIP_ULP = 2, MAX_QUOTIENT_ULP = 3;

int failures = 0;
void verdict(bool ok, const char* what) {
    if (!ok) { std::printf("FAIL %s\n", what); failures++; }
}

bool same_bits(float a, float b) { return std::memcmp(&a, &b, sizeof a) == 0; }

// RHO in 32 x 32 tiles, as bin_density_CU drains it. Meow.
void load_rho(std::vector<pinrec::SlotBeat>& field_DDR, const std::vector<std::vector<float>>& rho) {
    std::vector<float> column_order((size_t)efield::GRID * efield::GRID);
    for (int c = 0; c < efield::GRID; c++) std::memcpy(&column_order[(size_t)c * efield::GRID], rho[c].data(), efield::GRID * sizeof(float));
    fieldtile::to_tiles(column_order.data(), &field_DDR[0].v[0], efield::GRID);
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

int ulps_apart(float a, float b) {
    int32_t ia, ib;
    std::memcpy(&ia, &a, sizeof a);
    std::memcpy(&ib, &b, sizeof b);
    return std::abs(ia - ib);   // both positive here, so the bit patterns are ordered like the values. Meow.
}

// [5] efield_CU's DSP reciprocal against the golden's divide, over every denominator the scaling passes use
// (w_u^2 + w_v^2, all u, v but 0, 0): 1/d alone, and the scaled quotient n / d with n = w_u. Meow.
void check_reciprocal() {
    int worst_recip = 0, worst_quotient = 0;
    long recip_over_1 = 0, quotient_over_1 = 0;
    for (int u = 0; u < efield::GRID; u++)
        for (int v = 0; v < efield::GRID; v++) {
            if (u == 0 && v == 0) continue;
            const float d = omega_sq_ROM[u] + omega_sq_ROM[v];
            const float n = omega_ROM[u] + omega_ROM[v];   // nonzero for every u, v but 0, 0
            const float y = efield::reciprocal_dsp(d);
            const int recip_ulps = ulps_apart(y, 1.0f / d), quotient_ulps = ulps_apart(n * y, n / d);
            worst_recip = std::max(worst_recip, recip_ulps);
            worst_quotient = std::max(worst_quotient, quotient_ulps);
            recip_over_1 += recip_ulps > 1;
            quotient_over_1 += quotient_ulps > 1;
        }
    std::printf("[5] reciprocal_dsp over %d denominators: worst %d ulp (1/d), %d ulp (n/d) vs float divide; "
                "over 1 ulp: %ld (1/d), %ld (n/d)\n", efield::GRID * efield::GRID - 1, worst_recip, worst_quotient,
                recip_over_1, quotient_over_1);
    verdict(worst_recip <= MAX_RECIP_ULP && worst_quotient <= MAX_QUOTIENT_ULP, "[5] DSP reciprocal vs divide");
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
    check_reciprocal();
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
