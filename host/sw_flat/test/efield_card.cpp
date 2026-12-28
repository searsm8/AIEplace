// efield_card -- efield_CU (pl/src/modules/efield_CU.hpp) with its 8-lane AIE FFT graph (pl/synth/efield_card) on a
// VCK5000, on synthetic rho at grid 1024: the card twin of geert_card.cpp, same maps, same verdicts, so the two field
// solves compare on equal terms (#45). Built with -DEFIELD_XRT it launches the xclbin; built without, the "device"
// is efield_CU in g++ with a float FFT standing in for the AIE, which checks this host offline.
//
//   efield_card [<xclbin>] [runs=3]          XRT_DEVICE_BDF picks the card (default 0000:c1:00.1)
//
// Two maps (field_solve_reference.hpp: noise, placement-like), each launched `runs` times without reloading,
// every launch refilling field_DDR (NaN, then rho). Each launch is a verdict:
//   [1] model   every region (rho, scratch, Ex, Ey) vs efield_CU in g++ with a double FFT: rel_rms < BOUND_CARD and
//               no NaN. Scratch ends holding pass 5's output, so a wrong pass 5 shows there first.
//   [2] golden  Ex, Ey vs field_solve_reference (sw_only's own DCT.cpp): rel_rms < BOUND_CARD
//   [3] done    the kernel finished within LAUNCH_TIMEOUT, 10 s or EFIELD_TIMEOUT_S
//   [4] bench   LOOP_S > 0 only: back-to-back launches, then an idle window, for runtime and energy (card_bench.hpp)
// Meow.

#include "efield_aie_standin.hpp"
#include "field_solve_reference.hpp"
#include "card_bench.hpp"
#ifdef EFIELD_AIE
// -DEFIELD_AIE: efield_aie_CU (the PL moves data, aie/efield_math does the math) instead of efield_CU, same verdicts.
// The model stays efield_CU in g++: efield_aie_CU with its lane model is bit-identical to it (efield_aie_CU_test). Meow.
#include "efield_aie_lane_standin.hpp"
#define EFIELD_KERNEL "efield_aie_CU_top:{efield_aie_CU_top_1}"
#else
#define EFIELD_KERNEL "efield_CU_top:{efield_CU_top_1}"
#endif

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#ifdef EFIELD_XRT
#include "xrt/xrt_bo.h"
#include "xrt/xrt_device.h"
#include "xrt/xrt_kernel.h"
#endif

namespace {

using plalgo::efield::GRID;
using plalgo::efield::MATRIX_BEATS;
using plalgo::efield::NUM_REGIONS;
using Memory = std::vector<pinrec::SlotBeat>;

// Same bound and reasoning as geert_card: a float FFT stand-in sits ~1e-6 from the double one (efield_CU_test), a
// wiring or framing defect is order 1. Meow.
constexpr double BOUND_CARD = 1e-4;
const std::chrono::seconds LAUNCH_TIMEOUT(std::getenv("EFIELD_TIMEOUT_S") ? atoi(std::getenv("EFIELD_TIMEOUT_S")) : 10);
const char* const REGION_NAMES[NUM_REGIONS] = {"rho", "scratch", "field_x", "field_y"};
constexpr size_t REGION_FLOATS = (size_t)GRID * GRID;

struct Error { double rel_rms; size_t non_finite; };

double ms_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

Error compare(const float* got, const float* want, size_t count) {
    double err = 0, norm = 0;
    size_t non_finite = 0;
    for (size_t i = 0; i < count; i++) {
        if (!std::isfinite(got[i])) { non_finite++; continue; }
        const double diff = (double)got[i] - want[i];
        err += diff * diff;
        norm += (double)want[i] * want[i];
    }
    return {norm > 0 ? std::sqrt(err / norm) : std::sqrt(err), non_finite};
}

const float* region(const Memory& memory, int index) { return &memory[(size_t)index * MATRIX_BEATS].v[0]; }

Memory fresh_memory(const std::vector<std::vector<float>>& rho) {
    Memory memory((size_t)NUM_REGIONS * MATRIX_BEATS);
    float* all = &memory[0].v[0];
    std::fill(all, all + memory.size() * pinrec::LANES, std::numeric_limits<float>::quiet_NaN());
    std::vector<float> column_order((size_t)GRID * GRID);
    for (int c = 0; c < GRID; c++) std::memcpy(&column_order[(size_t)c * GRID], rho[c].data(), GRID * sizeof(float));
    fieldtile::to_tiles(column_order.data(), all, GRID);   // RHO in tiles, as bin_density_CU drains it. Meow.
    return memory;
}

#ifdef EFIELD_XRT
struct Device {
    xrt::device device;
    xrt::uuid uuid;
    xrt::kernel kernel;
    xrt::bo bo;
    Device(const std::string& bdf, const std::string& xclbin)
        : device(bdf), uuid(device.load_xclbin(xclbin)), kernel(device, uuid, EFIELD_KERNEL),
          bo(device, (size_t)NUM_REGIONS * MATRIX_BEATS * sizeof(pinrec::SlotBeat), xrt::bo::flags::normal,
             kernel.group_id(0)) {}

    double copy_to_card_ms = 0, copy_from_card_ms = 0;

    // Returns false if the kernel did not finish; ms gets the start-to-done time. Meow.
    bool launch(Memory& memory, float forward_scale, double& ms) {
        const auto copy_start = std::chrono::steady_clock::now();
        bo.write(memory.data());
        bo.sync(XCL_BO_SYNC_BO_TO_DEVICE);
        copy_to_card_ms = ms_since(copy_start);
        const bool done = launch_resident(forward_scale, ms);
        const auto copy_back_start = std::chrono::steady_clock::now();
        bo.sync(XCL_BO_SYNC_BO_FROM_DEVICE);
        bo.read(memory.data());
        copy_from_card_ms = ms_since(copy_back_start);
        return done;
    }

    // The kernel alone, on whatever is in the buffer on the card. Meow.
    bool launch_resident(float forward_scale, double& ms) {
        xrt::run run(kernel);
        for (int port = 0; port < 4; port++) run.set_arg(port, bo);   // field_rd0, field_rd1, field_wr0, field_wr1. Meow.
        run.set_arg(4, forward_scale);
        const auto start = std::chrono::steady_clock::now();
        run.start();
        const ert_cmd_state state = run.wait(std::chrono::duration_cast<std::chrono::milliseconds>(LAUNCH_TIMEOUT));
        ms = ms_since(start);
        return state == ERT_CMD_STATE_COMPLETED;
    }
};
#else
struct Device {
    double copy_to_card_ms = 0, copy_from_card_ms = 0;
    Memory resident;

    bool launch(Memory& memory, float forward_scale, double& ms) {
        resident = memory;
#ifdef EFIELD_AIE
        efield_test::AieLaneStandin standin;
        standin.in_double = false;
        const auto start = std::chrono::steady_clock::now();
        efield_test::run_efield_aie(memory, forward_scale, standin);
#else
        efield_test::AieStandin standin;
        standin.in_double = false;
        const auto start = std::chrono::steady_clock::now();
        efield_test::run_efield(memory, forward_scale, standin);
#endif
        ms = ms_since(start);
        const bool ok = standin.leftover_beats() == 0 && standin.protocol_errors == 0;
        if (!ok) printf("FAIL stand-in streams: leftover %ld, protocol errors %ld\n", standin.leftover_beats(),
                        standin.protocol_errors);
        return ok;
    }

    bool launch_resident(float forward_scale, double& ms) {
        Memory memory = resident;
        return launch(memory, forward_scale, ms);
    }
};
#endif

} // namespace

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
#ifdef EFIELD_XRT
    if (argc < 2) { fprintf(stderr, "usage: efield_card <xclbin> [runs=3]\n"); return 2; }
    const char* bdf_env = std::getenv("XRT_DEVICE_BDF");
    const std::string bdf = bdf_env ? bdf_env : "0000:c1:00.1";
    printf("loading %s on %s\n", argv[1], bdf.c_str());
    Device device(bdf, argv[1]);
    const int runs = argc > 2 ? atoi(argv[2]) : 3;
    const char* backend = std::getenv("XCL_EMULATION_MODE") ? std::getenv("XCL_EMULATION_MODE") : "card";
#else
    Device device;
    const int runs = argc > 2 ? atoi(argv[2]) : 1;
    const char* backend = "g++ float stand-in";
#endif
    printf("device: %s, %d launch(es) per map, bound %.0e\n", backend, runs, BOUND_CARD);
    const float forward_scale = 1.0f / ((float)GRID * GRID);   // as efield_CU_test: dct_normalize's 1/N per DCT

    bool ok = true;
    for (int kind = 0; kind < 2; kind++) {
        const char* map = kind == 0 ? "noise" : "placement-like";
        const auto rho = field_reference::synthetic_rho(kind);
        std::vector<float> golden_ex, golden_ey;
        field_reference::field_solve_reference(rho, golden_ex, golden_ey);
        Memory model = fresh_memory(rho);
        efield_test::AieStandin model_standin;
        efield_test::run_efield(model, forward_scale, model_standin);

        for (int launch = 0; launch < runs; launch++) {
            Memory memory = fresh_memory(rho);
            double ms = 0;
            const bool done = device.launch(memory, forward_scale, ms);
            printf("%s [3] %s launch %d: %s in %.3f ms\n", done ? "ok  " : "FAIL", map, launch,
                   done ? "done" : "NOT DONE (timeout)", ms);
            ok &= done;
            if (!done) {
                // How far a hung kernel got: DDR was NaN before the launch, so finite floats are what it wrote. Meow.
                for (int index = 0; index < NUM_REGIONS; index++) {
                    const float* got = region(memory, index);
                    size_t finite = 0, first_nan = REGION_FLOATS;
                    for (size_t i = 0; i < REGION_FLOATS; i++) {
                        if (std::isfinite(got[i])) finite++;
                        else if (first_nan == REGION_FLOATS) first_nan = i;
                    }
                    printf("[info] %s launch %d %-8s finite %zu of %zu, first non-finite at %zu (tile %zu)\n", map,
                           launch, REGION_NAMES[index], finite, REGION_FLOATS, first_nan,
                           first_nan / (fieldtile::TILE * fieldtile::TILE));
                }
                return 1;   // later launches would queue behind the hung one. Meow.
            }

            for (int index = 0; index < NUM_REGIONS; index++) {
                const Error e = compare(region(memory, index), region(model, index), REGION_FLOATS);
                const bool region_ok = e.rel_rms < BOUND_CARD && e.non_finite == 0;
                printf("%s [1] %s launch %d %-8s vs model: rel_rms %.3e, non-finite %zu\n", region_ok ? "ok  " : "FAIL",
                       map, launch, REGION_NAMES[index], e.rel_rms, e.non_finite);
                ok &= region_ok;
            }
            std::vector<float> got_ex(REGION_FLOATS), got_ey(REGION_FLOATS);   // EX, EY are tiles; the reference is not. Meow.
            fieldtile::from_tiles(region(memory, plalgo::efield::EX), got_ex.data(), GRID);
            fieldtile::from_tiles(region(memory, plalgo::efield::EY), got_ey.data(), GRID);
            const Error ex = compare(got_ex.data(), golden_ex.data(), REGION_FLOATS);
            const Error ey = compare(got_ey.data(), golden_ey.data(), REGION_FLOATS);
            const bool golden_ok = ex.rel_rms < BOUND_CARD && ey.rel_rms < BOUND_CARD && ex.non_finite + ey.non_finite == 0;
            printf("%s [2] %s launch %d field vs field_solve_reference: rel_rms Ex %.3e  Ey %.3e\n",
                   golden_ok ? "ok  " : "FAIL", map, launch, ex.rel_rms, ey.rel_rms);
            ok &= golden_ok;
        }
    }
    ok = ok && card_bench::run([&](double& ms) { return device.launch_resident(forward_scale, ms); },
                               device.copy_to_card_ms, device.copy_from_card_ms);
    printf("%s efield_card (%s)\n", ok ? "PASS" : "FAIL", backend);
    return ok ? 0 : 1;
}
