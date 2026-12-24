// placer_pl_check -- the placer_pl loop (placer_pl_loop.cpp: three kernels, the field on the device) vs sw_flat's
// Placer from the initial placement through `iterations` iterations, initialization included, at grid 1024.
//
//   placer_pl_check <config.toml> <work_dir> [iterations=12] [placer_pl.xclbin]
//
// Without an xclbin the three kernels run as their g++ models in this process (the AIE FFT a float stand-in); with
// one, through XRT (the card, or the emulator under XCL_EMULATION_MODE). PLACER_PL_FIELD=device (default) | host picks
// the field solve: efield_CU_top, or the host's Placer::field_solve on the device's rho.
//
// The device's field is float FFTs, sw_flat's is double, so the two runs would drift apart. The check splits the
// float path from the rest: the device runs first and keeps every solve's rho and field; then the golden runs with
// its field_solve replaced by the device's field (Placer::field_source), and everything else -- every deposit,
// gather, STEP, HPWL, COMBINE and the whole schedule -- must equal sw_flat BIT FOR BIT. Verdicts:
//   [N] solves    the device and the golden solved the field the same number of times
//   [R] rho       every solve: the device's rho equal to the golden's own deposit, every bin
//   [F] field     every solve: the device's field vs Placer::field_solve on that rho, rel_rms per axis < BOUND_FIELD
//   [T] trace     <work_dir>/{cpu,device}/schedule_trace.csv equal as text: every iteration's HPWL, overflow,
//                 both norms, step length, momentum, lambda, precond norms and kappa
//   [D] device    after the last iteration: [current] and [next] node, probe and combined gradient of every
//                 movable slot, next's borrowed probe copies, 1 / precond_weight, the HPWL totals and every norm
//   [S] streams   (model) the AIE stand-in saw whole frames and a clean protocol on every solve
//   [X] drift     the golden on the device's field vs sw_flat on its own: per iteration, HPWL rel diff < BOUND_HPWL
//                 and overflow abs diff < BOUND_OVERFLOW (the float field's consequence over the run)
// With PLACER_PL_FIELD=host there is no float path: [R], [F], [X] are skipped and the golden runs unmodified.
// PLACER_PL_MUTANT=no_restore|stale_momentum|skip_swap|lambda_after_schedule|stale_field|gather_axes_swapped|rho_region
// plants a host or interface mistake this check must fail on. Built with -DPL_WA_FIXED it drives the R24n36 gradient
// CU against wa_arith = "fixed".
//
// Built with -DFULL_CARD (make check-full-card) it drives full_card.xclbin. There the WL gradient is a second float
// path: the AIE tiles sum in another order than sw_flat. So it is treated as the field is: the golden takes the device's
// gradient, launch by launch, and everything else must still be bit-exact, the HPWL included. One more verdict:
//   [G] gradient  every launch: the device's raw gradient vs sw_flat's own at the same positions, every owned and
//                 borrowed slot: rel_rms < BOUND_GRADIENT_RMS, max error / rms < BOUND_GRADIENT_MAX, per axis
// The mutant wa_chunk_stride (this tree's ChunkDesc sent to the older mover) needs a design of 2+ chunks. Meow.

#include "placer_pl_loop.hpp"
#include "efield_model.hpp"   // FIELD_GRID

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
namespace pp = sw_flat::placer_pl;

namespace {

// density_chain's field bound (float FFT, observed <= 2.9e-7 on the card). Meow.
constexpr double BOUND_FIELD = 2e-5;
// [X]: observed on the model (2026-11-27, 30 iterations, grid 1024): HPWL 2.4e-7, overflow 1.2e-7 at most (adaptec1;
// mgc_fft_a and bigblue4 0: lambda is still ~1e-14 there). ~40x margin; a broken interface moves HPWL by percent. Over
// hundreds of iterations the drift grows, so this bound is for the gate's 30. Meow.
constexpr double BOUND_HPWL = 1e-5;
#ifdef FULL_CARD
// aie_gradient_check's bounds (branch claude/aie-vs-pl-grad-1567b6), held on the card on 2026-12-08: gradient rel_rms
// <= 4.6e-6, max error / rms <= 5.6e-5, trajectory overflow <= 3.4e-6 over 30 iterations. Meow.
constexpr double BOUND_GRADIENT_RMS = 1e-5, BOUND_GRADIENT_MAX = 1e-3;
constexpr double BOUND_OVERFLOW = 3e-5;
constexpr size_t INITIALIZATION_GRADIENTS = 2;
#else
constexpr double BOUND_OVERFLOW = 1e-5;
#endif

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

pp::Mutant mutant_from_env()
{
    const char* name = std::getenv("PLACER_PL_MUTANT");
    if (!name || !*name) return pp::Mutant::NONE;
    const std::pair<const char*, pp::Mutant> names[] = {
        {"no_restore", pp::Mutant::NO_RESTORE}, {"stale_momentum", pp::Mutant::STALE_MOMENTUM}, {"skip_swap", pp::Mutant::SKIP_SWAP},
        {"lambda_after_schedule", pp::Mutant::LAMBDA_AFTER_SCHEDULE}, {"stale_field", pp::Mutant::STALE_FIELD},
        {"gather_axes_swapped", pp::Mutant::GATHER_AXES_SWAPPED}, {"rho_region", pp::Mutant::RHO_REGION},
        {"hpwl_before_step", pp::Mutant::HPWL_BEFORE_STEP}, {"wa_chunk_stride", pp::Mutant::WA_CHUNK_STRIDE}};
    for (const auto& [n, m] : names) if (!std::strcmp(name, n)) return m;
    fprintf(stderr, "placer_pl_check: unknown PLACER_PL_MUTANT %s\n", name);
    exit(2);
}

// sqrt(sum (got - want)^2 / sum want^2) on one axis of two fields. Meow.
double rel_rms(const std::vector<sw_flat::Gradient>& got, const std::vector<sw_flat::Gradient>& want, int axis)
{
    double err = 0, norm = 0;
    for (size_t i = 0; i < want.size(); i++) {
        const double g = axis ? got[i].y : got[i].x, w = axis ? want[i].y : want[i].x;
        err += std::isfinite(g) ? (g - w) * (g - w) : INFINITY;
        norm += w * w;
    }
    return std::sqrt(err / norm);
}

} // namespace

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IOLBF, 0);
    if (argc < 3) { fprintf(stderr, "usage: placer_pl_check <config.toml> <work_dir> [iterations] [placer_pl.xclbin]\n"); return 2; }
    const fs::path work = argv[2];
    const int iterations = argc > 3 ? std::atoi(argv[3]) : 12;
    const std::string xclbin = argc > 4 ? argv[4] : "";
    const pp::Mutant mutant = mutant_from_env();
    const char* field_env = std::getenv("PLACER_PL_FIELD");
    const bool device_field = !field_env || !*field_env || !std::strcmp(field_env, "device");
    if (!device_field && std::strcmp(field_env, "host")) { fprintf(stderr, "placer_pl_check: PLACER_PL_FIELD is device or host\n"); return 2; }

    auto configure = [&](const char* side) {
        sw_flat::PlacerConfig cfg = sw_flat::read_placer_config(argv[1]);
        cfg.output_dir = (work / side).string();   // and the fixed model's headroom CSV
        cfg.dump_schedule_trace = true;
        // efield_CU is built for grid 1024 (density_chain's setting; the row cap is not a config key). Meow.
        if (device_field) { cfg.bins_per_row = pp::FIELD_GRID; cfg.grid_row_cap = false; }
        fs::create_directories(cfg.output_dir);
        fs::remove(fs::path(cfg.output_dir) / "schedule_trace.csv");
        return cfg;
    };

    // The device first: its fields are the golden's. Meow.
    sw_flat::Placer host;
    host.setup(configure("device"));
    pp::PlacerPlLoop loop(host, xclbin, device_field ? pp::FieldSolve::DEVICE : pp::FieldSolve::HOST, mutant);
    loop.record_fields = device_field;
#ifdef FULL_CARD
    loop.record_gradients = true;
#endif
    loop.run(iterations);
    printf("[info] placer_pl: %d iterations, stop %s, %zu launches, %zu field solves\n", host.iteration,
           host.stop_reason == sw_flat::StopReason::RUNNING ? "none" : sw_flat::stop_reason_name(host.stop_reason),
           loop.times().size(), loop.field_records.size());

    // The golden: Placer::run to iteration `iterations`'s gradient, then the first half of its iteration_update (up to
    // the step), where the device loop stops too; its field solves take the device's fields in order. Meow.
    sw_flat::Placer golden;
    golden.setup(configure("cpu"));
    size_t next_record = 0;
    long solves = 0, rho_differ = 0, rho_total = 0;
    double worst_field[2] = {0, 0};
    if (device_field) {
        golden.field_source = [&](std::vector<std::vector<float>>& density, std::vector<sw_flat::Gradient>& field) {
            solves++;
            const int bins = golden.bins;
            std::vector<std::vector<float>> own_density = density;
            std::vector<sw_flat::Gradient> own(field.size());
            golden.field_solve(own_density, own);
            if (next_record >= loop.field_records.size()) { field = own; return; }   // [N] fails
            const pp::FieldRecord& r = loop.field_records[next_record++];
            for (int col = 0; col < bins; col++)
                for (int row = 0; row < bins; row++) { rho_differ += !same_bits(density[col][row], r.rho[(size_t)col * bins + row]); rho_total++; }
            for (int a = 0; a < 2; a++) worst_field[a] = std::max(worst_field[a], rel_rms(r.field, own, a));
            field = r.field;
        };
    }
#ifdef FULL_CARD
    size_t next_gradient = 0, gradient_calls = 0;
    double worst_gradient_rms = 0, worst_gradient_max = 0;
    golden.gradient_source = [&](std::vector<sw_flat::Gradient>& probe_grad) {
        gradient_calls++;
        if (next_gradient >= loop.gradient_records.size()) return;   // [G] fails on the count
        const auto& device = loop.gradient_records[next_gradient++];
        for (int a = 0; a < 2; a++) {
            double err2 = 0, own2 = 0, worst = 0;
            long slots = 0;
            for (long s = 0; s < golden.layout.first_filler_slot; s++) {
                if (golden.layout.role[s] != sw_flat::SlotRole::OWNED && golden.layout.role[s] != sw_flat::SlotRole::BORROWED) continue;
                float& own = a ? probe_grad[s].y : probe_grad[s].x;
                const double err = std::isfinite(device[a][s]) ? (double)device[a][s] - own : INFINITY;
                err2 += err * err; own2 += (double)own * own; slots++;
                worst = std::max(worst, std::fabs(err));
                own = device[a][s];
            }
            worst_gradient_rms = std::max(worst_gradient_rms, std::sqrt(err2 / own2));
            worst_gradient_max = std::max(worst_gradient_max, worst / std::sqrt(own2 / slots));
        }
    };
#endif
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

    bool ok = true;
    if (device_field) {
        const bool same_count = (size_t)solves == loop.field_records.size() && next_record == loop.field_records.size();
        printf("%s [N] field solves                        device %zu  sw_flat %ld\n", same_count ? "ok  " : "FAIL",
               loop.field_records.size(), solves);
        ok &= same_count;
        printf("%s [R] rho, every solve                    %ld of %ld bins differ\n", rho_differ ? "FAIL" : "ok  ", rho_differ, rho_total);
        ok &= rho_differ == 0;
        const bool field_ok = worst_field[0] < BOUND_FIELD && worst_field[1] < BOUND_FIELD;
        printf("%s [F] field vs field_solve, worst solve   rel_rms Ex %.3e  Ey %.3e  (bound %.0e)\n", field_ok ? "ok  " : "FAIL",
               worst_field[0], worst_field[1], BOUND_FIELD);
        ok &= field_ok;
    }

#ifdef FULL_CARD
    {
        const bool gradient_ok = gradient_calls == loop.gradient_records.size() && worst_gradient_rms < BOUND_GRADIENT_RMS && worst_gradient_max < BOUND_GRADIENT_MAX;
        printf("%s [G] gradient vs sw_flat, worst launch    rel_rms %.3e (bound %.0e)  max / rms %.3e (bound %.0e), %zu device, %zu sw_flat\n",
               gradient_ok ? "ok  " : "FAIL", worst_gradient_rms, BOUND_GRADIENT_RMS, worst_gradient_max, BOUND_GRADIENT_MAX,
               loop.gradient_records.size(), gradient_calls);
        ok &= gradient_ok;
    }
#endif

    const std::string cpu_trace = read_file(work / "cpu" / "schedule_trace.csv"), device_trace = read_file(work / "device" / "schedule_trace.csv");
    const long cpu_rows = std::count(cpu_trace.begin(), cpu_trace.end(), '\n') - 1, device_rows = std::count(device_trace.begin(), device_trace.end(), '\n') - 1;
    if (cpu_trace != device_trace || cpu_rows != iterations) {
        printf("FAIL [T] schedule trace: %ld cpu rows, %ld device rows, not identical (diff %s/{cpu,device}/schedule_trace.csv)\n",
               cpu_rows, device_rows, work.c_str());
        ok = false;
    } else {
        printf("ok   [T] schedule trace                     %ld rows identical\n", cpu_rows);
    }

    pp::DeviceState current, next;
    std::vector<float> inv_precond;
    loop.read_state(current, next, inv_precond);
    const sw_flat::SlotLayout& L = golden.layout;
    Check node[2], probe[2], grad[2], sent, ipw;
    for (long s : golden.movable_slots) {
        const sw_flat::SlotState* golden_sets[2] = {&golden.current, &golden.next};
        const pp::DeviceState* device_sets[2] = {&current, &next};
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
    if (xclbin.empty()) {
        printf("%s [S] AIE stand-in streams                 %ld faults\n", loop.stream_faults() ? "FAIL" : "ok  ", loop.stream_faults());
        ok &= loop.stream_faults() == 0;
    }

    // [X]: the float field's drift, against sw_flat on its own double field. Meow.
    if (device_field && std::getenv("PLACER_PL_DRIFT") && !std::strcmp(std::getenv("PLACER_PL_DRIFT"), "0")) {
        printf("[info] [X] drift skipped (PLACER_PL_DRIFT=0)\n");
    } else if (device_field) {
        sw_flat::Placer pure;
        pure.setup(configure("pure"));
#ifdef FULL_CARD
        // initialization's two gradients are the device's. The first step length is |dx| / |dg| over a tiny trial step, so
        // their ~1e-7 rounding moves it by ~5e-5 and the HPWL by 2e-4 (mgc_fft_a; 2.4e-7 with these two shared), which
        // would hide a real drift of the loop. Meow.
        size_t gradients_taken = 0;
        pure.gradient_source = [&](std::vector<sw_flat::Gradient>& probe_grad) {
            if (gradients_taken >= INITIALIZATION_GRADIENTS) return;
            const auto& device = loop.gradient_records[gradients_taken++];
            for (long s = 0; s < pure.layout.first_filler_slot; s++)
                if (pure.layout.role[s] == sw_flat::SlotRole::OWNED || pure.layout.role[s] == sw_flat::SlotRole::BORROWED)
                    probe_grad[s] = {device[0][s], device[1][s]};
        };
#endif
        pure.run_until(iterations);
        double worst_hpwl = 0, worst_overflow = 0;
        int worst_at = 0;
        const size_t rows = std::min(pure.hpwl_history.size(), golden.hpwl_history.size());
        for (size_t i = 0; i < rows; i++) {
            const double rel = std::fabs(golden.hpwl_history[i] / pure.hpwl_history[i] - 1.0);
            if (rel > worst_hpwl) { worst_hpwl = rel; worst_at = (int)i; }
            worst_overflow = std::max(worst_overflow, (double)std::fabs(golden.ovfw_history[i] - pure.ovfw_history[i]));
        }
        const bool drift_ok = worst_hpwl < BOUND_HPWL && worst_overflow < BOUND_OVERFLOW && rows + 1 >= (size_t)iterations;
        printf("%s [X] drift vs sw_flat's own field         HPWL rel %.3e (row %d)  overflow abs %.3e over %zu rows  (bounds %.0e, %.0e)\n",
               drift_ok ? "ok  " : "FAIL", worst_hpwl, worst_at, worst_overflow, rows, BOUND_HPWL, BOUND_OVERFLOW);
        ok &= drift_ok;
    }

    // [info], not a verdict: per stage, the median launch, and the median iteration (iteration >= 2). Meow.
    {
        std::vector<double> per_stage[(int)pp::Stage::NUM_STAGES], per_iteration, bind_per_iteration;
        int row_iteration = -1;
        double row = 0, row_bind = 0;
        for (const pp::LaunchTimes& t : loop.times()) {
            if (t.iteration != row_iteration) {
                if (row_iteration >= 2) { per_iteration.push_back(row); bind_per_iteration.push_back(row_bind); }
                row = row_bind = 0;
                row_iteration = t.iteration;
            }
            row += t.bind_us + t.wait_us + t.scalars_us;   // wait, not run: HPWL runs beside the deposit, field and gathers. Meow.
            row_bind += t.bind_us;
            if (t.iteration >= 2) per_stage[(int)t.stage].push_back(t.run_us);
        }
        auto median = [](std::vector<double> v) { if (v.empty()) return 0.0; std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end()); return v[v.size() / 2]; };
        printf("[info] median run us per launch:");
        for (int s = 0; s < (int)pp::Stage::NUM_STAGES; s++)
            if (!per_stage[s].empty()) printf(" %s %.1f", pp::stage_name((pp::Stage)s), median(per_stage[s]));
        printf("\n[info] median launches us per iteration %.1f (bind %.1f) over %zu iterations\n", median(per_iteration),
               median(bind_per_iteration), per_iteration.size());
    }
#ifdef PL_WA_FIXED
    // The model's 36-bit slot words: none saturated, and none could in any add order, on either side. Meow.
    const bool unsaturated = golden.wa_saturated_words == 0 && golden.wa_at_risk_words == 0;
    printf("%s [W] slot words saturated %ld, at risk %ld (need 0, 0)\n", unsaturated ? "ok  " : "FAIL", golden.wa_saturated_words,
           golden.wa_at_risk_words);
    ok &= unsaturated;
#endif
    printf(ok ? "PASS: placer_pl bit-exact vs sw_flat (field %s), %d iterations\n" : "FAIL: placer_pl vs sw_flat (field %s)\n",
           device_field ? "device" : "host", iterations);
    return ok ? 0 : 1;
}
