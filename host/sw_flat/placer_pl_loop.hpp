#ifndef SW_FLAT_PLACER_PL_LOOP_HPP
#define SW_FLAT_PLACER_PL_LOOP_HPP

// placer_pl_loop.hpp -- sw_flat's placement loop on the placer_pl xclbin (#45, 2026-11-26): four kernels, every
// per-iteration slot pass and the field solve on the device, data between them in shared DDR buffers. The host keeps
// sw_flat's own schedule and stop test (a Placer whose state it feeds from the device's scalars). Derived from
// device_loop.{hpp,cpp}, which drives the one-kernel pl/src/top.cpp.
//
//   update_CU          pl/src/update_CU.cpp            STEP, COMBINE x / y
//   hpwl_gradient_pl   pl/src/hpwl_gradient_pl.cpp     HPWL and the WL gradient, x then y
//   density_CU_top     pl/synth/density_CU/            the deposit (rho, overflow excess); the gather, one axis a launch
//   efield_CU_top      pl/synth/efield_CU/ + AIE FFT   Ex, Ey from rho
//
// One iteration (field on) is seven launches: STEP; HPWL, started and left running beside the deposit, the field,
// gather x and gather y; COMBINE x, y. The host waits for HPWL before it reads the HPWL and the excess and runs the
// schedule (between the gathers and COMBINE); the gathers take the lambda from before the schedule moves it. The field solve is the device's (FieldSolve::DEVICE) or, for the bit-exact gate, the host's
// Placer::field_solve on the device's rho (FieldSolve::HOST).
//
//   initialization()      the initial placement, iteration zero's gradient / deposit / field / gathers, lambda_0, the BB
//                         estimate's trial step, then step 1
//   close_iteration()     the host's half of Placer::iteration_update, then COMBINE
//   next_iteration()      ++iteration, the momentum, the [current, next] swap as a kernel-argument swap, STEP .. gathers
//
// make check-placer-pl holds it equal to Placer::run bit for bit (with the device's field fed to the golden).
// Built with -DPL_WA_FIXED it drives the R24n36 gradient CU (wa_fixed_device.hpp).
//
// Built with -DFULL_CARD it drives full_card.xclbin (pl/synth/full_card): the same update_CU and density_CU_top, the field
// on efield_aie_CU_top, and HPWL on hpwl_gradient_aie_CU_top, float, one axis a launch: the host queues x and y together,
// and XRT runs them in turn on the one CU. Both movers' AIE graphs run from the xclbin's load; nothing starts them. Meow.

#include "placer/placer.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace sw_flat::placer_pl {

class Backend;   // the g++ models of the four kernels, or the xrt::kernels; placer_pl_loop.cpp

enum class FieldSolve { DEVICE, HOST };

// What one launch ran: a kernel and the stage of the iteration it is. Meow.
enum class Stage { STEP, HPWL, DEPOSIT, FIELD, GATHER_X, GATHER_Y, COMBINE, NUM_STAGES };
const char* stage_name(Stage stage);

// Microseconds per launch, by what the host spends them on. Meow.
struct LaunchTimes {
    int    iteration = 0;
    Stage  stage = Stage::STEP;
    double bind_us = 0;        // the kernel arguments (set_arg)
    double run_us = 0;         // start to wait's return: for HPWL, when wait_us is ~0, only an upper bound, since it
                               // ended while the host was still in the deposit, the field or a gather
    double wait_us = 0;        // the host blocked in wait: run_us, except for HPWL
    double scalars_us = 0;     // HPWL totals, norms or the overflow excess back
};

// Per iteration, the host's own work between launches. Meow.
struct HostTimes {
    int    iteration = 0;
    double positions_us = 0;   // the next probe positions back, only when a best-solution snapshot may fire
    double field_us = 0;       // FieldSolve::HOST: rho back, the host's field solve, the field down
    double schedule_us = 0;    // record, schedule, stop test, trace
};

// Both ends are float: the AIE's DSPLib FFT and the model's own. Observed on the card, each vs a double reference: 2.0e-7
// to 1.65e-6 (REPORT_45_aie_field_math_20261201); density_chain's bound. Meow.
constexpr double LOCKSTEP_FIELD_BOUND = 2e-5;

// Host-side and interface mistakes the check must catch (placer_pl_check). Never set outside it. Meow.
// HPWL_BEFORE_STEP: the gradient kernel started before STEP has written the probe positions it reads. Meow.
enum class Mutant { NONE, NO_RESTORE, STALE_MOMENTUM, SKIP_SWAP, LAMBDA_AFTER_SCHEDULE, STALE_FIELD, GATHER_AXES_SWAPPED, RHO_REGION,
                    HPWL_BEFORE_STEP,
                    WA_CHUNK_STRIDE,     // FULL_CARD: this tree's 9-word ChunkDesc sent to the 11-word WA mover
                    LOCKSTEP_LAMBDA };   // the lockstep device's gather at twice the lambda the model gets

// One SlotState of the device, slot-major per axis: what read_state returns. Meow.
struct DeviceState { std::vector<float> node[2], probe[2], grad[2]; };

// One field solve as the device left it: rho (column order) and the field (column order, both axes). Meow.
struct FieldRecord { std::vector<float> rho; std::vector<Gradient> field; };

// The scalar arguments that the design fixes. Meow.
struct Constants {
    int num_chunks = 0, offset_table_size_x = 0, offset_table_size_y = 0, lut_size = 0, offset_bits = 0;
    int filler_beat_offset = 0, num_filler_beats = 0, num_table_rows = 0;
    int num_slow_cells = 0, num_slow = 0, num_footprints = 0, grid_bins = 0, num_slot_beats = 0, num_cell_beats = 0;
    float bin_w = 0, bin_h = 0, inv_bin_w = 0, inv_bin_h = 0, fixed_scale = 0, rho_unit = 0, forward_scale = 0;
    unsigned int overflow_cap = 0;
};

class PlacerPlLoop {
public:
    // `host` has run setup(). xclbin "" runs the four kernels as their g++ models in this process. Meow.
    PlacerPlLoop(Placer& host, const std::string& xclbin, FieldSolve field_solve, Mutant mutant = Mutant::NONE);
    ~PlacerPlLoop();

    void initialization();
    bool close_iteration();   // true once the stop test fires
    void next_iteration();
    // initialization, then iterations to the stop test or until `max_iterations` is closed. Meow.
    void run(int max_iterations);

    // Every field solve's rho and field, read back after it (for the check; costs 12 MB a solve at grid 1024). Meow.
    bool record_fields = false;
    std::vector<FieldRecord> field_records;
    // Every gradient launch's raw output (borrowed rows not merged), x and y by slot. Meow.
    bool record_gradients = false;
    std::vector<std::array<std::vector<float>, 2>> gradient_records;

    // Set before initialization(). serial_gradient: the gradient runs alone, not beside the deposit, field and gathers,
    // so each phase's time is its own. lockstep ("" off, "all" or a kernel_label): the g++ models run the loop, and each
    // launch of that kernel also runs on the device from the model's own inputs; what it leaves in DDR is compared with
    // the model's, bit for bit (the field's Ex, Ey: rel_rms < LOCKSTEP_FIELD_BOUND). Implies serial_gradient. Meow.
    bool serial_gradient = false;
    std::string lockstep;
    long lockstep_launches() const, lockstep_failures() const;

    // Bulk reads for the end of a run and for checks, never per iteration. Meow.
    void read_state(DeviceState& current, DeviceState& next, std::vector<float>& inv_precond) const;
    const std::vector<float>& last_norms() const { return norms; }
    const int64_t* last_hpwl_totals() const { return hpwl_totals; }

    const std::vector<LaunchTimes>& times() const { return launch_times; }
    const std::vector<HostTimes>& host_times() const { return iteration_times; }
    int  num_slot_beats() const { return constants.num_slot_beats; }
    long stream_faults() const;   // the g++ model's AIE stand-in: frames or stream protocol wrong, 0 on a clean run
    double upload_seconds = 0;    // the design and the initial state, once
    long upload_bytes = 0;

    struct Args;   // one launch's arguments, placer_pl_loop.cpp (public only so its binding tables can name it)

private:
    void upload();
    void run_kernel(Stage stage, const Args& args);
    void start_hpwl();   // HPWL on the next probe positions, left running
    void wait_hpwl();    // its end and its totals; a no-op when none is running
    // [STEP,] HPWL started, deposit, field, gathers. Meow.
    void step_launches(bool with_step, float step_length, int step_from_norms);
    void deposit_and_field();
    void gathers(float force_lambda);
    void gather(int axis, float force_lambda);
    void combine(bool zero_force, bool combined_scratch);
    void read_positions();
    void swap_state();
    void initial_density_weight();
    HostTimes& host_time();

    Placer& host;
    std::string xclbin_path;
    std::unique_ptr<Backend> backend;   // made by upload(), which knows the constants
    FieldSolve field_solve;
    Mutant mutant;
    Constants constants;
    long num_slots = 0;
    size_t state_bytes = 0;            // one axis of one state field
    int current_set = 0;               // which state set is [current]; the other is [next]
    int field_solves = 0;
    std::vector<float> norms;          // the device's norms buffer after the last launch (plalgo::NUM_NORMS)
    int64_t hpwl_totals[2] = {0, 0};
    bool hpwl_running = false;
    LaunchTimes hpwl_launch;           // the running HPWL's, until wait_hpwl (FULL_CARD: both axes')
    std::chrono::steady_clock::time_point hpwl_start;
    uint64_t overflow_excess = 0;
    std::vector<float> probe_image[2];
    std::vector<LaunchTimes> launch_times;
    std::vector<HostTimes> iteration_times;
};

} // namespace sw_flat::placer_pl

#endif // SW_FLAT_PLACER_PL_LOOP_HPP
