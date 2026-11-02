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

static const int NUM_READS = 13, NUM_WRITES = 5, RUNS = 9, BEAT_BYTES = 64;
static const int BIGBLUE4_BEATS = 316000;     // one per-slot array on bigblue4, ~20 MB
static const int LONG_BEATS = 4 << 20;        // 256 MB

struct Case { const char* name; int reads, writes; };
static const Case CASES[] = {
    {"1R", 1, 0}, {"2R", 2, 0}, {"4R", 4, 0}, {"8R", 8, 0}, {"13R", 13, 0},
    {"1W", 0, 1}, {"2W", 0, 2}, {"5W", 0, 5},
    {"1R1W", 1, 1}, {"4R2W", 4, 2},
    {"31-stream COMBINE", 11, 2}, {"31-stream STEP", 13, 5},
    {"COMBINE 7R2W", 7, 2}, {"STEP 7R5W", 7, 5},
};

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

    const auto run_case = [&](const Case& c, int beats, int& failures) {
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
            run.set_arg(arg++, c.reads);
            run.set_arg(arg++, c.writes);
            const auto start = std::chrono::steady_clock::now();
            run.start();
            run.wait();
            seconds.push_back(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
        }
        checksums.sync(XCL_BO_SYNC_BO_FROM_DEVICE);
        const uint32_t* sums = checksums.map<uint32_t*>();
        for (int port = 0; port < NUM_READS; port++) {
            uint32_t expected = 0;
            if (port < c.reads) for (int beat = 0; beat < beats; beat++) expected ^= read_word(port, beat);
            if (sums[port] != expected) { printf("FAIL %s: read port %d checksum\n", c.name, port); failures++; }
        }
        for (int port = 0; port < NUM_WRITES; port++) {
            write_bos[port].sync(XCL_BO_SYNC_BO_FROM_DEVICE);
            const uint32_t* words = write_bos[port].map<uint32_t*>();
            for (int beat = 0; beat <= beats && beat < LONG_BEATS; beat++) {
                const uint32_t expected = port < c.writes && beat < beats ? uint32_t(beat) ^ (uint32_t(port) << 24) : 0xffffffffu;
                if (words[beat * (BEAT_BYTES / 4)] != expected) { printf("FAIL %s: write port %d beat %d\n", c.name, port, beat); failures++; break; }
            }
        }
        std::sort(seconds.begin(), seconds.end());
        const double total_bytes = double(c.reads + c.writes) * beats * BEAT_BYTES;
        printf("%-17s %2d %2d %9d %8.3f %8.3f %8.3f\n", c.name, c.reads, c.writes, beats, total_bytes / seconds[RUNS / 2] / 1e9,
               total_bytes / seconds.back() / 1e9, total_bytes / seconds.front() / 1e9);
        fflush(stdout);
    };

    int failures = 0;
    printf("case              R  W     beats   median     slow     fast  (GB/s, all ports together)\n");
    for (int beats : {LONG_BEATS, BIGBLUE4_BEATS})
        for (const Case& c : CASES) run_case(c, beats, failures);
    printf(failures ? "FAILED: %d checks\n" : "PASS: every checksum and written beat correct\n", failures);
    return failures ? 1 : 0;
}
