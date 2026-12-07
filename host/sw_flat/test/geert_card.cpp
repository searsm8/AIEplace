// geert_card -- Geert's 96-lane field solve (origin/geert: AIE v2 graph + PL v4_density_accelerator_96lanes) on a
// VCK5000, on synthetic rho at grid 1024. Built with -DGEERT_XRT it launches his xclbin; built without, the "device"
// is his PL code in g++ with a float FFT standing in for the AIE, which checks this host offline.
//
//   geert_card [<xclbin>] [runs=3]          XRT_DEVICE_BDF picks the card (default 0000:c1:00.1)
//
// Two maps (field_solve_reference.hpp: noise, placement-like), each launched `runs` times without reloading the
// xclbin, every launch refilling the whole buffer (NaN, then rho). Each launch is a verdict:
//   [1] model   every region (input, tmp, freq without DC, potential, Ex, Ey) vs his PL code in g++ with a double
//               FFT (geert_model.hpp): rel_rms < BOUND_CARD and no NaN. A wrong pass shows up in its region first.
//   [2] golden  Ex, Ey x EXPECTED_SCALE vs field_solve_reference (sw_only's own DCT.cpp): rel_rms < BOUND_CARD
//   [3] done    the kernel finished within LAUNCH_TIMEOUT, 10 s or GEERT_TIMEOUT_S (it hangs if frames do not come
//               back from the AIE)
//   [4] bench   LOOP_S > 0 only: back-to-back launches, then an idle window, for runtime and energy (card_bench.hpp)
// Meow.

#include "geert_model.hpp"
#include "field_solve_reference.hpp"
#include "card_bench.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

#ifdef GEERT_XRT
#include "xrt/xrt_bo.h"
#include "xrt/xrt_device.h"
#include "xrt/xrt_graph.h"
#include "xrt/xrt_kernel.h"

#include <memory>
#endif

namespace {

using geert_model::N;
using geert_model::NUM_REGIONS;
using geert_model::REGION_FLOATS;

// The AIE FFT is cfloat; a float FFT stand-in sits at ~2e-7 of the double one (geert_field_check). A wiring, framing
// or per-frame-drift defect is order 1 (the 2026-11-02 first-frame failure read 1.4), so 1e-4 keeps wide margin on
// both sides. Meow.
constexpr double BOUND_CARD = 1e-4;
constexpr double EXPECTED_SCALE = 0.25;   // golden = his / 4 (REPORT_45_geert_field_check_20261120.md)
// The card needs milliseconds; GEERT_TIMEOUT_S raises it for sw_emu. Meow.
const std::chrono::seconds LAUNCH_TIMEOUT(std::getenv("GEERT_TIMEOUT_S") ? atoi(std::getenv("GEERT_TIMEOUT_S")) : 10);
const char* const REGION_NAMES[NUM_REGIONS] = {"input", "tmp", "freq_no_dc", "potential", "field_x", "field_y"};

struct Error { double rel_rms; size_t non_finite; };

double ms_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

Error compare(const float* got, const float* want, size_t count, double scale = 1.0) {
    double err = 0, norm = 0;
    size_t non_finite = 0;
    for (size_t i = 0; i < count; i++) {
        if (!std::isfinite(got[i])) { non_finite++; continue; }
        const double diff = scale * got[i] - want[i];
        err += diff * diff;
        norm += (double)want[i] * want[i];
    }
    return {norm > 0 ? std::sqrt(err / norm) : std::sqrt(err), non_finite};
}

std::vector<float> fresh_memory(const std::vector<std::vector<float>>& rho) {
    std::vector<float> memory(NUM_REGIONS * REGION_FLOATS, std::numeric_limits<float>::quiet_NaN());
    for (int r = 0; r < N; r++)
        for (int c = 0; c < N; c++) memory[(size_t)r * N + c] = rho[c][r];
    return memory;
}

#ifdef GEERT_XRT
struct Device {
    xrt::device device;
    xrt::uuid uuid;
    xrt::kernel kernel;
    xrt::bo bo;
    std::unique_ptr<xrt::graph> graph;
    Device(const std::string& bdf, const std::string& xclbin)
        : device(bdf), uuid(device.load_xclbin(xclbin)),
          kernel(device, uuid, "density_accelerator:{density_accelerator_0}"),
          bo(device, NUM_REGIONS * REGION_FLOATS * sizeof(float), xrt::bo::flags::normal, kernel.group_id(0)) {
        // On the card his graph runs from load and the host leaves it alone, as his own host does. x86sim (sw_emu)
        // only runs a graph the host starts, so start it there, forever (run(0)). Meow.
        if (std::getenv("XCL_EMULATION_MODE")) {
            graph = std::make_unique<xrt::graph>(device, uuid, "aieplace");
            graph->run(0);
        }
    }

    double copy_to_card_ms = 0, copy_from_card_ms = 0;

    // Returns false if the kernel did not finish; ms gets the start-to-done time. Meow.
    bool launch(std::vector<float>& memory, double& ms) {
        const auto copy_start = std::chrono::steady_clock::now();
        bo.write(memory.data());
        bo.sync(XCL_BO_SYNC_BO_TO_DEVICE);
        copy_to_card_ms = ms_since(copy_start);
        if (!launch_resident(ms)) return false;
        const auto copy_back_start = std::chrono::steady_clock::now();
        bo.sync(XCL_BO_SYNC_BO_FROM_DEVICE);
        bo.read(memory.data());
        copy_from_card_ms = ms_since(copy_back_start);
        return true;
    }

    // The kernel alone, on whatever is in the buffer on the card. Meow.
    bool launch_resident(double& ms) {
        xrt::run run(kernel);
        for (int arg = 0; arg < 12; arg++) run.set_arg(arg, bo);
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
    std::vector<float> resident;

    bool launch(std::vector<float>& memory, double& ms) {
        resident = memory;
        const auto start = std::chrono::steady_clock::now();
        const geert_model::StreamCheck streams = geert_model::run(memory, false);
        ms = ms_since(start);
        if (!streams.ok) printf("FAIL stand-in streams: frames lane0 %ld, leftover %ld, protocol errors %ld\n",
                                streams.frames_lane0, streams.leftover, streams.protocol_errors);
        return streams.ok;
    }

    bool launch_resident(double& ms) {
        std::vector<float> memory = resident;
        return launch(memory, ms);
    }
};
#endif

} // namespace

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
#ifdef GEERT_XRT
    if (argc < 2) { fprintf(stderr, "usage: geert_card <xclbin> [runs=3]\n"); return 2; }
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

    bool ok = true;
    for (int kind = 0; kind < 2; kind++) {
        const char* map = kind == 0 ? "noise" : "placement-like";
        const auto rho = field_reference::synthetic_rho(kind);
        std::vector<float> golden_ex, golden_ey;
        field_reference::field_solve_reference(rho, golden_ex, golden_ey);
        std::vector<float> model = fresh_memory(rho);
        if (!geert_model::run(model, true).ok) { printf("FAIL %s: g++ model's own streams\n", map); return 1; }

        for (int launch = 0; launch < runs; launch++) {
            std::vector<float> memory = fresh_memory(rho);
            double ms = 0;
            const bool done = device.launch(memory, ms);
            printf("%s [3] %s launch %d: %s in %.3f ms\n", done ? "ok  " : "FAIL", map, launch,
                   done ? "done" : "NOT DONE (timeout)", ms);
            ok &= done;
            if (!done) continue;

            for (int region = 0; region < NUM_REGIONS; region++) {
                const Error e = compare(&memory[region * REGION_FLOATS], &model[region * REGION_FLOATS], REGION_FLOATS);
                const bool region_ok = e.rel_rms < BOUND_CARD && e.non_finite == 0;
                printf("%s [1] %s launch %d %-10s vs model: rel_rms %.3e, non-finite %zu\n", region_ok ? "ok  " : "FAIL",
                       map, launch, REGION_NAMES[region], e.rel_rms, e.non_finite);
                ok &= region_ok;
            }
            // His FIELD_X/Y[r][c] is the golden's efield[c * N + r]. Meow.
            std::vector<float> got_ex(REGION_FLOATS), got_ey(REGION_FLOATS);
            for (int r = 0; r < N; r++)
                for (int c = 0; c < N; c++) {
                    got_ex[(size_t)c * N + r] = memory[4 * REGION_FLOATS + (size_t)r * N + c];
                    got_ey[(size_t)c * N + r] = memory[5 * REGION_FLOATS + (size_t)r * N + c];
                }
            const Error ex = compare(got_ex.data(), golden_ex.data(), REGION_FLOATS, EXPECTED_SCALE);
            const Error ey = compare(got_ey.data(), golden_ey.data(), REGION_FLOATS, EXPECTED_SCALE);
            const bool golden_ok = ex.rel_rms < BOUND_CARD && ey.rel_rms < BOUND_CARD && ex.non_finite + ey.non_finite == 0;
            printf("%s [2] %s launch %d field x %.2f vs field_solve_reference: rel_rms Ex %.3e  Ey %.3e\n",
                   golden_ok ? "ok  " : "FAIL", map, launch, EXPECTED_SCALE, ex.rel_rms, ey.rel_rms);
            ok &= golden_ok;
        }
    }
    ok = ok && card_bench::run([&](double& ms) { return device.launch_resident(ms); }, device.copy_to_card_ms,
                               device.copy_from_card_ms);
    printf("%s geert_card (%s)\n", ok ? "PASS" : "FAIL", backend);
    return ok ? 0 : 1;
}
