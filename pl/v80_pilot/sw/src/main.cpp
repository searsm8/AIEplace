// V80 bandwidth pilot host: the Coyote counterpart of host/sw_flat/test/ddr_bandwidth_xrt.cpp.
// Each enabled channel moves one buffer of HBM through its hbm_channel core (reads) or from it (writes);
// rate = total bytes / wall time from the first request to the last completion, median of --runs.
// The kernel's own cycle timer gives a second rate without the host's request and polling latency.
// Exits non-zero on a wrong read checksum, a wrong written pattern, or a stall. Meow.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unistd.h>
#include <vector>

#include <boost/program_options.hpp>
#include <coyote/cThread.hpp>

namespace {

constexpr int NUM_CHANNELS = 16;  // N_CARD_AXI in hw/CMakeLists.txt
constexpr uint64_t BEAT_BYTES = 64;

enum Reg : uint32_t { START = 0, READ_MASK = 1, WRITE_MASK = 2, BEATS = 3, CHUNK_BEATS = 4, DONE = 5, TIMER = 6, CHECKSUM = 8 };

struct Mix {
    std::string name;
    int reads, writes;
};

// Reads take the low channels and writes the high ones, so a mix uses as many NMUs as it can. Meow.
uint32_t read_mask_of(int n) { return (1u << n) - 1; }
uint32_t write_mask_of(int n) { return ((1u << n) - 1) << (NUM_CHANNELS - n); }

// XOR of the pattern hbm_channel's write_port emits: word i of channel `port` is i ^ (port << 24). Meow.
uint32_t expected_checksum(uint64_t beats, int port) {
    uint32_t running = 0;
    for (uint64_t i = 0; i < beats; i++) running ^= uint32_t(i) ^ (uint32_t(port) << 24);
    return running;
}

struct RunResult {
    double wall_s, kernel_s;
    bool ok;
};

RunResult run_once(coyote::cThread& thread, std::vector<void*>& read_bufs, std::vector<void*>& write_bufs,
                   uint32_t read_mask, uint32_t write_mask, uint64_t bytes, double clock_mhz) {
    const uint64_t beats = bytes / BEAT_BYTES;
    thread.setCSR(read_mask, READ_MASK);
    thread.setCSR(write_mask, WRITE_MASK);
    thread.setCSR(beats, BEATS);
    thread.setCSR(beats, CHUNK_BEATS);
    thread.clearCompleted();
    thread.setCSR(1, START);

    const auto t0 = std::chrono::steady_clock::now();
    int n_reads = 0, n_writes = 0;
    for (int ch = 0; ch < NUM_CHANNELS; ch++) {
        if (read_mask >> ch & 1) {
            thread.invoke(coyote::CoyoteOper::LOCAL_READ,
                          coyote::localSg{.addr = read_bufs[ch], .len = uint32_t(bytes), .stream = coyote::STRM_CARD, .dest = uint32_t(ch)});
            n_reads++;
        }
        if (write_mask >> ch & 1) {
            thread.invoke(coyote::CoyoteOper::LOCAL_WRITE,
                          coyote::localSg{.addr = write_bufs[ch], .len = uint32_t(bytes), .stream = coyote::STRM_CARD, .dest = uint32_t(ch)});
            n_writes++;
        }
    }
    const uint32_t all_done = (1u << NUM_CHANNELS) - 1;
    while (thread.checkCompleted(coyote::CoyoteOper::LOCAL_READ) < uint32_t(n_reads) ||
           thread.checkCompleted(coyote::CoyoteOper::LOCAL_WRITE) < uint32_t(n_writes) ||
           (thread.getCSR(DONE) & all_done) != all_done) {
        if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(20)) {
            fprintf(stderr, "FAIL: stalled, reads %u/%d writes %u/%d done mask 0x%llx\n",
                    thread.checkCompleted(coyote::CoyoteOper::LOCAL_READ), n_reads,
                    thread.checkCompleted(coyote::CoyoteOper::LOCAL_WRITE), n_writes,
                    (unsigned long long)thread.getCSR(DONE));
            return {0, 0, false};
        }
    }
    const auto t1 = std::chrono::steady_clock::now();

    bool ok = true;
    for (int ch = 0; ch < NUM_CHANNELS; ch++) {
        if (!(read_mask >> ch & 1)) continue;
        const uint32_t got = uint32_t(thread.getCSR(CHECKSUM + ch));
        const uint32_t want = expected_checksum(beats, ch);
        if (got != want) {
            fprintf(stderr, "FAIL: channel %d read checksum 0x%08x, expected 0x%08x\n", ch, got, want);
            ok = false;
        }
    }
    const double kernel_s = double(thread.getCSR(TIMER)) / (clock_mhz * 1e6);
    return {std::chrono::duration<double>(t1 - t0).count(), kernel_s, ok};
}

double median(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

}  // namespace

int main(int argc, char** argv) {
    namespace po = boost::program_options;
    uint64_t mb_per_port;
    int runs;
    double clock_mhz;
    bool block_mode;
    po::options_description options("V80 HBM bandwidth pilot");
    options.add_options()
        ("mb", po::value<uint64_t>(&mb_per_port)->default_value(128), "MB per port per run (<= 128, Coyote's largest request)")
        ("runs", po::value<int>(&runs)->default_value(9), "runs per mix; the median is reported")
        ("clock-mhz", po::value<double>(&clock_mhz)->default_value(200), "vFPGA clock (ACLK_F), for the kernel-timer rate")
        ("block", po::bool_switch(&block_mode), "bitstream built with HBM_IMPL=block: pin channel i's buffers to HBM block i");
    po::variables_map args;
    po::store(po::parse_command_line(argc, argv, options), args);
    po::notify(args);

    const uint64_t bytes = mb_per_port << 20;
    if (bytes == 0 || bytes > (128ull << 20)) {
        fprintf(stderr, "--mb must be 1..128\n");
        return 2;
    }

    coyote::cThread thread(0, getpid());
    std::vector<void*> read_bufs(NUM_CHANNELS), write_bufs(NUM_CHANNELS);
    for (int ch = 0; ch < NUM_CHANNELS; ch++) {
        const int32_t mem_block = block_mode ? ch : -1;
        read_bufs[ch] = thread.getMem({.alloc = coyote::CoyoteAllocType::THP, .size = bytes, .mem_block = mem_block});
        write_bufs[ch] = thread.getMem({.alloc = coyote::CoyoteAllocType::THP, .size = bytes, .mem_block = mem_block});
        if (!read_bufs[ch] || !write_bufs[ch]) {
            fprintf(stderr, "FAIL: card buffer allocation, channel %d\n", ch);
            return 1;
        }
    }

    // Fill every read buffer with the channel's pattern through the kernel itself, so the read checksums
    // check HBM contents without a host-to-card copy. Meow.
    std::vector<void*> fill_targets = read_bufs;
    if (!run_once(thread, read_bufs, fill_targets, 0, write_mask_of(NUM_CHANNELS), bytes, clock_mhz).ok) return 1;

    const std::vector<Mix> mixes = {
        {"1R", 1, 0}, {"2R", 2, 0}, {"4R", 4, 0}, {"8R", 8, 0}, {"13R", 13, 0}, {"16R", 16, 0},
        {"1W", 0, 1}, {"2W", 0, 2}, {"5W", 0, 5}, {"8W", 0, 8}, {"16W", 0, 16},
        {"1R + 1W", 1, 1}, {"4R + 2W", 4, 2}, {"7R + 2W (COMBINE)", 7, 2}, {"7R + 5W (STEP)", 7, 5},
        {"11R + 2W", 11, 2}, {"13R + 5W", 13, 5}, {"16R + 16W", 16, 16},
    };

    printf("HBM_IMPL=%s, %llu MB per port, median of %d runs, clock %.0f MHz\n",
           block_mode ? "block" : "unified", (unsigned long long)mb_per_port, runs, clock_mhz);
    printf("%-20s %12s %14s\n", "ports", "wall GB/s", "kernel GB/s");
    bool all_ok = true;
    uint32_t written_mask = 0;
    for (const Mix& mix : mixes) {
        const uint32_t read_mask = read_mask_of(mix.reads), write_mask = write_mask_of(mix.writes);
        std::vector<double> wall, kernel;
        for (int r = 0; r < runs; r++) {
            const RunResult result = run_once(thread, read_bufs, write_bufs, read_mask, write_mask, bytes, clock_mhz);
            if (!result.ok) return 1;
            wall.push_back(result.wall_s);
            kernel.push_back(result.kernel_s);
        }
        written_mask |= write_mask;
        const double total = double(bytes) * (mix.reads + mix.writes);
        printf("%-20s %12.1f %14.1f\n", mix.name.c_str(), total / median(wall) / 1e9, total / median(kernel) / 1e9);
    }

    // The write mixes left each channel's pattern in write_bufs; read it back to prove the writes landed. Meow.
    if (!run_once(thread, write_bufs, write_bufs, written_mask, 0, bytes, clock_mhz).ok) all_ok = false;

    printf(all_ok ? "PASS\n" : "FAIL\n");
    return all_ok ? 0 : 1;
}
