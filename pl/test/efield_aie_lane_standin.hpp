#ifndef PL_TEST_EFIELD_AIE_LANE_STANDIN_HPP
#define PL_TEST_EFIELD_AIE_LANE_STANDIN_HPP

// The AIE field-math lanes (aie/efield_math) in software, for efield_aie_CU's offline checks: each whole frame
// (pl/src/format/field_frame.hpp) waiting on a to-AIE stream -> efield_aie_model's scale and pre -> a forward FFT
// (efield_CU's stand-in FFT, double or float) -> post -> the from-AIE stream. It also checks the protocol: TKEEP all
// ones, TLAST 0, and every header the one the frame's pass and row call for. Meow.

#include "efield_aie_model.hpp"
#include "efield_aie_standin.hpp"
#include "modules/efield_aie_CU.hpp"

#include <complex>
#include <vector>

namespace efield_test {

using plalgo::efield_aie::FieldBeat;

struct AieLaneStandin {
    hls::stream<FieldBeat> to[plalgo::efield::LANES], from[plalgo::efield::LANES];
    bool in_double = true;
    long frames[plalgo::efield::LANES] = {};
    long protocol_errors = 0, header_errors = 0;

    void transform_waiting() {
        using namespace plalgo;
        for (int lane = 0; lane < efield::LANES; lane++)
            while ((int)to[lane].size() >= efield_aie::SEND_BEATS_PER_FRAME) {
                std::vector<uint32_t> words(fieldframe::FRAME_WORDS);
                for (int b = 0; b < efield_aie::SEND_BEATS_PER_FRAME; b++) {
                    const FieldBeat beat = to[lane].read();
                    if (beat.keep != (ap_uint<8>)0xFF || beat.last != 0) protocol_errors++;
                    words[2 * b] = beat.data.range(31, 0);
                    words[2 * b + 1] = beat.data.range(63, 32);
                }
                // Frame i of a pass is band row i % 128 of lane `lane`: source row u = 8 (i % 128) + lane. Meow.
                const long pass_frame = frames[lane] % (efield::GRID / efield::LANES);
                const efield::PassSpec spec = efield::pass_spec((int)(frames[lane] / (efield::GRID / efield::LANES)) % efield::NUM_PASSES);
                header_errors += words[fieldframe::MODE_WORD]
                                 != fieldframe::mode_word(spec.transform, spec.scale, (int)(efield::LANES * pass_frame + lane));

                std::vector<float> line(fieldframe::POINTS);
                std::vector<efield_aie_model::cfloat_t> spectrum(fieldframe::POINTS);
                efield_aie_model::scale_line(words.data(), line.data());
                efield_aie_model::pre(line.data(), words[fieldframe::MODE_WORD], spectrum.data());
                if (in_double) {
                    std::vector<std::complex<double>> z(spectrum.begin(), spectrum.end());
                    fft_forward(z);
                    for (int k = 0; k < fieldframe::POINTS; k++) spectrum[k] = {(float)z[k].real(), (float)z[k].imag()};
                } else {
                    fft_forward(spectrum);
                }
                efield_aie_model::post(spectrum.data(), words[fieldframe::MODE_WORD], line.data());
                for (int b = 0; b < efield_aie::DATA_BEATS_PER_FRAME; b++)
                    from[lane].write(efield_aie::field_beat(efield::float_bits(line[2 * b]), efield::float_bits(line[2 * b + 1])));
                frames[lane]++;
            }
    }

    long leftover_beats() {
        long beats = 0;
        for (int lane = 0; lane < plalgo::efield::LANES; lane++) beats += (long)to[lane].size() + (long)from[lane].size();
        return beats;
    }
};

inline AieLaneStandin* active_lane_standin = nullptr;
inline void run_active_lane_standin() { active_lane_standin->transform_waiting(); }

// efield_aie_CU on field_DDR (RHO filled by the caller) with `standin` as the AIE. Meow.
inline void run_efield_aie(std::vector<pinrec::SlotBeat>& field_DDR, float forward_scale, AieLaneStandin& standin) {
    active_lane_standin = &standin;
    plalgo::efield_aie::aie_standin = run_active_lane_standin;
    auto& s = standin;
    plalgo::efield_aie_CU(field_DDR.data(), field_DDR.data(), field_DDR.data(), field_DDR.data(), forward_scale,
                          s.to[0], s.to[1], s.to[2], s.to[3], s.to[4], s.to[5], s.to[6], s.to[7],
                          s.from[0], s.from[1], s.from[2], s.from[3], s.from[4], s.from[5], s.from[6], s.from[7]);
    plalgo::efield_aie::aie_standin = nullptr;
}

} // namespace efield_test

#endif
