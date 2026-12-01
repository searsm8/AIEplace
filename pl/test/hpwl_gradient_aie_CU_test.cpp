// Verify hpwl_gradient_aie_CU (src/modules/hpwl_gradient_aie_CU.hpp) -- the PL pump of the AIE WA
// gradient (#45): gather, packets out, answers back through the reorder buffers, scatter-add. The
// tiles are the scalar model (aie/wa_group/src/wa_group_model.hpp, bit-exact with the AIE tile in
// x86sim and aiesimulator), run in a thread that answers each PLIO's packets in a shuffled tile
// order, as the pktmerge would. Same chunked setup and golden as hpwl_gradient_CU_test. Meow.
//
//   [1] STRUCTURE  vs the same-LUT double golden, rel_rms < STRUCT_RMS_TOL, max_rel < STRUCT_MAX_TOL,
//                  both axes; synthetic at capacity 4096 (several chunks) and 1M (one chunk)
//   [2] HPWL       total bit-exact vs the golden's integer sum
//   [3] ZERO       movable nodes with no in-scope pin get exactly 0
//   [4] ORDER      a second run with another answer order gives bit-identical gradients and HPWL:
//                  the scatter follows the record stream, not the tiles
//   [5] COVERAGE   answers really arrived out of order, and both packet kinds ran
//
// `hpwl_gradient_aie_CU_test --netlist FILE [CAPACITY]` runs [1]-[4] on a real design. Meow.

#include "aie_tier1_stub.hpp"   // thread-safe hls::stream + PL_TIER1_THREADS, BEFORE the module
#include "wa_gradient_golden.hpp"
#include "modules/hpwl_gradient_aie_CU.hpp"
#include "borrowed_fusion.hpp"
#include "wa_group_model.hpp"

#include <atomic>
#include <cstdio>
#include <deque>
#include <random>

using namespace plalgo;

namespace {

struct AieStats { long small = 0, large = 0, configs = 0, out_of_order = 0, answers = 0; };

// The tiles of all four PLIOs: assemble each packet, answer it with the model, and release the
// answers of each PLIO in a random tile order (one tile's answers stay in order, as on the array). Meow.
void aie_model(hls::stream<PlioBeat> to_aie[AIE_PLIOS], hls::stream<PlioBeat> from_aie[AIE_PLIOS],
               std::atomic<bool>& stop, unsigned seed, AieStats& stats) {
    std::mt19937 rng(seed);
    wagroup::Config config[AIE_PLIOS][AIE_TILES_PER_PLIO];
    std::vector<uint32_t> assembling[AIE_PLIOS];
    std::deque<std::vector<uint32_t>> pending[AIE_PLIOS][AIE_TILES_PER_PLIO];
    long issued_seq[AIE_PLIOS] = {}, last_released_seq[AIE_PLIOS] = {};
    std::deque<long> seq[AIE_PLIOS][AIE_TILES_PER_PLIO];
    for (int p = 0; p < AIE_PLIOS; p++) last_released_seq[p] = -1;

    auto answer = [&](int p, const std::vector<uint32_t>& words) {
        const int tile = (int)(words[0] & 0x1F);
        const int command = (int)words[1];
        const uint32_t tag = words[2], argument = words[3];
        wagroup::Config& c = config[p][tile];
        std::vector<float> body;
        for (size_t w = 4; w < words.size(); w++) body.push_back(wagroup::bits_float(words[w]));
        if (command == wagroup::CMD_CONFIG) {
            c.inv_gamma = body[0];
            c.inv_lut_step = body[1];
            c.set_lut(std::vector<float>(body.begin() + 4, body.begin() + 4 + argument));
            stats.configs++;
            return;
        }
        std::vector<float> grad, hpwl;
        if (command == wagroup::CMD_SMALL) {
            wagroup::small_block_model(c, (int)(argument & 0xFF), (int)(argument >> 8), body.data(), grad, hpwl);
            stats.small++;
        } else {
            const int span = (int)argument;
            int counts[wagroup::MAX_SPAN];
            const uint32_t low = words[4 + span * wagroup::LANES], high = words[5 + span * wagroup::LANES];
            for (int b = 0; b < 4; b++) { counts[b] = (int)(low >> (8 * b) & 0xFF); counts[b + 4] = (int)(high >> (8 * b) & 0xFF); }
            hpwl.assign(4, 0.0f);
            wagroup::large_net_model(c, span, counts, body.data(), grad, hpwl[0]);
            stats.large++;
        }
        std::vector<uint32_t> out = {0, (uint32_t)command, tag, argument};
        for (float v : grad) out.push_back(wagroup::float_bits(v));
        for (float v : hpwl) out.push_back(wagroup::float_bits(v));
        pending[p][tile].push_back(out);
        seq[p][tile].push_back(issued_seq[p]++);
    };

    while (!stop) {
        bool idle = true;
        for (int p = 0; p < AIE_PLIOS; p++) {
            while (!to_aie[p].empty()) {
                idle = false;
                const PlioBeat beat = to_aie[p].read();
                for (int w = 0; w < wagroup::BEAT; w++) assembling[p].push_back(beat_word(beat, w));
                if (beat.last) { answer(p, assembling[p]); assembling[p].clear(); }
            }
            int ready[AIE_TILES_PER_PLIO], count = 0;
            for (int t = 0; t < AIE_TILES_PER_PLIO; t++) if (!pending[p][t].empty()) ready[count++] = t;
            if (!count) continue;
            idle = false;
            const int t = ready[rng() % count];
            const std::vector<uint32_t> out = pending[p][t].front();
            pending[p][t].pop_front();
            if (seq[p][t].front() < last_released_seq[p]) stats.out_of_order++;
            last_released_seq[p] = std::max(last_released_seq[p], seq[p][t].front());
            seq[p][t].pop_front();
            stats.answers++;
            for (size_t w = 0; w < out.size(); w += wagroup::BEAT)
                from_aie[p].write(make_beat(out[w], out[w + 1], out[w + 2], out[w + 3], w + wagroup::BEAT == out.size()));
        }
        if (idle) std::this_thread::yield();
    }
}

struct DeviceAxis {
    int64_t hpwl_total_fixed = -1;
    std::vector<float> node_grad;   // per parsed node
};

DeviceAxis run_axis(const packer::Chunked& ch, size_t num_parsed, int axis, const std::vector<float>& node_pos,
                    const golden::Lut& lut, unsigned seed, AieStats& stats) {
    const packer::ChunkedDevice dev = packer::chunked_device_arrays(ch, axis, node_pos);
    const auto parcels = sw_flat::borrowed_parcels(ch);
    std::vector<float> pos_slots = dev.slot_images;
    for (int j = 0; j < ch.num_chunks; j++) sw_flat::fused_send(ch, j, parcels[j], pos_slots);   // iteration_update_CU's STEP, before
    std::vector<pinrec::RecordBeat> records(dev.records.size() / pinrec::LANES);
    std::memcpy(records.data(), dev.records.data(), dev.records.size() * sizeof(uint32_t));
    std::vector<pinrec::SlotBeat> pos(pos_slots.size() / pinrec::LANES);
    std::memcpy(pos.data(), pos_slots.data(), pos_slots.size() * sizeof(float));
    std::vector<pinrec::SlotBeat> grad(pos.size());
    for (auto& beat : grad) for (float& v : beat.v) v = NAN;     // unwritten slots stay visibly wrong

    static hls::stream<PlioBeat> to_aie[AIE_PLIOS], from_aie[AIE_PLIOS];
    std::atomic<bool> stop(false);
    std::thread tiles([&] { aie_model(to_aie, from_aie, stop, seed, stats); });
    DeviceAxis out;
    hpwl_gradient_aie_CU(dev.desc.data(), dev.group_ends.data(), (int)dev.desc.size(), records.data(), pos.data(), dev.macro_beats.data(),
                         dev.macro_offsets.data(), dev.offset_table.data(), (int)dev.offset_table.size(), lut.table.data(), lut.size,
                         grad.data(), dev.offset_bits, 1.0f / golden::GAMMA, lut.inv_step, out.hpwl_total_fixed, to_aie, from_aie);
    stop = true;
    tiles.join();
    for (int p = 0; p < AIE_PLIOS; p++)
        if (!to_aie[p].empty() || !from_aie[p].empty()) { std::printf("FAIL: PLIO %d has beats left over\n", p); std::exit(1); }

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

bool run_config(const char* label, const packer::Netlist& nl, long capacity, const std::vector<float> node_pos[2],
                const golden::Lut& lut, AieStats& stats) {
    packer::Config cfg;
    packer::Chunked ch = packer::encode_chunked(nl, cfg, capacity);
    if (packer::check_chunked(nl, ch, cfg)) { std::printf("FAIL [%s] chunked packer check\n", label); return false; }
    const std::vector<int> large_nets = packer::chunked_large_nets(ch);
    std::vector<char> touched(nl.movable.size(), 0);
    for (const auto& net : nl.nets) if (packer::in_scope(net)) for (const auto& pin : net) touched[pin.node] = 1;
    for (int net : large_nets) for (const auto& pin : nl.nets[net]) touched[pin.node] = 1;

    bool ok = true;
    std::printf("     [%s] %d chunks, %ld borrowed, %zu large nets\n", label, ch.num_chunks, ch.num_borrowed, large_nets.size());
    for (int axis = 0; axis < 2; axis++) {
        const DeviceAxis dev = run_axis(ch, nl.movable.size(), axis, node_pos[axis], lut, 1000u + axis, stats);
        const golden::Err s = golden::compare(nl, dev.node_grad, golden::wa_gradient(nl, axis, node_pos[axis], lut, true, large_nets));
        const bool s_ok = s.rel_rms < golden::STRUCT_RMS_TOL && s.max_rel < golden::STRUCT_MAX_TOL;
        std::printf("%s [1] [%s] axis %d structure: rel_rms=%.3e max_rel=%.3e\n", s_ok ? "ok  " : "FAIL", label, axis, s.rel_rms, s.max_rel);
        ok &= s_ok;
        const int64_t hpwl_want = golden::hpwl_total_fixed(nl, axis, node_pos[axis], large_nets);
        const bool hpwl_ok = dev.hpwl_total_fixed == hpwl_want;
        std::printf("%s [2] [%s] axis %d HPWL total: device=%lld golden=%lld\n", hpwl_ok ? "ok  " : "FAIL", label, axis,
                    (long long)dev.hpwl_total_fixed, (long long)hpwl_want);
        ok &= hpwl_ok;
        long untouched = 0, nonzero = 0;
        for (size_t node = 0; node < nl.movable.size(); node++)
            if (nl.movable[node] && !touched[node]) { untouched++; nonzero += dev.node_grad[node] != 0.0f; }
        if (nonzero) { std::printf("FAIL [3] [%s] axis %d: %ld of %ld untouched nodes non-zero\n", label, axis, nonzero, untouched); ok = false; }

        if (axis == 0) {   // [4] another answer order, bit for bit the same result
            AieStats again;
            const DeviceAxis rerun = run_axis(ch, nl.movable.size(), axis, node_pos[axis], lut, 7777u, again);
            long differ = 0;
            for (size_t node = 0; node < nl.movable.size(); node++)
                differ += std::memcmp(&rerun.node_grad[node], &dev.node_grad[node], sizeof(float)) != 0;
            const bool same = differ == 0 && rerun.hpwl_total_fixed == dev.hpwl_total_fixed;
            std::printf("%s [4] [%s] another answer order: %ld node gradients differ, HPWL %s\n", same ? "ok  " : "FAIL", label, differ,
                        rerun.hpwl_total_fixed == dev.hpwl_total_fixed ? "equal" : "differs");
            ok &= same;
        }
    }
    return ok;
}

} // namespace

int main(int argc, char** argv) {
    packer::Netlist nl;
    const bool real = argc >= 3 && fixture::load_from_args(3, argv, nl);
    if (!real) {
        fixture::SyntheticSpec spec;
        spec.max_large_degree = pinrec::MAX_LARGE_NET_DEGREE;   // every span group
        nl = fixture::build_synthetic(20260922u, spec);
        fixture::add_large_net_cases(nl);
    }
    const std::vector<float> node_pos[2] = {fixture::random_positions(nl.movable.size(), 11u, golden::EXTENT),
                                            fixture::random_positions(nl.movable.size(), 12u, golden::EXTENT)};
    const golden::Lut lut = golden::make_lut();
    AieStats stats;
    bool ok = true;
    if (real) {
        const long capacity = argc >= 4 ? std::atol(argv[3]) : SLOT_CAPACITY;
        ok = run_config(nl.name.c_str(), nl, capacity, node_pos, lut, stats);
    } else {
        ok &= run_config("capacity=4096", nl, 4096, node_pos, lut, stats);
        ok &= run_config("capacity=1M", nl, SLOT_CAPACITY, node_pos, lut, stats);
    }
    const bool covered = stats.small > 0 && stats.large > 0 && stats.out_of_order > 0;
    std::printf("%s [5] coverage: %ld small packets, %ld large, %ld config; %ld of %ld answers released out of order\n",
                covered ? "ok  " : "FAIL", stats.small, stats.large, stats.configs, stats.out_of_order, stats.answers);
    ok &= covered;
    std::printf(ok ? "PASS: hpwl_gradient_aie_CU\n" : "FAIL: hpwl_gradient_aie_CU\n");
    return ok ? 0 : 1;
}
