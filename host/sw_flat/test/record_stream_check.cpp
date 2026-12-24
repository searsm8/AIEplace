// record_stream_check -- #45 step 5b: sw_flat's record-stream arithmetic (placer/record_stream.cpp) vs
// hpwl_gradient_CU itself, run in g++ on the same positions. BIT FOR BIT. The borrowed exchange around
// the CU is iteration_update_CU's (#47 B4 = A), here its golden: borrowed_fusion.hpp's fused_send
// before, fused_merge after.
//
//   record_stream_check <config.toml> [iterations=30]
//
// The config must turn on wa_sums = "tree", grad_merge = "stream", hpwl = "fixed" and wa_exp = "lut"
// (test/record_stream_check.sh appends them). Positions: the initial placement plus `iterations`
// steps, so nets have real spans. Then, at those probe positions, both axes:
//   [1] GRADIENT  every OWNED slot's WA gradient equals the CU's, bit for bit
//   [2] HPWL      stream_hpwl_fixed's int64 per axis equals the CU's hpwl_total_fixed
//   [3] CONTROL   sw_only's arithmetic (serial sums, file-order merge, same table) differs from the CU
//                 on some slots, so [1] can fail. Each switch alone is reported as [info].
// The CU's grad image starts NaN, so a slot it never writes cannot pass.
//
// Built with -DPL_WA_FIXED (record_stream_check_fixed) it checks the R24 CU against the R24 model: the config
// must also set wa_arith = "fixed" and the R24n36 wa_widths, and
//   [3] CONTROL   is the float path instead: it must differ from the fixed CU on some slots
//   [W] WIDTHS    no value fell outside the device's narrowed words (wa_gamma_hw.hpp HPWLFX_WIDTH)
// WA_FIXED_MUTANT_HOST=1 builds the fixed-pin slots from the float image (the mutant the gate must catch). Meow.

#include "placer/placer.hpp"

#include "../../../pl/test/tier1_stub.hpp"   // PL_TIER1_STUB + hls::stream stand-in, BEFORE the module
#include "modules/hpwl_gradient_CU.hpp"
#include "borrowed_fusion.hpp"
#ifdef PL_WA_FIXED
#include "wa_fixed_device.hpp"
#include <filesystem>
#endif

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

struct DeviceAxis {
    std::vector<float> grad;   // per global slot (the layout's chunk part)
    int64_t hpwl_fixed = -1;
};

DeviceAxis run_device(const sw_flat::Placer& placer, int axis)
{
    std::vector<float> node_pos(placer.design.num_nodes());
    for (int node = 0; node < placer.design.num_nodes(); node++) {
        const long slot = placer.layout.home_slot[node];
        const sw_flat::Position p = slot < 0 ? sw_flat::Position(placer.design.node_x[node], placer.design.node_y[node])
                                             : placer.next.probe_pos[slot];
        node_pos[node] = axis ? p.y : p.x;
    }
#ifdef PL_WA_FIXED
    packer::ChunkedDevice dev = packer::chunked_device_arrays(placer.chunked, axis, node_pos);
    const pinrec::WaFixedScalars wa_scalars = sw_flat::wa_fixed_scalars(placer.gamma, sw_flat::PL_LUT_STEP_NORM, placer.die_w,
                                                                        placer.die_h, placer.exp_lut.size());
    const std::vector<int32_t> offset_table = sw_flat::wa_fixed_device_tables(placer.chunked, axis, node_pos, wa_scalars.pos_frac, dev,
                                                                              std::getenv("WA_FIXED_MUTANT_HOST") != nullptr);
    const std::vector<int32_t> exp_lut = sw_flat::wa_fixed_exp_lut(placer.exp_lut.size(), sw_flat::PL_LUT_STEP_NORM);
#else
    const packer::ChunkedDevice dev = packer::chunked_device_arrays(placer.chunked, axis, node_pos);
#endif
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
#ifdef PL_WA_FIXED
    plalgo::hpwl_gradient_CU(dev.desc.data(), dev.group_ends.data(), (int)dev.desc.size(), records.data(), records.data(), pos.data(),
                             dev.macro_beats.data(), dev.macro_offsets.data(), offset_table.data(), (int)offset_table.size(),
                             exp_lut.data(), (int)exp_lut.size(), grad.data(), dev.offset_bits, wa_scalars, out.hpwl_fixed);
#else
    const float inv_lut_step = 1.0f / (sw_flat::PL_LUT_STEP_NORM * placer.gamma);
    plalgo::hpwl_gradient_CU(dev.desc.data(), dev.group_ends.data(), (int)dev.desc.size(), records.data(), records.data(), pos.data(),
                             dev.macro_beats.data(), dev.macro_offsets.data(),
                             dev.offset_table.data(), (int)dev.offset_table.size(),
                             placer.exp_lut.data(), (int)placer.exp_lut.size(), grad.data(), dev.offset_bits,
                             placer.inv_gamma, inv_lut_step, out.hpwl_fixed);
#endif
    const float* slots = reinterpret_cast<const float*>(grad.data());
    out.grad.assign(slots, slots + grad.size() * pinrec::LANES);
    for (int j = 0; j < placer.chunked.num_chunks; j++) sw_flat::fused_merge(placer.chunked, j, parcels[j], out.grad);
    return out;
}

// OWNED slots whose gradient differs from the device's in any bit, either axis. Meow.
long count_differing(const sw_flat::Placer& placer, const DeviceAxis device[2], double* max_rel = nullptr)
{
    long differing = 0;
    for (long slot = 0; slot < placer.layout.first_filler_slot; slot++) {
        if (placer.layout.role[slot] != sw_flat::SlotRole::OWNED) continue;
        for (int axis = 0; axis < 2; axis++) {
            const float mine = axis ? placer.next.probe_grad[slot].y : placer.next.probe_grad[slot].x;
            const float theirs = device[axis].grad[slot];
            if (std::memcmp(&mine, &theirs, sizeof mine) == 0) continue;
            differing++;
            if (max_rel && theirs != 0) *max_rel = std::max(*max_rel, std::fabs((double)mine - theirs) / std::fabs((double)theirs));
        }
    }
    return differing;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: record_stream_check <config.toml> [iterations]\n"); return 2; }
    const int iterations = argc > 2 ? atoi(argv[2]) : 30;
    sw_flat::PlacerConfig cfg = sw_flat::read_placer_config(argv[1]);
    cfg.dump_schedule_trace = false;
    if (!(cfg.wa_sums_tree && cfg.grad_merge_stream && cfg.hpwl_fixed && cfg.wa_exp_lut)) {
        fprintf(stderr, "record_stream_check: the config must set wa_sums = \"tree\", grad_merge = \"stream\", hpwl = \"fixed\", wa_exp = \"lut\"\n");
        return 2;
    }
#ifdef PL_WA_FIXED
    if (!cfg.wa_fixed || cfg.wa_widths.find("name=" WA_FIXED_WIDTHS_NAME ",") != 0) {
        fprintf(stderr, "record_stream_check_fixed: the config must set wa_arith = \"fixed\" and the " WA_FIXED_WIDTHS_NAME " wa_widths\n");
        return 2;
    }
    cfg.output_dir = std::string(argv[1]) + ".out";   // the model writes its headroom CSV there. Meow.
    std::filesystem::create_directories(cfg.output_dir);
#else
    if (cfg.wa_fixed) { fprintf(stderr, "record_stream_check: the float CU's config must not set wa_arith = \"fixed\"\n"); return 2; }
#endif
    sw_flat::Placer placer;
    placer.setup(cfg);
    placer.run_until(iterations);
    if (placer.nan_detected) { printf("FAIL %s: NaN before iteration %d\n", placer.design.name.c_str(), iterations); return 1; }
    placer.merge_borrowed_gradients();   // as run_device's fused_merge does; sw_flat does it in the update. Meow.
    const DeviceAxis device[2] = {run_device(placer, 0), run_device(placer, 1)};
    long owned = 0;
    for (long slot = 0; slot < placer.layout.first_filler_slot; slot++) owned += placer.layout.role[slot] == sw_flat::SlotRole::OWNED;

    int failures = 0;
    const long gradient_diff = count_differing(placer, device);
    printf("[1] GRADIENT  %ld of %ld owned slots x 2 axes differ from hpwl_gradient_CU (need 0)\n", gradient_diff, owned);
    failures += gradient_diff != 0;

    int64_t mine[2];
    placer.stream_hpwl_fixed(true, mine);
    for (int axis = 0; axis < 2; axis++) {
        const bool same = mine[axis] == device[axis].hpwl_fixed;
        printf("[2] HPWL      axis %d: sw_flat %lld, CU %lld %s\n", axis, (long long)mine[axis], (long long)device[axis].hpwl_fixed, same ? "" : "MISMATCH");
        failures += !same;
    }

    // [info] the HPWL three ways at these positions: the int64 stream sum, sw_only's metric (summed in
    // double since 2026-10-16; in float it read 0.39% low on bigblue4), and a double sum over the
    // stream's nets (the reference both are read against). Meow.
    {
        auto double_sum = [&](const std::vector<int>& nets) {
            double total = 0;
            for (int net : nets) {
                const int first = placer.design.net_first_pin[net], degree = placer.design.net_degree(net);
                if (degree == 0 || degree > placer.cfg.ignore_net_degree) continue;
                double lo[2] = {INFINITY, INFINITY}, hi[2] = {-INFINITY, -INFINITY};
                for (int i = 0; i < degree; i++) {
                    const sw_flat::Position p = sw_flat::pin_position(placer, first + i, true);
                    lo[0] = std::min(lo[0], (double)p.x); hi[0] = std::max(hi[0], (double)p.x);
                    lo[1] = std::min(lo[1], (double)p.y); hi[1] = std::max(hi[1], (double)p.y);
                }
                total += (hi[0] - lo[0]) + (hi[1] - lo[1]);
            }
            return total;
        };
        const double reference = double_sum(placer.stream.nets), by_name = double_sum(placer.nets_by_name);
        const double fixed = placer.stream_wirelength(true), floating = placer.total_wirelength(placer.cfg.ignore_net_degree, true);
        printf("[info]        HPWL vs a double sum over the stream's nets: int64 %+.2e, sw_only's metric %+.2e "
               "(sw_only's net set in double: %+.2e)\n",
               (fixed - reference) / reference, (floating - reference) / reference, (by_name - reference) / reference);
    }

#ifdef PL_WA_FIXED
    // [W] the device's narrowed words held every value; [3] the float path at the same positions. Meow.
    printf("[W] WIDTHS    %ld values outside the device's narrowed words (need 0)\n", hpwlfx::width_violations());
    for (const auto& [line, count] : hpwlfx::width_violation_lines()) printf("    line %d: %ld\n", line, count);
    failures += hpwlfx::width_violations() != 0;
    // [S] the model's slot words: none saturated, and none could in any add order (wa_fixed.cpp node_bits).
    // Counted over every iteration so far, the device's call included. Meow.
    printf("[S] SATURATED slot words %ld, at risk %ld (need 0, 0)\n", placer.wa_saturated_words, placer.wa_at_risk_words);
    failures += placer.wa_saturated_words != 0 || placer.wa_at_risk_words != 0;
    placer.cfg.wa_fixed = false;
    placer.compute_hpwl_partials();
    double float_rel = 0;
    const long float_diff = count_differing(placer, device, &float_rel);
    printf("[3] CONTROL   the float path: %ld slot-axes differ (need > 0), max_rel %.2e\n", float_diff, float_rel);
    failures += float_diff == 0;
#else
    // [3] and the [info] rows: the same positions, other arithmetic. Meow.
    auto variant = [&](bool tree, bool stream, double& max_rel) {
        placer.cfg.wa_sums_tree = tree;
        placer.cfg.grad_merge_stream = stream;
        placer.compute_hpwl_partials();
        max_rel = 0;
        return count_differing(placer, device, &max_rel);
    };
    double max_rel;
    const long control = variant(false, false, max_rel);
    printf("[3] CONTROL   serial sums + file merge: %ld slot-axes differ (need > 0), max_rel %.2e\n", control, max_rel);
    failures += control == 0;
    long only = variant(true, false, max_rel);
    printf("[info]        tree sums + file merge:   %ld differ, max_rel %.2e\n", only, max_rel);
    only = variant(false, true, max_rel);
    printf("[info]        serial sums + stream merge: %ld differ, max_rel %.2e\n", only, max_rel);
#endif

    printf("%s %s: %d chunks, %ld owned slots, iteration %d\n", failures ? "FAIL" : "PASS", placer.design.name.c_str(),
           placer.chunked.num_chunks, owned, placer.iteration);
    return failures ? 1 : 0;
}
