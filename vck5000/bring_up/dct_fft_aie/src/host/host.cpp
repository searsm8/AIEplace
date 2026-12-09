// host.cpp -- drives the DCT-transpose <-> AIE-FFT integration test on the VCK5000.
//
//   flow:  fill mat_in (1024x1024 real) -> start AIE FFT graph (128 frames/lane) -> run the
//          PL `top` kernel (streams rows through the pool, writes the transposed transform)
//          -> read mat_out back -> assert rel_rms vs the double golden < TOL, exit 0/non-zero.
//
// The AIE FFT is single-precision cfloat, so the bar is a HARDWARE tolerance (~1e-3), not the
// ~1e-8 the software model hits. That is deliberate: a real integration failure -- a mis-wired
// lane, a dropped/duplicated beat, an endian/pack error, a graph-iteration mismatch -- shows up
// as an order-1 or structural error, not a few-percent drift. TOL catches those with margin.
//
//   usage: ./host <xclbin> [dct|idct|idxst]     (default dct)

#include <chrono>
#include <memory>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <random>

#include "xrt/xrt_device.h"
#include "xrt/xrt_kernel.h"
#include "xrt/xrt_bo.h"
#include "xrt/xrt_hw_context.h"
#include "experimental/xrt_graph.h"

#include "golden.hpp"

// Must match GRID in src/pl/formats.hpp and FFT_POINT_SIZE in src/aie/DensityFFTGraph.h.
static const int N          = 1024;
static const int FFT_LANES  = 8;
static const double TOL     = 1e-3;   // single-precision AIE FFT + PL float, whole-matrix rel_rms

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: %s <xclbin> [dct|idct|idxst]\n", argv[0]);
        return EXIT_FAILURE;
    }
    const char* xclbin_path = argv[1];
    std::string mode = (argc >= 3) ? argv[2] : "dct";
    int xform = golden::XF_DCT;
    if      (mode == "dct")   xform = golden::XF_DCT;
    else if (mode == "idct")  xform = golden::XF_IDCT;
    else if (mode == "idxst") xform = golden::XF_IDXST;
    else { std::printf("unknown transform '%s' (dct|idct|idxst)\n", mode.c_str()); return EXIT_FAILURE; }

    const size_t elems = (size_t)N * N;
    const size_t bytes = elems * sizeof(float);

    // ---- device / xclbin ----
    // find the VCK5000 card (default bdf c1:00.1)
    const char* bdf_env = std::getenv("VCK5000_BDF"); // env var to override the default BDF
    const std::string bdf = bdf_env ? bdf_env : "c1:00.1"; // default VCK5000 BDF
    xrt::device device;
    try {
        device = xrt::device(bdf);
    } catch (const std::exception& e) {
        std::printf("failed to open device at BDF %s: %s\n", bdf.c_str(), e.what());
        return EXIT_FAILURE;
    }

    // load the xclbin
    xrt::uuid uuid = device.load_xclbin(xclbin_path);
    // This shim only implements graph/kernel access through a hw_context,
    // not the legacy device+uuid constructors (those throw
    // "open_graph_handle: Operation not supported" here).
    xrt::hw_context hwctx = xrt::hw_context(device, uuid, xrt::hw_context::access_mode::exclusive);
    xrt::kernel top    = xrt::kernel(hwctx, "top");
    // XRT 2.18 on vck refuses graph handles here, so FFT_FREE_RUN trusts the graph to start at load. Meow.
    const bool free_run = std::getenv("FFT_FREE_RUN") != nullptr;
    std::unique_ptr<xrt::graph> fft;
    if (!free_run) fft = std::make_unique<xrt::graph>(hwctx, "dct_fft_graph");  // instance name from graph.cpp

    // ---- buffers: mat_in (group 0), mat_out (group 1) ----
    xrt::bo bo_in  = xrt::bo(device, bytes, top.group_id(0));
    xrt::bo bo_out = xrt::bo(device, bytes, top.group_id(1));
    float* in_map  = bo_in.map<float*>();
    float* out_map = bo_out.map<float*>();

    // ---- reproducible test matrix, and the same values in the golden's Mat form ----
    std::mt19937 rng(2024);
    std::uniform_real_distribution<float> uni(-1.0f, 1.0f);
    golden::Mat in_mat(N, golden::Vec(N));
    for (int r = 0; r < N; r++)
        for (int c = 0; c < N; c++) {
            float v = uni(rng);
            in_map[(size_t)r * N + c] = v;
            in_mat[r][c] = (double)v;
        }
    std::memset(out_map, 0, bytes);
    bo_in.sync(XCL_BO_SYNC_BO_TO_DEVICE);

    // ---- run: start the AIE FFT graph (one frame/lane per row-batch), then the PL kernel ----
    // Each graph iteration = FFT_LANES instances x 1 frame = FFT_LANES rows; N rows total.
    const auto pass_start = std::chrono::steady_clock::now();
    if (fft) fft->run(N / FFT_LANES);
    xrt::run run = top(bo_in, bo_out, xform);
    const ert_cmd_state run_state = run.wait(std::chrono::seconds(10));
    if (run_state != ERT_CMD_STATE_COMPLETED) {
        std::printf("TEST FAILED  transform=%s  kernel did not finish in 10 s (state %d)\n", mode.c_str(), (int)run_state);
        run.abort();
        return EXIT_FAILURE;
    }
    if (fft) fft->wait();
    // One field solve is 6 of these passes; this is DDR + PL + FFT together, so an upper bound on the FFT. Meow.
    const double pass_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - pass_start).count();
    std::printf("[time] one %s pass: %.3f ms wall clock (%d rows, %d lanes)\n", mode.c_str(), pass_ms, N, FFT_LANES);

    bo_out.sync(XCL_BO_SYNC_BO_FROM_DEVICE);

    // ---- verify: device output vs double golden (makhoul recipe = what the PL/AIE implement) ----
    golden::Mat gold = golden::pass_golden(in_mat, xform, /*makhoul=*/true);
    golden::Mat dev(N, golden::Vec(N));
    for (int r = 0; r < N; r++)
        for (int c = 0; c < N; c++)
            dev[r][c] = (double)out_map[(size_t)r * N + c];

    double rr = golden::rel_rms(dev, gold);
    if (rr < TOL) {
        std::printf("TEST PASSED  transform=%s  rel_rms=%.3e (tol %.1e)\n", mode.c_str(), rr, TOL);
        return EXIT_SUCCESS;
    }
    std::printf("TEST FAILED  transform=%s  rel_rms=%.3e (tol %.1e)\n", mode.c_str(), rr, TOL);
    // point at the first gross mismatch to aid debugging a wiring failure.
    for (int r = 0; r < N; r++)
        for (int c = 0; c < N; c++) {
            double d = std::fabs(dev[r][c] - gold[r][c]);
            if (d > 1e-2 * (1.0 + std::fabs(gold[r][c]))) {
                std::printf("  first big diff at [%d][%d]: dev=%.5g gold=%.5g\n", r, c, dev[r][c], gold[r][c]);
                return EXIT_FAILURE;
            }
        }
    return EXIT_FAILURE;
}
