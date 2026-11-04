// ddr_bandwidth_xrt -- drives pl/synth/ddr_bandwidth: sustained DDR bandwidth by port mix on the card.
//
//   ddr_bandwidth_xrt <kernel.xclbin> [device_bdf]
//
// Each case runs equal-length sequential streams on N read and M write ports, in separate buffers. Rate is
// total bytes over wall time, median of RUNS, so it is what all ports sustain together until the slowest
// ends. Exits non-zero if a read checksum or any written beat is wrong. Meow.

#include <xrt/xrt_bo.h>
#include <xrt/xrt_device.h>
#include <xrt/xrt_kernel.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

static const int NUM_READS = 16, NUM_WRITES = 6, RUNS = 9, BEAT_BYTES = 64;
static const int BIGBLUE4_BEATS = 316000;     // one per-slot array on bigblue4, ~20 MB
static const int LONG_BEATS = 4 << 20;        // 256 MB

// r0-r12 and w0-w4 are the default port shape; r13 burst 64, r14 burst 64 + 32 outstanding, r15 64
// outstanding, w5 burst 64 + 32 outstanding. Meow.
struct Case { std::string name; int read_mask, write_mask; };
static std::vector<Case> make_cases() {
    std::vector<Case> cases = {
        {"1R", 0x1, 0}, {"2R", 0x3, 0}, {"4R", 0xf, 0}, {"8R", 0xff, 0}, {"13R", 0x1fff, 0},
        {"1W", 0, 0x1}, {"2W", 0, 0x3}, {"5W", 0, 0x1f},
        {"1R1W", 0x1, 0x1}, {"4R2W", 0xf, 0x3},
        {"COMBINE 7R2W", 0x7f, 0x3}, {"STEP 7R5W", 0x7f, 0x1f},
        {"r13 burst64", 1 << 13, 0}, {"r14 b64 out32", 1 << 14, 0}, {"r15 out64", 1 << 15, 0},
        {"w5 b64 out32", 0, 1 << 5}, {"r14+w5 shaped", 1 << 14, 1 << 5},
        {"r13+r14 shaped", 3 << 13, 0},
        {"rec+pos+grad", 0x3, 0x1}, {"rec+pos+grad shp", 3 << 13, 1 << 5},
    };
    for (int port = 0; port < NUM_READS; port++) cases.push_back({"r" + std::to_string(port) + " alone", 1 << port, 0});
    for (int port = 1; port < NUM_READS; port++) cases.push_back({"r0+r" + std::to_string(port), 1 | 1 << port, 0});
    for (int port = 0; port < NUM_WRITES; port++) cases.push_back({"r0+w" + std::to_string(port), 1, 1 << port});
    return cases;
}

static uint32_t read_word(int port, int beat) { return uint32_t(beat) * 2654435761u ^ uint32_t(port); }

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: ddr_bandwidth_xrt <kernel.xclbin> [device_bdf]\n"); return 2; }
    xrt::device device = argc > 2 ? xrt::device(std::string(argv[2])) : xrt::device(0);
    const xrt::uuid uuid = device.load_xclbin(argv[1]);
    xrt::kernel kernel(device, uuid, "ddr_bandwidth_top");

    const size_t buffer_bytes = size_t(LONG_BEATS) * BEAT_BYTES;
    std::vector<xrt::bo> read_bos, write_bos;
    std::vector<uint32_t> read_sums(NUM_READS, 0);
    for (int port = 0; port < NUM_READS; port++) {
        read_bos.emplace_back(device, buffer_bytes, kernel.group_id(port));
        uint32_t* words = read_bos[port].map<uint32_t*>();
        std::fill_n(words, buffer_bytes / 4, 0u);
        for (int beat = 0; beat < LONG_BEATS; beat++) words[beat * (BEAT_BYTES / 4)] = read_word(port, beat);
        read_bos[port].sync(XCL_BO_SYNC_BO_TO_DEVICE);
    }
    for (int port = 0; port < NUM_WRITES; port++) write_bos.emplace_back(device, buffer_bytes, kernel.group_id(NUM_READS + port));
    xrt::bo checksums(device, 4096, kernel.group_id(NUM_READS + NUM_WRITES));
    for (int port = 0; port < NUM_READS; port++) printf("[info] r%-2d buffer at 0x%llx\n", port, (unsigned long long)read_bos[port].address());
    for (int port = 0; port < NUM_WRITES; port++) printf("[info] w%-2d buffer at 0x%llx\n", port, (unsigned long long)write_bos[port].address());

    const auto run_case = [&](const Case& c, int beats, int& failures) {
        const int reads = __builtin_popcount(c.read_mask), writes = __builtin_popcount(c.write_mask);
        for (int port = 0; port < NUM_WRITES; port++) {
            std::fill_n(write_bos[port].map<uint32_t*>(), buffer_bytes / 4, 0xffffffffu);
            write_bos[port].sync(XCL_BO_SYNC_BO_TO_DEVICE);
        }
        std::vector<double> seconds;
        for (int r = 0; r < RUNS; r++) {
            xrt::run run(kernel);
            int arg = 0;
            for (xrt::bo& bo : read_bos) run.set_arg(arg++, bo);
            for (xrt::bo& bo : write_bos) run.set_arg(arg++, bo);
            run.set_arg(arg++, checksums);
            run.set_arg(arg++, beats);
            run.set_arg(arg++, c.read_mask);
            run.set_arg(arg++, c.write_mask);
            const auto start = std::chrono::steady_clock::now();
            run.start();
            run.wait();
            seconds.push_back(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
        }
        checksums.sync(XCL_BO_SYNC_BO_FROM_DEVICE);
        const uint32_t* sums = checksums.map<uint32_t*>();
        for (int port = 0; port < NUM_READS; port++) {
            uint32_t expected = 0;
            if ((c.read_mask >> port) & 1) for (int beat = 0; beat < beats; beat++) expected ^= read_word(port, beat);
            if (sums[port] != expected) { printf("FAIL %s: read port %d checksum\n", c.name.c_str(), port); failures++; }
        }
        for (int port = 0; port < NUM_WRITES; port++) {
            write_bos[port].sync(XCL_BO_SYNC_BO_FROM_DEVICE);
            const uint32_t* words = write_bos[port].map<uint32_t*>();
            for (int beat = 0; beat <= beats && beat < LONG_BEATS; beat++) {
                const uint32_t expected = (c.write_mask >> port) & 1 && beat < beats ? uint32_t(beat) ^ (uint32_t(port) << 24) : 0xffffffffu;
                if (words[beat * (BEAT_BYTES / 4)] != expected) { printf("FAIL %s: write port %d beat %d\n", c.name.c_str(), port, beat); failures++; break; }
            }
        }
        std::sort(seconds.begin(), seconds.end());
        const double total_bytes = double(reads + writes) * beats * BEAT_BYTES;
        printf("%-17s %2d %2d %9d %8.3f %8.3f %8.3f\n", c.name.c_str(), reads, writes, beats, total_bytes / seconds[RUNS / 2] / 1e9,
               total_bytes / seconds.back() / 1e9, total_bytes / seconds.front() / 1e9);
        fflush(stdout);
    };

    int failures = 0;
    printf("case              R  W     beats   median     slow     fast  (GB/s, all ports together)\n");
    for (int beats : {LONG_BEATS, BIGBLUE4_BEATS})
        for (const Case& c : make_cases()) run_case(c, beats, failures);
    printf(failures ? "FAILED: %d checks\n" : "PASS: every checksum and written beat correct\n", failures);
    return failures ? 1 : 0;
}
