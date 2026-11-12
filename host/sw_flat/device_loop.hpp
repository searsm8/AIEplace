#ifndef SW_FLAT_DEVICE_LOOP_HPP
#define SW_FLAT_DEVICE_LOOP_HPP

// device_loop.hpp -- sw_flat's placement loop with every per-iteration datapath on the device (#45 step 7,
// Mark 2026-11-10): the partial top (pl/src/top.cpp: hpwl_gradient_CU, update_step_CU, update_combine_CU)
// runs one launch per iteration, positions and gradients stay in device buffers between launches, and the
// host keeps sw_flat's own schedule and stop test (a Placer whose state it feeds from the device's scalars).
//
//   initialization()      three launches: iteration zero's gradient + COMBINE, the BB estimate's trial STEP,
//                         then step 1 (see device_loop.cpp)
//   close_iteration()     the host's half of Placer::iteration_update: HPWL and norms from the device,
//                         overflow from the host's deposit, then record / schedule / stop test / trace
//   next_iteration()      ++iteration, the momentum, the [current, next] swap as a kernel-argument swap,
//                         then one launch: STEP, HPWL x, y, COMBINE x, y
//
// The golden is Placer::run with [sw_flat] field = "off" (the density force is zeros); make check-device-loop
// holds the two equal bit for bit. Until bin_density_CU joins the kernel, the overflow needs the probe
// positions on the host: that transfer is the one bulk read per iteration, timed on its own. Meow.

#include "placer/placer.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace sw_flat::device {

class TopBackend;   // the g++ model of top() or the xrt::kernel, device_loop.cpp

// Microseconds per launch, by what the host spends them on. Meow.
struct LaunchTimes {
    int    iteration = 0, first_phase = 0;
    double bind_us = 0;        // the kernel arguments (set_arg)
    double run_us = 0;         // start to wait's return
    double scalars_us = 0;     // HPWL totals + norms back (56 B)
    double positions_us = 0;   // TEMPORARY: the next probe positions back, both axes, for the host's overflow
    double overflow_us = 0;    // TEMPORARY: the host's deposit
    double schedule_us = 0;    // record, schedule, stop test, trace
};

// Host-side mistakes the check must catch (device_loop_check). Never set outside it. Meow.
enum class Mutant { NONE, NO_RESTORE, STALE_MOMENTUM, SKIP_SWAP };

// One SlotState of the device, slot-major per axis: what read_state returns. Meow.
struct DeviceState { std::vector<float> node[2], probe[2], grad[2]; };

// top()'s scalar arguments that the design fixes. Meow.
struct TopConstants {
    int num_chunks = 0, offset_table_size_x = 0, offset_table_size_y = 0, lut_size = 0, offset_bits = 0;
    int filler_beat_offset = 0, num_filler_beats = 0, num_table_rows = 0;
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
    void upload();
    void launch(int first_phase, float step_length, int step_from_norms);
    void read_positions();
    void swap_state();

    Placer& host;
    std::string xclbin_path;
    std::unique_ptr<TopBackend> backend;   // made by upload(), which knows the constants
    Mutant mutant;
    TopConstants constants;
    long num_slots = 0;
    size_t state_bytes = 0;            // one axis of one state field
    int current_set = 0;               // which state set is [current]; the other is [next]
    std::vector<float> norms;          // the device's norms buffer after the last launch (plalgo::NUM_NORMS)
    int64_t hpwl_totals[2] = {0, 0};
    std::vector<float> probe_image[2];
    std::vector<LaunchTimes> launch_times;
};

} // namespace sw_flat::device

#endif // SW_FLAT_DEVICE_LOOP_HPP
