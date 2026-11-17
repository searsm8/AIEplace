// device_main.cpp -- sw_flat_device: sw_flat_place's run with the per-iteration datapath on the device
// (device_loop.hpp). A driver of its own rather than a --backend switch in sw_flat_place: it needs the PL
// sources (and XRT for a card), which sw_flat_place and its check-placer gate should not. Meow.
//
//   sw_flat_device <config.toml> <output_dir> [--xclbin top.xclbin] [--iterations N]
//
// No --xclbin: top() runs as its g++ model. The config needs the device's sw_flat knobs: field = "off", or the
// density CU's arithmetic with the field on (device_loop.hpp).
// Writes <output_dir>/schedule_trace.csv (when dump_schedule_trace = true), the same text sw_flat_place writes
// for the same config, and <output_dir>/device_times.csv, one row per launch. Meow.

#include "device_loop.hpp"

#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <experimental/filesystem>
#include <fstream>
#include <string>

namespace fs = std::experimental::filesystem;

int main(int argc, char** argv)
{
    if (argc < 3) { fprintf(stderr, "usage: sw_flat_device <config.toml> <output_dir> [--xclbin top.xclbin] [--iterations N]\n"); return 2; }
    std::string xclbin;
    int max_iterations = INT_MAX;
    for (int i = 3; i + 1 < argc; i += 2) {
        if (!std::strcmp(argv[i], "--xclbin")) xclbin = argv[i + 1];
        else if (!std::strcmp(argv[i], "--iterations")) max_iterations = std::atoi(argv[i + 1]);
        else { fprintf(stderr, "sw_flat_device: unknown option %s\n", argv[i]); return 2; }
    }
    sw_flat::PlacerConfig cfg = sw_flat::read_placer_config(argv[1]);
    cfg.output_dir = argv[2];
    fs::create_directories(cfg.output_dir);
    fs::remove(fs::path(cfg.output_dir) / "schedule_trace.csv");

    sw_flat::Placer host;
    host.setup(cfg);
    sw_flat::device::DeviceLoop loop(host, xclbin);
    const auto start = std::chrono::steady_clock::now();
    loop.run(max_iterations);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

    std::ofstream times(fs::path(cfg.output_dir) / "device_times.csv");
    times << "iteration,phase_mask,bind_us,run_us,scalars_us,positions_us,overflow_us,field_us,schedule_us\n";
    double sums[7] = {};
    int steady = 0, last_iteration = -1;
    for (const sw_flat::device::LaunchTimes& t : loop.times()) {
        times << t.iteration << ',' << t.phase_mask << ',' << t.bind_us << ',' << t.run_us << ',' << t.scalars_us << ','
              << t.positions_us << ',' << t.overflow_us << ',' << t.field_us << ',' << t.schedule_us << '\n';
        if (t.iteration < 2) continue;
        const double row[7] = {t.bind_us, t.run_us, t.scalars_us, t.positions_us, t.overflow_us, t.field_us, t.schedule_us};
        for (int c = 0; c < 7; c++) sums[c] += row[c];
        steady += t.iteration != last_iteration;
        last_iteration = t.iteration;
    }
    printf("%s: %d iterations, %s, last HPWL %.6e, overflow %.4f; %.3f s, upload %.3f s (%.1f MB)\n", host.design.name.c_str(),
           host.iteration, sw_flat::stop_reason_name(host.stop_reason), host.hpwl_history.back(), host.ovfw_history.back(),
           seconds, loop.upload_seconds, loop.upload_bytes / 1e6);
    if (steady)
        printf("mean us per iteration over %d iterations: bind %.1f run %.1f scalars %.1f positions %.1f overflow %.1f field %.1f schedule %.1f\n",
               steady, sums[0] / steady, sums[1] / steady, sums[2] / steady, sums[3] / steady, sums[4] / steady, sums[5] / steady,
               sums[6] / steady);
    return 0;
}
