// top_check -- #45 partial top: pl/src/top.cpp (hpwl_gradient_CU + iteration_update_CU, no density path) vs sw_flat
// with [sw_flat] field = "off", run in g++, BIT FOR BIT, over consecutive launches.
//
//   top_check <config.toml> [first_iteration=5] [launches=4]
//
// The placer runs to `first_iteration`'s gradient; the device takes its state and runs COMBINE alone. Then each
// launch is STEP, the gradient for both axes and COMBINE, on the device's own buffers: nothing but the host's
// scalars crosses between launches, and the host swaps current / next as the real host will. The placer runs the
// same iteration beside it and hands over only the scalars (its schedule is the host's). Per launch:
//   [S] STEP     every movable node and probe position, every borrowed probe copy, 1 / precond_weight, a1 / a2
//                and the step length STEP formed from the norms
//   [H] HPWL     both axes' fixed-point HPWL, equal to stream_hpwl_fixed
//   [C] COMBINE  every movable slot's combined gradient (so the device's WL gradient too) and the three norms
// Positions, gradients and the norms buffer are the device's from the first launch on, so a wrong value
// anywhere shows in every launch after it. Meow.
//
// Built with -DTOP_XRT it is top_xrt: the same checks, with every launch run by the `top` kernel through XRT.
//   top_xrt <top.xclbin> <config.toml> [first_iteration=5] [launches=4]
// The device buffers are refilled from the host's before each launch and read back after it, so the host's
// cur / next swap stays a std::swap. XRT_DEVICE_BDF picks the card (vck: device 0 is a U55C).
//
// Built with -DPL_WA_FIXED (top_check_fixed) the top's hpwl_gradient_CU is the R24 CU and the golden is sw_flat
// with wa_arith = "fixed" at the R24 widths: the host sends the fixed tables and scalars (wa_fixed_device.hpp).
// Not with TOP_XRT yet. Meow.

#include "placer/placer.hpp"

#include "../../../pl/test/tier1_stub.hpp"   // PL_TIER1_STUB + hls::stream stand-in, BEFORE the modules
#include "top.cpp"
#include "borrowed_fusion.hpp"
#include "step_constants.hpp"
#ifdef PL_WA_FIXED
#ifdef TOP_XRT
#error "top_xrt is not built for PL_WA_FIXED"
#endif
#include "wa_fixed_device.hpp"
#include <filesystem>
#endif

#ifdef TOP_XRT
#include "xrt/xrt_bo.h"
#include "xrt/xrt_device.h"
#include "xrt/xrt_kernel.h"
#include <algorithm>
#include <chrono>
#include <string>
#endif

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace {

using pinrec::LANES;
using pinrec::SlotBeat;

bool same_bits(float a, float b) { return std::memcmp(&a, &b, sizeof a) == 0; }

std::vector<SlotBeat> beats_of(const std::vector<float>& image) {
    std::vector<SlotBeat> beats(image.size() / LANES);
    std::memcpy(beats.data(), image.data(), image.size() * sizeof(float));
    return beats;
}
float slot_value(const std::vector<SlotBeat>& beats, long slot) { return beats[slot / LANES].v[slot % LANES]; }

struct Check {
    long differ = 0, total = 0;
    void count(float a, float b) { differ += !same_bits(a, b); total++; }
};

bool report(const char* what, const Check& c) {
    printf("%s %-34s %ld of %ld differ\n", c.differ ? "FAIL" : "ok  ", what, c.differ, c.total);
    return c.differ == 0;
}
bool report_norm(const char* what, float device, float golden) {
    const bool ok = same_bits(device, golden);
    printf("%s %-34s device %.9e  sw_flat %.9e\n", ok ? "ok  " : "FAIL", what, device, golden);
    return ok;
}
bool report_hpwl(int axis, int64_t device, int64_t golden) {
    const bool ok = device == golden;
    printf("%s [H] HPWL axis %d                     device %lld  sw_flat %lld\n", ok ? "ok  " : "FAIL", axis, (long long)device, (long long)golden);
    return ok;
}

// The device's per-iteration buffers, one SlotState: [axis]. Meow.
struct DeviceState { std::vector<SlotBeat> node[2], probe[2], grad[2]; };

} // namespace

int main(int argc, char** argv)
{
#ifdef TOP_XRT
    if (argc < 3) { fprintf(stderr, "usage: top_xrt <top.xclbin> <config.toml> [first_iteration] [launches]\n"); return 2; }
    const char* xclbin_path = argv[1];
    argv++; argc--;
#endif
    if (argc < 2) { fprintf(stderr, "usage: top_check <config.toml> [first_iteration] [launches]\n"); return 2; }
    const int first = argc > 2 ? std::atoi(argv[2]) : 5;
    const int launches = argc > 3 ? std::atoi(argv[3]) : 4;
    sw_flat::Placer p;
    sw_flat::PlacerConfig cfg = sw_flat::read_placer_config(argv[1]);
#ifdef PL_WA_FIXED
    if (!cfg.wa_fixed || cfg.wa_widths.find("name=R24n36,") != 0) {
        fprintf(stderr, "top_check_fixed: the config must set wa_arith = \"fixed\" and the R24n36 wa_widths\n");
        return 2;
    }
    cfg.output_dir = std::string(argv[1]) + ".out";   // the model writes its headroom CSV there. Meow.
    std::filesystem::create_directories(cfg.output_dir);
#else
    if (cfg.wa_fixed) { fprintf(stderr, "top_check: the float CU's config must not set wa_arith = \"fixed\"\n"); return 2; }
#endif
    p.setup(cfg);
    if (!p.cfg.grad_merge_stream || !p.cfg.wa_sums_tree || !p.cfg.hpwl_fixed || !p.cfg.wa_exp_lut || !p.cfg.reductions_lanes || !p.cfg.combine_per_axis || !p.cfg.field_off) {
        fprintf(stderr, "top_check: needs wa_sums = \"tree\", grad_merge = \"stream\", hpwl = \"fixed\", wa_exp = \"lut\", "
                        "reductions = \"lanes\", combine = \"per_axis\", field = \"off\"\n");
        return 2;
    }

    const sw_flat::SlotLayout& L = p.layout;
    const long num_slots = L.num_slots;
    const int num_chunks = p.chunked.num_chunks;

    // Constant inputs. Fixed pins are where the design file puts them, so any positions build their slots. Meow.
    std::vector<float> node_pos(p.design.num_nodes());
    packer::ChunkedDevice dev[2];
#ifdef PL_WA_FIXED
    std::vector<int32_t> offset_q[2];   // and dev's macro offsets and fixed-pin slots, rewritten in Q.P. Meow.
#endif
    for (int a = 0; a < 2; a++) {
        for (int node = 0; node < p.design.num_nodes(); node++) node_pos[node] = a ? p.design.node_y[node] : p.design.node_x[node];
        dev[a] = packer::chunked_device_arrays(p.chunked, a, node_pos, true);
#ifdef PL_WA_FIXED
        offset_q[a] = sw_flat::wa_fixed_device_tables(p.chunked, a, node_pos, sw_flat::wa_fixed_pos_frac(p.die_w, p.die_h), dev[a]);
#endif
    }
    std::vector<pinrec::ChunkDesc> chunks = dev[0].desc;
    for (pinrec::ChunkDesc d : dev[1].desc) {
        d.record_beat_offset += (int32_t)(dev[0].records.size() / LANES);
        d.macro_beat_offset += (int32_t)dev[0].macro_beats.size();
        chunks.push_back(d);
    }
    std::vector<uint32_t> record_words = dev[0].records;
    record_words.insert(record_words.end(), dev[1].records.begin(), dev[1].records.end());
    std::vector<pinrec::RecordBeat> records(record_words.size() / LANES);
    std::memcpy(records.data(), record_words.data(), record_words.size() * sizeof(uint32_t));
    std::vector<pinrec::MacroBeat> macro_beats = dev[0].macro_beats;
    macro_beats.insert(macro_beats.end(), dev[1].macro_beats.begin(), dev[1].macro_beats.end());
    std::vector<SlotBeat> macro_offsets = dev[0].macro_offsets;
    macro_offsets.insert(macro_offsets.end(), dev[1].macro_offsets.begin(), dev[1].macro_offsets.end());
#ifdef PL_WA_FIXED
    std::vector<int32_t> offset_table = offset_q[0];
    offset_table.insert(offset_table.end(), offset_q[1].begin(), offset_q[1].end());
    const std::vector<int32_t> exp_lut = sw_flat::wa_fixed_exp_lut(p.exp_lut.size(), sw_flat::PL_LUT_STEP_NORM);
#else
    std::vector<float> offset_table = dev[0].offset_table;
    offset_table.insert(offset_table.end(), dev[1].offset_table.begin(), dev[1].offset_table.end());
#endif
    if (dev[0].group_ends != dev[1].group_ends) { printf("FAIL group_ends differ between the axes\n"); return 1; }

    const sw_flat::FusedDevice fused = sw_flat::fused_device_ops(p.chunked);
    const int filler_beat_offset = (int)(L.first_filler_slot / LANES), num_filler_beats = (int)((num_slots - L.first_filler_slot) / LANES);
    std::vector<uint16_t> movable_mask(num_slots / LANES, 0);
    std::vector<long> movable, borrowed, fixed_pins;
    for (long s = 0; s < num_slots; s++) {
        if (L.role[s] == sw_flat::SlotRole::OWNED || L.role[s] == sw_flat::SlotRole::FILLER) {
            movable_mask[s / LANES] |= (uint16_t)(1u << (s % LANES));
            movable.push_back(s);
        }
        if (L.role[s] == sw_flat::SlotRole::BORROWED) borrowed.push_back(s);
        if (L.role[s] == sw_flat::SlotRole::FIXED_PIN) fixed_pins.push_back(s);
    }
    std::vector<float> pins(num_slots, 0.0f);
    for (int i = 0; i < (int)p.reduce_slots.size(); i++) pins[p.reduce_slots[i]] = i < p.filler_start ? p.num_pins[p.reduce_slots[i]] : 0.0f;
    const float die_size[2] = {(float)p.die_w, (float)p.die_h};
    const float clamp_size[2] = {p.cfg.enable_density_clamp ? p.bin_w * (float)M_SQRT2 : 0.0f, p.cfg.enable_density_clamp ? p.bin_h * (float)M_SQRT2 : 0.0f};
    const sw_flat::StepConstants constants = sw_flat::build_step_constants(num_slots, movable, L.width, L.height, pins, clamp_size, die_size);
    const std::vector<SlotBeat> zero_force(num_slots / LANES, SlotBeat{});
    printf("[info] %d chunks, %zu movable, %zu borrowed, %zu fixed-pin slots; %zu record beats per axis\n",
           num_chunks, movable.size(), borrowed.size(), fixed_pins.size(), dev[0].records.size() / LANES);

    p.run_until(first);
    if (p.stop_reason != sw_flat::StopReason::RUNNING) { printf("FAIL the placer stopped before iteration %d\n", first); return 1; }

    // The placer's state at iteration `first`'s gradient, as device images. Fixed pins in both probe buffers:
    // hpwl reads them from whichever is next, and STEP never writes them. Meow.
    DeviceState cur, next;
    for (int a = 0; a < 2; a++) {
        auto image = [&](const auto& v, bool with_fixed) {
            std::vector<float> out(num_slots, NAN);
            for (long s = 0; s < (long)v.size() && s < num_slots; s++) out[s] = a ? v[s].y : v[s].x;
            if (with_fixed) for (long s : fixed_pins) out[s] = dev[a].slot_images[s];
            return beats_of(out);
        };
        cur.node[a] = image(p.current.node_pos, false);  cur.probe[a] = image(p.current.probe_pos, true);  cur.grad[a] = image(p.current.probe_grad, false);
        next.node[a] = image(p.next.node_pos, false);    next.probe[a] = image(p.next.probe_pos, true);    next.grad[a] = image(p.next.probe_grad, false);
    }
    std::vector<float> inv_pw(num_slots, NAN);
    for (long s : movable) inv_pw[s] = 1.0f / p.precond_weight[s];
    std::vector<SlotBeat> inv_pw_b = beats_of(inv_pw);
    float norms[plalgo::NUM_NORMS] = {};
    int64_t hpwl_totals[2] = {-1, -1};

#ifdef TOP_XRT
    const char* device_bdf = std::getenv("XRT_DEVICE_BDF");
    xrt::device device = device_bdf ? xrt::device(std::string(device_bdf)) : xrt::device(0);
    xrt::kernel kernel(device, device.load_xclbin(xclbin_path), "top");
    // XRT rejects a zero-size bo, so an empty array (no macro pins) gets a few words the kernel never reads. Meow.
    auto make_bo = [&](int arg, const auto& host) {
        const size_t bytes = host.size() * sizeof(host[0]);
        xrt::bo bo(device, std::max<size_t>(bytes, 64), kernel.group_id(arg));
        if (bytes) bo.write(host.data(), bytes, 0);
        bo.sync(XCL_BO_SYNC_BO_TO_DEVICE);
        return bo;
    };
    auto read_bo = [](xrt::bo& bo, auto& host) {
        bo.sync(XCL_BO_SYNC_BO_FROM_DEVICE);
        bo.read(host.data(), host.size() * sizeof(host[0]), 0);
    };
    xrt::bo chunks_bo = make_bo(3, chunks), group_ends_bo = make_bo(4, dev[0].group_ends), records_bo = make_bo(5, records),
            macro_beats_bo = make_bo(7, macro_beats), macro_offsets_bo = make_bo(8, macro_offsets),
            offset_table_bo = make_bo(9, offset_table), exp_lut_bo = make_bo(12, p.exp_lut), owners_bo = make_bo(18, fused.owners),
            fused_ops_bo = make_bo(19, fused.ops), movable_bo = make_bo(22, movable_mask), zero_force_bo = make_bo(23, zero_force),
            slot_words_bo = make_bo(40, constants.words), slot_table_bo = make_bo(41, constants.table);
    double kernel_ms_total = 0;

    auto launch = [&](int first_phase, const plalgo::UpdateScalars& step_scalars) {
        std::vector<float> norms_v(norms, norms + plalgo::NUM_NORMS);
        std::vector<int64_t> hpwl_v(hpwl_totals, hpwl_totals + 2);
        xrt::bo hpwl_bo = make_bo(17, hpwl_v), norms_bo = make_bo(45, norms_v), inv_pw_bo = make_bo(39, inv_pw_b);
        xrt::bo cur_bo[6] = {make_bo(25, cur.node[0]), make_bo(26, cur.node[1]), make_bo(27, cur.probe[0]),
                             make_bo(28, cur.probe[1]), make_bo(29, cur.grad[0]), make_bo(30, cur.grad[1])};
        xrt::bo next_bo[6] = {make_bo(31, next.node[0]), make_bo(32, next.node[1]), make_bo(33, next.probe[0]),
                              make_bo(34, next.probe[1]), make_bo(35, next.grad[0]), make_bo(36, next.grad[1])};
        xrt::run run(kernel);
        int arg = 0;
        run.set_arg(arg++, first_phase); run.set_arg(arg++, (int)NUM_PHASES); run.set_arg(arg++, num_chunks);
        // records twice: hpwl reads alternate 4 KB blocks of it on two ports (record_fetch.hpp). Meow.
        for (xrt::bo* bo : {&chunks_bo, &group_ends_bo, &records_bo, &records_bo, &macro_beats_bo, &macro_offsets_bo, &offset_table_bo})
            run.set_arg(arg++, *bo);
        run.set_arg(arg++, (int)dev[0].offset_table.size()); run.set_arg(arg++, (int)dev[1].offset_table.size());
        run.set_arg(arg++, exp_lut_bo); run.set_arg(arg++, (int)p.exp_lut.size()); run.set_arg(arg++, dev[0].offset_bits);
        run.set_arg(arg++, p.inv_gamma); run.set_arg(arg++, 1.0f / (sw_flat::PL_LUT_STEP_NORM * p.gamma));
        run.set_arg(arg++, hpwl_bo); run.set_arg(arg++, owners_bo); run.set_arg(arg++, fused_ops_bo);
        run.set_arg(arg++, filler_beat_offset); run.set_arg(arg++, num_filler_beats); run.set_arg(arg++, movable_bo);
        run.set_arg(arg++, zero_force_bo); run.set_arg(arg++, zero_force_bo);
        for (xrt::bo& bo : cur_bo) run.set_arg(arg++, bo);
        for (xrt::bo& bo : next_bo) run.set_arg(arg++, bo);
        run.set_arg(arg++, next_bo[4]); run.set_arg(arg++, next_bo[5]);   // combined: next_grad's buffers
        run.set_arg(arg++, inv_pw_bo); run.set_arg(arg++, slot_words_bo); run.set_arg(arg++, slot_table_bo);
        run.set_arg(arg++, (int)constants.table.size());
        run.set_arg(arg++, step_scalars); run.set_arg(arg++, plalgo::UpdateScalars{});
        run.set_arg(arg++, norms_bo);

        const auto start = std::chrono::steady_clock::now();
        run.start();
        run.wait();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        kernel_ms_total += ms;
        printf("[info] kernel run %.3f ms (first_phase %d)\n", ms, first_phase);

        read_bo(next_bo[0], next.node[0]); read_bo(next_bo[1], next.node[1]); read_bo(next_bo[2], next.probe[0]);
        read_bo(next_bo[3], next.probe[1]); read_bo(next_bo[4], next.grad[0]); read_bo(next_bo[5], next.grad[1]);
        read_bo(inv_pw_bo, inv_pw_b); read_bo(norms_bo, norms_v); read_bo(hpwl_bo, hpwl_v);
        std::copy(norms_v.begin(), norms_v.end(), norms);
        std::copy(hpwl_v.begin(), hpwl_v.end(), hpwl_totals);
    };
#else
    auto launch = [&](int first_phase, const plalgo::UpdateScalars& step_scalars) {
        const plalgo::UpdateScalars combine_scalars{};
        top(first_phase, NUM_PHASES, num_chunks, chunks.data(), dev[0].group_ends.data(), records.data(), records.data(),
            macro_beats.data(), macro_offsets.data(), offset_table.data(), (int)dev[0].offset_table.size(), (int)dev[1].offset_table.size(),
#ifdef PL_WA_FIXED
            exp_lut.data(), (int)exp_lut.size(), dev[0].offset_bits,
            sw_flat::wa_fixed_scalars(p.gamma, sw_flat::PL_LUT_STEP_NORM, p.die_w, p.die_h, p.exp_lut.size()), hpwl_totals,
#else
            p.exp_lut.data(), (int)p.exp_lut.size(), dev[0].offset_bits, p.inv_gamma, 1.0f / (sw_flat::PL_LUT_STEP_NORM * p.gamma), hpwl_totals,
#endif
            fused.owners.data(), fused.ops.data(), filler_beat_offset, num_filler_beats, movable_mask.data(),
            zero_force.data(), zero_force.data(),
            cur.node[0].data(), cur.node[1].data(), cur.probe[0].data(), cur.probe[1].data(), cur.grad[0].data(), cur.grad[1].data(),
            next.node[0].data(), next.node[1].data(), next.probe[0].data(), next.probe[1].data(), next.grad[0].data(), next.grad[1].data(),
            next.grad[0].data(), next.grad[1].data(), inv_pw_b.data(),
            constants.words.data(), constants.table.data(), (int)constants.table.size(), step_scalars, combine_scalars, norms);
    };
#endif

    // Placer::iteration_update up to the combined gradient and its BB step length. Meow.
    auto close_iteration = [&]() {
        const float force_lambda = p.density_weight;
        p.record_iteration_results();
        p.update_schedule();
        const bool stop = p.check_convergence();
        p.merge_borrowed_gradients();
        p.combine_gradients(force_lambda);
        p.step_length = p.lipschitz_estimate();
        return stop;
    };
    auto check_combine = [&]() {
        Check grad;
        for (long s : movable) { grad.count(slot_value(next.grad[0], s), p.next.probe_grad[s].x); grad.count(slot_value(next.grad[1], s), p.next.probe_grad[s].y); }
        bool ok = report("[C] COMBINE gradients", grad);
        ok &= report_norm("[C] grad_norm_sq", plalgo::combine_norm(norms, plalgo::NORM_GRAD), p.last_grad_norm_sq);
        ok &= report_norm("[C] gwl_L1", plalgo::combine_norm(norms, plalgo::NORM_GWL), p.last_gwl_L1);
        ok &= report_norm("[C] gden_L1", plalgo::combine_norm(norms, plalgo::NORM_GDEN), p.last_gden_L1);
        return ok;
    };

    printf("--- launch 0: COMBINE, iteration %d ---\n", p.iteration);
    launch(PHASE_COMBINE_X, plalgo::UpdateScalars{});
    bool stop = close_iteration();
    norms[plalgo::NORM_POS] = p.last_pos_norm_sq;   // |v_k - v_k-1|^2, from the STEP before the window, which ran on the placer
    bool ok = check_combine();

    for (int c = 1; c <= launches && ok; c++) {
        if (stop) { printf("FAIL the placer stopped at iteration %d: pick an earlier window\n", p.iteration); return 1; }
        // The host's swap: k's next is k+1's current, and STEP writes over k-1. Meow.
        for (int a = 0; a < 2; a++) { std::swap(cur.node[a], next.node[a]); std::swap(cur.probe[a], next.probe[a]); std::swap(cur.grad[a], next.grad[a]); }
        ++p.iteration;
        printf("--- launch %d: STEP, HPWL, COMBINE, iteration %d ---\n", c, p.iteration);
        p.update_precond_weights();
        p.take_step();
        plalgo::UpdateScalars step_scalars{};
        step_scalars.step_length = NAN;   // STEP forms its own from the norms (#44)
        step_scalars.step_from_norms = 1;
        step_scalars.momentum_coeff = p.momentum_coeff;
        step_scalars.lambda_area_coef = p.precond_coef * p.density_weight;
        step_scalars.precond_enabled = p.cfg.enable_preconditioning;
        for (SlotBeat& beat : inv_pw_b) for (float& lane : beat.v) lane = NAN;   // STEP must not read the old one
        launch(PHASE_STEP, step_scalars);   // gamma: the schedule's, as compute_hpwl_partials below reads it

        Check node, probe, sent, ipw;
        for (long s : movable) {
            node.count(slot_value(next.node[0], s), p.next.node_pos[s].x);    node.count(slot_value(next.node[1], s), p.next.node_pos[s].y);
            probe.count(slot_value(next.probe[0], s), p.next.probe_pos[s].x); probe.count(slot_value(next.probe[1], s), p.next.probe_pos[s].y);
            ipw.count(slot_value(inv_pw_b, s), 1.0f / p.precond_weight[s]);
        }
        for (long s : borrowed) { sent.count(slot_value(next.probe[0], s), p.next.probe_pos[s].x); sent.count(slot_value(next.probe[1], s), p.next.probe_pos[s].y); }
        ok &= report("[S] STEP node positions", node);
        ok &= report("[S] STEP probe positions", probe);
        ok &= report("[S] STEP borrowed copies (send)", sent);
        ok &= report("[S] STEP 1 / precond_weight", ipw);
        ok &= report_norm("[S] a1_norm", norms[plalgo::STEP_NORMS + 0], p.precond_a1_norm);
        ok &= report_norm("[S] a2_norm", norms[plalgo::STEP_NORMS + 1], p.precond_a2_norm);
        ok &= report_norm("[S] step_length, from the norms", norms[plalgo::NORM_STEP_LENGTH], p.step_length);

        p.compute_hpwl_partials();
        int64_t golden_hpwl[2];
        p.stream_hpwl_fixed(true, golden_hpwl);
        for (int a = 0; a < 2; a++) ok &= report_hpwl(a, hpwl_totals[a], golden_hpwl[a]);
        p.compute_electric_fields();
        stop = close_iteration();
        ok &= report_norm("[S] pos_norm_sq", norms[plalgo::NORM_POS], p.last_pos_norm_sq);
        ok &= check_combine();
    }
#ifdef TOP_XRT
    printf("[info] kernel time over all launches %.3f ms\n", kernel_ms_total);
#endif
#ifdef PL_WA_FIXED
    printf("%s [W] %ld values outside the R24 CU's narrowed words (need 0)\n", hpwlfx::width_violations() ? "FAIL" : "ok  ",
           hpwlfx::width_violations());
    ok &= hpwlfx::width_violations() == 0;
    // The model's 36-bit slot words: none saturated, and none could in any add order (wa_fixed.cpp node_bits). Meow.
    const bool unsaturated = p.wa_saturated_words == 0 && p.wa_at_risk_words == 0;
    printf("%s [S] slot words saturated %ld, at risk %ld (need 0, 0)\n", unsaturated ? "ok  " : "FAIL", p.wa_saturated_words, p.wa_at_risk_words);
    ok &= unsaturated;
#endif
    printf(ok ? "PASS: top bit-exact vs sw_flat (field off)\n" : "FAIL: top vs sw_flat (field off)\n");
    return ok ? 0 : 1;
}
