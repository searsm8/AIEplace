// wirelength.cpp -- sw_only's Partials.cpp (computeHpwlPartials_CPU, the exact WA gradient) and the
// HPWL metric (DataBase::computeTotalWirelength). Nets of degree 2..ignore_net_degree only (XPlace's
// net_mask). Meow.

#include "placer.hpp"

#include <algorithm>
#include <cmath>

namespace sw_flat {

// Per net in parallel into pin_partials, then replayed serially in file order (net, then pin):
// sw_only's deterministic path, so every slot's probe_grad rounds identically. [sw_flat] wa_sums and
// grad_merge swap either half for the PL's (record_stream.cpp). Meow.
void Placer::compute_hpwl_partials()
{
    PhaseTimer timer{time_gradient};
    for (long slot : movable_slots) next.probe_grad[slot].clear();
    if (cfg.wa_fixed) { compute_fixed_gradient(next.probe_grad); return; }
    if (cfg.wa_sums_tree) compute_stream_partials();
    else compute_net_partials();
    if (nan_detected) return;
    if (cfg.grad_merge_stream) {
        merge_stream_gradient();
        if (cfg.wa_fixed_compare) compare_fixed_gradient();
        if (gradient_source) gradient_source(next.probe_grad);
        return;
    }
    if (cfg.wa_sums_tree)
        for (size_t lane = 0; lane < stream.lane_pin.size(); lane++)
            if (stream.lane_pin[lane] >= 0) pin_partials[stream.lane_pin[lane]] = lane_grad[lane];

    for (int net : gradient_nets) {
        const int first = design.net_first_pin[net];
        for (int i = 0; i < design.net_degree(net); i++)
            if (pin_slot[first + i] >= 0) next.probe_grad[pin_slot[first + i]] += pin_partials[first + i];
    }
    if (const char* path = getenv("TWO_PIN_STATS")) two_pin_stats(path);
}

// TEMPORARY experiment (2026-11-06): how far 2-pin WA partials are from +/-1, and the gradient error of
// replacing them with +/-1 always (opt2) or only when d/gamma >= T (opt1). One CSV row per call. Meow.
void Placer::two_pin_stats(const char* path)
{
    static const float THRESHOLDS[] = {2, 4, 8, 12, 16};
    constexpr int NUM_T = 5;
    static FILE* out = nullptr;
    if (!out) {
        out = fopen(path, "w");
        fprintf(out, "call,gamma,evals,exact_pm1,dev_lt_1e-6,dev_lt_1e-3,dev_lt_1e-2,dev_lt_1e-1,dev_ge_1e-1,"
                     "overshoot,max_g,d_zero,closed_form_err,grad_norm,relerr_opt2");
        for (float t : THRESHOLDS) fprintf(out, ",frac_t_lt_%g,relerr_T%g", t, t);
        fprintf(out, "\n");
    }
    static int call = 0;
    std::vector<Gradient> delta_opt2(next.probe_grad.size()), delta_t[NUM_T];
    for (auto& d : delta_t) d.assign(next.probe_grad.size(), Gradient{});
    long evals = 0, exact_pm1 = 0, dev_bins[5] = {}, overshoot = 0, d_zero = 0, below_t[NUM_T] = {};
    double max_g = 0, closed_form_err = 0;
    for (int net : gradient_nets) {
        if (design.net_degree(net) != 2) continue;
        const int first = design.net_first_pin[net];
        const Position p0 = pin_position(*this, first, true), p1 = pin_position(*this, first + 1, true);
        for (int axis = 0; axis < 2; axis++) {
            const float c0 = axis ? p0.y : p0.x, c1 = axis ? p1.y : p1.x;
            const int max_pin = c0 >= c1 ? 0 : 1;
            const float g = axis ? pin_partials[first + max_pin].y : pin_partials[first + max_pin].x;
            const double t = std::fabs((double)c0 - c1) * inv_gamma;
            const double half = t / 2, sech = 1 / std::cosh(half);
            closed_form_err = std::max(closed_form_err, std::fabs(g - (std::tanh(half) + half * sech * sech)));
            evals++;
            d_zero += t == 0;
            const double dev = std::fabs(g - 1.0);
            if (g == 1.0f) exact_pm1++;
            else dev_bins[dev < 1e-6 ? 0 : dev < 1e-3 ? 1 : dev < 1e-2 ? 2 : dev < 1e-1 ? 3 : 4]++;
            overshoot += g > 1.0f;
            max_g = std::max(max_g, (double)g);
            for (int i = 0; i < 2; i++) {
                const long slot = pin_slot[first + i];
                const float err = (i == max_pin ? 1.0f : -1.0f) * (1.0f - g);   // approx - exact
                if (slot >= 0) (axis ? delta_opt2[slot].y : delta_opt2[slot].x) += err;
                for (int k = 0; k < NUM_T; k++)
                    if (t >= THRESHOLDS[k] && slot >= 0) (axis ? delta_t[k][slot].y : delta_t[k][slot].x) += err;
            }
            for (int k = 0; k < NUM_T; k++) below_t[k] += t < THRESHOLDS[k];
        }
    }
    auto norm = [&](const std::vector<Gradient>& v) {
        double s = 0;
        for (long slot : movable_slots) s += (double)v[slot].x * v[slot].x + (double)v[slot].y * v[slot].y;
        return std::sqrt(s);
    };
    const double grad_norm = norm(next.probe_grad);
    fprintf(out, "%d,%g,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%.6f,%ld,%.3e,%.6e,%.6e", call++, gamma, evals, exact_pm1,
            dev_bins[0], dev_bins[1], dev_bins[2], dev_bins[3], dev_bins[4], overshoot, max_g, d_zero,
            closed_form_err, grad_norm, norm(delta_opt2) / grad_norm);
    for (int k = 0; k < NUM_T; k++) fprintf(out, ",%.6f,%.6e", (double)below_t[k] / evals, norm(delta_t[k]) / grad_norm);
    fprintf(out, "\n");
    fflush(out);
}

void Placer::compute_net_partials()
{
    const bool use_lut = cfg.wa_exp_lut;
    const float inv_lut_step = 1.0f / (PL_LUT_STEP_NORM * gamma);   // the pl_algo host's

    #pragma omp parallel for schedule(dynamic, 256)
    for (int k = 0; k < (int)gradient_nets.size(); k++) {
        if (nan_detected) continue;
        const int net = gradient_nets[k];
        const int first = design.net_first_pin[net];
        const int net_size = design.net_degree(net);

        float min_x = __FLT_MAX__, min_y = __FLT_MAX__, max_x = -__FLT_MAX__, max_y = -__FLT_MAX__;
        for (int i = 0; i < net_size; i++) {
            Position p = pin_position(*this, first + i, true);
            min_x = std::min(min_x, p.x); max_x = std::max(max_x, p.x);
            min_y = std::min(min_y, p.y); max_y = std::max(max_y, p.y);
        }

        static thread_local std::vector<AIEplace::Term> A;
        if ((int)A.size() < net_size) A.resize(net_size);
        for (int i = 0; i < net_size; i++) {
            Position p = pin_position(*this, first + i, true);
            if (use_lut) {
                A[i].plus.x  = lut_exp(exp_lut, inv_lut_step, max_x - p.x);
                A[i].minus.x = lut_exp(exp_lut, inv_lut_step, p.x - min_x);
                A[i].plus.y  = lut_exp(exp_lut, inv_lut_step, max_y - p.y);
                A[i].minus.y = lut_exp(exp_lut, inv_lut_step, p.y - min_y);
            } else {
                A[i].plus.x  = std::exp((p.x - max_x) * inv_gamma);
                A[i].minus.x = std::exp((min_x - p.x) * inv_gamma);
                A[i].plus.y  = std::exp((p.y - max_y) * inv_gamma);
                A[i].minus.y = std::exp((min_y - p.y) * inv_gamma);
            }
        }

        AIEplace::Term B, C;
        B.clear(); C.clear();
        for (int i = 0; i < net_size; i++) {
            Position p = pin_position(*this, first + i, true);
            B.plus.x  += A[i].plus.x;
            B.minus.x += A[i].minus.x;
            B.plus.y  += A[i].plus.y;
            B.minus.y += A[i].minus.y;
            C.plus.x  += A[i].plus.x  * p.x;
            C.minus.x += A[i].minus.x * p.x;
            C.plus.y  += A[i].plus.y  * p.y;
            C.minus.y += A[i].minus.y * p.y;
        }
        if (B.plus.x == 0 || B.minus.x == 0 || B.plus.y == 0 || B.minus.y == 0) {
            nan_detected = true;
            continue;
        }

        float bpx_sq_inv = 1.0f / (B.plus.x * B.plus.x);
        float bmx_sq_inv = 1.0f / (B.minus.x * B.minus.x);
        float bpy_sq_inv = 1.0f / (B.plus.y * B.plus.y);
        float bmy_sq_inv = 1.0f / (B.minus.y * B.minus.y);

        for (int i = 0; i < net_size; i++) {
            Position p = pin_position(*this, first + i, true);
            Gradient partial;
            partial.x = ((1 + p.x * inv_gamma) * B.plus.x - (C.plus.x * inv_gamma))
                      * (A[i].plus.x * bpx_sq_inv)
                    - ((1 - p.x * inv_gamma) * B.minus.x + (C.minus.x * inv_gamma))
                      * (A[i].minus.x * bmx_sq_inv);
            partial.y = ((1 + p.y * inv_gamma) * B.plus.y - (C.plus.y * inv_gamma))
                      * (A[i].plus.y * bpy_sq_inv)
                    - ((1 - p.y * inv_gamma) * B.minus.y + (C.minus.y * inv_gamma))
                      * (A[i].minus.y * bmy_sq_inv);
            if (partial.x != partial.x || partial.y != partial.y) {
                nan_detected = true;
                break;
            }
            pin_partials[first + i] = partial;
        }
    }
}

// Net::computeWirelength_HPWL summed in net-name order, in double like DataBase::computeTotalWirelength;
// a masked net adds +0.0f (exact). Degree 1 is NOT masked here (its HPWL is 0), unlike the gradient. Meow.
float Placer::total_wirelength(int max_net_degree, bool at_probe) const
{
    double total = 0.0;
    for (int net : nets_by_name) {
        const int degree = design.net_degree(net);
        if (degree == 0 || degree > max_net_degree) { total += 0.0f; continue; }
        const int first = design.net_first_pin[net];
        Position first_pos = pin_position(*this, first, at_probe);
        float min_x = first_pos.x, max_x = first_pos.x;
        float min_y = first_pos.y, max_y = first_pos.y;
        for (int i = 0; i < degree; i++) {
            Position p = pin_position(*this, first + i, at_probe);
            min_x = std::min(min_x, p.x); max_x = std::max(max_x, p.x);
            min_y = std::min(min_y, p.y); max_y = std::max(max_y, p.y);
        }
        total += (max_x - min_x) + (max_y - min_y);
    }
    return (float)total;
}

} // namespace sw_flat
