// wa_fixed_check -- the fixed-point beat-loop prototype (wa_fixed_top.hpp, the C that is synthesized)
// vs host/sw_flat/placer/wa_fixed.cpp, BIT FOR BIT, on a real design's record stream. No tolerance.
//
//   wa_fixed_check <config.toml> [iterations=30]
//
// Positions: the initial placement plus `iterations` float steps, so nets have real spans. Then, both axes:
//   [1] MODEL     the reference (wa_fixed_ref.hpp) at V = 24 equals the model's own integers per chunk
//                 slot (captured before the float conversion, model_capture.cpp): the reference IS the model
//   [2] DEVICE    for every variant, the HLS C's per-slot gradient (after an exact host-side macro fold)
//                 equals the reference at that variant's width; at V = 24 also the model's integers
//   [3] HPWL      every variant's HPWL equals the model's stream_hpwl_fixed_point
//   [4] WIDTHS    no value of the reference falls outside the device's ap_int width (it would wrap there)
//   [5] CONTROL   the V = 26 reference differs from the V = 24 one on some slots, so [2] can fail
// Exits 0 only if every check passes. Meow.

#include "wa_fixed_top.hpp"
#include "wa_fixed_ref.hpp"
#include "borrowed_fusion.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace wa_capture { extern std::vector<int64_t>* sink; }

namespace {

using hpwlfx_ref::HostScalars;

struct DeviceAxis { std::vector<int64_t> grad; int64_t hpwl = 0; long refresh_offset_mismatch = 0; };

// One axis through wa_fixed_chunk, chunk by chunk, as hpwl_gradient_CU's compute_pass: positions
// (borrowed rows sent), refresh macro pins, the beat loop, fold macro pins, in exact integers. Meow.
template <class Cfg>
DeviceAxis run_device(const sw_flat::Placer& placer, int axis)
{
    constexpr int V = Cfg::V;
    const HostScalars h = hpwlfx_ref::host_scalars(placer, V);
    const int P = h.pos_frac;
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

    if (h.lut_scale.shift < 0 || h.gamma_scale.shift < 0) { fprintf(stderr, "negative scalar shift: the device right-shifts only\n"); exit(2); }
    hpwlfx::FixedScalars sc;
    sc.lut_mult_lo = hpwlfx::mlo_t(h.lut_scale.mult - (int64_t(1) << 23));
    sc.lut_shift = h.lut_scale.shift;
    sc.gamma_mult_lo = hpwlfx::mlo_t(h.gamma_scale.mult - (int64_t(1) << 23));
    sc.gamma_shift = h.gamma_scale.shift;
    sc.pos_frac = P;
    sc.lut_size = (int)h.lut_lo.size();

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
        hls::stream<hpwlfx::PosBeatQ> pos_in;
        hls::stream<ap_uint<72>> table_in;
        hls::stream<hpwlfx::GradBeatQ<Cfg>> grad_out;
        for (int b = 0; b < desc.num_beats; b++) {
            pinrec::RecordBeat rb;
            std::memcpy(&rb, &dev.records[((size_t)desc.record_beat_offset + b) * pinrec::LANES], sizeof rb);
            records.write(rb);
        }
        for (int b = 0; b < desc.num_slot_beats; b++) {
            hpwlfx::PosBeatQ beat;
            for (int j = 0; j < pinrec::LANES; j++) beat.v[j] = hpwlfx::pos_t(pos_q[b * pinrec::LANES + j]);
            pos_in.write(beat);
        }
        for (float offset : dev.offset_table) table_in.write(ap_uint<72>(ap_int<72>(hpwlfx_ref::to_fixed(offset, P))));
        for (size_t i = 0; i < h.lut_lo.size(); i++)
            table_in.write((ap_uint<72>(h.lut_delta[i]) << hpwlfx::LUT_DELTA_LSB) | ap_uint<72>(h.lut_lo[i]));
        for (int g = 0; g < pinrec::NUM_GROUP_ENDS; g++) table_in.write(ap_uint<72>(dev.group_ends[k * pinrec::NUM_GROUP_ENDS + g]));
        const int movable_slot_beats = desc.first_fixed_slot / pinrec::LANES;
        int64_t chunk_hpwl_q = 0;
        hpwlfx::wa_fixed_chunk<Cfg>(records, pos_in, table_in, grad_out, desc.num_slot_beats, movable_slot_beats,
                                    (int)dev.offset_table.size(), desc.num_beats, desc.first_fixed_slot, dev.offset_bits, sc, chunk_hpwl_q);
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

int failures = 0;

void report_widths(const char* name, const hpwlfx_ref::WidthViolations& w)
{
    printf("[4] WIDTHS    %-6s %ld values outside the device widths (need 0)%s", name, w.total(), w.total() ? ":" : "\n");
    if (w.total())
        printf(" x %ld d %ld B %ld C %ld wa %ld diff %ld u %ld g %ld lane %ld grad %ld\n",
               w.x, w.d, w.B, w.C, w.wa, w.diff, w.u, w.g, w.lane, w.grad);
    failures += w.total() != 0;
}

template <class Cfg>
void check_variant(const char* name, const sw_flat::Placer& placer, const std::vector<long>& slots,
                   const std::vector<int64_t> model[2], const int64_t model_hpwl[2])
{
    hpwlfx_ref::WidthViolations widths;
    for (int axis = 0; axis < 2; axis++) {
        const std::vector<int64_t> ref = hpwlfx_ref::reference_gradient<Cfg::V, Cfg::A_MUL>(placer, axis, widths);
        const DeviceAxis device = run_device<Cfg>(placer, axis);
        const long diff = count_diff(slots, device.grad, ref);
        printf("[2] DEVICE    %-6s axis %d: %ld of %zu slots differ from the reference (need 0)\n", name, axis, diff, slots.size());
        failures += diff != 0;
        if (model) {
            const long model_diff = count_diff(slots, device.grad, model[axis]);
            printf("[2] DEVICE    %-6s axis %d: %ld of %zu slots differ from the model's integers (need 0)\n", name, axis, model_diff, slots.size());
            failures += model_diff != 0;
        }
        const bool same_hpwl = device.hpwl == model_hpwl[axis];
        printf("[3] HPWL      %-6s axis %d: device %lld, model %lld %s\n", name, axis, (long long)device.hpwl, (long long)model_hpwl[axis],
               same_hpwl ? "" : "MISMATCH");
        failures += !same_hpwl;
    }
    report_widths(name, widths);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: wa_fixed_check <config.toml> [iterations]\n"); return 2; }
    const int iterations = argc > 2 ? atoi(argv[2]) : 30;
    sw_flat::PlacerConfig cfg = sw_flat::read_placer_config(argv[1]);
    cfg.dump_schedule_trace = false;
    if (!(cfg.wa_sums_tree && cfg.grad_merge_stream && cfg.hpwl_fixed && cfg.wa_exp_lut)) {
        fprintf(stderr, "wa_fixed_check: the config must set wa_sums = \"tree\", grad_merge = \"stream\", hpwl = \"fixed\", wa_exp = \"lut\"\n");
        return 2;
    }
    sw_flat::Placer placer;
    placer.setup(cfg);
    placer.run_until(iterations);
    if (placer.nan_detected) { printf("FAIL %s: NaN before iteration %d\n", placer.design.name.c_str(), iterations); return 1; }
    const std::vector<long> slots = chunk_slots(placer);

    // The model's own integers: chunk by chunk, slot by slot, two per slot (x and y, in the order the
    // compiler evaluates Gradient's arguments). Meow.
    std::vector<int64_t> captured;
    wa_capture::sink = &captured;
    std::vector<sw_flat::Gradient> model_out = placer.next.probe_grad;
    placer.compute_fixed_gradient(model_out);
    wa_capture::sink = nullptr;
    if (captured.size() != 2 * slots.size()) {
        printf("FAIL: captured %zu model values, expected %zu\n", captured.size(), 2 * slots.size());
        return 1;
    }
    hpwlfx_ref::WidthViolations widths24;
    std::vector<int64_t> ref24[2] = {hpwlfx_ref::reference_gradient<24, 24>(placer, 0, widths24),
                                     hpwlfx_ref::reference_gradient<24, 24>(placer, 1, widths24)};
    std::vector<int64_t> model[2] = {std::vector<int64_t>(placer.layout.role.size(), 0), std::vector<int64_t>(placer.layout.role.size(), 0)};
    long order_diff[2] = {0, 0};   // the capture order as (x, y), and as (y, x)
    for (size_t i = 0; i < slots.size(); i++)
        for (int axis = 0; axis < 2; axis++) {
            order_diff[0] += captured[2 * i + axis] != ref24[axis][slots[i]];
            order_diff[1] += captured[2 * i + 1 - axis] != ref24[axis][slots[i]];
        }
    const int y_first = order_diff[1] < order_diff[0];
    for (size_t i = 0; i < slots.size(); i++)
        for (int axis = 0; axis < 2; axis++) model[axis][slots[i]] = captured[2 * i + (y_first ? 1 - axis : axis)];
    const long model_diff = std::min(order_diff[0], order_diff[1]);
    printf("[1] MODEL     reference V=24: %ld of %zu slot-axes differ from the model's integers (need 0)\n", model_diff, 2 * slots.size());
    failures += model_diff != 0;
    int64_t model_hpwl[2];
    placer.stream_hpwl_fixed_point(true, model_hpwl);

    check_variant<hpwlfx::WaCfg<24>>("fx24", placer, slots, model, model_hpwl);
    check_variant<hpwlfx::WaCfg<26, 23>>("fx26t", placer, slots, nullptr, model_hpwl);
    check_variant<hpwlfx::WaCfg<26>>("fx26", placer, slots, nullptr, model_hpwl);
    check_variant<hpwlfx::WaCfg<26, 26, true>>("fx26s", placer, slots, nullptr, model_hpwl);
    check_variant<hpwlfx::WaCfg<32>>("fx32", placer, slots, nullptr, model_hpwl);

    hpwlfx_ref::WidthViolations widths26;
    long control = 0;
    for (int axis = 0; axis < 2; axis++)
        control += count_diff(slots, hpwlfx_ref::reference_gradient<26, 26>(placer, axis, widths26), ref24[axis]);
    printf("[5] CONTROL   V=26 vs V=24 reference: %ld slot-axes differ (need > 0)\n", control);
    failures += control == 0;

    printf("%s %s: %d chunks, %zu gradient slots, P = %d, iteration %d\n", failures ? "FAIL" : "PASS", placer.design.name.c_str(),
           placer.chunked.num_chunks, slots.size(), hpwlfx_ref::pos_frac_bits(placer.die_w, placer.die_h, 24), placer.iteration);
    return failures ? 1 : 0;
}
