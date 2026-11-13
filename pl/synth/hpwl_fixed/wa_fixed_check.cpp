// wa_fixed_check -- the fixed-point beat-loop prototypes (the C that is synthesized) vs their goldens, BIT
// FOR BIT, on a real design's record stream. No tolerance.
//
//   wa_fixed_check <config.toml> [iterations=30]
//
// Positions: the initial placement plus `iterations` float steps, so nets have real spans. Two modes, by
// the config's [sw_flat] wa_widths:
//
// gamma frame (wa_widths = R24 or R22, the quality study's models): the golden is host/sw_flat/placer/
// wa_fixed.cpp itself, compiled unchanged (model_capture.cpp captures its integers per chunk slot).
//   [2] DEVICE    wa_gamma_top.hpp's per-slot gradient (after an exact host macro fold) equals the model's
//   [3] HPWL      equals the model's stream_hpwl_fixed_point
//   [4] WIDTHS    0 values outside the device's narrowed words (HPWLFX_WIDTH), and the reciprocal's
//                 eps and y1 fit for every seed cell at both ends of its range (so for every B)
//   [5] CONTROL   the model's integers are not all zero
//
// die frame (wa_widths unset, the fx variants): the golden is wa_fixed_ref.hpp, a frozen copy of the
// 2026-11-06 model, which equalled that model on 6/6 designs (commit 44765b5). The merged model's die-frame
// default normalizes its reciprocal, so it is a different model; its difference is printed as [info].
//   [2] DEVICE    every fx variant equals the reference at its width
//   [3] HPWL      equals the model's stream_hpwl_fixed_point (unchanged in the die frame)
//   [4] WIDTHS    no reference value falls outside the device's ap_int widths
//   [5] CONTROL   the V = 26 reference differs from the V = 24 one on some slots
// Exits 0 only if every check passes. Meow.

#include "wa_gamma_top.hpp"
#include "wa_fixed_ref.hpp"
#include "borrowed_fusion.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <type_traits>

namespace wa_capture { extern std::vector<int64_t>* sink; extern int frac; }

namespace {

template <class Cfg> struct IsGamma : std::false_type {};
template <int W, int G> struct IsGamma<hpwlfx::GammaCfg<W, G>> : std::true_type {};

int bits_needed(int64_t magnitude)   // the model's: signed bits that hold +-magnitude
{
    int bits = 1;
    while (magnitude > 0) { magnitude >>= 1; bits++; }
    return bits;
}

// The gamma-frame model's host scalars (wa_fixed.cpp fixed_gradient at pos_bits 32, idx_frac 20, d_bits 27,
// gamma_bits 24) and its reciprocal seed table (Recip::NEWTON, recip_table_bits 10, F = W + 4). Meow.
struct GammaHost {
    int pos_frac;
    hpwlfx_ref::Scaled lut_scale;
    int64_t d_sat;
    int d_shift;
    std::vector<int64_t> lut_lo, lut_delta, seed_y0;
};
GammaHost gamma_host(const sw_flat::Placer& p, int W)
{
    GammaHost h;
    int integer_bits = 0;
    while ((int64_t(1) << integer_bits) < 2 * (int64_t)std::max(p.die_w, p.die_h)) integer_bits++;
    h.pos_frac = std::max(0, std::min(hpwlfx::GPOS_BITS - 1 - integer_bits, W));
    const hpwlfx_ref::HostScalars tables = hpwlfx_ref::host_scalars(p, W);
    h.lut_lo = tables.lut_lo;
    h.lut_delta = tables.lut_delta;
    const float inv_lut_step = 1.0f / (sw_flat::PL_LUT_STEP_NORM * p.gamma);
    const int64_t lut_last = (int64_t)h.lut_lo.size() - 1;
    h.d_sat = (int64_t)std::ceil((double)lut_last * sw_flat::PL_LUT_STEP_NORM * p.gamma * std::ldexp(1.0, h.pos_frac));
    h.d_shift = std::max(0, bits_needed(h.d_sat) - (hpwlfx::D_PORT_BITS + 1));
    h.lut_scale = hpwlfx_ref::scaled((double)inv_lut_step * std::ldexp(1.0, hpwlfx::GIDX_FRAC - h.pos_frac + h.d_shift));
    const int F = W + 4, T = hpwlfx::RECIP_TABLE_BITS;
    for (int cell = 0; cell < (1 << T); cell++) {
        const double mid = 1.0 + (cell + 0.5) / (double)(int64_t(1) << T);
        h.seed_y0.push_back((int64_t)std::floor(std::ldexp(1.0 / mid, F)));
    }
    return h;
}

int failures = 0;

// The reciprocal's narrowed words for EVERY B: m y0 is monotone in B within a cell and y1 monotone in eps,
// so a cell's extremes are at its lowest and highest B. Meow.
template <class Cfg>
void check_seed_cells(const GammaHost& h)
{
    constexpr int F = Cfg::F, LEAD = Cfg::LEAD, T = hpwlfx::RECIP_TABLE_BITS, E = Cfg::EPS_BITS;
    using i128 = __int128;
    long bad = 0;
    int64_t eps_min = 0, eps_max = 0;
    for (int cell = 0; cell < (1 << T); cell++)
        for (i128 b_frac : {i128(0), (i128(1) << (LEAD - T)) - 1}) {
            const i128 Bn = (i128(1) << LEAD) + (i128(cell) << (LEAD - T)) + b_frac, y0 = h.seed_y0[cell];
            const i128 my = (Bn * y0) >> LEAD, eps = my - (i128(1) << F);
            const i128 y1 = (y0 * ((i128(2) << F) - my)) >> F;
            eps_min = std::min(eps_min, (int64_t)eps);
            eps_max = std::max(eps_max, (int64_t)eps);
            bad += eps < -(i128(1) << (E - 1)) || eps >= (i128(1) << (E - 1)) || y1 <= 0 || y1 >= (i128(1) << F)
                   || y0 <= (i128(1) << (F - 1)) || y0 >= (i128(1) << F);
        }
    printf("[4] WIDTHS    seed cells: eps in [%lld, %lld], fits %d bits; %ld cell ends outside a word (need 0)\n",
           (long long)eps_min, (long long)eps_max, E, bad);
    failures += bad != 0;
}

struct DeviceAxis { std::vector<int64_t> grad; int64_t hpwl = 0; };

// One axis through the device chunk function, chunk by chunk, as hpwl_gradient_CU's compute_pass: positions
// (borrowed rows sent), refresh macro pins, the beat loop, fold macro pins, in exact integers. Meow.
template <class Cfg>
DeviceAxis run_device(const sw_flat::Placer& placer, int axis)
{
    constexpr bool GAMMA = IsGamma<Cfg>::value;
    const hpwlfx_ref::HostScalars h = hpwlfx_ref::host_scalars(placer, Cfg::V);
    const GammaHost gh = GAMMA ? gamma_host(placer, Cfg::V) : GammaHost{};
    const int P = GAMMA ? gh.pos_frac : h.pos_frac;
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

    hpwlfx::FixedScalars sc;
    hpwlfx::GammaScalars gsc;
    if constexpr (GAMMA) {
        // The device right-shifts only, and u's 0.05 is a hardware constant: hold the host to both. Meow.
        const hpwlfx_ref::Scaled step = hpwlfx_ref::scaled((double)sw_flat::PL_LUT_STEP_NORM);
        if (gh.lut_scale.shift < 0 || gh.d_sat >= (int64_t(1) << 34) ||
            step.mult != (1 << 23) + (int64_t)hpwlfx::STEP_MULT_LO || step.shift != hpwlfx::STEP_SHIFT) {
            fprintf(stderr, "gamma scalars outside the device's: lut shift %d, d_sat %lld, step %lld >> %d\n", gh.lut_scale.shift,
                    (long long)gh.d_sat, (long long)step.mult, step.shift);
            exit(2);
        }
        gsc = {hpwlfx::mlo_t(gh.lut_scale.mult - (int64_t(1) << 23)), gh.lut_scale.shift, ap_uint<34>(gh.d_sat), gh.d_shift,
               (int)gh.lut_lo.size()};
    } else {
        if (h.lut_scale.shift < 0 || h.gamma_scale.shift < 0) { fprintf(stderr, "negative scalar shift: the device right-shifts only\n"); exit(2); }
        sc = {hpwlfx::mlo_t(h.lut_scale.mult - (int64_t(1) << 23)), h.lut_scale.shift,
              hpwlfx::mlo_t(h.gamma_scale.mult - (int64_t(1) << 23)), h.gamma_scale.shift, P, (int)h.lut_lo.size()};
    }
    const std::vector<int64_t>& lut_lo = GAMMA ? gh.lut_lo : h.lut_lo;
    const std::vector<int64_t>& lut_delta = GAMMA ? gh.lut_delta : h.lut_delta;

    DeviceAxis out;
    out.grad.assign(dev.slot_images.size(), 0);
    int64_t hpwl_q = 0;
    for (int k = 0; k < (int)dev.desc.size(); k++) {
        const pinrec::ChunkDesc& desc = dev.desc[k];
        const long base = (long)desc.slot_beat_offset * pinrec::LANES;
        const int num_slots = desc.num_slot_beats * pinrec::LANES;
        std::vector<int64_t> pos_q(num_slots);
        for (int s = 0; s < num_slots; s++) pos_q[s] = hpwlfx_ref::to_fixed(pos_slots[base + s], P);
        // FIXED_PIN slots: the float image holds fl(node + offset); the model floors node and offset
        // separately, so the host builds these constants in fixed instead. Meow.
        const packer::Encoded& enc = placer.chunked.chunks[k].enc;
        for (size_t node = 0; node < enc.kind.size(); node++)
            if (enc.kind[node] == packer::FIXED_PIN && enc.node_slot[node] >= 0)
                pos_q[enc.node_slot[node]] = hpwlfx_ref::to_fixed(node_pos[enc.base_node[node]], P)
                                           + hpwlfx_ref::to_fixed(enc.pinned_offset[node][axis], P);
        // refresh_macro_pins in fixed: pin = floor(macro 2^P) + floor(offset 2^P), the model's lane_parts. Meow.
        for (int t = desc.macro_beat_offset; t < desc.macro_beat_offset + desc.num_macro_beats; t++) {
            const pinrec::MacroBeat& beat = dev.macro_beats[t];
            if (beat.macro_slot == pinrec::MACRO_BEAT_SKIP) continue;
            for (int lane = 0; lane < pinrec::LANES; lane++)
                if (beat.lane_valid >> lane & 1)
                    pos_q[pinrec::macro_lane_slot(beat, lane)] = pos_q[beat.macro_slot] + hpwlfx_ref::to_fixed(dev.macro_offsets[t].v[lane], P);
        }
        hls::stream<pinrec::RecordBeat> records;
        hls::stream<ap_uint<72>> table_in;
        hls::stream<hpwlfx::GradBeatQ<Cfg>> grad_out;
        for (int b = 0; b < desc.num_beats; b++) {
            pinrec::RecordBeat rb;
            std::memcpy(&rb, &dev.records[((size_t)desc.record_beat_offset + b) * pinrec::LANES], sizeof rb);
            records.write(rb);
        }
        for (float offset : dev.offset_table) table_in.write(ap_uint<72>(ap_int<72>(hpwlfx_ref::to_fixed(offset, P))));
        for (size_t i = 0; i < lut_lo.size(); i++)
            table_in.write((ap_uint<72>(lut_delta[i]) << hpwlfx::LUT_DELTA_LSB) | ap_uint<72>(lut_lo[i]));
        for (int g = 0; g < pinrec::NUM_GROUP_ENDS; g++) table_in.write(ap_uint<72>(dev.group_ends[k * pinrec::NUM_GROUP_ENDS + g]));
        const int movable_slot_beats = desc.first_fixed_slot / pinrec::LANES;
        int64_t chunk_hpwl_q = 0;
        if constexpr (GAMMA) {
            for (size_t cell = 0; cell < gh.seed_y0.size(); cell++)
                table_in.write((ap_uint<72>(cell * gh.seed_y0[cell]) << hpwlfx::SEED_CELL_Y0_LSB) | ap_uint<72>(gh.seed_y0[cell]));
            hls::stream<hpwlfx::PosBeatG> pos_in;
            for (int b = 0; b < desc.num_slot_beats; b++) {
                hpwlfx::PosBeatG beat;
                for (int j = 0; j < pinrec::LANES; j++) beat.v[j] = ap_int<hpwlfx::GPOS_BITS>(pos_q[b * pinrec::LANES + j]);
                pos_in.write(beat);
            }
            hpwlfx::wa_gamma_chunk<Cfg>(records, pos_in, table_in, grad_out, desc.num_slot_beats, movable_slot_beats,
                                        (int)dev.offset_table.size(), desc.num_beats, desc.first_fixed_slot, dev.offset_bits, gsc, chunk_hpwl_q);
        } else {
            hls::stream<hpwlfx::PosBeatQ> pos_in;
            for (int b = 0; b < desc.num_slot_beats; b++) {
                hpwlfx::PosBeatQ beat;
                for (int j = 0; j < pinrec::LANES; j++) beat.v[j] = hpwlfx::pos_t(pos_q[b * pinrec::LANES + j]);
                pos_in.write(beat);
            }
            hpwlfx::wa_fixed_chunk<Cfg>(records, pos_in, table_in, grad_out, desc.num_slot_beats, movable_slot_beats,
                                        (int)dev.offset_table.size(), desc.num_beats, desc.first_fixed_slot, dev.offset_bits, sc, chunk_hpwl_q);
        }
        hpwl_q += chunk_hpwl_q;
        std::vector<int64_t> grad(num_slots, 0);
        for (int b = 0; b < movable_slot_beats; b++) {
            const hpwlfx::GradBeatQ<Cfg> beat = grad_out.read();
            for (int j = 0; j < pinrec::LANES; j++) grad[b * pinrec::LANES + j] = (int64_t)beat.v[j];
        }
        // fold_macro_pins in exact integers (order-free). Meow.
        std::unordered_map<long, int64_t> running;
        for (int t = desc.macro_beat_offset; t < desc.macro_beat_offset + desc.num_macro_beats; t++) {
            const pinrec::MacroBeat& beat = dev.macro_beats[t];
            if (beat.macro_slot == pinrec::MACRO_BEAT_SKIP) continue;
            int64_t& sum = running[beat.macro_slot];
            if (beat.flags & pinrec::MACRO_BEAT_FIRST) sum = 0;
            for (int lane = 0; lane < pinrec::LANES; lane++)
                if (beat.lane_valid >> lane & 1) sum += grad[pinrec::macro_lane_slot(beat, lane)];
            if (beat.flags & pinrec::MACRO_BEAT_LAST) grad[beat.macro_slot] = sum;
        }
        for (int s = 0; s < num_slots; s++) out.grad[base + s] = grad[s];
    }
    out.hpwl = hpwl_q << (pinrec::HPWL_FRAC_BITS - P);
    return out;
}

// Chunk slots that get a gradient: the model's out range per chunk. Meow.
std::vector<long> chunk_slots(const sw_flat::Placer& p)
{
    std::vector<long> slots;
    for (int k = 0; k < p.chunked.num_chunks; k++)
        for (long slot = p.layout.chunk_first_slot[k]; slot < p.stream.chunk_movable_end[k]; slot++) slots.push_back(slot);
    return slots;
}

long count_diff(const std::vector<long>& slots, const std::vector<int64_t>& a, const std::vector<int64_t>& b)
{
    long differing = 0;
    for (long slot : slots)
        if (a[slot] != b[slot] && ++differing <= 3 && getenv("WA_DEBUG"))
            printf("    slot %ld: %lld vs %lld\n", slot, (long long)a[slot], (long long)b[slot]);
    return differing;
}

void check_hpwl(const char* name, int axis, int64_t device, int64_t model)
{
    printf("[3] HPWL      %-6s axis %d: device %lld, model %lld %s\n", name, axis, (long long)device, (long long)model,
           device == model ? "" : "MISMATCH");
    failures += device != model;
}

// The model's integers per slot and axis. The capture order is chunk, slot, then Gradient's two arguments
// in the order the compiler evaluates them: whichever of (x, y) and (y, x) `golden` matches. Meow.
void unpack_capture(const std::vector<int64_t>& captured, const std::vector<long>& slots, const std::vector<int64_t> golden[2],
                    std::vector<int64_t> model[2])
{
    long order_diff[2] = {0, 0};
    for (size_t i = 0; i < slots.size(); i++)
        for (int axis = 0; axis < 2; axis++) {
            order_diff[0] += captured[2 * i + axis] != golden[axis][slots[i]];
            order_diff[1] += captured[2 * i + 1 - axis] != golden[axis][slots[i]];
        }
    const int y_first = order_diff[1] < order_diff[0];
    for (size_t i = 0; i < slots.size(); i++)
        for (int axis = 0; axis < 2; axis++) model[axis][slots[i]] = captured[2 * i + (y_first ? 1 - axis : axis)];
}

template <class Cfg>
void check_fx_variant(const char* name, const sw_flat::Placer& placer, const std::vector<long>& slots, const int64_t model_hpwl[2])
{
    hpwlfx_ref::WidthViolations widths;
    for (int axis = 0; axis < 2; axis++) {
        const std::vector<int64_t> ref = hpwlfx_ref::reference_gradient<Cfg::V, Cfg::A_MUL>(placer, axis, widths);
        const DeviceAxis device = run_device<Cfg>(placer, axis);
        const long diff = count_diff(slots, device.grad, ref);
        printf("[2] DEVICE    %-6s axis %d: %ld of %zu slots differ from the reference (need 0)\n", name, axis, diff, slots.size());
        failures += diff != 0;
        check_hpwl(name, axis, device.hpwl, model_hpwl[axis]);
    }
    printf("[4] WIDTHS    %-6s %ld values outside the device widths (need 0)%s", name, widths.total(), widths.total() ? ":" : "\n");
    if (widths.total())
        printf(" x %ld d %ld B %ld C %ld wa %ld diff %ld u %ld g %ld lane %ld grad %ld\n",
               widths.x, widths.d, widths.B, widths.C, widths.wa, widths.diff, widths.u, widths.g, widths.lane, widths.grad);
    failures += widths.total() != 0;
}

void run_fx(const sw_flat::Placer& placer, const std::vector<long>& slots, const std::vector<int64_t>& captured, const int64_t model_hpwl[2])
{
    hpwlfx_ref::WidthViolations widths24;
    const std::vector<int64_t> ref24[2] = {hpwlfx_ref::reference_gradient<24, 24>(placer, 0, widths24),
                                           hpwlfx_ref::reference_gradient<24, 24>(placer, 1, widths24)};
    std::vector<int64_t> model[2] = {std::vector<int64_t>(placer.layout.role.size(), 0), std::vector<int64_t>(placer.layout.role.size(), 0)};
    unpack_capture(captured, slots, ref24, model);
    printf("[info]        the merged model's die-frame default vs the 11-06 model (wa_fixed_ref.hpp): %ld of %zu slot-axes differ "
           "(not a verdict: its reciprocal is normalized)\n", count_diff(slots, model[0], ref24[0]) + count_diff(slots, model[1], ref24[1]),
           2 * slots.size());

    check_fx_variant<hpwlfx::WaCfg<24>>("fx24", placer, slots, model_hpwl);
    check_fx_variant<hpwlfx::WaCfg<26, 23>>("fx26t", placer, slots, model_hpwl);
    check_fx_variant<hpwlfx::WaCfg<26>>("fx26", placer, slots, model_hpwl);
    check_fx_variant<hpwlfx::WaCfg<26, 26, true>>("fx26s", placer, slots, model_hpwl);
    check_fx_variant<hpwlfx::WaCfg<32>>("fx32", placer, slots, model_hpwl);

    hpwlfx_ref::WidthViolations widths26;
    long control = 0;
    for (int axis = 0; axis < 2; axis++)
        control += count_diff(slots, hpwlfx_ref::reference_gradient<26, 26>(placer, axis, widths26), ref24[axis]);
    printf("[5] CONTROL   V=26 vs V=24 reference: %ld slot-axes differ (need > 0)\n", control);
    failures += control == 0;
}

template <class Cfg>
void run_gamma(const char* name, const sw_flat::Placer& placer, const std::vector<long>& slots, const std::vector<int64_t>& captured,
               const int64_t model_hpwl[2])
{
    const GammaHost host = gamma_host(placer, Cfg::W);
    printf("[info]        %s: P = %d, d_sat = %lld, d_shift = %d\n", name, host.pos_frac, (long long)host.d_sat, host.d_shift);
    check_seed_cells<Cfg>(host);
    hpwlfx::width_violations() = 0;
    const DeviceAxis device[2] = {run_device<Cfg>(placer, 0), run_device<Cfg>(placer, 1)};
    const std::vector<int64_t> device_grad[2] = {device[0].grad, device[1].grad};
    std::vector<int64_t> model[2] = {std::vector<int64_t>(placer.layout.role.size(), 0), std::vector<int64_t>(placer.layout.role.size(), 0)};
    unpack_capture(captured, slots, device_grad, model);
    long nonzero = 0;
    for (int axis = 0; axis < 2; axis++) {
        const long diff = count_diff(slots, device[axis].grad, model[axis]);
        printf("[2] DEVICE    %-6s axis %d: %ld of %zu slots differ from the model's integers (need 0)\n", name, axis, diff, slots.size());
        failures += diff != 0;
        check_hpwl(name, axis, device[axis].hpwl, model_hpwl[axis]);
        for (long slot : slots) nonzero += model[axis][slot] != 0;
    }
    printf("[4] WIDTHS    %-6s %ld values outside the device's narrowed words (need 0)\n", name, hpwlfx::width_violations());
    for (const auto& [line, count] : hpwlfx::width_violation_lines()) printf("    wa_gamma_hw.hpp:%d  %ld\n", line, count);
    failures += hpwlfx::width_violations() != 0;
    printf("[5] CONTROL   the model's gradient is nonzero on %ld slot-axes (need > 0)\n", nonzero);
    failures += nonzero == 0;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: wa_fixed_check <config.toml> [iterations]\n"); return 2; }
    const int iterations = argc > 2 ? atoi(argv[2]) : 30;
    sw_flat::PlacerConfig cfg = sw_flat::read_placer_config(argv[1]);
    cfg.dump_schedule_trace = false;
    // The model writes its headroom CSV here (since the quality study's model, 2026-11-11). Meow.
    cfg.output_dir = std::string(argv[1]) + ".out";
    std::filesystem::create_directories(cfg.output_dir);
    if (!(cfg.wa_sums_tree && cfg.grad_merge_stream && cfg.hpwl_fixed && cfg.wa_exp_lut)) {
        fprintf(stderr, "wa_fixed_check: the config must set wa_sums = \"tree\", grad_merge = \"stream\", hpwl = \"fixed\", wa_exp = \"lut\"\n");
        return 2;
    }
    const bool gamma = cfg.wa_widths.find("frame=gamma") != std::string::npos;
    const std::string name = gamma ? cfg.wa_widths.substr(5, cfg.wa_widths.find(',') - 5) : "fx";
    if (gamma && name != "R24" && name != "R22") { fprintf(stderr, "wa_fixed_check: wa_widths must start name=R24 or name=R22\n"); return 2; }
    wa_capture::frac = name == "R22" ? 22 : 24;

    sw_flat::Placer placer;
    placer.setup(cfg);
    placer.run_until(iterations);
    if (placer.nan_detected) { printf("FAIL %s: NaN before iteration %d\n", placer.design.name.c_str(), iterations); return 1; }
    const std::vector<long> slots = chunk_slots(placer);

    std::vector<int64_t> captured;
    wa_capture::sink = &captured;
    std::vector<sw_flat::Gradient> model_out = placer.next.probe_grad;
    placer.compute_fixed_gradient(model_out);
    wa_capture::sink = nullptr;
    if (captured.size() != 2 * slots.size()) {
        printf("FAIL: captured %zu model values, expected %zu\n", captured.size(), 2 * slots.size());
        return 1;
    }
    int64_t model_hpwl[2];
    placer.stream_hpwl_fixed_point(true, model_hpwl);

    if (!gamma) run_fx(placer, slots, captured, model_hpwl);
    else if (name == "R24") run_gamma<hpwlfx::GammaCfg<24>>("R24", placer, slots, captured, model_hpwl);
    else run_gamma<hpwlfx::GammaCfg<22>>("R22", placer, slots, captured, model_hpwl);

    printf("%s %s %s: %d chunks, %zu gradient slots, iteration %d\n", failures ? "FAIL" : "PASS", name.c_str(),
           placer.design.name.c_str(), placer.chunked.num_chunks, slots.size(), placer.iteration);
    return failures ? 1 : 0;
}
