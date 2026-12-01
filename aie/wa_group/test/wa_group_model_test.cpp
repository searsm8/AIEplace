// wa_group_model_test.cpp -- tier-1 harness for the wa_group tile contract (plain g++, no Vitis).
//
//   1. encodes a netlist into the PL's pin-record stream (beat_packer, unchunked) and cuts it into
//      the pump's packets: small-net blocks of up to 8 beats of one degree, one large net per packet
//      with its pads dropped (packet_plan below is the reference for the HLS pump's issue side)
//   2. answers every packet with the scalar float model of the tile (wa_group_model.hpp)
//   3. scatter-adds the answers per slot in record order, folds pin slots into their nodes and checks
//      the gradient against golden::wa_gradient (double, straight from the netlist) and the HPWL total
//      bit for bit against golden::hpwl_total_fixed
//   4. checks the model's own pieces: the reciprocal's ULP bound and the table lookup's floor rule
//   5. with --emit DIR, writes a sample of axis-0 packets and the model's answers for the simulators
//
//   wa_group_model_test [--netlist FILE] [--sample N] [--ids a,b,..] [--emit DIR]
//
// Positions are random, then pulled toward their nets' centroids a few times, so net spans land at a
// few gamma and the exp lookups cover the table instead of all sitting at 0 or at the cutoff. Meow.

#include "wa_group_model.hpp"
#include "record_design.hpp"
#include "wa_gradient_golden.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

// Observed 2026-12-01: synthetic 4.3e-7, adaptec1 7.7e-7, mgc_fft_a 1.39e-6 (worst); a real regression is orders of magnitude.
constexpr double MAX_REL_RMS         = 5e-6;
constexpr double MIN_INTERIOR_LOOKUP = 0.20;   // share of exp lookups strictly inside the table
constexpr double MIN_CUTOFF_LOOKUP   = 0.001;  // and some past the cutoff, so that branch runs

std::vector<float> relaxed_positions(const packer::Netlist& nl, unsigned seed) {
    std::vector<float> pos = fixture::random_positions(nl.movable.size(), seed, golden::EXTENT);
    for (int pass = 0; pass < 4; pass++) {
        std::vector<double> pull(pos.size(), 0.0);
        std::vector<int> count(pos.size(), 0);
        for (const auto& net : nl.nets) {
            double centroid = 0;
            for (const auto& pin : net) centroid += pos[pin.node];
            centroid /= net.size();
            for (const auto& pin : net) { pull[pin.node] += centroid; count[pin.node]++; }
        }
        for (size_t node = 0; node < pos.size(); node++)
            if (nl.movable[node] && count[node]) pos[node] = 0.5f * pos[node] + 0.5f * (float)(pull[node] / count[node]);
    }
    return pos;
}

// One packet of the pump's plan: which record positions it carries and how.
struct Packet {
    int  command;                 // wagroup::CMD_SMALL / CMD_LARGE
    int  degree_or_span;
    std::vector<long> positions;  // record beats carried, in order (a large net's pads are not)
    int  counts[wagroup::MAX_SPAN] = {};   // CMD_LARGE: live lanes per carried beat
};

// The reference packetisation (what the HLS pump's issue side must do): degree groups cut into
// blocks of MAX_BLOCK_BEATS consecutive beats (bubbles included, a group's last block shorter);
// the large-net section net by net, a net ending after `span` real beats, pads skipped (packer
// rules L1-L3, L7). Meow.
std::vector<Packet> packet_plan(const packer::Encoded& enc) {
    std::vector<Packet> plan;
    const auto& records = enc.records[0];
    long position = 0;
    for (int group = 0; group < pinrec::NET_DEGREES_PROCESSED; group++) {
        const int degree = group + pinrec::MIN_NET_DEGREE;
        for (; position < enc.degree_group_end[group]; ) {
            Packet packet{wagroup::CMD_SMALL, degree, {}};
            for (; position < enc.degree_group_end[group] && (int)packet.positions.size() < wagroup::MAX_BLOCK_BEATS; position++)
                packet.positions.push_back(position);
            plan.push_back(packet);
        }
    }
    for (int span_group = 0; span_group < pinrec::SPAN_GROUPS; span_group++) {
        const int span = span_group + 2;
        Packet packet{wagroup::CMD_LARGE, span, {}};
        for (; position < enc.span_group_end[span_group]; position++) {
            const uint32_t* beat = &records[position * pinrec::LANES];
            if (beat[0] == pinrec::EMPTY_RECORD) continue;   // pad
            int count = 0;
            while (count < pinrec::LANES && beat[count] != pinrec::EMPTY_RECORD) count++;
            packet.counts[packet.positions.size()] = count;
            packet.positions.push_back(position);
            if ((int)packet.positions.size() == span) { plan.push_back(packet); packet = Packet{wagroup::CMD_LARGE, span, {}}; }
        }
        if (!packet.positions.empty()) { std::printf("FAIL: a span-%d net is cut short by its group end\n", span); std::exit(1); }
    }
    return plan;
}

// AIE packet header as the PL writes it: id, type 0, source row/column all ones, odd parity in bit 31.
uint32_t packet_header(unsigned id) {
    uint32_t header = (id & 0x1F) | (0x1Fu << 16) | (0x7Fu << 21);
    return header | (__builtin_popcount(header) % 2 ? 0u : 0x80000000u);
}

// A simulator PLIO file for a 128-bit packet stream: 4 words a line, "TLAST" before a packet's last line.
struct PacketWriter {
    FILE* file = nullptr;
    bool open(const std::string& path) { file = std::fopen(path.c_str(), "w"); return file; }
    void packet(const std::vector<uint32_t>& words) {
        for (size_t w = 0; w < words.size(); w += wagroup::BEAT) {
            if (w + wagroup::BEAT >= words.size()) std::fprintf(file, "TLAST\n");
            std::fprintf(file, "%d %d %d %d\n", (int)words[w], (int)words[w + 1], (int)words[w + 2], (int)words[w + 3]);
        }
    }
    ~PacketWriter() { if (file) std::fclose(file); }
};

// ULP distance between two positive floats
long ulp_apart(float a, float b) {
    int ia, ib;
    std::memcpy(&ia, &a, sizeof ia); std::memcpy(&ib, &b, sizeof ib);
    return std::labs((long)ia - (long)ib);
}

// The reciprocal the tile uses must stay within RECIP_MAX_ULP of a true divide over every B^2 a net
// can produce: B is in [1, MAX_DEGREE] (the max pin alone contributes 1), so B^2 is in [1, 9216].
constexpr long RECIP_MAX_ULP = 4;   // observed 2 at RECIP_STEPS = 3 (2026-12-01). Meow.
int check_reciprocal() {
    long worst = 0;
    for (float value = 1.0f; value <= (float)(wagroup::MAX_DEGREE * wagroup::MAX_DEGREE); value *= 1.0003f)
        worst = std::max(worst, ulp_apart(wagroup::reciprocal(value), 1.0f / value));
    std::printf("reciprocal: worst %ld ULP vs 1/x over [1, %d] (bound %ld)\n", worst, wagroup::MAX_DEGREE * wagroup::MAX_DEGREE, RECIP_MAX_ULP);
    if (worst > RECIP_MAX_ULP) { std::printf("FAIL: reciprocal\n"); return 1; }
    return 0;
}

// The tile's table lookup (round-the-tie by the 2^23 magic, index -1 entry, zero entry) must equal
// the floor rule value + f * slope on every index, with ties at the integers and both table ends.
// Swept at 1/4096 steps plus every integer. Meow.
int check_lut_rule(const wagroup::Config& config, const golden::Lut& lut) {
    long mismatches = 0, checked = 0;
    auto floor_rule = [&](float c) {
        if (c >= (float)(config.lut_size - 1)) return 0.0f;   // (int) of a huge c is undefined
        const int i = (int)c;
        const float f = c - (float)i;
        return lut.table[i] + (lut.table[i + 1] - lut.table[i]) * f;
    };
    auto check = [&](float c) {
        checked++;
        if (wagroup::float_bits(wagroup::lut_exp_index(config, c)) != wagroup::float_bits(floor_rule(c))) {
            if (!mismatches) std::printf("lut rule: first mismatch at c = %.9g: %.9g vs %.9g\n", c, wagroup::lut_exp_index(config, c), floor_rule(c));
            mismatches++;
        }
    };
    for (int k = 0; k <= (config.lut_size + 4) * 4096; k++) check((float)k / 4096.0f);
    for (float c : {1e3f, 1e6f, 3e38f}) check(c);
    std::printf("lut rule: %ld of %ld indices differ from the floor rule (bound 0)\n", mismatches, checked);
    if (mismatches) { std::printf("FAIL: lut rule\n"); return 1; }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    packer::Netlist nl;
    std::string emit_dir;
    std::vector<unsigned> packet_ids = {0};
    long sample = 400;
    bool real = false;
    for (int i = 1; i < argc; i++) {
        if (!std::strcmp(argv[i], "--netlist") && i + 1 < argc) { nl = packer::read_netlist(argv[++i]); real = true; }
        else if (!std::strcmp(argv[i], "--sample") && i + 1 < argc) sample = std::atol(argv[++i]);
        else if (!std::strcmp(argv[i], "--emit") && i + 1 < argc) emit_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--ids") && i + 1 < argc) {
            packet_ids.clear();
            for (char* token = std::strtok(argv[++i], ","); token; token = std::strtok(nullptr, ",")) packet_ids.push_back((unsigned)std::atoi(token));
        }
    }
    if (!real) {
        fixture::SyntheticSpec spec;
        spec.max_large_degree = pinrec::MAX_LARGE_NET_DEGREE;   // every span group
        nl = fixture::build_synthetic(7, spec);
    }

    const golden::Lut lut = golden::make_lut();
    wagroup::Config config;
    config.inv_gamma    = 1.0f / golden::GAMMA;
    config.inv_lut_step = lut.inv_step;
    config.set_lut(lut.table);
    int failures = check_reciprocal() + check_lut_rule(config, lut);

    packer::Config cfg;
    const packer::Encoded enc = packer::encode_netlist(nl, cfg);
    if (!enc.fits || packer::check(nl, enc, cfg)) { std::printf("FAIL: packer\n"); return 1; }
    const std::vector<Packet> plan = packet_plan(enc);
    long small_packets = 0, large_packets = 0, small_vectors = 0, large_vectors = 0;
    for (const Packet& packet : plan) {
        if (packet.command == wagroup::CMD_SMALL) {
            small_packets++;
            small_vectors += (long)((packet.positions.size() * wagroup::nets_per_beat(packet.degree_or_span) + 7) / 8) * packet.degree_or_span;
        } else { large_packets++; large_vectors += 2 * packet.degree_or_span; }
    }
    std::printf("[info] %s: %zu beats -> %ld small packets (%ld vectors), %ld large (%ld vectors); %zu large nets kept, %ld dropped\n",
                nl.name.c_str(), enc.issue.size(), small_packets, small_vectors, large_packets, large_vectors,
                enc.large_nets.size(), enc.large_dropped);

    PacketWriter input, expected;
    if (!emit_dir.empty()) {
        if (!input.open(emit_dir + "/input.dat") || !expected.open(emit_dir + "/expected.dat")) {
            std::fprintf(stderr, "cannot write into %s\n", emit_dir.c_str()); return 2;
        }
        for (unsigned id : packet_ids) {
            std::vector<uint32_t> words = {packet_header(id), (uint32_t)wagroup::CMD_CONFIG, 0, (uint32_t)lut.size,
                                           wagroup::float_bits(config.inv_gamma), wagroup::float_bits(config.inv_lut_step), 0, 0};
            for (int i = 0; i < wagroup::lut_words(lut.size); i++) words.push_back(i < lut.size ? wagroup::float_bits(lut.table[i]) : 0);
            input.packet(words);
        }
    }

    long lookups = 0, interior = 0, cutoff = 0, emitted = 0, emitted_vectors = 0;
    for (int axis = 0; axis < 2; axis++) {
        const std::vector<float> node_pos = relaxed_positions(nl, 100 + axis);
        std::vector<float> image = packer::slot_positions(enc, axis, node_pos);
        for (const packer::MacroPin& mp : enc.macro_pins) image[enc.node_slot[mp.pin_node]] = node_pos[mp.macro_node] + mp.offset[axis];
        const std::vector<float>& offsets = enc.offset_table[axis];
        auto pin_position = [&](uint32_t record) {
            if (record == pinrec::EMPTY_RECORD) return 0.0f;
            return image[pinrec::record_node_slot(record, enc.offset_bits)] + offsets[pinrec::record_offset_idx(record, enc.offset_bits)];
        };

        std::vector<float> grad_slot(enc.num_slots, 0.0f);
        int64_t hpwl_fixed = 0;
        for (size_t k = 0; k < plan.size(); k++) {
            const Packet& packet = plan[k];
            std::vector<float> words;
            for (long position : packet.positions)
                for (int lane = 0; lane < pinrec::LANES; lane++) words.push_back(pin_position(enc.records[axis][position * pinrec::LANES + lane]));
            std::vector<float> grad, hpwl;
            if (packet.command == wagroup::CMD_SMALL) {
                wagroup::small_block_model(config, packet.degree_or_span, (int)packet.positions.size(), words.data(), grad, hpwl);
            } else {
                hpwl.resize(1);
                wagroup::large_net_model(config, packet.degree_or_span, packet.counts, words.data(), grad, hpwl[0]);
            }
            for (float value : hpwl) hpwl_fixed += pinrec::hpwl_to_fixed(value);
            for (size_t b = 0; b < packet.positions.size(); b++)
                for (int lane = 0; lane < pinrec::LANES; lane++) {
                    const uint32_t record = enc.records[axis][packet.positions[b] * pinrec::LANES + lane];
                    if (record == pinrec::EMPTY_RECORD) continue;
                    const uint32_t slot = pinrec::record_node_slot(record, enc.offset_bits);
                    if (slot < (uint32_t)enc.first_fixed_slot) grad_slot[slot] += grad[b * pinrec::LANES + lane];
                }

            if (axis == 0) {   // exp-table coverage, from the live lanes of every packet
                for (size_t b = 0; b < packet.positions.size(); b++)
                    for (int lane = 0; lane < pinrec::LANES; lane++)
                        if (enc.records[0][packet.positions[b] * pinrec::LANES + lane] != pinrec::EMPTY_RECORD) lookups++;
            }
            if (axis == 0 && input.file && (long)(k * sample / plan.size()) != (long)((k + 1) * sample / plan.size())) {
                const unsigned id = packet_ids[emitted % packet_ids.size()];
                const uint32_t argument = packet.command == wagroup::CMD_SMALL
                    ? (uint32_t)(packet.degree_or_span | (int)packet.positions.size() << 8) : (uint32_t)packet.degree_or_span;
                std::vector<uint32_t> in_words = {packet_header(id), (uint32_t)packet.command, (uint32_t)emitted, argument};
                std::vector<uint32_t> out_words = {0, (uint32_t)packet.command, (uint32_t)emitted, argument};
                for (float value : words) in_words.push_back(wagroup::float_bits(value));
                if (packet.command == wagroup::CMD_LARGE) {   // the counts beat follows the body
                    uint32_t low = 0, high = 0;
                    for (int b = 0; b < 4; b++) { low |= (uint32_t)packet.counts[b] << (8 * b); high |= (uint32_t)packet.counts[b + 4] << (8 * b); }
                    in_words.insert(in_words.end(), {low, high, 0, 0});
                }
                for (float value : grad) out_words.push_back(wagroup::float_bits(value));
                for (float value : hpwl) out_words.push_back(wagroup::float_bits(value));
                if (packet.command == wagroup::CMD_LARGE) out_words.insert(out_words.end(), {0, 0, 0});
                input.packet(in_words);
                expected.packet(out_words);
                emitted++;
                emitted_vectors += packet.command == wagroup::CMD_SMALL
                    ? (long)((packet.positions.size() * wagroup::nets_per_beat(packet.degree_or_span) + 7) / 8) * packet.degree_or_span
                    : 2 * packet.degree_or_span;
            }
        }

        // fold slots into parsed nodes: a macro pin's gradient belongs to its macro
        std::vector<float> node_grad(nl.movable.size(), 0.0f);
        for (size_t node = 0; node < enc.kind.size(); node++) {
            const long slot = enc.node_slot[node];
            if (slot < 0 || slot >= enc.first_fixed_slot) continue;
            node_grad[enc.base_node[node]] += grad_slot[slot];
        }
        const golden::Err err = golden::compare(nl, node_grad, golden::wa_gradient(nl, axis, node_pos, lut, true, enc.large_nets));
        const int64_t hpwl_want = golden::hpwl_total_fixed(nl, axis, node_pos, enc.large_nets);
        std::printf("axis %d: rel_rms vs double golden %.3e (bound %.1e), max_rel %.3e; HPWL %lld vs golden %lld\n", axis,
                    err.rel_rms, MAX_REL_RMS, err.max_rel, (long long)hpwl_fixed, (long long)hpwl_want);
        if (!(err.rel_rms <= MAX_REL_RMS)) { std::printf("FAIL: rel_rms\n"); failures++; }
        if (hpwl_fixed != hpwl_want) { std::printf("FAIL: HPWL total\n"); failures++; }

        if (axis == 0) {   // coverage of the table: interior and past-cutoff lookups, as the golden sees them
            for (size_t n = 0; n < nl.nets.size(); n++) {
                const bool kept = packer::in_scope(nl.nets[n]) ||
                                  std::find(enc.large_nets.begin(), enc.large_nets.end(), (int)n) != enc.large_nets.end();
                if (!kept) continue;
                std::vector<float> p;
                for (const auto& pin : nl.nets[n]) p.push_back(fixture::pin_position(nl, pin, 0, node_pos));
                const float hi = *std::max_element(p.begin(), p.end()), lo = *std::min_element(p.begin(), p.end());
                for (float x : p)
                    for (float distance : {hi - x, x - lo}) {
                        const float index_float = distance * config.inv_lut_step;
                        if (index_float >= (float)(config.lut_size - 1)) cutoff++;
                        else if (index_float >= 1.0f) interior++;
                    }
            }
        }
    }

    const double interior_share = (double)interior / (2.0 * lookups), cutoff_share = (double)cutoff / (2.0 * lookups);
    std::printf("[info] %ld live lanes, %.1f%% of exp lookups interior, %.2f%% past the cutoff\n", lookups, 100 * interior_share, 100 * cutoff_share);
    if (interior_share < MIN_INTERIOR_LOOKUP) { std::printf("FAIL: positions do not exercise the table interior\n"); failures++; }
    if (cutoff_share < MIN_CUTOFF_LOOKUP)     { std::printf("FAIL: positions never reach the cutoff branch\n"); failures++; }

    if (input.file) {
        for (unsigned id : packet_ids) input.packet({packet_header(id), (uint32_t)wagroup::CMD_END, 0, 0});
        std::printf("[info] emitted %ld packets, %ld pin-vectors, to %zu tile ids\n", emitted, emitted_vectors, packet_ids.size());
    }
    std::printf(failures ? "FAIL\n" : "PASS\n");
    return failures ? 1 : 0;
}
