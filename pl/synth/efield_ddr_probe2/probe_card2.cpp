// probe_card2 -- times efield_ddr_probe2 (efield_CU's DDR traffic at 5a0f79a, efield_ddr_probe2.cpp) on a VCK5000.
//
//   probe_card2 <xclbin> [runs=5]     XRT_DEVICE_BDF picks the card (default 0000:c1:00.1)
//   probe_card2                       offline: the kernel in g++, every mode once (checks this host and the kernel)
//
// Modes are efield_ddr_probe2's enable bits: one or two port pairs, lockstep or free reads, reads and/or writes.
// Verdicts:
//   [1] done    every launch finished within 10 s
//   [2] reads   with reads on and writes off, every sink[pass] equals the XOR of that pass's source region
//   [3] writes  with writes on and reads off, the buffer afterwards is identical in every port mode
// The times are the measurement, printed [info]. Meow.

#include <ap_int.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <string>
#include <vector>

#ifdef PROBE_XRT
#include "xrt/xrt_bo.h"
#include "xrt/xrt_device.h"
#include "xrt/xrt_kernel.h"
#else
#include "efield_ddr_probe2.cpp"
#endif

namespace probe_host {

typedef ap_uint<512> ddr;

constexpr size_t REGION = 1024 * 1024 / 16, BUFFER_WORDS = 4 * REGION, WORD_BYTES = 64;
constexpr int PASSES = 6;
constexpr unsigned PASS_SRC[PASSES] = {0, 1, 3, 1, 3, 1};
enum { READS = 1, WRITES = 2, TWO_PORTS = 4, LOCKSTEP = 8 };

ddr expected_xor(const std::vector<ddr>& buffer, int pass) {
    ddr acc = 0;
    for (size_t i = 0; i < REGION; i++) acc ^= buffer[PASS_SRC[pass] * REGION + i];
    return acc;
}

std::string mode_name(int enable) {
    std::string name = enable & TWO_PORTS ? "2 pairs" : "1 pair ";
    name += enable & READS ? (enable & LOCKSTEP ? " lockstep" : " free    ") : "         ";
    name += (enable & (READS | WRITES)) == (READS | WRITES) ? " reads + writes" : enable & READS ? " reads only" : " writes only";
    return name;
}

#ifdef PROBE_XRT
struct Device {
    xrt::device device;
    xrt::uuid uuid;
    xrt::kernel kernel;
    xrt::bo buffer, sink;
    Device(const std::string& bdf, const std::string& xclbin)
        : device(bdf), uuid(device.load_xclbin(xclbin)),
          kernel(device, uuid, "efield_ddr_probe2:{efield_ddr_probe2_1}"),
          buffer(device, BUFFER_WORDS * WORD_BYTES, xrt::bo::flags::normal, kernel.group_id(0)),
          sink(device, PASSES * WORD_BYTES, xrt::bo::flags::normal, kernel.group_id(4)) {}

    bool launch(std::vector<ddr>& memory, std::vector<ddr>& sink_out, int enable, double& ms) {
        buffer.write(memory.data());
        buffer.sync(XCL_BO_SYNC_BO_TO_DEVICE);
        xrt::run run(kernel);
        for (int port = 0; port < 4; port++) run.set_arg(port, buffer);   // every port on one buffer, as efield_card. Meow.
        run.set_arg(4, sink);
        run.set_arg(5, enable);
        const auto start = std::chrono::steady_clock::now();
        run.start();
        const ert_cmd_state state = run.wait(std::chrono::milliseconds(10000));
        ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        sink.sync(XCL_BO_SYNC_BO_FROM_DEVICE);
        sink.read(sink_out.data());
        buffer.sync(XCL_BO_SYNC_BO_FROM_DEVICE);
        buffer.read(memory.data());
        return state == ERT_CMD_STATE_COMPLETED;
    }
};
#else
struct Device {
    bool launch(std::vector<ddr>& memory, std::vector<ddr>& sink_out, int enable, double& ms) {
        const auto start = std::chrono::steady_clock::now();
        efield_ddr_probe2(memory.data(), memory.data(), memory.data(), memory.data(), sink_out.data(), enable);
        ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        return true;
    }
};
#endif

int run(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
#ifdef PROBE_XRT
    if (argc < 2) { fprintf(stderr, "usage: probe_card2 <xclbin> [runs=5]\n"); return 2; }
    const char* bdf_env = std::getenv("XRT_DEVICE_BDF");
    const std::string bdf = bdf_env ? bdf_env : "0000:c1:00.1";
    printf("loading %s on %s\n", argv[1], bdf.c_str());
    Device device(bdf, argv[1]);
    const int runs = argc > 2 ? atoi(argv[2]) : 5;
#else
    Device device;
    const int runs = 1;
#endif
    // Lockstep is what efield_CU does; free at the same total rate isolates the coupling. Meow.
    const std::vector<int> modes = {
        READS | WRITES | LOCKSTEP,             READS | LOCKSTEP,             WRITES,
        READS | WRITES | LOCKSTEP | TWO_PORTS, READS | LOCKSTEP | TWO_PORTS, WRITES | TWO_PORTS,
        READS | WRITES | TWO_PORTS,            READS | TWO_PORTS,
    };

    std::mt19937_64 rng(45);
    std::vector<ddr> initial(BUFFER_WORDS);
    for (ddr& word : initial)
        for (int part = 0; part < 8; part++) word.range(64 * part + 63, 64 * part) = rng();

    bool ok = true;
    std::map<int, std::vector<ddr>> written;   // writes-only buffer, by port mode. Meow.
    for (int enable : modes) {
        std::vector<double> times;
        for (int launch = 0; launch < runs; launch++) {
            std::vector<ddr> memory = initial, sink(PASSES);
            double ms = 0;
            const bool done = device.launch(memory, sink, enable, ms);
            printf("%s [1] %s launch %d: %s in %.3f ms\n", done ? "ok  " : "FAIL", mode_name(enable).c_str(), launch,
                   done ? "done" : "NOT DONE (timeout)", ms);
            if (!done) return 1;   // later launches would queue behind it. Meow.
            times.push_back(ms);
            if (!(enable & WRITES)) {
                int wrong = 0;
                for (int pass = 0; pass < PASSES; pass++) wrong += sink[pass] != expected_xor(initial, pass);
                printf("%s [2] %s launch %d: %d of %d passes' read XOR wrong\n", wrong ? "FAIL" : "ok  ",
                       mode_name(enable).c_str(), launch, wrong, PASSES);
                ok &= wrong == 0;
            }
            if (!(enable & READS) && launch == 0) written[enable & TWO_PORTS] = memory;
        }
        std::sort(times.begin(), times.end());
        printf("[info] %s: min %.3f ms, median %.3f ms over %d launches\n", mode_name(enable).c_str(), times.front(),
               times[times.size() / 2], runs);
    }
    const bool same = written[0] == written[TWO_PORTS] && written[0] != initial;
    printf("%s [3] writes-only buffer identical on 1 and 2 port pairs\n", same ? "ok  " : "FAIL");
    ok &= same;
    printf("%s probe_card2\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

} // namespace probe_host

int main(int argc, char** argv) { return probe_host::run(argc, argv); }
