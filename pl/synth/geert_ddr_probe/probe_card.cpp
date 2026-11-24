// probe_card -- times ddr_probe (Geert's field-solve DDR traffic alone, ddr_probe.cpp) on a VCK5000.
//
//   probe_card <xclbin> [runs=5]     XRT_DEVICE_BDF picks the card (default 0000:c1:00.1)
//   probe_card                       offline: ddr_probe in g++, reads only, one launch (checks this host)
//
// Three modes, `runs` launches each: reads + writes (his solve's traffic), reads only, writes only. Verdicts:
//   [1] done   every launch finished within 10 s
//   [2] reads  with writes off, every sink[pass] equals the XOR of his read pattern over the buffer, computed here:
//              the kernel really read what it was timed reading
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
#endif

namespace probe_host {   // its own namespace: offline, ddr_probe.cpp is in this translation unit too. Meow.

typedef ap_uint<512> ddr;


constexpr unsigned N = 1024, WORDS = 64, REGION = N * N / 16, WORKERS = 6, NUM_REGIONS = 6;
constexpr int NUM_PASSES = 8;
constexpr unsigned PASS_SRC[NUM_PASSES] = {0, 1, 2, 1, 2, 1, 2, 1};
constexpr bool PASS_DCT[NUM_PASSES] = {true, true, false, false, false, false, false, false};
constexpr size_t BUFFER_WORDS = (size_t)NUM_REGIONS * REGION;
constexpr size_t WORD_BYTES = 64;

// ddr_probe's read pattern over all 6 workers, as the kernel XORs it (ddr_probe.cpp read_worker). Meow.
ddr expected_sink(const std::vector<ddr>& buffer, int pass) {
    const unsigned base = PASS_SRC[pass] * REGION;
    ddr acc = 0;
    for (unsigned tile = 0; tile < WORDS; tile++)
        for (unsigned n = 0; n < N; n++) {
            if (PASS_DCT[pass]) {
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

#ifdef PROBE_XRT
struct Device {
    xrt::device device;
    xrt::uuid uuid;
    xrt::kernel kernel;
    xrt::bo buffer, sink;
    Device(const std::string& bdf, const std::string& xclbin)
        : device(bdf), uuid(device.load_xclbin(xclbin)), kernel(device, uuid, "ddr_probe:{ddr_probe_1}"),
          buffer(device, BUFFER_WORDS * WORD_BYTES, xrt::bo::flags::normal, kernel.group_id(0)),
          sink(device, NUM_PASSES * WORD_BYTES, xrt::bo::flags::normal, kernel.group_id(12)) {}

    bool launch(std::vector<ddr>& memory, std::vector<ddr>& sink_out, int enable, double& ms) {
        buffer.write(memory.data());
        buffer.sync(XCL_BO_SYNC_BO_TO_DEVICE);
        xrt::run run(kernel);
        for (int port = 0; port < 12; port++) run.set_arg(port, buffer);   // all 12 on one buffer, as his host. Meow.
        run.set_arg(12, sink);
        run.set_arg(13, enable);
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
    bool launch(std::vector<ddr>& memory, std::vector<ddr>& sink_out, int enable, double& ms) {
        const auto start = std::chrono::steady_clock::now();
        const ddr* m = memory.data();
        ddr* w = memory.data();
        ddr_probe(m, m, m, m, m, m, w, w, w, w, w, w, sink_out.data(), enable);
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
    const int modes[] = {3, 1, 2};
#else
    Device device;
    const int runs = 1;
    const int modes[] = {1};
#endif

    std::mt19937_64 rng(45);
    std::vector<ddr> initial(BUFFER_WORDS);
    for (ddr& word : initial)
        for (int part = 0; part < 8; part++) word.range(64 * part + 63, 64 * part) = rng();

    bool ok = true;
    for (int enable : modes) {
        const char* name = enable == 3 ? "reads + writes" : enable == 1 ? "reads only" : "writes only";
        std::vector<double> times;
        for (int launch = 0; launch < runs; launch++) {
            std::vector<ddr> memory = initial, sink(NUM_PASSES);
            double ms = 0;
            const bool done = device.launch(memory, sink, enable, ms);
            printf("%s [1] %-14s launch %d: %s in %.3f ms\n", done ? "ok  " : "FAIL", name, launch,
                   done ? "done" : "NOT DONE (timeout)", ms);
            if (!done) return 1;   // later launches would queue behind it. Meow.
            times.push_back(ms);
            if (enable == 1) {
                int wrong = 0;
                for (int pass = 0; pass < NUM_PASSES; pass++) wrong += sink[pass] != expected_sink(initial, pass);
                printf("%s [2] %-14s launch %d: %d of %d passes' read XOR wrong\n", wrong ? "FAIL" : "ok  ", name,
                       launch, wrong, NUM_PASSES);
                ok &= wrong == 0;
            }
        }
        std::sort(times.begin(), times.end());
        printf("[info] %-14s min %.3f ms, median %.3f ms over %d launches\n", name, times.front(),
               times[times.size() / 2], runs);
    }
    printf("%s probe_card\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

} // namespace probe_host

int main(int argc, char** argv) { return probe_host::run(argc, argv); }
