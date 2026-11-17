#ifndef SW_FLAT_DEVICE_LOOP_HPP
#define SW_FLAT_DEVICE_LOOP_HPP

// device_loop.hpp -- sw_flat's placement loop with every per-iteration datapath on the device (#45 step 7, Mark
// 2026-11-10; the full top 2026-11-17): pl/src/top.cpp runs the gradient, the deposit, the force gather, STEP and
// COMBINE; positions and gradients stay in device buffers between launches, and the host keeps sw_flat's own
// schedule and stop test (a Placer whose state it feeds from the device's scalars).
//
// FIELD ON (the device's density arithmetic, see device_loop.cpp): two launches per iteration, PHASES_A (STEP,
// HPWL x, y, DEPOSIT) and PHASES_B (GATHER x, COMBINE x, GATHER y, COMBINE y); between them the host reads rho,
// solves the field (Placer::field_solve, until the AI Engine FFT) and writes it back, and runs the schedule from the
// HPWL and the device's overflow excess.
// FIELD OFF ([sw_flat] field = "off"): one launch per iteration, PHASES_FIELD_OFF, zero forces, and the overflow from
// the host's own deposit (the partial top's loop).
//
//   initialization()      the initial placement, iteration zero's gradient / deposit / field, lambda_0, the BB
//                         estimate's trial step, then step 1
//   close_iteration()     the host's half of Placer::iteration_update (+ launch B with the field on)
//   next_iteration()      ++iteration, the momentum, the [current, next] swap as a kernel-argument swap, launch A
//
// make check-device-loop holds it equal to Placer::run bit for bit. Built with -DPL_WA_FIXED it drives the R24n36
// gradient CU: the static tables in fixed point and its five scalars per launch (wa_fixed_device.hpp). Meow.

#include "placer/placer.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace sw_flat::device {

class TopBackend;   // the g++ model of top() or the xrt::kernel, device_loop.cpp

// Microseconds per launch, by what the host spends them on. Meow.
struct LaunchTimes {
    int    iteration = 0, phase_mask = 0;
    double bind_us = 0;        // the kernel arguments (set_arg)
    double run_us = 0;         // start to wait's return
    double scalars_us = 0;     // HPWL totals, norms and the overflow excess back
    double positions_us = 0;   // the next probe positions back: field off always (host deposit), field on only when a best-solution snapshot may fire
    double overflow_us = 0;    // field off: the host's deposit
    double field_us = 0;       // field on: rho back, the host's field solve, the field down
    double schedule_us = 0;    // record, schedule, stop test, trace
};

// Host-side mistakes the check must catch (device_loop_check). Never set outside it. Meow.
enum class Mutant { NONE, NO_RESTORE, STALE_MOMENTUM, SKIP_SWAP, LAMBDA_AFTER_SCHEDULE };

// One SlotState of the device, slot-major per axis: what read_state returns. Meow.
struct DeviceState { std::vector<float> node[2], probe[2], grad[2]; };

// top()'s scalar arguments that the design fixes. Meow.
struct TopConstants {
    int num_chunks = 0, offset_table_size_x = 0, offset_table_size_y = 0, lut_size = 0, offset_bits = 0;
    int filler_beat_offset = 0, num_filler_beats = 0, num_table_rows = 0;
    int num_slow_cells = 0, num_slow = 0, num_footprints = 0, grid_bins = 0, num_slot_beats = 0, num_cell_beats = 0;
    float bin_w = 0, bin_h = 0, inv_bin_w = 0, inv_bin_h = 0, fixed_scale = 0, rho_unit = 0;
    unsigned int overflow_cap = 0;
};

class DeviceLoop {
public:
    // `host` has run setup(). xclbin "" runs top() as the g++ model in this process. Meow.
    DeviceLoop(Placer& host, const std::string& xclbin, Mutant mutant = Mutant::NONE);
    ~DeviceLoop();

    void initialization();
    bool close_iteration();   // true once the stop test fires
    void next_iteration();
    // initialization, then iterations to the stop test or until `max_iterations` is closed. Meow.
    void run(int max_iterations);

    // Bulk reads for the end of a run and for checks, never per iteration. Meow.
    void read_state(DeviceState& current, DeviceState& next, std::vector<float>& inv_precond) const;
    const std::vector<float>& last_norms() const { return norms; }
    const int64_t* last_hpwl_totals() const { return hpwl_totals; }

    const std::vector<LaunchTimes>& times() const { return launch_times; }
    double upload_seconds = 0;   // the design and the initial state, once
    long upload_bytes = 0;

private:
    struct Launch;   // one launch's per-launch arguments, device_loop.cpp
    void upload();
    void launch(const Launch& l);
    void launch_a(float step_length, int step_from_norms);
    void launch_b(float force_lambda);
    void solve_field();
    void read_positions();
    void swap_state();
    void initial_density_weight();

    Placer& host;
    std::string xclbin_path;
    std::unique_ptr<TopBackend> backend;   // made by upload(), which knows the constants
    Mutant mutant;
    bool field_on = false;
    TopConstants constants;
    long num_slots = 0;
    size_t state_bytes = 0;            // one axis of one state field
    int current_set = 0;               // which state set is [current]; the other is [next]
    std::vector<float> norms;          // the device's norms buffer after the last launch (plalgo::NUM_NORMS)
    int64_t hpwl_totals[2] = {0, 0};
    uint64_t overflow_excess = 0;
    std::vector<float> probe_image[2];
    std::vector<float> rho_image, field_image;   // field on: grid_bins^2, and x then y
    std::vector<LaunchTimes> launch_times;
};

} // namespace sw_flat::device

#endif // SW_FLAT_DEVICE_LOOP_HPP
