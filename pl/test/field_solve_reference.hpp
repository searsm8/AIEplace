#ifndef PL_TEST_FIELD_SOLVE_REFERENCE_HPP
#define PL_TEST_FIELD_SOLVE_REFERENCE_HPP

// The field solve's double-precision reference and two synthetic rho maps at grid 1024, shared by efield_CU_test
// (pl/test) and Geert's card check (host/sw_flat/test/geert_card.cpp). Link sw_only's DCT.cpp. Meow.

#include "DCT.h"

#include <cmath>
#include <random>
#include <vector>

namespace field_reference {

constexpr int GRID = 1024;

// field_solve (host/sw_flat/placer/density.cpp), the same calls in the same order, on density[col][row]; the
// outputs are indexed [col * GRID + row]. Meow.
inline void field_solve_reference(std::vector<std::vector<float>> density, std::vector<float>& ex,
                                  std::vector<float>& ey) {
    const int n = GRID;
    std::vector<std::vector<float>> temp(n, std::vector<float>(n)), a_uv(n, std::vector<float>(n));
    for (int r = 0; r < n; r++) AIEplace::DCT_fft(density[r].data(), temp[r].data(), n, true);
    temp = AIEplace::transpose(temp);
    for (int c = 0; c < n; c++) AIEplace::DCT_fft(temp[c].data(), a_uv[c].data(), n, true);
    a_uv = AIEplace::transpose(a_uv);
    std::vector<std::vector<float>> Ex(n, std::vector<float>(n)), Ey(n, std::vector<float>(n));
    for (int u = 0; u < n; u++)
        for (int v = 0; v < n; v++) {
            if (u == 0 && v == 0) continue;
            float w_u = 2 * M_PI * u / n;
            float w_v = 2 * M_PI * v / n;
            float denom = w_u * w_u + w_v * w_v;
            Ex[u][v] = a_uv[u][v] * w_u / denom;
            Ey[u][v] = a_uv[u][v] * w_v / denom;
        }
    for (int r = 0; r < n; r++) {
        AIEplace::IDCT_fft(Ex[r].data(), Ex[r].data(), n);
        AIEplace::IDXST_fft(Ey[r].data(), Ey[r].data(), n);
    }
    Ex = AIEplace::transpose(Ex); Ey = AIEplace::transpose(Ey);
    for (int r = 0; r < n; r++) {
        AIEplace::IDXST_fft(Ex[r].data(), Ex[r].data(), n);
        AIEplace::IDCT_fft(Ey[r].data(), Ey[r].data(), n);
    }
    Ex = AIEplace::transpose(Ex); Ey = AIEplace::transpose(Ey);
    ex.resize((size_t)n * n); ey.resize((size_t)n * n);
    for (int c = 0; c < n; c++)
        for (int r = 0; r < n; r++) { ex[(size_t)c * n + r] = Ex[c][r]; ey[(size_t)c * n + r] = Ey[c][r]; }
}

// Two maps, indexed [col][row]: uniform noise (every frequency excited), and placement-like (a floor plus dense
// blocks, a hot spot, an empty strip), whose spectrum is dominated by a few low frequencies, as a real rho is. Meow.
inline std::vector<std::vector<float>> synthetic_rho(int kind) {
    const int n = GRID;
    std::mt19937 rng(20261119 + kind);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    std::vector<std::vector<float>> rho(n, std::vector<float>(n));
    for (int c = 0; c < n; c++)
        for (int r = 0; r < n; r++) {
            if (kind == 0) { rho[c][r] = uni(rng); continue; }
            float value = 0.3f + 0.2f * uni(rng);
            if (c > 100 && c < 300 && r > 600 && r < 900) value = 1.0f;          // a macro
            if ((c - 700) * (c - 700) + (r - 300) * (r - 300) < 80 * 80) value += 2.5f * uni(rng);   // a hot spot
            if (c > 900) value = 0.0f;                                           // an empty strip
            rho[c][r] = value;
        }
    return rho;
}

} // namespace field_reference

#endif
