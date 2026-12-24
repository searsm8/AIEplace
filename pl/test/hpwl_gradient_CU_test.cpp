// Verify hpwl_gradient_CU (src/modules/hpwl_gradient_CU.hpp) -- WA gradient for a design split into
// chunks: borrowed positions out, borrowed gradients back, through the borrowers' borrowed rows (#41, #47).
// The exchange is iteration_update_CU's (#47 B4 = A), so here its golden, borrowed_fusion.hpp's
// fused_send before the CU and fused_merge after (iteration_update_CU_test holds the device to them).
// From vck5000/test/hpwl_gradient_computer_v2_test.cpp @ 41f2193 (#45). Meow.
//
// Golden: wa_gradient_golden.hpp (sw_only's WA partial in double from the PARSED netlist), so it
// is independent of the partition, homes, borrowed slots and borrowed layout. Each movable parsed
// node's device gradient is read from its OWNER chunk's slot. Borrowed slots and macro-pin slots
// start as NaN, so a missed send, refresh or fold cannot pass.
//
//   [1] STRUCTURE  vs same-LUT golden, rel_rms < 1e-5, max_rel < 1e-3, both axes:
//                  capacity 4096 (several chunks), 2560 (bare cut, many owner blocks per borrower) and
//                  1M (one chunk, nothing borrowed)
//   [2] LUT BUDGET vs true-exp golden, rel_rms < 1e-4, max_rel < 1e-3 (chunked config)
//   [3] ZERO       movable nodes with no in-scope pin get exactly 0
//   [4] HPWL       the total-HPWL by-product, bit-exact vs the golden's integer sum; the golden's
//                  quantization within 2^-HPWL_FRAC_BITS per net of the exact double sum
//   [5] COVERAGE   several chunks; borrowed cells and macros exist; borrowed gradients carry a
//                  real share of the total (a dropped merge would be visible); borrowers with many
//                  owner blocks, and blocks of several rows. The device exchange's ring buffers are
//                  iteration_update_CU_test's to cover, not this harness's. Meow.
//   [6] FETCH      the two-port record fetch: 136 ranges (on/off 4 KB blocks, odd/even block counts,
//                  empty, one block) come out in buffer order, each port carrying its parity's blocks;
//                  and [1] ran chunks unaligned at both ends with an odd block count. Meow.
//
// `hpwl_gradient_CU_test --netlist FILE [CAPACITY]` runs [1]+[4] on a real design (FILE from
// `make -C host/sw_flat netlists`); CAPACITY defaults to the on-chip SLOT_CAPACITY. Meow.

//
// Built with -DPL_WA_FIXED (hpwl_gradient_CU_fixed_test) the R24 CU runs, fed the host's fixed tables
// (wa_fixed_device.hpp): [1]/[2] hold it to the same double goldens and tolerances, and [4]'s golden is the
// model's HPWL (positions floored to Q.P node and offset apart, spans summed). Its bit-for-bit gate against the
// R24 model is host/sw_flat's check-record-stream; this one covers the synthetic corner cases. Meow.

#include "tier1_stub.hpp"                  // PL_TIER1_STUB + hls::stream stand-in, BEFORE the module
#include "wa_gradient_golden.hpp"
#include "modules/hpwl_gradient_CU.hpp"
#include "borrowed_fusion.hpp"
#ifdef PL_WA_FIXED
#include "wa_fixed_device.hpp"
#endif
#ifdef PL_HPWL_COUNTERS
#include "hpwl_counters_check.hpp"
#endif

#include <cstdio>

using namespace plalgo;

struct DeviceAxis {
    int64_t hpwl_total_fixed = -1;
    std::vector<float>   node_grad;   // per parsed node
};

static DeviceAxis run_axis(const packer::Chunked& ch, size_t num_parsed, int axis, const std::vector<float>& node_pos,
                           const golden::Lut& lut) {
#ifdef PL_WA_FIXED
    packer::ChunkedDevice dev = packer::chunked_device_arrays(ch, axis, node_pos);
    const pinrec::WaFixedScalars wa_scalars = sw_flat::wa_fixed_scalars(golden::GAMMA, golden::PLACE_STEP_NORM, (int)golden::EXTENT,
                                                                        (int)golden::EXTENT, lut.size);
    const std::vector<int32_t> offset_table = sw_flat::wa_fixed_device_tables(ch, axis, node_pos, wa_scalars.pos_frac, dev);
    const std::vector<int32_t> exp_lut = sw_flat::wa_fixed_exp_lut(lut.size, golden::PLACE_STEP_NORM);
#else
    const packer::ChunkedDevice dev = packer::chunked_device_arrays(ch, axis, node_pos);
#endif
    const auto parcels = sw_flat::borrowed_parcels(ch);
    std::vector<float> pos_slots = dev.slot_images;
    for (int j = 0; j < ch.num_chunks; j++) sw_flat::fused_send(ch, j, parcels[j], pos_slots);   // iteration_update_CU's STEP, before
    std::vector<pinrec::RecordBeat> records(dev.records.size() / pinrec::LANES);
    std::memcpy(records.data(), dev.records.data(), dev.records.size() * sizeof(uint32_t));
    std::vector<pinrec::SlotBeat> pos(pos_slots.size() / pinrec::LANES);
    std::memcpy(pos.data(), pos_slots.data(), pos_slots.size() * sizeof(float));
    std::vector<pinrec::SlotBeat> grad(pos.size());
    for (auto& beat : grad) for (float& v : beat.v) v = NAN;     // unwritten slots stay visibly wrong
    DeviceAxis out;
#ifdef PL_HPWL_COUNTERS
    hls::stream<CounterMark> marks;
    hpwl_gradient_CU(dev.desc.data(), dev.group_ends.data(), (int)dev.desc.size(), records.data(), records.data(), pos.data(), dev.macro_beats.data(), dev.macro_offsets.data(),
                     dev.offset_table.data(), (int)dev.offset_table.size(), lut.table.data(), lut.size,
                     grad.data(), dev.offset_bits, 1.0f / golden::GAMMA, lut.inv_step, out.hpwl_total_fixed, marks);
    std::vector<CounterEntry> counter_log(MAX_COUNTER_ENTRIES + 1);
    cycle_recorder(marks, counter_log.data());
    counters::Summary summary;
    if (dev.desc.size() * 15 + 3 < (size_t)MAX_COUNTER_ENTRIES && counters::check_counter_log(counter_log.data(), dev.desc, false, summary))
        exit(1);
#elif defined(PL_WA_FIXED)
    hpwl_gradient_CU(dev.desc.data(), dev.group_ends.data(), (int)dev.desc.size(), records.data(), records.data(), pos.data(),
                     dev.macro_beats.data(), dev.macro_offsets.data(), offset_table.data(), (int)offset_table.size(),
                     exp_lut.data(), (int)exp_lut.size(), grad.data(), dev.offset_bits, wa_scalars, out.hpwl_total_fixed);
#else
    hpwl_gradient_CU(dev.desc.data(), dev.group_ends.data(), (int)dev.desc.size(), records.data(), records.data(), pos.data(), dev.macro_beats.data(), dev.macro_offsets.data(),
                     dev.offset_table.data(), (int)dev.offset_table.size(), lut.table.data(), lut.size,
                     grad.data(), dev.offset_bits, 1.0f / golden::GAMMA, lut.inv_step, out.hpwl_total_fixed);
#endif

    std::vector<float> grad_slots(grad.size() * pinrec::LANES);
    std::memcpy(grad_slots.data(), grad.data(), grad_slots.size() * sizeof(float));
    for (int j = 0; j < ch.num_chunks; j++) sw_flat::fused_merge(ch, j, parcels[j], grad_slots);   // iteration_update_CU's COMBINE, after
    out.node_grad.assign(num_parsed, NAN);
    for (int k = 0; k < ch.num_chunks; k++) {
        const packer::Chunk& c = ch.chunks[k];
        const long base = (long)dev.desc[k].slot_beat_offset * pinrec::LANES;
        for (size_t l = 0; l < c.work_node.size(); l++) {
            const int node = c.work_node[l];
            if (!c.borrowed[l] && (size_t)node < num_parsed && ch.global.work.movable[node])
                out.node_grad[node] = grad_slots[base + c.enc.node_slot[l]];
        }
    }
    return out;
}

#ifdef PL_WA_FIXED
// The R24 model's HPWL (wa_fixed.cpp stream_hpwl_fixed_point) over golden::hpwl_total_fixed's nets: each pin
// floor(node 2^P) + floor(offset 2^P), each net's span shifted to 2^-HPWL_FRAC_BITS units. A pin is at most two
// Q.P units below its exact position, so a span is within two units of its exact value. Meow.
static int64_t fixed_hpwl_golden(const packer::Netlist& nl, int axis, const std::vector<float>& node_pos, const std::vector<int>& large_nets,
                                 int pos_frac, double& exact, long& num_nets) {
    std::vector<char> keep(nl.nets.size(), 0);
    for (size_t n = 0; n < nl.nets.size(); n++) keep[n] = packer::in_scope(nl.nets[n]);
    for (int n : large_nets) keep[n] = 1;
    int64_t total = 0;
    exact = 0;
    num_nets = 0;
    for (size_t n = 0; n < nl.nets.size(); n++) {
        if (!keep[n]) continue;
        int64_t hi = INT64_MIN, lo = INT64_MAX;
        double hi_exact = -INFINITY, lo_exact = INFINITY;   // node + offset in double: golden::span rounds it to float. Meow.
        for (const packer::Pin& pin : nl.nets[n]) {
            const float offset = nl.offset_value[axis][pin.offset_key[axis]];
            const int64_t q = sw_flat::wa_fixed_q(node_pos[pin.node], pos_frac) + sw_flat::wa_fixed_q(offset, pos_frac);
            hi = std::max(hi, q);
            lo = std::min(lo, q);
            hi_exact = std::max(hi_exact, (double)node_pos[pin.node] + offset);
            lo_exact = std::min(lo_exact, (double)node_pos[pin.node] + offset);
        }
        total += (hi - lo) << (pinrec::HPWL_FRAC_BITS - pos_frac);
        exact += hi_exact - lo_exact;
        num_nets++;
    }
    return total;
}
#endif

static bool run_config(const char* label, const packer::Netlist& nl, long capacity, const std::vector<float> node_pos[2],
                       const golden::Lut& lut, bool check_lut_budget, packer::Chunked* keep = nullptr, int fm_passes = 1) {
    packer::Config cfg;
    cfg.partition_fm_passes = fm_passes;
    packer::Chunked ch = packer::encode_chunked(nl, cfg, capacity);
    if (packer::check_chunked(nl, ch, cfg)) { printf("FAIL [%s] chunked packer check\n", label); return false; }
    for (const auto& c : ch.chunks)
        if (c.enc.num_slots > SLOT_CAPACITY) { printf("FAIL [%s] a chunk exceeds on-chip capacity\n", label); return false; }
    const std::vector<int> large_nets = packer::chunked_large_nets(ch);
    std::vector<char> touched(nl.movable.size(), 0);
    for (const auto& net : nl.nets) if (packer::in_scope(net)) for (const auto& pin : net) touched[pin.node] = 1;
    for (int net : large_nets) for (const auto& pin : nl.nets[net]) touched[pin.node] = 1;

    bool ok = true;
    printf("     [%s] %d chunks, %ld borrowed, %zu large nets\n", label, ch.num_chunks, ch.num_borrowed, large_nets.size());
    for (int axis = 0; axis < 2; axis++) {
        const DeviceAxis dev = run_axis(ch, nl.movable.size(), axis, node_pos[axis], lut);
        const golden::Err s = golden::compare(nl, dev.node_grad, golden::wa_gradient(nl, axis, node_pos[axis], lut, true, large_nets));
        const bool s_ok = s.rel_rms < golden::STRUCT_RMS_TOL && s.max_rel < golden::STRUCT_MAX_TOL;
        printf("%s [1] [%s] axis %d structure: rel_rms=%.3e max_rel=%.3e\n", s_ok ? "ok  " : "FAIL", label, axis, s.rel_rms, s.max_rel);
        ok &= s_ok;
        if (check_lut_budget) {
            const golden::Err l = golden::compare(nl, dev.node_grad, golden::wa_gradient(nl, axis, node_pos[axis], lut, false, large_nets));
            const bool l_ok = l.rel_rms < golden::LUT_RMS_TOL && l.max_rel < golden::LUT_MAX_TOL;
            printf("%s [2] [%s] axis %d LUT budget: rel_rms=%.3e max_rel=%.3e\n", l_ok ? "ok  " : "FAIL", label, axis, l.rel_rms, l.max_rel);
            ok &= l_ok;
        }
        double hpwl_exact = 0;
        long hpwl_nets = 0;
#ifdef PL_WA_FIXED
        const int pos_frac = sw_flat::wa_fixed_pos_frac((int)golden::EXTENT, (int)golden::EXTENT);
        const int64_t hpwl_want = fixed_hpwl_golden(nl, axis, node_pos[axis], large_nets, pos_frac, hpwl_exact, hpwl_nets);
        const double hpwl_unit = std::ldexp(2.0, -pos_frac);
#else
        const int64_t hpwl_want = golden::hpwl_total_fixed(nl, axis, node_pos[axis], large_nets, &hpwl_exact, &hpwl_nets);
        const double hpwl_unit = std::ldexp(1.0, -pinrec::HPWL_FRAC_BITS);
#endif
        const double hpwl_quant_err = std::fabs((double)hpwl_want / (1 << pinrec::HPWL_FRAC_BITS) - hpwl_exact);
        const bool hpwl_ok = dev.hpwl_total_fixed == hpwl_want && hpwl_quant_err <= hpwl_nets * hpwl_unit;
        printf("%s [4] [%s] axis %d HPWL total: device=%lld golden=%lld (%ld nets, quantization %.2e)\n", hpwl_ok ? "ok  " : "FAIL",
               label, axis, (long long)dev.hpwl_total_fixed, (long long)hpwl_want, hpwl_nets, hpwl_quant_err);
        ok &= hpwl_ok;

        long untouched = 0, nonzero = 0;
        for (size_t node = 0; node < nl.movable.size(); node++)
            if (nl.movable[node] && !touched[node]) { untouched++; nonzero += dev.node_grad[node] != 0.0f; }
        if (nonzero) { printf("FAIL [3] [%s] axis %d: %ld of %ld untouched nodes non-zero\n", label, axis, nonzero, untouched); ok = false; }
    }
    if (keep) *keep = std::move(ch);
    return ok;
}

// [6] FETCH  the two-port record fetch alone (record_fetch.hpp): for ranges starting and ending on and off
// 4 KB blocks, odd and even block counts, inside one block and empty, the merged beats are the buffer's range
// in order, and each port carried exactly its parity's blocks. Meow.
static bool check_record_fetch() {
    std::vector<pinrec::RecordBeat> buffer(1200);
    for (size_t beat = 0; beat < buffer.size(); beat++)
        for (int lane = 0; lane < pinrec::LANES; lane++) buffer[beat].r[lane] = uint32_t(beat * pinrec::LANES + lane);
    long cases = 0, failures = 0;
    for (uint32_t first : {0u, 1u, 63u, 64u, 65u, 100u, 128u, 191u})
        for (uint32_t num_beats : {0u, 1u, 2u, 62u, 63u, 64u, 65u, 127u, 128u, 129u, 191u, 192u, 193u, 255u, 320u, 333u, 1000u}) {
            hls::stream<pinrec::RecordBeat> a_beats, b_beats, merged;
            read_record_blocks(buffer.data(), first, num_beats, 0, a_beats);
            read_record_blocks(buffer.data(), first, num_beats, 1, b_beats);
            uint32_t expect_a = 0;
            for (uint32_t beat = first; beat < first + num_beats; beat++)
                expect_a += ((beat / RECORD_BLOCK_BEATS - first / RECORD_BLOCK_BEATS) & 1) == 0;
            const bool split_ok = a_beats.size() == (int)expect_a && b_beats.size() == (int)(num_beats - expect_a);
            merge_record_blocks(a_beats, b_beats, first, num_beats, merged);
            bool order_ok = merged.size() == (int)num_beats;
            for (uint32_t i = 0; order_ok && i < num_beats; i++)
                order_ok = std::memcmp(merged.read().r, buffer[first + i].r, sizeof(pinrec::RecordBeat)) == 0;
            cases++;
            if (!split_ok || !order_ok) {
                failures++;
                printf("FAIL [6] fetch first=%u num_beats=%u: %s\n", first, num_beats, split_ok ? "out of order" : "wrong port split");
            }
        }
    printf("%s [6] fetch: %ld ranges, %ld wrong\n", failures ? "FAIL" : "ok  ", cases, failures);
    return failures == 0;
}

int main(int argc, char** argv) {
    packer::Netlist nl;
    const bool real = argc >= 3 && fixture::load_from_args(3, argv, nl);
    if (!real) {
        fixture::SyntheticSpec spec;
        spec.max_large_degree = pinrec::MAX_LARGE_NET_DEGREE;   // every span group
        nl = fixture::build_synthetic(20260922u, spec);
        fixture::add_large_net_cases(nl);                     // split nodes, nets that must drop
    }
    const std::vector<float> node_pos[2] = {fixture::random_positions(nl.movable.size(), 11u, golden::EXTENT),
                                            fixture::random_positions(nl.movable.size(), 12u, golden::EXTENT)};
    const golden::Lut lut = golden::make_lut();
    if (real) {
        const long capacity = argc >= 4 ? std::atol(argv[3]) : SLOT_CAPACITY;
        return run_config(nl.name.c_str(), nl, capacity, node_pos, lut, false) ? 0 : 1;
    }

    bool ok = true;
    packer::Chunked ch, tight;
    ok &= run_config("capacity=4096", nl, 4096, node_pos, lut, true, &ch);
    // Many small chunks: a borrower's borrowed rows hold blocks from many owners (C7). Bare cut at 2560
    // (30 chunks); the per-owner blocks' row rounding means 2048 and below fit no K (scan 2026-10-09). Meow.
    ok &= run_config("capacity=2560", nl, 2560, node_pos, lut, false, &tight, 0);
#if defined(PL_WA_FIXED) && PL_SLOT_BITS == 32
    // In one chunk this netlist's synthetic movable macros sum past 32 bits (2^31.1): R24n32 does not cover movable
    // macros of this size (MMS), and clamps. ISPD has none; check-record-stream-n32 holds its designs. Meow.
    printf("[info] [capacity=1M] skipped: movable macros exceed the 32-bit slot word\n");
#else
    ok &= run_config("capacity=1M", nl, SLOT_CAPACITY, node_pos, lut, false);
#endif

    // [5] the borrowed-copy exchange's corner cases are present, so [1] exercised them. Meow.
    long borrowed_block_count = 0, max_blocks = 0, multi_row_blocks = 0;
    for (const packer::Chunk& c : tight.chunks) {
        borrowed_block_count += (long)c.borrowed_blocks.size();
        max_blocks = std::max(max_blocks, (long)c.borrowed_blocks.size());
        for (const auto& block : c.borrowed_blocks) multi_row_blocks += block.rows > 1;
    }
    const bool borrowed_covered = borrowed_block_count >= 50 && max_blocks >= 5 && multi_row_blocks >= 10;
    printf("%s [5] coverage: capacity=2560 has %ld borrowed blocks, up to %ld per borrower, %ld of several rows\n",
           borrowed_covered ? "ok  " : "FAIL", borrowed_block_count, max_blocks, multi_row_blocks);
    ok &= borrowed_covered;

    // [5] coverage: the return path must carry real gradient. Share of |grad|^2 on nodes that are
    // borrowed somewhere (their total needs the borrowed merge) -- a dropped return path would lose it.
    // Macros cross chunks as macros: a macro gradient folded from a borrowed macro's local pins (C6). Meow.
    long borrowed_cells = 0, borrowed_macros = 0;
    std::vector<char> held_borrowed(ch.global.kind.size(), 0);
    for (const packer::Chunk& c : ch.chunks)
        for (size_t l = 0; l < c.work_node.size(); l++)
            if (c.borrowed[l]) {
                held_borrowed[c.work_node[l]] = 1;
                borrowed_cells += ch.global.kind[c.work_node[l]] == packer::CELL;
                borrowed_macros += ch.global.kind[c.work_node[l]] == packer::MACRO;
            }
    const std::vector<double> gx = golden::wa_gradient(nl, 0, node_pos[0], lut, true);
    double borrowed_share = 0, total = 0;
    for (size_t node = 0; node < nl.movable.size(); node++) {
        if (!nl.movable[node]) continue;
        total += gx[node] * gx[node];
        if (held_borrowed[node]) borrowed_share += gx[node] * gx[node];
    }
    const bool covered = ch.num_chunks >= 3 && borrowed_cells >= 100 && borrowed_macros >= 2 && borrowed_share > 0.05 * total;
    printf("%s [5] coverage: %d chunks, %ld borrowed cells, %ld borrowed macros, borrowed nodes carry %.1f%% of |grad|^2\n",
           covered ? "ok  " : "FAIL", ch.num_chunks, borrowed_cells, borrowed_macros, 100.0 * borrowed_share / total);
    ok &= covered;

    ok &= check_record_fetch();
    // [6] coverage: [1] ran chunks whose record range starts off a 4 KB block and spans an odd block count. Meow.
    const packer::ChunkedDevice tight_dev = packer::chunked_device_arrays(tight, 0, node_pos[0]);
    long unaligned_odd = 0;
    for (const pinrec::ChunkDesc& d : tight_dev.desc) {
        const uint32_t first = d.record_beat_offset, end = first + d.num_beats;
        const uint32_t blocks = d.num_beats ? (end - 1) / RECORD_BLOCK_BEATS - first / RECORD_BLOCK_BEATS + 1 : 0;
        unaligned_odd += first % RECORD_BLOCK_BEATS != 0 && end % RECORD_BLOCK_BEATS != 0 && blocks % 2 == 1;
    }
    printf("%s [6] coverage: capacity=2560 has %ld of %zu chunks unaligned at both ends with an odd block count\n",
           unaligned_odd ? "ok  " : "FAIL", unaligned_odd, tight_dev.desc.size());
    ok &= unaligned_odd > 0;

    printf(ok ? "PASS: hpwl_gradient_CU\n" : "FAIL: hpwl_gradient_CU\n");
    return ok ? 0 : 1;
}
