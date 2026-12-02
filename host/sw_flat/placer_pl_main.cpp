// placer_pl_main.cpp -- placer_pl_host: sw_flat's placement on the placer_pl xclbin (placer_pl_loop.hpp), three
// kernels and the AIE field solve, the host keeping the schedule and the stop test.
//
//   placer_pl_host <config.toml> <output_dir> [--xclbin placer_pl.xclbin] [--iterations N] [--field device|host]
//
// No --xclbin: the three kernels run as their g++ models. The config needs the device's sw_flat knobs (the density
// CU's arithmetic, grid 1024; placer_pl_loop.hpp). Writes <output_dir>/schedule_trace.csv (when dump_schedule_trace =
// true), <output_dir>/placer_pl_launches.csv (one row per launch) and <output_dir>/placer_pl_iterations.csv (one row
// per iteration: its wall time and the host's share). Meow.

#include "placer_pl_loop.hpp"
#include "efield_model.hpp"   // FIELD_GRID

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <experimental/filesystem>
#include <fstream>
#include <string>

namespace fs = std::experimental::filesystem;
namespace pp = sw_flat::placer_pl;

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IOLBF, 0);
    if (argc < 3) {
        fprintf(stderr, "usage: placer_pl_host <config.toml> <output_dir> [--xclbin placer_pl.xclbin] [--iterations N] [--field device|host]\n");
        return 2;
    }
    std::string xclbin;
    int max_iterations = INT_MAX;
    bool golden = false;
    pp::FieldSolve field = pp::FieldSolve::DEVICE;
    for (int i = 3; i + 1 < argc; i += 2) {
        if (!std::strcmp(argv[i], "--golden")) { golden = !std::strcmp(argv[i + 1], "1"); continue; }
        if (!std::strcmp(argv[i], "--xclbin")) xclbin = argv[i + 1];
        else if (!std::strcmp(argv[i], "--iterations")) max_iterations = std::atoi(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--field")) field = !std::strcmp(argv[i + 1], "host") ? pp::FieldSolve::HOST : pp::FieldSolve::DEVICE;
        else { fprintf(stderr, "placer_pl_host: unknown option %s\n", argv[i]); return 2; }
    }
    sw_flat::PlacerConfig cfg = sw_flat::read_placer_config(argv[1]);
    // efield_CU is built for grid 1024 (the row cap is not a config key). Meow.
    if (field == pp::FieldSolve::DEVICE) { cfg.bins_per_row = pp::FIELD_GRID; cfg.grid_row_cap = false; }
    cfg.output_dir = argv[2];
    fs::create_directories(cfg.output_dir);
    fs::remove(fs::path(cfg.output_dir) / "schedule_trace.csv");

    sw_flat::Placer host;
    host.setup(cfg);
    pp::PlacerPlLoop loop(host, xclbin, field);
    using clock = std::chrono::steady_clock;
    const auto start = clock::now();
    loop.initialization();
    const double init_s = std::chrono::duration<double>(clock::now() - start).count();
    std::vector<std::pair<int, double>> iteration_us;   // close_iteration of k + next_iteration's launches of k + 1
    auto mark = clock::now();
    while (true) {
        const int k = host.iteration;
        const bool stop = loop.close_iteration();
        if (!stop && host.iteration < max_iterations) loop.next_iteration();
        const auto now = clock::now();
        iteration_us.push_back({k, std::chrono::duration<double, std::micro>(now - mark).count()});
        mark = now;
        if (stop || host.iteration >= max_iterations) break;
    }
    const double seconds = std::chrono::duration<double>(clock::now() - start).count();

    std::ofstream launches(fs::path(cfg.output_dir) / "placer_pl_launches.csv");
    launches << "iteration,stage,bind_us,run_us,wait_us,scalars_us\n";
    for (const pp::LaunchTimes& t : loop.times())
        launches << t.iteration << ',' << pp::stage_name(t.stage) << ',' << t.bind_us << ',' << t.run_us << ',' << t.wait_us << ','
                 << t.scalars_us << '\n';
    std::ofstream rows(fs::path(cfg.output_dir) / "placer_pl_iterations.csv");
    rows << "iteration,wall_us,positions_us,field_us,schedule_us\n";
    for (const auto& [k, us] : iteration_us) {
        const auto& ht = loop.host_times();
        const auto it = std::find_if(ht.begin(), ht.end(), [&](const pp::HostTimes& h) { return h.iteration == k; });
        const pp::HostTimes h = it == ht.end() ? pp::HostTimes{} : *it;
        rows << k << ',' << us << ',' << h.positions_us << ',' << h.field_us << ',' << h.schedule_us << '\n';
    }

    printf("%s: %d iterations, %s, last HPWL %.6e, overflow %.4f; %.3f s (initialization %.3f s), upload %.3f s (%.1f MB)\n",
           host.design.name.c_str(), host.iteration, sw_flat::stop_reason_name(host.stop_reason), host.hpwl_history.back(),
           host.ovfw_history.back(), seconds, init_s, loop.upload_seconds, loop.upload_bytes / 1e6);
    // Medians over the steady loop (iteration >= 2): per stage the kernel run time, and the whole iteration. Meow.
    auto median = [](std::vector<double> v) { if (v.empty()) return 0.0; std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end()); return v[v.size() / 2]; };
    std::vector<double> run_us[(int)pp::Stage::NUM_STAGES], bind_us, wall;
    for (const pp::LaunchTimes& t : loop.times())
        if (t.iteration >= 2) { run_us[(int)t.stage].push_back(t.run_us); bind_us.push_back(t.bind_us + t.scalars_us); }
    for (const auto& [k, us] : iteration_us) if (k >= 2) wall.push_back(us);
    printf("median run ms per launch:");
    for (int s = 0; s < (int)pp::Stage::NUM_STAGES; s++)
        if (!run_us[s].empty()) printf(" %s %.3f", pp::stage_name((pp::Stage)s), median(run_us[s]) / 1e3);
    printf("; bind + scalars %.1f us per launch\nmedian ms per iteration %.3f over %zu iterations\n", median(bind_us),
           median(wall) / 1e3, wall.size());

    // --golden 1: sw_flat on its own (double) field, the same config and iterations, its trace in <output_dir>/sw_flat;
    // how far the device's run is from it per iteration (the float field's drift; [info], placer_pl_check holds the
    // bits). Meow.
    if (golden) {
        sw_flat::PlacerConfig gcfg = cfg;
        gcfg.output_dir = (fs::path(cfg.output_dir) / "sw_flat").string();
        fs::create_directories(gcfg.output_dir);
        fs::remove(fs::path(gcfg.output_dir) / "schedule_trace.csv");
        sw_flat::Placer pure;
        pure.setup(gcfg);
        pure.run_until(host.iteration);
        double worst_hpwl = 0, worst_overflow = 0;
        size_t worst_at = 0;
        const size_t n = std::min(pure.hpwl_history.size(), host.hpwl_history.size());
        for (size_t i = 0; i < n; i++) {
            const double rel = std::fabs(host.hpwl_history[i] / pure.hpwl_history[i] - 1.0);
            if (rel > worst_hpwl) { worst_hpwl = rel; worst_at = i; }
            worst_overflow = std::max(worst_overflow, (double)std::fabs(host.ovfw_history[i] - pure.ovfw_history[i]));
        }
        printf("vs sw_flat (own field) over %zu iterations: worst HPWL rel diff %.3e (row %zu), worst overflow abs diff %.3e; "
               "last HPWL device %.6e sw_flat %.6e, overflow device %.4f sw_flat %.4f\n", n, worst_hpwl, worst_at, worst_overflow,
               host.hpwl_history[n - 1], pure.hpwl_history[n - 1], host.ovfw_history[n - 1], pure.ovfw_history[n - 1]);
    }
    return 0;
}
