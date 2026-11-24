// probe_card -- times the two field solves' DDR traffic alone on a VCK5000: ddr_probe (Geert's, ddr_probe.cpp) and
// efield_ddr_probe (efield_CU's, efield_ddr_probe.cpp), both in one xclbin.
//
//   probe_card <xclbin> [runs=5]     XRT_DEVICE_BDF picks the card (default 0000:c1:00.1)
//   probe_card                       offline: both kernels in g++, reads only, one launch (checks this host)
//
// Per kernel, three modes, `runs` launches each: reads + writes (the solve's traffic), reads only, writes only.
// Verdicts:
//   [1] done   every launch finished within 10 s
//   [2] reads  with writes off, every sink[pass] equals the XOR of that kernel's read pattern over the buffer,
//              computed here: the kernel really read what it was timed reading
// The times are the measurement, printed [info]. Meow.

#include <ap_int.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#ifdef PROBE_XRT
#include "xrt/xrt_bo.h"
#include "xrt/xrt_device.h"
#include "xrt/xrt_kernel.h"
#else
#include "ddr_probe.cpp"
#include "efield_ddr_probe.cpp"
#endif

namespace probe_host {   // its own namespace: offline, the kernels are in this translation unit too. Meow.

typedef ap_uint<512> ddr;

constexpr unsigned N = 1024, WORDS = 64, REGION = N * N / 16;
constexpr size_t BUFFER_WORDS = 6 * (size_t)REGION;   // Geert's 6 regions; efield_CU uses the first 4
constexpr size_t WORD_BYTES = 64;
constexpr int MAX_PASSES = 8;

constexpr unsigned GEERT_SRC[8] = {0, 1, 2, 1, 2, 1, 2, 1};
constexpr bool GEERT_DCT[8] = {true, true, false, false, false, false, false, false};
constexpr unsigned EFIELD_SRC[6] = {0, 1, 3, 1, 3, 1};

// ddr_probe's read pattern over all 6 workers, as the kernel XORs it (ddr_probe.cpp read_worker). Meow.
ddr expected_geert(const std::vector<ddr>& buffer, int pass) {
    const unsigned base = GEERT_SRC[pass] * REGION;
    ddr acc = 0;
    for (unsigned tile = 0; tile < WORDS; tile++)
        for (unsigned n = 0; n < N; n++) {
            if (GEERT_DCT[pass]) {
                const unsigned logical = n < N / 2 ? 2 * n : 2 * N - 1 - 2 * n;
                acc ^= buffer[base + logical * WORDS + tile];
            } else {
                acc ^= buffer[base + n * WORDS + tile];
                if (n != 0) {
                    const ddr mirror = buffer[base + (N - n) * WORDS + tile];
                    const ddr swapped = (mirror.range(255, 0), mirror.range(511, 256));
                    acc ^= swapped;
                }
            }
        }
    return acc;
}

// efield_ddr_probe reads every beat of the source region once. Meow.
ddr expected_efield(const std::vector<ddr>& buffer, int pass) {
    ddr acc = 0;
    for (size_t i = 0; i < REGION; i++) acc ^= buffer[EFIELD_SRC[pass] * (size_t)REGION + i];
    return acc;
}

struct Probe {
    const char* name;
    int passes;
    ddr (*expected)(const std::vector<ddr>&, int);
};
const Probe PROBES[2] = {{"Geert", 8, expected_geert}, {"efield_CU", 6, expected_efield}};

#ifdef PROBE_XRT
struct Device {
    xrt::device device;
    xrt::uuid uuid;
    xrt::kernel kernels[2];
    xrt::bo buffer, sink;
    Device(const std::string& bdf, const std::string& xclbin)
        : device(bdf), uuid(device.load_xclbin(xclbin)),
          kernels{xrt::kernel(device, uuid, "ddr_probe:{ddr_probe_1}"),
                  xrt::kernel(device, uuid, "efield_ddr_probe:{efield_ddr_probe_1}")},
          buffer(device, BUFFER_WORDS * WORD_BYTES, xrt::bo::flags::normal, kernels[0].group_id(0)),
          sink(device, MAX_PASSES * WORD_BYTES, xrt::bo::flags::normal, kernels[0].group_id(12)) {}

    bool launch(int probe, std::vector<ddr>& memory, std::vector<ddr>& sink_out, int enable, double& ms) {
        buffer.write(memory.data());
        buffer.sync(XCL_BO_SYNC_BO_TO_DEVICE);
        xrt::run run(kernels[probe]);
        const int ports = probe == 0 ? 12 : 2;   // every port on one buffer, as both hosts do. Meow.
        for (int port = 0; port < ports; port++) run.set_arg(port, buffer);
        run.set_arg(ports, sink);
        run.set_arg(ports + 1, enable);
        const auto start = std::chrono::steady_clock::now();
        run.start();
        const ert_cmd_state state = run.wait(std::chrono::milliseconds(10000));
        ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        sink.sync(XCL_BO_SYNC_BO_FROM_DEVICE);
        sink.read(sink_out.data());
        return state == ERT_CMD_STATE_COMPLETED;
    }
};
#else
struct Device {
    bool launch(int probe, std::vector<ddr>& memory, std::vector<ddr>& sink_out, int enable, double& ms) {
        const auto start = std::chrono::steady_clock::now();
        const ddr* m = memory.data();
        ddr* w = memory.data();
        if (probe == 0) ddr_probe(m, m, m, m, m, m, w, w, w, w, w, w, sink_out.data(), enable);
        else efield_ddr_probe(m, w, sink_out.data(), enable);
        ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        return true;
    }
};
#endif

int run(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
#ifdef PROBE_XRT
    if (argc < 2) { fprintf(stderr, "usage: probe_card <xclbin> [runs=5]\n"); return 2; }
    const char* bdf_env = std::getenv("XRT_DEVICE_BDF");
    const std::string bdf = bdf_env ? bdf_env : "0000:c1:00.1";
    printf("loading %s on %s\n", argv[1], bdf.c_str());
    Device device(bdf, argv[1]);
    const int runs = argc > 2 ? atoi(argv[2]) : 5;
    const std::vector<int> modes = {3, 1, 2};
#else
    Device device;
    const int runs = 1;
    const std::vector<int> modes = {1};
#endif

    std::mt19937_64 rng(45);
    std::vector<ddr> initial(BUFFER_WORDS);
    for (ddr& word : initial)
        for (int part = 0; part < 8; part++) word.range(64 * part + 63, 64 * part) = rng();

    bool ok = true;
    for (int probe = 0; probe < 2; probe++)
        for (int enable : modes) {
            const char* mode = enable == 3 ? "reads + writes" : enable == 1 ? "reads only" : "writes only";
            std::vector<double> times;
            for (int launch = 0; launch < runs; launch++) {
                std::vector<ddr> memory = initial, sink(MAX_PASSES);
                double ms = 0;
                const bool done = device.launch(probe, memory, sink, enable, ms);
                printf("%s [1] %-9s %-14s launch %d: %s in %.3f ms\n", done ? "ok  " : "FAIL", PROBES[probe].name,
                       mode, launch, done ? "done" : "NOT DONE (timeout)", ms);
                if (!done) return 1;   // later launches would queue behind it. Meow.
                times.push_back(ms);
                if (enable == 1) {
                    int wrong = 0;
                    for (int pass = 0; pass < PROBES[probe].passes; pass++)
                        wrong += sink[pass] != PROBES[probe].expected(initial, pass);
                    printf("%s [2] %-9s %-14s launch %d: %d of %d passes' read XOR wrong\n", wrong ? "FAIL" : "ok  ",
                           PROBES[probe].name, mode, launch, wrong, PROBES[probe].passes);
                    ok &= wrong == 0;
                }
            }
            std::sort(times.begin(), times.end());
            printf("[info] %-9s %-14s min %.3f ms, median %.3f ms over %d launches\n", PROBES[probe].name, mode,
                   times.front(), times[times.size() / 2], runs);
        }
    printf("%s probe_card\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

} // namespace probe_host

int main(int argc, char** argv) { return probe_host::run(argc, argv); }
