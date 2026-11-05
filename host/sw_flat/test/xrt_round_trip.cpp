// xrt_round_trip -- #44 step 1: what one host round trip costs on the card, with no datapath work.
//
//   xrt_round_trip <ddr_bandwidth_top.xclbin> [device_bdf]
//
// Drives pl/synth/ddr_bandwidth with beats = 0: every stream loop runs zero times, so a call is the
// launch, the kernel's control handshake and its 16-word checksum write. Four cases, ROUNDS each after
// WARMUP, median and spread in microseconds:
//   launch+wait            start(); wait()                                  the floor of any CU call
//   +read scalars          ... + sync 64 B from the device and read it      #44 arm B's per-iteration stall
//   +write, launch, read   set a scalar arg, start, wait, sync, read        the full host-in-the-loop turn
//   queued x8 (per call)   8 runs started back to back, then 8 waits        launch cadence with no waiting
//   work: ...              the last two again with one port reading WORK_BEATS: if queued per call is
//                          close to the work alone, the launch overhead hides under the call ahead
// Exits non-zero if a checksum word is not 0 (the kernel XORs nothing when beats = 0). Meow.

#include <xrt/xrt_bo.h>
#include <xrt/xrt_device.h>
#include <xrt/xrt_kernel.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

static const int NUM_READS = 16, NUM_WRITES = 6, WARMUP = 50, ROUNDS = 2000, QUEUE_DEPTH = 8;
static const size_t SMALL_BYTES = 4096;
static const int WORK_BEATS = 25000;                 // one read port, 1.6 MB: ~100 us at ~16 GB/s
static const size_t WORK_BYTES = size_t(WORK_BEATS) * 64;

using Clock = std::chrono::steady_clock;

static void report(const char* name, std::vector<double> micros) {
    std::sort(micros.begin(), micros.end());
    const auto at = [&](double q) { return micros[size_t(q * (micros.size() - 1))]; };
    printf("%-22s %9.1f %9.1f %9.1f %9.1f\n", name, at(0.5), at(0.1), at(0.9), at(0.99));
    fflush(stdout);
}

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: xrt_round_trip <ddr_bandwidth_top.xclbin> [device_bdf]\n"); return 2; }
    xrt::device device = argc > 2 ? xrt::device(std::string(argv[2])) : xrt::device(0);
    const xrt::uuid uuid = device.load_xclbin(argv[1]);
    xrt::kernel kernel(device, uuid, "ddr_bandwidth_top");

    std::vector<xrt::bo> port_bos;
    for (int port = 0; port < NUM_READS + NUM_WRITES; port++)
        port_bos.emplace_back(device, port == 0 ? WORK_BYTES : SMALL_BYTES, kernel.group_id(port));
    std::fill_n(port_bos[0].map<uint32_t*>(), WORK_BYTES / 4, 0u);   // all zero, so the work cases' checksum is 0 too. Meow.
    port_bos[0].sync(XCL_BO_SYNC_BO_TO_DEVICE);
    xrt::bo checksums(device, SMALL_BYTES, kernel.group_id(NUM_READS + NUM_WRITES));
    std::fill_n(checksums.map<uint32_t*>(), SMALL_BYTES / 4, 0xffffffffu);
    checksums.sync(XCL_BO_SYNC_BO_TO_DEVICE);

    const auto make_run = [&]() {
        xrt::run run(kernel);
        int arg = 0;
        for (xrt::bo& bo : port_bos) run.set_arg(arg++, bo);
        run.set_arg(arg++, checksums);
        run.set_arg(arg++, 0);   // beats
        run.set_arg(arg++, 0);   // read_mask
        run.set_arg(arg++, 0);   // write_mask
        return run;
    };
    const int BEATS_ARG = NUM_READS + NUM_WRITES + 1;
    xrt::run run = make_run();
    const uint32_t* sums = checksums.map<uint32_t*>();
    volatile uint32_t sink = 0;

    const auto timed = [&](const char* name, int calls_per_round, const std::function<void()>& round) {
        for (int i = 0; i < WARMUP; i++) round();
        std::vector<double> micros;
        for (int i = 0; i < ROUNDS; i++) {
            const auto start = Clock::now();
            round();
            micros.push_back(std::chrono::duration<double, std::micro>(Clock::now() - start).count() / calls_per_round);
        }
        report(name, micros);
    };

    printf("case                     median       p10       p90       p99  (us per call, %d rounds)\n", ROUNDS);
    timed("launch+wait", 1, [&] { run.start(); run.wait(); });
    timed("+read scalars", 1, [&] {
        run.start(); run.wait();
        checksums.sync(XCL_BO_SYNC_BO_FROM_DEVICE, 64, 0);
        sink = sink + sums[0];
    });
    timed("+write, launch, read", 1, [&] {
        run.set_arg(BEATS_ARG, int(sink & 0));
        run.start(); run.wait();
        checksums.sync(XCL_BO_SYNC_BO_FROM_DEVICE, 64, 0);
        sink = sink + sums[0];
    });
    std::vector<xrt::run> queue;
    for (int i = 0; i < QUEUE_DEPTH; i++) queue.push_back(make_run());
    timed("queued x8 (per call)", QUEUE_DEPTH, [&] {
        for (xrt::run& queued : queue) queued.start();
        for (xrt::run& queued : queue) queued.wait();
    });

    // With real work per call: does a queued launch's overhead hide under the call ahead of it? Meow.
    run.set_arg(BEATS_ARG, WORK_BEATS);
    run.set_arg(BEATS_ARG + 1, 1);   // read_mask: r0 only
    for (xrt::run& queued : queue) { queued.set_arg(BEATS_ARG, WORK_BEATS); queued.set_arg(BEATS_ARG + 1, 1); }
    timed("work: launch+wait", 1, [&] { run.start(); run.wait(); });
    timed("work: queued x8", QUEUE_DEPTH, [&] {
        for (xrt::run& queued : queue) queued.start();
        for (xrt::run& queued : queue) queued.wait();
    });

    checksums.sync(XCL_BO_SYNC_BO_FROM_DEVICE);
    int failures = 0;
    for (int port = 0; port < NUM_READS; port++)
        if (sums[port] != 0) { printf("FAIL: checksum word %d is 0x%08x, want 0 (did the kernel run?)\n", port, sums[port]); failures++; }
    printf(failures ? "FAILED: %d checks\n" : "PASS: the kernel ran and wrote its 16 zero checksums\n", failures);
    return failures ? 1 : 0;
}
