// top_check -- #45 full top: pl/src/top.cpp (hpwl_gradient_CU, bin_density_CU + density_force_CU, update_step_CU,
// update_combine_CU) vs sw_flat, run in g++, BIT FOR BIT, over consecutive launches.
//
//   top_check <config.toml> [first_iteration] [launches]
//
// FIELD ON (the config has no field = "off"; it must carry the device's density arithmetic: deposit = "fixed",
// bin_index = "multiply", force_sum = "separable", overflow_map = "snapshot"). Defaults: first 1, 30 launches.
// The placer runs to `first`'s gradient and field; the device takes its state and runs DEPOSIT, the host solves
// the field from the DEVICE's rho, then GATHER x, COMBINE x, GATHER y, COMBINE y. Then each iteration is two
// launches, PHASES_A (STEP, HPWL x, y, DEPOSIT) and PHASES_B, with the host's field solve between, on the device's
// own buffers. The placer runs the same iteration beside it and hands over only scalars (its schedule is the
// host's). Per iteration:
//   [S] STEP     every movable node and probe position, every borrowed probe copy, 1 / precond_weight, a1 / a2,
//                the step length STEP formed from the norms
//   [H] HPWL     both axes' fixed-point HPWL, equal to stream_hpwl_fixed
//   [R] DEPOSIT  every bin of rho equal to deposit_fixed_point's map, and the overflow excess to snapshot_excess
//   [F] FIELD    the host's field from the device's rho equal to the placer's efield (both axes, every bin)
//   [G] GATHER   every movable slot's force, both axes, equal to separable_force at the lambda COMBINE uses
//   [C] COMBINE  every movable slot's combined gradient and the three norms
// FIELD OFF (field = "off"): the partial top's check, PHASES_FIELD_OFF, zero forces. Defaults: first 5, 4 launches.
//
// TOP_MUTANT=stale_field|lambda_after_schedule|swap_field_axes plants a host-side mistake of the full top's
// interface; the check must FAIL on each (top_check.sh runs them).
//
// Built with -DPL_WA_FIXED (top_check_fixed) the gradient CU is R24n36 and the golden is sw_flat with wa_arith =
// "fixed" at those widths: the host sends the fixed tables and scalars (wa_fixed_device.hpp). The card run of the
// top is device_loop_check with BACKEND=xrt TARGET=hw (the former -DTOP_XRT build of this file is gone). Meow.

#include "placer/placer.hpp"

#include "../../../pl/test/tier1_stub.hpp"   // PL_TIER1_STUB + hls::stream stand-in, BEFORE the modules
#include "top.cpp"
#include "borrowed_fusion.hpp"
#include "density_inputs.hpp"
#include "step_constants.hpp"
#ifdef PL_WA_FIXED
#include "wa_fixed_device.hpp"
#include <filesystem>
#endif

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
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
bool report_int(const char* what, long long device, long long golden) {
    const bool ok = device == golden;
    printf("%s %-34s device %lld  sw_flat %lld\n", ok ? "ok  " : "FAIL", what, device, golden);
    return ok;
}

// The device's per-iteration buffers, one SlotState: [axis]. Meow.
struct DeviceState { std::vector<SlotBeat> node[2], probe[2], grad[2]; };

enum class Mutant { NONE, STALE_FIELD, LAMBDA_AFTER_SCHEDULE, SWAP_FIELD_AXES };
Mutant mutant_from_env() {
    const char* name = std::getenv("TOP_MUTANT");
    if (!name || !*name) return Mutant::NONE;
    const std::string m = name;
    if (m == "stale_field") return Mutant::STALE_FIELD;
    if (m == "lambda_after_schedule") return Mutant::LAMBDA_AFTER_SCHEDULE;
    if (m == "swap_field_axes") return Mutant::SWAP_FIELD_AXES;
    fprintf(stderr, "top_check: unknown TOP_MUTANT %s\n", name);
    exit(2);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: top_check <config.toml> [first_iteration] [launches]\n"); return 2; }
    const Mutant mutant = mutant_from_env();
    sw_flat::Placer p;
    sw_flat::PlacerConfig cfg = sw_flat::read_placer_config(argv[1]);
#ifdef PL_WA_FIXED
    if (!cfg.wa_fixed || cfg.wa_widths.find("name=" WA_FIXED_WIDTHS_NAME ",") != 0) {
        fprintf(stderr, "top_check_fixed: the config must set wa_arith = \"fixed\" and the " WA_FIXED_WIDTHS_NAME " wa_widths\n");
        return 2;
    }
    cfg.output_dir = std::string(argv[1]) + ".out";   // the model writes its headroom CSV there. Meow.
    std::filesystem::create_directories(cfg.output_dir);
#else
    if (cfg.wa_fixed) { fprintf(stderr, "top_check: the float CU's config must not set wa_arith = \"fixed\"\n"); return 2; }
#endif
    p.setup(cfg);
    const bool field_on = !p.cfg.field_off;
    const int first = argc > 2 ? std::atoi(argv[2]) : field_on ? 1 : 5;
    const int launches = argc > 3 ? std::atoi(argv[3]) : field_on ? 30 : 4;
    if (!p.cfg.grad_merge_stream || !p.cfg.wa_sums_tree || !p.cfg.hpwl_fixed || !p.cfg.wa_exp_lut || !p.cfg.reductions_lanes || !p.cfg.combine_per_axis) {
        fprintf(stderr, "top_check: needs wa_sums = \"tree\", grad_merge = \"stream\", hpwl = \"fixed\", wa_exp = \"lut\", "
                        "reductions = \"lanes\", combine = \"per_axis\"\n");
        return 2;
    }
    if (field_on && (!p.cfg.deposit_fixed || !p.cfg.bin_index_multiply || !p.cfg.force_separable || !p.cfg.overflow_snapshot)) {
        fprintf(stderr, "top_check: with the field on, needs deposit = \"fixed\", bin_index = \"multiply\", force_sum = \"separable\", "
                        "overflow_map = \"snapshot\" (the density CU's arithmetic)\n");
        return 2;
    }
    if (mutant != Mutant::NONE && !field_on) { fprintf(stderr, "top_check: TOP_MUTANT needs the field on\n"); return 2; }

    const sw_flat::SlotLayout& L = p.layout;
    const long num_slots = L.num_slots;
    const int num_chunks = p.chunked.num_chunks;
    if (field_on && (p.bins > densrec::GRID_MAX || p.bins % LANES || L.first_filler_slot % LANES || num_chunks > plalgo::GATHER_CHUNKS_MAX)) {
        printf("FAIL grid %d, filler tail at %ld or %d chunks: outside the density CU's range\n", p.bins, L.first_filler_slot, num_chunks);
        return 1;
    }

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

    // The density CU's inputs (density_inputs.hpp) and its buffers. With the field off DEPOSIT and GATHER never
    // run and the forces stay the zeros COMBINE subtracts. Meow.
    const sw_flat::DensityInputs density = sw_flat::make_density_inputs(p);
    std::vector<densrec::FootprintBeat> footprint_idx(num_slots / LANES);
    for (long s = 0; s < num_slots; s++) footprint_idx[s / LANES].idx[s % LANES] = density.index[s];
    const long grid_bins_sq = (long)p.bins * p.bins;
    std::vector<SlotBeat> force[2] = {std::vector<SlotBeat>(num_slots / LANES, SlotBeat{}), std::vector<SlotBeat>(num_slots / LANES, SlotBeat{})};
    std::vector<SlotBeat> rho(field_on ? grid_bins_sq / LANES : 1), field(field_on ? 2 * grid_bins_sq / LANES : 1);
    uint64_t overflow_excess = 0;
    printf("[info] %d chunks, %zu movable, %zu borrowed, %zu fixed-pin slots; %zu record beats per axis; field %s, grid %d, "
           "%zu footprints, %zu slow\n", num_chunks, movable.size(), borrowed.size(), fixed_pins.size(), dev[0].records.size() / LANES,
           field_on ? "on" : "off", p.bins, density.footprints.size(), density.slow.size());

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

    auto launch = [&](int phase_mask, const plalgo::UpdateScalars& s, float force_lambda) {
#ifdef PL_WA_FIXED
        const pinrec::WaFixedScalars ws = sw_flat::wa_fixed_scalars(p.gamma, sw_flat::PL_LUT_STEP_NORM, p.die_w, p.die_h, p.exp_lut.size());
#endif
        top(phase_mask, num_chunks, chunks.data(), dev[0].group_ends.data(), records.data(), records.data(),
            macro_beats.data(), macro_offsets.data(), offset_table.data(), (int)dev[0].offset_table.size(), (int)dev[1].offset_table.size(),
#ifdef PL_WA_FIXED
            exp_lut.data(), (int)exp_lut.size(), dev[0].offset_bits, ws.lut_mult_lo, ws.lut_shift, ws.d_sat, ws.d_shift, ws.pos_frac,
#else
            p.exp_lut.data(), (int)p.exp_lut.size(), dev[0].offset_bits, p.inv_gamma, 1.0f / (sw_flat::PL_LUT_STEP_NORM * p.gamma),
#endif
            hpwl_totals, fused.owners.data(), fused.ops.data(), filler_beat_offset, num_filler_beats, movable_mask.data(),
            force[0].data(), force[1].data(),
            cur.node[0].data(), cur.node[1].data(), cur.probe[0].data(), cur.probe[1].data(), cur.grad[0].data(), cur.grad[1].data(),
            next.node[0].data(), next.node[1].data(), next.probe[0].data(), next.probe[1].data(), next.grad[0].data(), next.grad[1].data(),
            next.grad[0].data(), next.grad[1].data(), inv_pw_b.data(),
            constants.words.data(), constants.table.data(), (int)constants.table.size(),
            s.step_length, s.momentum_coeff, s.lambda_area_coef, s.precond_enabled, s.step_from_norms, norms,
            footprint_idx.data(), density.slow.data(), density.num_slow_cells, (int)density.slow.size(),
            density.footprints.data(), (int)density.footprints.size(), density.fixed_base.data(),
            p.bins, p.bin_w, p.bin_h, density.inv_bin_w, density.inv_bin_h, density.fixed_scale, density.rho_unit,
            density.overflow_cap, (int)(num_slots / LANES), filler_beat_offset, rho.data(), &overflow_excess, field.data(), force_lambda);
    };

    // Placer::iteration_update up to the combined gradient and its BB step length. Meow.
    auto close_iteration = [&](float force_lambda) {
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
    // The device's rho in column order: the CU drains it in 32 x 32 tiles. Meow.
    auto rho_column_order = [&]() {
        std::vector<float> column(grid_bins_sq);
        fieldtile::from_tiles(&rho[0].v[0], column.data(), p.bins);
        return column;
    };
    // [R] the device's rho and excess against the placer's deposit (which has just run). Meow.
    auto check_deposit = [&]() {
        Check bins;
        const std::vector<float> rho_column = rho_column_order();
        for (long bin = 0; bin < grid_bins_sq; bin++)
            bins.count(rho_column[bin], (float)p.bin_fixed[bin] * p.fixed_unit);
        bool ok = report("[R] DEPOSIT rho", bins);
        ok &= report_int("[R] DEPOSIT overflow excess", (long long)overflow_excess, (long long)p.snapshot_excess);
        return ok;
    };
    // [F] the host's half: the field from the DEVICE's rho, into the field buffer (x then y). Meow.
    std::vector<sw_flat::Gradient> host_field;
    auto solve_field = [&](bool refresh) {
        std::vector<std::vector<float>> map(p.bins, std::vector<float>(p.bins));
        const std::vector<float> rho_column = rho_column_order();
        for (int col = 0; col < p.bins; col++)
            for (int row = 0; row < p.bins; row++) map[col][row] = rho_column[(size_t)col * p.bins + row];
        host_field.assign(grid_bins_sq, {});
        p.field_solve(map, host_field);
        Check check;
        for (long bin = 0; bin < grid_bins_sq; bin++) { check.count(host_field[bin].x, p.efield[bin].x); check.count(host_field[bin].y, p.efield[bin].y); }
        const bool ok = report("[F] field from the device's rho", check);
        if (!refresh) return ok;   // mutant stale_field: the previous iteration's field stays in the buffer
        const bool swap = mutant == Mutant::SWAP_FIELD_AXES;
        // The gather reads efield_CU's 32 x 32 tile layout (format/field_tiles.hpp), not column order. Meow.
        std::vector<float> column_x(grid_bins_sq), column_y(grid_bins_sq);
        for (long bin = 0; bin < grid_bins_sq; bin++) {
            column_x[bin] = swap ? host_field[bin].y : host_field[bin].x;
            column_y[bin] = swap ? host_field[bin].x : host_field[bin].y;
        }
        fieldtile::to_tiles(column_x.data(), &field[0].v[0], p.bins);
        fieldtile::to_tiles(column_y.data(), &field[grid_bins_sq / LANES].v[0], p.bins);
        return ok;
    };
    auto check_gather = [&](float force_lambda) {
        Check forces;
        for (long s : movable) {
            const sw_flat::Gradient golden = p.separable_force(s, force_lambda);
            forces.count(slot_value(force[0], s), golden.x);
            forces.count(slot_value(force[1], s), golden.y);
        }
        return report("[G] GATHER forces", forces);
    };
    // Launch B and the placer's iteration_update; the gather's lambda is the one the placer's combine uses. Meow.
    auto field_and_combine = [&](bool refresh_field, bool& stop) {
        bool ok = check_deposit();
        ok &= solve_field(refresh_field);
        float force_lambda = p.density_weight;
        stop = close_iteration(force_lambda);
        const float device_lambda = mutant == Mutant::LAMBDA_AFTER_SCHEDULE ? p.density_weight : force_lambda;
        launch(PHASES_B, plalgo::UpdateScalars{}, device_lambda);
        ok &= check_gather(force_lambda);
        return ok;
    };

    printf("--- launch 0: %s, iteration %d ---\n", field_on ? "DEPOSIT, then GATHER + COMBINE" : "COMBINE", p.iteration);
    bool stop = false, ok = true;
    if (field_on) {
        launch(phase_bit(PHASE_DEPOSIT), plalgo::UpdateScalars{}, 0.0f);
        ok &= field_and_combine(true, stop);
    } else {
        launch(PHASES_COMBINE, plalgo::UpdateScalars{}, 0.0f);
        stop = close_iteration(p.density_weight);
    }
    norms[plalgo::NORM_POS] = p.last_pos_norm_sq;   // |v_k - v_k-1|^2, from the STEP before the window, which ran on the placer
    ok &= check_combine();

    for (int c = 1; c <= launches && ok; c++) {
        if (stop) { printf("FAIL the placer stopped at iteration %d: pick an earlier window\n", p.iteration); return 1; }
        // The host's swap: k's next is k+1's current, and STEP writes over k-1. Meow.
        for (int a = 0; a < 2; a++) { std::swap(cur.node[a], next.node[a]); std::swap(cur.probe[a], next.probe[a]); std::swap(cur.grad[a], next.grad[a]); }
        ++p.iteration;
        printf("--- launch %d: STEP, HPWL%s, iteration %d ---\n", c, field_on ? ", DEPOSIT | field | GATHER, COMBINE" : ", COMBINE", p.iteration);
        p.update_precond_weights();
        p.take_step();
        plalgo::UpdateScalars step_scalars{};
        step_scalars.step_length = NAN;   // STEP forms its own from the norms (#44)
        step_scalars.step_from_norms = 1;
        step_scalars.momentum_coeff = p.momentum_coeff;
        step_scalars.lambda_area_coef = p.precond_coef * p.density_weight;
        step_scalars.precond_enabled = p.cfg.enable_preconditioning;
        for (SlotBeat& beat : inv_pw_b) for (float& lane : beat.v) lane = NAN;   // STEP must not read the old one
        launch(field_on ? PHASES_A : PHASES_FIELD_OFF, step_scalars, 0.0f);   // gamma: the schedule's, as compute_hpwl_partials below reads it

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
        for (int a = 0; a < 2; a++) ok &= report_int(a ? "[H] HPWL axis 1" : "[H] HPWL axis 0", hpwl_totals[a], golden_hpwl[a]);
        p.compute_electric_fields();
        if (field_on) ok &= field_and_combine(!(mutant == Mutant::STALE_FIELD && c >= 2), stop);
        else stop = close_iteration(p.density_weight);
        ok &= report_norm("[S] pos_norm_sq", norms[plalgo::NORM_POS], p.last_pos_norm_sq);
        ok &= check_combine();
    }
#ifdef PL_WA_FIXED
    printf("%s [W] %ld values outside the R24 CU's narrowed words (need 0)\n", hpwlfx::width_violations() ? "FAIL" : "ok  ",
           hpwlfx::width_violations());
    ok &= hpwlfx::width_violations() == 0;
    // The model's slot words: none saturated, and none could in any add order (wa_fixed.cpp node_bits). Meow.
    const bool unsaturated = p.wa_saturated_words == 0 && p.wa_at_risk_words == 0;
    printf("%s [S] slot words saturated %ld, at risk %ld (need 0, 0)\n", unsaturated ? "ok  " : "FAIL", p.wa_saturated_words, p.wa_at_risk_words);
    ok &= unsaturated;
#endif
    const char* what = field_on ? "field on" : "field off";
    printf(ok ? "PASS: top bit-exact vs sw_flat (%s, %d launches from iteration %d)\n" : "FAIL: top vs sw_flat (%s)\n", what, launches, first);
    return ok ? 0 : 1;
}
