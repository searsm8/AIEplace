// separable_force_check -- #48: force_sum = "separable" against the bin-by-bin sum, on the same field.
//
//   separable_force_check <config.toml> [iteration=30]
//
// The two forms are the same sum in a different float order, so they may differ by rounding only. Per
// movable slot and axis: |separable - bins| <= TOLERANCE (TOLERANCE_WIDE for wide footprints) * sum |lambda * overlap * E|, the second term
// being the bin-by-bin form run on |E| (the scale a rounding error is relative to). Exits non-zero on
// any violation, on an all-zero field, or when the design has wide footprints that never get checked. Meow.

#include "placer/placer.hpp"
#include "density_inputs.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

constexpr double TOLERANCE = 1e-5;        // cells: observed 3.8e-7 (a few roundings in <= 16 terms); a wrong bin or weight is O(1)
constexpr double TOLERANCE_WIDE = 1e-4;   // wide footprints: observed 4.7e-6 (mms/adaptec2), thousands of terms each

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: separable_force_check <config.toml> [iteration]\n"); return 2; }
    sw_flat::Placer p;
    p.setup(sw_flat::read_placer_config(argv[1]));
    p.run_until(argc > 2 ? std::atoi(argv[2]) : 30);

    auto abs_field = p.efield;
    double field_abs = 0;
    for (auto& e : abs_field) { e.x = std::fabs(e.x); e.y = std::fabs(e.y); field_abs += e.x + e.y; }
    if (field_abs == 0) { printf("FAIL the field is all zero: nothing is checked\n"); return 1; }

    const sw_flat::DensityInputs in = sw_flat::make_density_inputs(p);
    std::vector<char> wide(p.layout.num_slots, 0);
    for (const auto& s : in.slow) wide[s.slot] = 1;

    long checked = 0, wide_checked = 0, failed = 0;
    double worst = 0, worst_wide = 0;
    for (long slot : p.reduce_slots) {
        p.cfg.force_separable = false;
        const sw_flat::Gradient bins = p.electrostatic_force(slot);
        p.cfg.force_separable = true;
        const sw_flat::Gradient separable = p.electrostatic_force(slot);
        std::swap(p.efield, abs_field);
        p.cfg.force_separable = false;
        const sw_flat::Gradient scale = p.electrostatic_force(slot);
        std::swap(p.efield, abs_field);
        double& worst_here = wide[slot] ? worst_wide : worst;
        for (int axis = 0; axis < 2; axis++) {
            const double diff = std::fabs((double)(axis ? separable.y - bins.y : separable.x - bins.x));
            const double size = std::fabs((double)(axis ? scale.y : scale.x));
            const double ratio = size > 0 ? diff / size : (diff > 0 ? INFINITY : 0);
            worst_here = std::max(worst_here, ratio);
            if (ratio > (wide[slot] ? TOLERANCE_WIDE : TOLERANCE)) {
                if (failed++ < 5) printf("FAIL slot %ld axis %d: separable %.9e bins %.9e scale %.3e\n", slot, axis,
                                         axis ? separable.y : separable.x, axis ? bins.y : bins.x, size);
            }
        }
        checked++;
        wide_checked += wide[slot];
    }
    printf("[info] %ld slots (%ld wide); worst |diff|/scale %.2e cells, %.2e wide (bounds %.0e, %.0e)\n",
           checked, wide_checked, worst, worst_wide, TOLERANCE, TOLERANCE_WIDE);
    if (!in.slow.empty() && wide_checked == 0) { printf("FAIL the design has wide footprints, none checked\n"); return 1; }
    printf("%s %ld of %ld slots outside the bound\n", failed ? "FAIL" : "ok  ", failed, checked);
    return failed ? 1 : 0;
}
