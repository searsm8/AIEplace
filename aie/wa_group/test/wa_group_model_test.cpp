// wa_group_model_test.cpp -- tier-1 harness for the wa_group tile (plain g++, no Vitis).
//
//   1. packs a netlist into the tile's group streams (8 nets per vector, one degree per group)
//   2. runs the scalar float model over them
//   3. checks it against golden::wa_gradient (double, straight from the netlist) and the HPWL exactly
//   4. with --emit DIR, writes the input stream and the model's expected output for the AIE simulators
//
//   wa_group_model_test [--netlist FILE] [--groups N] [--emit DIR]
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
#include <map>
#include <string>

namespace {

// Observed on the synthetic netlist 2026-11-20; a real regression is orders of magnitude (rel_rms).
constexpr double MAX_REL_RMS         = 2e-6;   // observed 4.2e-7
constexpr double MIN_INTERIOR_LOOKUP = 0.20;   // share of exp lookups strictly inside the table
constexpr double MIN_CUTOFF_LOOKUP   = 0.001;  // and some past the cutoff, so that branch runs

struct Group {
    int degree;
    int nets[wagroup::VEC];   // indices into nl.nets, -1 for a padded lane
};

std::vector<Group> make_groups(const packer::Netlist& nl) {
    std::map<int, std::vector<int>> by_degree;
    for (size_t n = 0; n < nl.nets.size(); n++) by_degree[(int)nl.nets[n].size()].push_back((int)n);
    std::vector<Group> groups;
    for (auto& [degree, nets] : by_degree)
        for (size_t first = 0; first < nets.size(); first += wagroup::VEC) {
            Group group{degree, {}};
            for (int lane = 0; lane < wagroup::VEC; lane++)
                group.nets[lane] = first + lane < nets.size() ? nets[first + lane] : -1;
            groups.push_back(group);
        }
    return groups;
}

std::vector<float> relaxed_positions(const packer::Netlist& nl, int axis, unsigned seed) {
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
    (void)axis;
    return pos;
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

} // namespace

// ULP distance between two positive floats
long ulp_apart(float a, float b) {
    int ia, ib;
    std::memcpy(&ia, &a, sizeof ia); std::memcpy(&ib, &b, sizeof ib);
    return std::labs((long)ia - (long)ib);
}

// The reciprocal the tile uses must stay within RECIP_MAX_ULP of a true divide over every B^2 a net
// can produce: B is in [1, MAX_DEGREE] (the max pin alone contributes 1), so B^2 is in [1, 9216].
constexpr long RECIP_MAX_ULP = 2;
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

int main(int argc, char** argv) {
    packer::Netlist nl;
    std::string emit_dir;
    std::vector<unsigned> packet_ids = {0};
    int max_groups = 1 << 30;
    bool real = false;
    for (int i = 1; i < argc; i++) {
        if (!std::strcmp(argv[i], "--netlist") && i + 1 < argc) { nl = packer::read_netlist(argv[++i]); real = true; }
        else if (!std::strcmp(argv[i], "--groups") && i + 1 < argc) max_groups = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--emit") && i + 1 < argc) emit_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--ids") && i + 1 < argc) {
            packet_ids.clear();
            for (char* token = std::strtok(argv[++i], ","); token; token = std::strtok(nullptr, ",")) packet_ids.push_back((unsigned)std::atoi(token));
        }
    }
    if (!real) nl = fixture::build_synthetic(7);

    const golden::Lut lut = golden::make_lut();
    wagroup::Config config;
    config.inv_gamma    = 1.0f / golden::GAMMA;
    config.inv_lut_step = lut.inv_step;
    config.set_lut(lut.table);

    std::vector<Group> groups = make_groups(nl);
    const bool full_design = max_groups >= (int)groups.size();
    if (!full_design) {   // evenly spaced across the degree-sorted groups, so every degree range and the largest are in
        std::vector<Group> sampled;
        for (int k = 0; k < max_groups; k++) sampled.push_back(groups[(size_t)k * (groups.size() - 1) / std::max(1, max_groups - 1)]);
        groups = sampled;
    }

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

    int failures = check_reciprocal() + check_lut_rule(config, lut);
    long lookups = 0, interior = 0, cutoff = 0, padded_lanes = 0;
    for (int axis = 0; axis < 2; axis++) {
        const std::vector<float> node_pos = relaxed_positions(nl, axis, 100 + axis);
        std::vector<double> node_grad(nl.movable.size(), 0.0);
        long hpwl_mismatches = 0;
        std::vector<char> in_groups(nl.nets.size(), 0);
        int group_index = 0;
        for (const Group& group : groups) {
            std::vector<float> x((size_t)group.degree * wagroup::VEC, 0.0f), grad(x.size()), hpwl(wagroup::VEC);
            for (int lane = 0; lane < wagroup::VEC; lane++) {
                if (group.nets[lane] < 0) { if (axis == 0) padded_lanes++; continue; }
                const auto& net = nl.nets[group.nets[lane]];
                for (int j = 0; j < group.degree; j++) x[j * wagroup::VEC + lane] = fixture::pin_position(nl, net[j], axis, node_pos);
            }
            wagroup::wa_group_model(config, group.degree, x.data(), grad.data(), hpwl.data());

            for (int lane = 0; lane < wagroup::VEC; lane++) {
                if (group.nets[lane] < 0) continue;
                const auto& net = nl.nets[group.nets[lane]];
                in_groups[group.nets[lane]] = 1;
                float net_max = x[lane], net_min = x[lane];
                for (int j = 0; j < group.degree; j++) {
                    const float pos = x[j * wagroup::VEC + lane];
                    net_max = std::max(net_max, pos); net_min = std::min(net_min, pos);
                    if (nl.movable[net[j].node]) node_grad[net[j].node] += grad[j * wagroup::VEC + lane];
                }
                if (hpwl[lane] != net_max - net_min) hpwl_mismatches++;
                if (axis == 0)
                    for (int j = 0; j < group.degree; j++)
                        for (float distance : {net_max - x[j * wagroup::VEC + lane], x[j * wagroup::VEC + lane] - net_min}) {
                            const float index_float = distance * config.inv_lut_step;
                            lookups++;
                            if ((int)index_float >= config.lut_size - 1) cutoff++;
                            else if ((int)index_float > 0) interior++;
                        }
            }
            if (axis == 0 && input.file) {
                const uint32_t tag = (uint32_t)group_index;
                std::vector<uint32_t> in_words = {packet_header(packet_ids[group_index % packet_ids.size()]), (uint32_t)group.degree, tag, 0};
                std::vector<uint32_t> out_words = {0, (uint32_t)group.degree, tag, 0};
                for (size_t w = 0; w < x.size(); w++) { in_words.push_back(wagroup::float_bits(x[w])); out_words.push_back(wagroup::float_bits(grad[w])); }
                for (float value : hpwl) out_words.push_back(wagroup::float_bits(value));
                input.packet(in_words);
                expected.packet(out_words);
            }
            group_index++;
        }
        // golden over exactly the nets this run packed
        std::vector<int> all_nets;
        for (size_t n = 0; n < nl.nets.size(); n++) if (!packer::in_scope(nl.nets[n])) all_nets.push_back((int)n);
        std::vector<double> reference;
        if (full_design) reference = golden::wa_gradient(nl, axis, node_pos, lut, true, all_nets);
        if (full_design) {
            double err2 = 0, ref2 = 0;
            for (size_t node = 0; node < reference.size(); node++) {
                if (!nl.movable[node]) continue;
                err2 += (node_grad[node] - reference[node]) * (node_grad[node] - reference[node]);
                ref2 += reference[node] * reference[node];
            }
            const double rel_rms = std::sqrt(err2 / ref2);
            std::printf("axis %d: rel_rms vs double golden %.3e (bound %.1e), hpwl mismatches %ld\n", axis, rel_rms, MAX_REL_RMS, hpwl_mismatches);
            if (!(rel_rms <= MAX_REL_RMS)) { std::printf("FAIL: rel_rms\n"); failures++; }
        }
        if (hpwl_mismatches) { std::printf("FAIL: hpwl not exactly max-min\n"); failures++; }
    }

    const double interior_share = (double)interior / lookups, cutoff_share = (double)cutoff / lookups;
    std::printf("[info] %zu groups, %ld padded lanes, %ld exp lookups: %.1f%% interior, %.2f%% past the cutoff\n",
                groups.size(), padded_lanes, lookups, 100 * interior_share, 100 * cutoff_share);
    if (interior_share < MIN_INTERIOR_LOOKUP) { std::printf("FAIL: positions do not exercise the table interior\n"); failures++; }
    if (cutoff_share < MIN_CUTOFF_LOOKUP)     { std::printf("FAIL: positions never reach the cutoff branch\n"); failures++; }

    if (input.file) for (unsigned id : packet_ids) input.packet({packet_header(id), (uint32_t)wagroup::CMD_END, 0, 0});
    std::printf(failures ? "FAIL\n" : "PASS\n");
    return failures ? 1 : 0;
}
