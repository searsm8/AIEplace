// efield_aie_CU_test -- tier 1 for pl/src/modules/efield_aie_CU.hpp: the field solve with the PL only moving data and
// the AIE lane's math (aie/efield_math) in software (efield_aie_lane_standin.hpp, efield_aie_model.hpp). Checks,
// each a verdict:
//   [1] same     EX, EY and SCRATCH bit-identical to today's efield_CU with its stand-in, same FFT (double, then float),
//                on two synthetic rho maps: the move changes no operation, only where it runs
//   [2] field    Ex, Ey vs field_solve_reference, as efield_CU_test's [2] and [3] bounds
//   [3] protocol every lane carried 6 x 128 frames of 513 beats, each header the pass's transform and scale and the
//                frame's row, TKEEP all ones, TLAST 0, nothing left on any stream
// The AIE kernels themselves against efield_aie_model are aie/efield_math/test/kernel_check (x86sim). Meow.

#include "efield_aie_lane_standin.hpp"

#include "field_solve_reference.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

using namespace plalgo;
using field_reference::field_solve_reference;
using field_reference::synthetic_rho;

namespace {

// efield_CU_test's bounds: the field path is the same arithmetic, so the same observed values hold. Meow.
constexpr double BOUND_DOUBLE = 1e-6, BOUND_FLOAT = 2e-5;

int failures = 0;
void verdict(bool ok, const char* what) {
    if (!ok) { std::printf("FAIL %s\n", what); failures++; }
}

void load_rho(std::vector<pinrec::SlotBeat>& field_DDR, const std::vector<std::vector<float>>& rho) {
    std::memset(field_DDR.data(), 0, field_DDR.size() * sizeof(pinrec::SlotBeat));
    std::vector<float> column_order((size_t)efield::GRID * efield::GRID);
    for (int c = 0; c < efield::GRID; c++) std::memcpy(&column_order[(size_t)c * efield::GRID], rho[c].data(), efield::GRID * sizeof(float));
    fieldtile::to_tiles(column_order.data(), &field_DDR[0].v[0], efield::GRID);   // RHO in tiles, as bin_density_CU drains it. Meow.
}

long differing_words(const std::vector<pinrec::SlotBeat>& a, const std::vector<pinrec::SlotBeat>& b, int region) {
    const size_t begin = (size_t)region * efield::MATRIX_BEATS, end = begin + efield::MATRIX_BEATS;
    long differ = 0;
    for (size_t i = begin; i < end; i++)
        for (int j = 0; j < pinrec::LANES; j++) differ += std::memcmp(&a[i].v[j], &b[i].v[j], sizeof(float)) != 0;
    return differ;
}

} // namespace

int main() {
    const float forward_scale = 1.0f / ((float)efield::GRID * efield::GRID);
    const size_t field_beats = (size_t)efield::NUM_REGIONS * efield::MATRIX_BEATS;
    std::vector<pinrec::SlotBeat> today_DDR(field_beats), moved_DDR(field_beats);
    for (int kind = 0; kind < 2; kind++) {
        const auto rho = synthetic_rho(kind);
        std::vector<float> ex, ey;
        field_solve_reference(rho, ex, ey);
        for (int precision = 0; precision < 2; precision++) {
            const char* fft = precision == 0 ? "double" : "float ";
            load_rho(today_DDR, rho);
            efield_test::AieStandin today;
            today.in_double = (precision == 0);
            efield_test::run_efield(today_DDR, forward_scale, today);

            load_rho(moved_DDR, rho);
            efield_test::AieLaneStandin moved;
            moved.in_double = (precision == 0);
            efield_test::run_efield_aie(moved_DDR, forward_scale, moved);

            const long differ = differing_words(today_DDR, moved_DDR, efield::EX) + differing_words(today_DDR, moved_DDR, efield::EY)
                              + differing_words(today_DDR, moved_DDR, efield::SCRATCH);
            std::printf("[1] rho %s, %s FFT: %ld words of EX, EY, SCRATCH differ from efield_CU\n",
                        kind == 0 ? "noise    " : "placement", fft, differ);
            verdict(differ == 0, "[1] efield_aie_CU differs from efield_CU");

            const double rr_x = efield_test::rel_rms(moved_DDR, efield::EX, ex), rr_y = efield_test::rel_rms(moved_DDR, efield::EY, ey);
            const double bound = precision == 0 ? BOUND_DOUBLE : BOUND_FLOAT;
            std::printf("[2] rho %s, %s FFT: rel_rms Ex %.3e  Ey %.3e  (bound %.0e)\n", kind == 0 ? "noise    " : "placement",
                        fft, rr_x, rr_y, bound);
            verdict(rr_x < bound && rr_y < bound, "[2] field vs reference");

            bool frames_ok = true;
            for (int lane = 0; lane < efield::LANES; lane++)
                frames_ok &= moved.frames[lane] == (long)efield::NUM_PASSES * efield::GRID / efield::LANES;
            const long leftover = moved.leftover_beats();
            if (!frames_ok || leftover || moved.protocol_errors || moved.header_errors)
                std::printf("[3] frames lane0 %ld, leftover beats %ld, keep/last errors %ld, header errors %ld\n",
                            moved.frames[0], leftover, moved.protocol_errors, moved.header_errors);
            verdict(frames_ok && !leftover && !moved.protocol_errors && !moved.header_errors, "[3] stream protocol");
        }
    }
    if (failures) { std::printf("FAIL: %d check(s)\n", failures); return 1; }
    std::printf("PASS efield_aie_CU\n");
    return 0;
}
