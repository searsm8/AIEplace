// aie_gradient_check -- #45: the AIE WA gradient (hpwl_gradient_aie_CU, the PL pump, with the wa_group tiles as their
// bit-exact scalar model, pl/test/wa_aie_model.hpp) against sw_flat, on a real design.
//
//   aie_gradient_check <config.toml> [iterations=30]
//
// The config must turn on the PL arithmetic (wa_sums = "tree", grad_merge = "stream", hpwl = "fixed", wa_exp = "lut";
// test/aie_gradient_check.sh appends them), so sw_flat's gradient is hpwl_gradient_CU's bit for bit.
//   [1] GRADIENT    after `iterations` steps, at the probe positions: the AIE pump's gradient vs sw_flat's float WA
//                   gradient, every OWNED slot, both axes, rel_rms and max error / rms within the bounds below. The
//                   sums run in another order (pin order per net on the tile, Dhar trees on the PL), so not bit-exact.
//   [2] HPWL        the pump's int64 HPWL total equals sw_flat's stream_hpwl_fixed, bit for bit
//   [3] CONTROL     a run whose every gradient is replaced by hpwl_gradient_CU's (g++) is bit-identical to plain
//                   sw_flat: proves the substitution in [4] touches nothing else
//   [4] TRAJECTORY  the same run with the AIE pump's gradient: HPWL and overflow every iteration within the bounds
// Meow.

#include "placer/placer.hpp"

#include "../../../pl/test/aie_tier1_stub.hpp"   // thread-safe hls::stream, BEFORE the modules
#include "modules/hpwl_gradient_CU.hpp"
#include "modules/hpwl_gradient_aie_CU.hpp"
#include "borrowed_fusion.hpp"
#include "../../../pl/test/wa_aie_model.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace {

// Observed 2026-12-01 (fft_a, adaptec1, bigblue4): gradient rel_rms <= 4.6e-6, max error / rms <= 5.6e-5 (the bounds are
// the PL CU harness's STRUCT tolerances); trajectory HPWL |rel| <= 1.3e-6, overflow |diff| <= 3.4e-6. A wrong gradient
// is orders of magnitude off. Meow.
constexpr double GRAD_RMS_TOL       = 1e-5;
constexpr double GRAD_MAX_TOL       = 1e-3;
constexpr double TRAJECTORY_HPWL_TOL = 1e-5;   // |rel| difference of the HPWL, every iteration
constexpr double TRAJECTORY_OVFL_TOL = 3e-5;   // |abs| difference of the overflow, every iteration

enum class Unit { CU, AIE };

struct DeviceAxis {
    std::vector<float> raw;      // per global slot, as the CU drains it (borrowed rows not yet merged)
    std::vector<float> merged;   // after fused_merge: owners hold their whole gradient
    int64_t hpwl_fixed = -1;
};

DeviceAxis run_device(const sw_flat::Placer& placer, int axis, Unit unit, unsigned seed)
{
    std::vector<float> node_pos(placer.design.num_nodes());
    for (int node = 0; node < placer.design.num_nodes(); node++) {
        const long slot = placer.layout.home_slot[node];
        const sw_flat::Position p = slot < 0 ? sw_flat::Position(placer.design.node_x[node], placer.design.node_y[node])
                                             : placer.next.probe_pos[slot];
        node_pos[node] = axis ? p.y : p.x;
    }
    const packer::ChunkedDevice dev = packer::chunked_device_arrays(placer.chunked, axis, node_pos);
    const auto parcels = sw_flat::borrowed_parcels(placer.chunked);
    std::vector<float> pos_slots = dev.slot_images;
    for (int j = 0; j < placer.chunked.num_chunks; j++) sw_flat::fused_send(placer.chunked, j, parcels[j], pos_slots);
    std::vector<pinrec::RecordBeat> records(dev.records.size() / pinrec::LANES);
    std::memcpy(records.data(), dev.records.data(), dev.records.size() * sizeof(uint32_t));
    std::vector<pinrec::SlotBeat> pos(pos_slots.size() / pinrec::LANES);
    std::memcpy(pos.data(), pos_slots.data(), pos_slots.size() * sizeof(float));
    std::vector<pinrec::SlotBeat> grad(pos.size());
    for (auto& beat : grad) for (float& v : beat.v) v = NAN;
    DeviceAxis out;
    const float inv_lut_step = 1.0f / (sw_flat::PL_LUT_STEP_NORM * placer.gamma);
    if (unit == Unit::CU) {
        hls::default_stream_capacity = (size_t)1 << 40;   // its stages run one after another here
        plalgo::hpwl_gradient_CU(dev.desc.data(), dev.group_ends.data(), (int)dev.desc.size(), records.data(), pos.data(),
                                 dev.macro_beats.data(), dev.macro_offsets.data(), dev.offset_table.data(), (int)dev.offset_table.size(),
                                 placer.exp_lut.data(), (int)placer.exp_lut.size(), grad.data(), dev.offset_bits,
                                 placer.inv_gamma, inv_lut_step, out.hpwl_fixed);
    } else {
        hls::default_stream_capacity = 64;
        static hls::stream<plalgo::PlioBeat> to_aie[plalgo::AIE_PLIOS], from_aie[plalgo::AIE_PLIOS];
        std::atomic<bool> stop(false);
        waaie::AieStats stats;
        std::thread tiles([&] { waaie::aie_model(to_aie, from_aie, stop, seed, stats); });
        plalgo::hpwl_gradient_aie_CU(dev.desc.data(), dev.group_ends.data(), (int)dev.desc.size(), records.data(), pos.data(),
                                     dev.macro_beats.data(), dev.macro_offsets.data(), dev.offset_table.data(), (int)dev.offset_table.size(),
                                     placer.exp_lut.data(), (int)placer.exp_lut.size(), grad.data(), dev.offset_bits,
                                     placer.inv_gamma, inv_lut_step, out.hpwl_fixed,
                                     to_aie[0], to_aie[1], to_aie[2], to_aie[3], from_aie[0], from_aie[1], from_aie[2], from_aie[3]);
        stop = true;
        tiles.join();
    }
    const float* slots = reinterpret_cast<const float*>(grad.data());
    out.raw.assign(slots, slots + grad.size() * pinrec::LANES);
    out.merged = out.raw;
    for (int j = 0; j < placer.chunked.num_chunks; j++) sw_flat::fused_merge(placer.chunked, j, parcels[j], out.merged);
    return out;
}

// The device's gradient in place of sw_flat's, on the slots compute_hpwl_partials writes (owned and borrowed rows,
// before the borrowed merge that iteration_update does). Meow.
void substitute(sw_flat::Placer& placer, Unit unit, unsigned seed)
{
    const DeviceAxis x = run_device(placer, 0, unit, seed), y = run_device(placer, 1, unit, seed + 1);
    for (long slot = 0; slot < placer.layout.first_filler_slot; slot++) {
        const sw_flat::SlotRole role = placer.layout.role[slot];
        if (role != sw_flat::SlotRole::OWNED && role != sw_flat::SlotRole::BORROWED) continue;
        placer.next.probe_grad[slot].x = x.raw[slot];
        placer.next.probe_grad[slot].y = y.raw[slot];
    }
}

// Placer::run_until, with every gradient optionally replaced. Meow.
void run_until(sw_flat::Placer& placer, int last, bool replace, Unit unit)
{
    placer.initialization();
    for (unsigned call = 0;; call++) {
        placer.compute_hpwl_partials();
        if (replace) substitute(placer, unit, 100u + 2u * call);
        placer.compute_electric_fields();
        if (placer.iteration >= last || placer.stop_reason != sw_flat::StopReason::RUNNING) return;
        placer.iteration_update();
    }
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: aie_gradient_check <config.toml> [iterations]\n"); return 2; }
    const int iterations = argc > 2 ? atoi(argv[2]) : 30;
    sw_flat::PlacerConfig cfg = sw_flat::read_placer_config(argv[1]);
    cfg.dump_schedule_trace = false;
    if (!(cfg.wa_sums_tree && cfg.grad_merge_stream && cfg.hpwl_fixed && cfg.wa_exp_lut)) {
        fprintf(stderr, "aie_gradient_check: the config must set wa_sums = \"tree\", grad_merge = \"stream\", hpwl = \"fixed\", wa_exp = \"lut\"\n");
        return 2;
    }
    int failures = 0;

    // [1] [2] at the probe positions after `iterations` plain steps
    sw_flat::Placer placer;
    placer.setup(cfg);
    placer.run_until(iterations);
    if (placer.nan_detected) { printf("FAIL %s: NaN before iteration %d\n", placer.design.name.c_str(), iterations); return 1; }
    placer.merge_borrowed_gradients();
    double err2 = 0, ref2 = 0, worst = 0;
    long owned = 0;
    for (int axis = 0; axis < 2; axis++) {
        const DeviceAxis aie = run_device(placer, axis, Unit::AIE, 7u + axis);
        for (long slot = 0; slot < placer.layout.first_filler_slot; slot++) {
            if (placer.layout.role[slot] != sw_flat::SlotRole::OWNED) continue;
            owned += axis == 0;
            const double want = axis ? placer.next.probe_grad[slot].y : placer.next.probe_grad[slot].x;
            const double err = aie.merged[slot] - want;
            err2 += err * err; ref2 += want * want;
            worst = std::isnan(err) ? INFINITY : std::max(worst, std::fabs(err));
        }
        int64_t mine[2];
        placer.stream_hpwl_fixed(true, mine);
        const bool same = mine[axis] == aie.hpwl_fixed;
        printf("%s [2] HPWL        axis %d: sw_flat %lld, AIE pump %lld\n", same ? "ok  " : "FAIL", axis, (long long)mine[axis], (long long)aie.hpwl_fixed);
        failures += !same;
    }
    const double rms = std::sqrt(ref2 / (2.0 * owned)), rel_rms = std::sqrt(err2 / ref2), max_rel = worst / rms;
    const bool grad_ok = rel_rms < GRAD_RMS_TOL && max_rel < GRAD_MAX_TOL;
    printf("%s [1] GRADIENT    %ld owned slots x 2 axes at iteration %d: rel_rms %.3e (bound %.0e), max error / rms %.3e (bound %.0e)\n",
           grad_ok ? "ok  " : "FAIL", owned, iterations, rel_rms, GRAD_RMS_TOL, max_rel, GRAD_MAX_TOL);
    failures += !grad_ok;

    // [3] [4] trajectories: plain, every gradient from the CU, every gradient from the AIE pump
    sw_flat::Placer plain, by_cu, by_aie;
    plain.setup(cfg); by_cu.setup(cfg); by_aie.setup(cfg);
    run_until(plain, iterations, false, Unit::CU);
    run_until(by_cu, iterations, true, Unit::CU);
    run_until(by_aie, iterations, true, Unit::AIE);
    const size_t steps = plain.hpwl_history.size();
    const bool control = by_cu.hpwl_history == plain.hpwl_history && by_cu.ovfw_history == plain.ovfw_history;
    printf("%s [3] CONTROL     %zu iterations with hpwl_gradient_CU's gradient: HPWL and overflow %s plain sw_flat's\n",
           control ? "ok  " : "FAIL", steps, control ? "bit-identical to" : "DIFFER from");
    failures += !control;
    double worst_hpwl = 0, worst_ovfl = 0;
    bool same_length = by_aie.hpwl_history.size() == steps;
    for (size_t k = 0; same_length && k < steps; k++) {
        worst_hpwl = std::max(worst_hpwl, std::fabs((double)by_aie.hpwl_history[k] - plain.hpwl_history[k]) / plain.hpwl_history[k]);
        worst_ovfl = std::max(worst_ovfl, std::fabs((double)by_aie.ovfw_history[k] - plain.ovfw_history[k]));
    }
    const bool traj_ok = same_length && worst_hpwl < TRAJECTORY_HPWL_TOL && worst_ovfl < TRAJECTORY_OVFL_TOL;
    printf("%s [4] TRAJECTORY  %zu iterations with the AIE gradient: worst HPWL |rel| %.3e (bound %.0e), worst overflow |diff| %.3e "
           "(bound %.0e); final HPWL %.6e vs %.6e\n", traj_ok ? "ok  " : "FAIL", by_aie.hpwl_history.size(), worst_hpwl, TRAJECTORY_HPWL_TOL,
           worst_ovfl, TRAJECTORY_OVFL_TOL, by_aie.hpwl_history.back(), plain.hpwl_history.back());
    failures += !traj_ok;

    printf("%s %s: %d chunks, %ld owned slots, %d iterations\n", failures ? "FAIL" : "PASS", placer.design.name.c_str(),
           placer.chunked.num_chunks, owned, iterations);
    return failures ? 1 : 0;
}
