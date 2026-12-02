#ifndef PL_WA_AIE_MODEL_HPP
#define PL_WA_AIE_MODEL_HPP

// wa_aie_model.hpp -- the wa_group AIE tiles as a host thread, for the tier-1 and sw_flat checks of
// hpwl_gradient_aie_CU: every PLIO's packets are assembled, answered with the scalar float model
// (aie/wa_group/src/wa_group_model.hpp, bit-exact with the tile in x86sim and aiesimulator) and
// released in a random tile order, one tile's answers in order, as the pktmerge would. Include after
// aie_tier1_stub.hpp and the module. Meow.

#include "wa_group_model.hpp"

#include <algorithm>
#include <atomic>
#include <deque>
#include <random>

namespace waaie {

using plalgo::AIE_PLIOS;
using plalgo::AIE_TILES_PER_PLIO;
using plalgo::PlioBeat;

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
        if (command == wagroup::CMD_FLUSH) {
            pending[p][tile].push_back({0, (uint32_t)wagroup::CMD_FLUSH, tag, 0});
            seq[p][tile].push_back(issued_seq[p]++);
            return;
        }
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
                for (int w = 0; w < wagroup::BEAT; w++) assembling[p].push_back(plalgo::beat_word(beat, w));
                if (beat.last) { answer(p, assembling[p]); assembling[p].clear(); }
            }
            int ready[AIE_TILES_PER_PLIO], count = 0;
            for (int t = 0; t < AIE_TILES_PER_PLIO; t++) if (!pending[p][t].empty()) ready[count++] = t;
            if (!count) continue;
            idle = false;
            const int t = ready[rng() % count];
            // release only an answer that fits: one thread serves every PLIO, and a blocking write into a full
            // from_aie[p] would stop the others, which on the array run independently. Meow.
            if (from_aie[p].size() + (int)(pending[p][t].front().size() / wagroup::BEAT) > 64) continue;
            const std::vector<uint32_t> out = pending[p][t].front();
            pending[p][t].pop_front();
            if (seq[p][t].front() < last_released_seq[p]) stats.out_of_order++;
            last_released_seq[p] = std::max(last_released_seq[p], seq[p][t].front());
            seq[p][t].pop_front();
            stats.answers++;
            for (size_t w = 0; w < out.size(); w += wagroup::BEAT)
                from_aie[p].write(plalgo::make_beat(out[w], out[w + 1], out[w + 2], out[w + 3], w + wagroup::BEAT == out.size()));
        }
        if (idle) std::this_thread::yield();
    }
}

} // namespace waaie

#endif // PL_WA_AIE_MODEL_HPP
