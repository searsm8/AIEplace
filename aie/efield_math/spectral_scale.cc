// spectral_scale -- efield_CU's load_beat scaling (pl/src/modules/efield_CU.hpp), 8 points a step, split over
// SCALE_PARTS tiles in series: part p copies the frame through and scales points p * N / SCALE_PARTS onward.
//
// Why split: the AIE1 compiler does not software-pipeline these float loops (each op waits out the float unit's
// latency), so one tile takes ~7,900 cycles a scaled line, twice the FFT's per-frame time. Interleaving 2 or 4
// vectors a step spilled the eight vector registers and got slower (15-17 K). A quarter line a tile is ~2,000.
// Measured in aiesimulator, kernel_check, 2026-12-01.
//
// Bit for bit the PL's rounding, with fewer vector operations:
//   - a mac or msc rounds its product before the add (PLAN_45_aie_offload, "Does the AIE round like the PL"; and
//     kernel_check holds this bit for bit), so w_u^2 + w_v^2 and Newton's 2 - d y round as the PL's two operations
//   - forward_scale is a power of two, so (a * fs) * w = a * (fs * w) exactly (no underflow at these magnitudes)
// Meow.

#include "kernels.h"
#include "efield_math_tables.h"
#include "format/field_frame.hpp"

#include <aie_api/aie.hpp>
#include <aie_api/aie_adf.hpp>

using fieldframe::POINTS;
using vfloat = aie::vector<float, 8>;
using afloat = aie::accum<accfloat, 8>;

// efield_CU's reciprocal_dsp, 8 lanes: the integer seed 0x7EF311C3 - bits(d), then three Newton steps
// y <- y (2 - d y). Meow.
static inline vfloat reciprocal(vfloat denom, afloat two) {
    vfloat y = aie::vector_cast<float>(aie::sub(aie::broadcast<int32, 8>(0x7EF311C3), aie::vector_cast<int32>(denom)));
    y = aie::mul(y, aie::msc(two, denom, y).to_vector<float>()).to_vector<float>();
    y = aie::mul(y, aie::msc(two, denom, y).to_vector<float>()).to_vector<float>();
    y = aie::mul(y, aie::msc(two, denom, y).to_vector<float>()).to_vector<float>();
    return y;
}

template <int PART>
void spectral_scale(input_window<int32>* frame_in, output_window<int32>* frame_out) {
    constexpr int FIRST = PART * POINTS / SCALE_PARTS, LAST = FIRST + POINTS / SCALE_PARTS;
    const int32* src = (const int32*)frame_in->ptr;
    int32* dst = (int32*)frame_out->ptr;
    for (int v = 0; v < POINTS; v += 8)
        chess_prepare_for_pipelining
        aie::store_v(dst + v, aie::load_v<8>(src + v));
    dst[fieldframe::MODE_WORD] = src[fieldframe::MODE_WORD];
    dst[fieldframe::SCALE_WORD] = src[fieldframe::SCALE_WORD];
    const unsigned mode = (unsigned)src[fieldframe::MODE_WORD];
    const int scale = fieldframe::scale_of(mode);
    if (scale == fieldframe::SCALE_NONE) return;

    const int u = fieldframe::row_of(mode);
    const float* line = (const float*)src;
    float* scaled_line = (float*)dst;
    const vfloat forward_scale = aie::broadcast<float, 8>(((const float*)src)[fieldframe::SCALE_WORD]);
    const vfloat w_u = aie::broadcast<float, 8>(efm_omega[u]);
    const afloat w_u_sq = aie::mul(w_u, w_u);
    afloat two;
    two.from_vector(aie::broadcast<float, 8>(2.0f));
    // field_solve: denom = w_u*w_u + w_v*w_v, E = a_uv * w / denom, w = w_u (Ex, SCALE_X) or w_v (Ey, SCALE_Y). One
    // loop per direction: a branch in the loop body costs more again. Meow.
    if (scale == fieldframe::SCALE_X) {
        const vfloat fs_w_u = aie::mul(w_u, forward_scale).to_vector<float>();
        for (int v = FIRST; v < LAST; v += 8)
            chess_prepare_for_pipelining
        {
            const vfloat w_v = aie::load_v<8>(efm_omega + v);
            const vfloat denom = aie::mac(w_u_sq, w_v, w_v).to_vector<float>();
            const vfloat a_w = aie::mul(aie::load_v<8>(line + v), fs_w_u).to_vector<float>();
            aie::store_v(scaled_line + v, aie::mul(a_w, reciprocal(denom, two)).to_vector<float>());
        }
    } else {
        for (int v = FIRST; v < LAST; v += 8)
            chess_prepare_for_pipelining
        {
            const vfloat w_v = aie::load_v<8>(efm_omega + v);
            const vfloat denom = aie::mac(w_u_sq, w_v, w_v).to_vector<float>();
            const vfloat fs_w_v = aie::mul(w_v, forward_scale).to_vector<float>();
            const vfloat a_w = aie::mul(aie::load_v<8>(line + v), fs_w_v).to_vector<float>();
            aie::store_v(scaled_line + v, aie::mul(a_w, reciprocal(denom, two)).to_vector<float>());
        }
    }
    if (u == 0 && FIRST == 0) scaled_line[0] = 0.0f;   // u = v = 0: denom 0, the golden skips it. Meow.
}
