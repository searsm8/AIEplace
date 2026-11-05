// two_port_records_xrt -- drives pl/synth/two_port_records: can two read ports, merged in order, feed the records
// stream at one beat per cycle? Both kernel ports get the SAME buffer; the kernel splits it into even and odd 4 KB
// blocks. Built by hand, against XRT on the card host:
//   g++ -std=c++17 -O2 -I$XILINX_XRT/include two_port_records_xrt.cpp -o two_port_records_xrt \
//       -L$XILINX_XRT/lib -lxrt_coreutil -luuid -pthread
//   two_port_records_xrt <kernel.xclbin> [device_bdf]
// Cycles count from the merge's first beat to its last at the 250 MHz kernel clock. Exits non-zero if any run's
// checksum or beat count is wrong. The pass condition (two ports <= ~1.02 cycles per beat) is reported, not
// asserted: it is the measurement's answer, not a defect. Meow.

#include <xrt/xrt_bo.h>
#include <xrt/xrt_device.h>
#include <xrt/xrt_kernel.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

static const int RUNS = 9, BEAT_BYTES = 64, WORDS_PER_BEAT = 8;
static const double KERNEL_HZ = 250e6;
static const int RECORDS_BEATS = (40 << 20) / BEAT_BYTES;    // bigblue4's record stream, ~40 MB
static const int LONG_BEATS = (256 << 20) / BEAT_BYTES;      // 256 MB
static const double TWO_PORT_GOAL = 1.02;                    // cycles per beat

static uint64_t buffer_word(int beat, int word) {
    return (uint64_t(beat) * 0x9E3779B97F4A7C15ull) ^ (uint64_t(word) << 56) ^ (uint64_t(word) * 1000003u);
}

// The kernel's merge checksum over the first num_beats beats, in buffer order. Meow.
static uint64_t expected_checksum(int num_beats) {
    uint64_t checksum = 0;
    for (int beat = 0; beat < num_beats; beat++) {
        uint64_t folded = 0;
        for (int word = 0; word < WORDS_PER_BEAT; word++) folded ^= buffer_word(beat, word);
        checksum = ((checksum << 1) | (checksum >> 63)) ^ folded ^ uint64_t(beat);
    }
    return checksum;
}

static double median(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: two_port_records_xrt <kernel.xclbin> [device_bdf]\n"); return 2; }
    xrt::device device = argc > 2 ? xrt::device(std::string(argv[2])) : xrt::device(0);
    const xrt::uuid uuid = device.load_xclbin(argv[1]);
    xrt::kernel kernel(device, uuid, "two_port_records_top");

    xrt::bo records(device, size_t(LONG_BEATS) * BEAT_BYTES, kernel.group_id(0));
    uint64_t* words = records.map<uint64_t*>();
    for (int beat = 0; beat < LONG_BEATS; beat++)
        for (int word = 0; word < WORDS_PER_BEAT; word++) words[size_t(beat) * WORDS_PER_BEAT + word] = buffer_word(beat, word);
    records.sync(XCL_BO_SYNC_BO_TO_DEVICE);
    xrt::bo results(device, 4096, kernel.group_id(2));
    printf("[info] records buffer at 0x%llx, group ids a %d b %d results %d\n", (unsigned long long)records.address(),
           kernel.group_id(0), kernel.group_id(1), kernel.group_id(2));

    int failures = 0;
    printf("mode     beats      cyc/beat  starved    first_wait  kernel_GB/s  wall_GB/s  (median of %d; cyc/beat min..max)\n", RUNS);
    for (int num_beats : {RECORDS_BEATS, LONG_BEATS}) {
        const uint64_t expected = expected_checksum(num_beats);
        for (int one_port : {1, 0}) {
            std::vector<double> cycles_per_beat, starved, first_wait, wall_seconds;
            for (int r = 0; r < RUNS; r++) {
                std::fill_n(results.map<uint64_t*>(), 8, ~0ull);
                results.sync(XCL_BO_SYNC_BO_TO_DEVICE);
                const auto start = std::chrono::steady_clock::now();
                xrt::run run = kernel(records, records, results, num_beats, one_port);
                run.wait();
                wall_seconds.push_back(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
                results.sync(XCL_BO_SYNC_BO_FROM_DEVICE);
                const uint64_t* out = results.map<uint64_t*>();
                if (out[2] != expected || out[3] != uint64_t(num_beats)) {
                    printf("FAIL %s %d beats run %d: checksum %016llx expected %016llx, %llu beats\n", one_port ? "1-port" : "2-port",
                           num_beats, r, (unsigned long long)out[2], (unsigned long long)expected, (unsigned long long)out[3]);
                    failures++;
                }
                cycles_per_beat.push_back(double(out[0]) / num_beats);
                starved.push_back(double(out[1]));
                first_wait.push_back(double(out[4]));
            }
            const double cpb = median(cycles_per_beat);
            const double bytes = double(num_beats) * BEAT_BYTES;
            printf("%-7s %9d %9.4f %10.0f %10.0f %11.2f %10.2f  (%.4f..%.4f)%s\n", one_port ? "1-port" : "2-port", num_beats, cpb,
                   median(starved), median(first_wait), bytes / (cpb * num_beats / KERNEL_HZ) / 1e9, bytes / median(wall_seconds) / 1e9,
                   *std::min_element(cycles_per_beat.begin(), cycles_per_beat.end()),
                   *std::max_element(cycles_per_beat.begin(), cycles_per_beat.end()),
                   one_port ? "" : (cpb <= TWO_PORT_GOAL ? "  [info] meets 1.02" : "  [info] misses 1.02"));
            fflush(stdout);
        }
    }
    printf(failures ? "FAILED: %d runs with a wrong checksum or beat count\n" : "PASS: every checksum and beat count correct\n", failures);
    return failures ? 1 : 0;
}
