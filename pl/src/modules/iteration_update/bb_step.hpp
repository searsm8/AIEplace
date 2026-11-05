#ifndef PL_ITERATION_UPDATE_BB_STEP_HPP
#define PL_ITERATION_UPDATE_BB_STEP_HPP

// bb_step_length -- lipschitz_estimate's Barzilai-Borwein step from its two sums, |v_next - v|^2 and
// |P^-1 (g_next - g)|^2. One definition for sw_flat's Placer::lipschitz_estimate and iteration_update_CU's
// STEP (#44), so the host and the device round the same three operations. Meow.

#include <cmath>

namespace plalgo {

inline float bb_step_length(float pos_norm_sq, float grad_norm_sq) {
    return std::sqrt(pos_norm_sq) / std::sqrt(grad_norm_sq + 1e-8f);
}

} // namespace plalgo

#endif // PL_ITERATION_UPDATE_BB_STEP_HPP
