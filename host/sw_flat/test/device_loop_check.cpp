// device_loop_check -- the device-resident loop (device_loop.cpp) vs sw_flat's Placer, BIT FOR BIT, from the initial
// placement through `iterations` iterations, initialization included: with the field on (the full top: DEPOSIT, the
// host's field solve, GATHER; the config carries the density CU's arithmetic) or field = "off" (the partial top).
//
//   device_loop_check <config.toml> <work_dir> [iterations=12] [top.xclbin]
//
// Without an xclbin, top() runs as its g++ model in this process; with one, through XRT (the card, or the
// emulator under XCL_EMULATION_MODE). DEVICE_LOOP_MUTANT=no_restore|stale_momentum|skip_swap|lambda_after_schedule
// plants a host-side mistake that this check must fail on. Built with -DPL_WA_FIXED (device_loop_check_fixed) it
// drives the R24n36 gradient CU against wa_arith = "fixed". Verdicts:
//   [T] trace     <work_dir>/{cpu,device}/schedule_trace.csv equal as text: every iteration's HPWL, overflow,
//                 both norms, step length, momentum, lambda, precond norms and kappa
//   [D] device    after the last iteration: [current] and [next] node, probe and combined gradient of every
//                 movable slot, next's borrowed probe copies, 1 / precond_weight, the HPWL totals and every norm
// Meow.

#include "device_loop.hpp"

#include "../../../pl/test/tier1_stub.hpp"               // hls_stream.h for update_streams.hpp
#include "modules/iteration_update/update_streams.hpp"   // the norms buffer's layout

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <experimental/filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace fs = std::experimental::filesystem;

namespace {

bool same_bits(float a, float b) { return std::memcmp(&a, &b, sizeof a) == 0; }

struct Check {
    long differ = 0, total = 0;
    void count(float a, float b) { differ += !same_bits(a, b); total++; }
};
bool report(const char* what, const Check& c)
{
    printf("%s %-36s %ld of %ld differ\n", c.differ ? "FAIL" : "ok  ", what, c.differ, c.total);
    return c.differ == 0;
}
bool report_scalar(const char* what, float device, float golden)
{
    const bool ok = same_bits(device, golden);
    printf("%s %-36s device %.9e  sw_flat %.9e\n", ok ? "ok  " : "FAIL", what, device, golden);
    return ok;
}

std::string read_file(const fs::path& path)
{
    std::ifstream in(path);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

sw_flat::device::Mutant mutant_from_env()
{
    const char* name = std::getenv("DEVICE_LOOP_MUTANT");
    if (!name || !*name) return sw_flat::device::Mutant::NONE;
    if (!std::strcmp(name, "no_restore")) return sw_flat::device::Mutant::NO_RESTORE;
    if (!std::strcmp(name, "stale_momentum")) return sw_flat::device::Mutant::STALE_MOMENTUM;
    if (!std::strcmp(name, "skip_swap")) return sw_flat::device::Mutant::SKIP_SWAP;
    if (!std::strcmp(name, "lambda_after_schedule")) return sw_flat::device::Mutant::LAMBDA_AFTER_SCHEDULE;
    fprintf(stderr, "device_loop_check: unknown DEVICE_LOOP_MUTANT %s\n", name);
    exit(2);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 3) { fprintf(stderr, "usage: device_loop_check <config.toml> <work_dir> [iterations] [top.xclbin]\n"); return 2; }
    const fs::path work = argv[2];
    const int iterations = argc > 3 ? std::atoi(argv[3]) : 12;
    const std::string xclbin = argc > 4 ? argv[4] : "";
    const sw_flat::device::Mutant mutant = mutant_from_env();

    auto configure = [&](const char* side) {
        sw_flat::PlacerConfig cfg = sw_flat::read_placer_config(argv[1]);
        cfg.output_dir = (work / side).string();   // and the fixed model's headroom CSV
        cfg.dump_schedule_trace = true;
        fs::create_directories(cfg.output_dir);
        fs::remove(fs::path(cfg.output_dir) / "schedule_trace.csv");
        return cfg;
    };

    // The golden: Placer::run to iteration `iterations`'s gradient, then the first half of its iteration_update
    // (up to the step), where the device loop stops too. Meow.
    sw_flat::Placer golden;
    golden.setup(configure("cpu"));
    golden.run_until(iterations);
    if (golden.stop_reason != sw_flat::StopReason::RUNNING) { printf("FAIL the placer stopped at iteration %d: ask for fewer\n", golden.iteration); return 1; }
    {
        const float force_lambda = golden.density_weight;
        const sw_flat::StopReason row_stop_reason = golden.stop_reason;
        golden.record_iteration_results();
        golden.update_schedule();
        golden.check_convergence();
        golden.merge_borrowed_gradients();
        golden.combine_gradients(force_lambda);
        golden.step_length = golden.lipschitz_estimate();
        golden.dump_schedule_trace(row_stop_reason);
    }

    sw_flat::Placer host;
    host.setup(configure("device"));
    sw_flat::device::DeviceLoop loop(host, xclbin, mutant);
    loop.run(iterations);
    printf("[info] device loop: %d iterations, stop %s, %zu launches\n", host.iteration, host.stop_reason == sw_flat::StopReason::RUNNING ? "none" : sw_flat::stop_reason_name(host.stop_reason), loop.times().size());

    bool ok = true;
    const std::string cpu_trace = read_file(work / "cpu" / "schedule_trace.csv"), device_trace = read_file(work / "device" / "schedule_trace.csv");
    const long cpu_rows = std::count(cpu_trace.begin(), cpu_trace.end(), '\n') - 1, device_rows = std::count(device_trace.begin(), device_trace.end(), '\n') - 1;
    if (cpu_trace != device_trace || cpu_rows != iterations) {
        printf("FAIL [T] schedule trace: %ld cpu rows, %ld device rows, not identical (diff %s/{cpu,device}/schedule_trace.csv)\n",
               cpu_rows, device_rows, work.c_str());
        ok = false;
    } else {
        printf("ok   [T] schedule trace                     %ld rows identical\n", cpu_rows);
    }

    sw_flat::device::DeviceState current, next;
    std::vector<float> inv_precond;
    loop.read_state(current, next, inv_precond);
    const sw_flat::SlotLayout& L = golden.layout;
    Check node[2], probe[2], grad[2], sent, ipw;
    for (long s : golden.movable_slots) {
        const sw_flat::SlotState* golden_sets[2] = {&golden.current, &golden.next};
        const sw_flat::device::DeviceState* device_sets[2] = {&current, &next};
        for (int w = 0; w < 2; w++) {
            node[w].count(device_sets[w]->node[0][s], golden_sets[w]->node_pos[s].x);   node[w].count(device_sets[w]->node[1][s], golden_sets[w]->node_pos[s].y);
            probe[w].count(device_sets[w]->probe[0][s], golden_sets[w]->probe_pos[s].x); probe[w].count(device_sets[w]->probe[1][s], golden_sets[w]->probe_pos[s].y);
            grad[w].count(device_sets[w]->grad[0][s], golden_sets[w]->probe_grad[s].x);  grad[w].count(device_sets[w]->grad[1][s], golden_sets[w]->probe_grad[s].y);
        }
        ipw.count(inv_precond[s], 1.0f / golden.precond_weight[s]);
    }
    for (long s = 0; s < L.num_slots; s++)
        if (L.role[s] == sw_flat::SlotRole::BORROWED) { sent.count(next.probe[0][s], golden.next.probe_pos[s].x); sent.count(next.probe[1][s], golden.next.probe_pos[s].y); }
    ok &= report("[D] current node positions", node[0]);
    ok &= report("[D] current probe positions", probe[0]);
    ok &= report("[D] current combined gradients", grad[0]);
    ok &= report("[D] next node positions", node[1]);
    ok &= report("[D] next probe positions", probe[1]);
    ok &= report("[D] next combined gradients", grad[1]);
    ok &= report("[D] next borrowed copies", sent);
    ok &= report("[D] 1 / precond_weight", ipw);

    const float* norms = loop.last_norms().data();
    ok &= report_scalar("[D] grad_norm_sq", plalgo::combine_norm(norms, plalgo::NORM_GRAD), golden.last_grad_norm_sq);
    ok &= report_scalar("[D] gwl_L1", plalgo::combine_norm(norms, plalgo::NORM_GWL), golden.last_gwl_L1);
    ok &= report_scalar("[D] gden_L1", plalgo::combine_norm(norms, plalgo::NORM_GDEN), golden.last_gden_L1);
    ok &= report_scalar("[D] pos_norm_sq", norms[plalgo::NORM_POS], golden.last_pos_norm_sq);
    ok &= report_scalar("[D] a1_norm", norms[plalgo::STEP_NORMS + 0], golden.precond_a1_norm);
    ok &= report_scalar("[D] a2_norm", norms[plalgo::STEP_NORMS + 1], golden.precond_a2_norm);
    int64_t golden_hpwl[2];
    golden.stream_hpwl_fixed(true, golden_hpwl);
    for (int a = 0; a < 2; a++) {
        const bool same = loop.last_hpwl_totals()[a] == golden_hpwl[a];
        printf("%s [D] HPWL axis %d                          device %lld  sw_flat %lld\n", same ? "ok  " : "FAIL", a,
               (long long)loop.last_hpwl_totals()[a], (long long)golden_hpwl[a]);
        ok &= same;
    }

    // [info], not a verdict: where the host's time goes, per iteration of the steady loop (iteration >= 2; with the
    // field on an iteration is two launches, summed). Meow.
    constexpr int COLUMNS = 8;
    std::vector<double> columns[COLUMNS];
    double row[COLUMNS] = {};
    int row_iteration = -1;
    auto flush = [&]() {
        if (row_iteration < 2) return;
        row[COLUMNS - 1] = 0;
        for (int c = 0; c < COLUMNS - 1; c++) row[COLUMNS - 1] += row[c];
        for (int c = 0; c < COLUMNS; c++) columns[c].push_back(row[c]);
    };
    for (const sw_flat::device::LaunchTimes& t : loop.times()) {
        if (t.iteration != row_iteration) { flush(); std::fill(row, row + COLUMNS, 0.0); row_iteration = t.iteration; }
        const double values[COLUMNS - 1] = {t.bind_us, t.run_us, t.scalars_us, t.positions_us, t.overflow_us, t.field_us, t.schedule_us};
        for (int c = 0; c < COLUMNS - 1; c++) row[c] += values[c];
    }
    flush();
    if (!columns[0].empty()) {
        static const char* NAMES[COLUMNS] = {"bind", "run", "scalars", "positions", "overflow", "field", "schedule", "total"};
        printf("[info] median us per iteration over %zu iterations:", columns[0].size());
        for (int c = 0; c < COLUMNS; c++) {
            std::nth_element(columns[c].begin(), columns[c].begin() + columns[c].size() / 2, columns[c].end());
            printf(" %s %.1f", NAMES[c], columns[c][columns[c].size() / 2]);
        }
        printf("\n");
    }
#ifdef PL_WA_FIXED
    // The model's 36-bit slot words: none saturated, and none could in any add order, on either side. Meow.
    const bool unsaturated = golden.wa_saturated_words == 0 && golden.wa_at_risk_words == 0;
    printf("%s [W] slot words saturated %ld, at risk %ld (need 0, 0)\n", unsaturated ? "ok  " : "FAIL", golden.wa_saturated_words,
           golden.wa_at_risk_words);
    ok &= unsaturated;
#endif
    const char* field = host.cfg.field_off ? "field off" : "field on";
    printf(ok ? "PASS: device loop bit-exact vs sw_flat (%s), %d iterations\n" : "FAIL: device loop vs sw_flat (%s)\n", field, iterations);
    return ok ? 0 : 1;
}
