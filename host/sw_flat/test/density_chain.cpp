// density_chain -- #45: the whole density path, deposit -> field -> gather, against sw_flat on a real design at grid
// 1024, phase 1. The device is two kernels in one xclbin (pl/synth/density_kernel):
//   density_CU_top  mode 0: rho_DDR from the positions (bin_density_CU); mode 1: one axis's forces from that
//                       axis's field (density_force_CU), on the same 64 URAM banks
//   efield_CU_top       Ex, Ey from rho, each FFT on the 8-lane AIE graph
// rho, Ex and Ey live in one 16 MB buffer, efield_CU's field_DDR: bin_density_CU drains rho into its RHO region and
// the gather reads its EX / EY regions in place. No host copy between stages.
//
//   density_chain <config.toml> [iterations=30]                     offline: both tops in g++, the AIE a software FFT
//   density_chain <config.toml> <iterations> <xclbin> [runs=3]      with -DCHAIN_XRT: on the card (XRT_DEVICE_BDF)
//
// Runs sw_flat_place to `iterations` with the device's density settings (fixed-point slot-order deposit, multiply
// bin index, separable force sum, grid 1024 uncapped), then the golden: deposit_fixed_point -> field_solve (double
// FFTs) -> separable_force on every OWNED / FILLER slot. Checks, each a verdict:
//   [1] rho      the RHO region bit-equal to sw_flat's deposit, every bin
//   [2] field    Ex, Ey (untiled) vs field_solve: rel_rms < BOUND_FIELD (offline also a double-FFT run, BOUND_DOUBLE)
//   [3] gather   every force bit-equal to separable_force evaluated on the device's OWN field; other lanes 0; the
//                stream exactly COMBINE's beat count. With [1], this proves deposit and gather bit-exact in the chain
//   [4] force    vs sw_flat's forces on the golden field: rel_rms per axis < BOUND_FORCE
//   [5] streams  (offline) 6 x 128 frames a lane, nothing left on a stream;  (card) every launch done in time
// Offline also runs one mutant per interface, each of which must FAIL the check it targets:
//   [6] rho -> field    rho written row-major (transposed) into RHO: field rel_rms must exceed BOUND_FIELD
//   [7] field -> gather every 32 x 32 tile of Ex transposed: the x force must miss BOUND_FORCE
//   [8] field -> gather the gather pointed at EY for the x axis: the x force must miss BOUND_FORCE
// Meow.

#include "density_inputs.hpp"
#include "efield_aie_standin.hpp"
#include "modules/density_force_CU.hpp"
#include "packer/beat_packer.hpp"

#ifdef CHAIN_XRT
#include "xrt/xrt_bo.h"
#include "xrt/xrt_device.h"
#include "xrt/xrt_kernel.h"
#else
#include "../../../pl/synth/density_CU/density_CU_top.cpp"
#endif

#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace sw_flat;
using pinrec::LANES;
namespace efield = plalgo::efield;

namespace {

// Offline field bounds as efield_check (observed ~1e-7 / ~2e-7, REPORT_45_field_pl); the card's DSPLib FFT is float
// and measured 2.0e-7 / 2.6e-7 on a placement-like map (REPORT_45_efield_CU_final), so it gets the float bound.
// BOUND_FORCE: the force error follows the field's; observed at most 2.5e-7 (float FFT, mgc_fft_a, adaptec1, bigblue4,
// 2026-11-25), so the field's bound is ~80x margin, and every mutant lands at 1e-1 or more. Meow.
constexpr double BOUND_DOUBLE = 1e-6;
constexpr double BOUND_FIELD  = 2e-5;
constexpr double BOUND_FORCE  = 2e-5;
constexpr int MODE_DEPOSIT = 0, MODE_GATHER = 1;
constexpr size_t MATRIX_FLOATS = (size_t)efield::GRID * efield::GRID;

bool same_bits(float a, float b) { return std::memcmp(&a, &b, sizeof a) == 0; }

// Everything density_CU_top reads, in DDR form (density_force_check's and bin_density_check's inputs). Meow.
struct ChainInputs {
    DensityInputs in;
    std::vector<pinrec::SlotBeat> pos_x, pos_y;
    std::vector<densrec::FootprintBeat> index;
    std::vector<pinrec::ChunkDesc> chunks;
    std::vector<long> walk;   // COMBINE's walk: the slot beat each force beat belongs to
    int num_slot_beats = 0, num_cell_beats = 0, filler_beat_offset = 0, num_filler_beats = 0;
    float forward_scale = 0;
};

ChainInputs make_chain_inputs(const Placer& p) {
    ChainInputs c;
    c.in = make_density_inputs(p);
    const long num_slots = p.layout.num_slots;
    c.num_slot_beats = (int)(num_slots / LANES);
    c.num_cell_beats = (int)(p.layout.first_filler_slot / LANES);
    c.pos_x.resize(c.num_slot_beats); c.pos_y.resize(c.num_slot_beats); c.index.resize(c.num_slot_beats);
    for (long s = 0; s < num_slots; s++) {
        c.pos_x[s / LANES].v[s % LANES] = p.next.probe_pos[s].x;
        c.pos_y[s / LANES].v[s % LANES] = p.next.probe_pos[s].y;
        c.index[s / LANES].idx[s % LANES] = c.in.index[s];
    }
    c.chunks = packer::chunked_device_arrays(p.chunked, 0, std::vector<float>(p.chunked.global.kind.size(), 0.0f)).desc;
    c.filler_beat_offset = c.num_cell_beats;
    c.num_filler_beats = c.num_slot_beats - c.num_cell_beats;
    for (const pinrec::ChunkDesc& d : c.chunks)
        for (int b = 0; b < d.first_borrowed_slot / LANES; b++) c.walk.push_back(d.slot_beat_offset + b);
    for (int b = 0; b < c.num_filler_beats; b++) c.walk.push_back(c.filler_beat_offset + b);
    const float n = (float)efield::GRID;
    c.forward_scale = p.cfg.dct_normalize ? 1.0f / (n * n) : 1.0f;
    return c;
}

using Memory = std::vector<pinrec::SlotBeat>;
float* region(Memory& m, int index) { return &m[(size_t)index * efield::MATRIX_BEATS].v[0]; }
std::vector<float> untiled(Memory& memory, int index) {
    std::vector<float> column_order(MATRIX_FLOATS);
    fieldtile::from_tiles(region(memory, index), column_order.data(), efield::GRID);
    return column_order;
}


struct StageTimes { double deposit = 0, field = 0, gather[2] = {0, 0}; };

#ifdef CHAIN_XRT
const std::chrono::milliseconds LAUNCH_TIMEOUT(10000);

xrt::bo make_bo(xrt::device& device, const xrt::kernel& kernel, int arg, const void* data, size_t bytes) {
    xrt::bo bo(device, std::max<size_t>(bytes, 4096), xrt::bo::flags::normal, kernel.group_id(arg));
    if (data && bytes) { bo.write(data, bytes, 0); bo.sync(XCL_BO_SYNC_BO_TO_DEVICE); }
    return bo;
}

struct Device {
    xrt::device device;
    xrt::uuid uuid;
    xrt::kernel density, field_solve;
    const ChainInputs& c;
    xrt::bo field, rho_view, axis_view[2], pos_x, pos_y, index, slow, footprints, fixed_base, chunks, force[2], excess;
    bool all_done = true;

    Device(const std::string& bdf, const std::string& xclbin, const ChainInputs& inputs)
        : device(bdf), uuid(device.load_xclbin(xclbin)),
          density(device, uuid, "density_CU_top:{density_CU_top_1}"),
          field_solve(device, uuid, "efield_CU_top:{efield_CU_top_1}"), c(inputs) {
        const size_t matrix_bytes = (size_t)efield::MATRIX_BEATS * sizeof(pinrec::SlotBeat);
        field = xrt::bo(device, efield::NUM_REGIONS * matrix_bytes, xrt::bo::flags::normal, field_solve.group_id(0));
        // Sub-buffers: bin_density_CU drains into RHO and the gather reads EX / EY where efield_CU left them. Meow.
        rho_view = xrt::bo(field, matrix_bytes, (size_t)efield::RHO * matrix_bytes);
        axis_view[0] = xrt::bo(field, matrix_bytes, (size_t)efield::EX * matrix_bytes);
        axis_view[1] = xrt::bo(field, matrix_bytes, (size_t)efield::EY * matrix_bytes);
        const auto bytes = [](const auto& v) { return v.size() * sizeof(v[0]); };
        pos_x      = make_bo(device, density, 1, c.pos_x.data(), bytes(c.pos_x));
        pos_y      = make_bo(device, density, 2, c.pos_y.data(), bytes(c.pos_y));
        index      = make_bo(device, density, 3, c.index.data(), bytes(c.index));
        slow       = make_bo(device, density, 6, c.in.slow.data(), bytes(c.in.slow));
        footprints = make_bo(device, density, 9, c.in.footprints.data(), bytes(c.in.footprints));
        fixed_base = make_bo(device, density, 11, c.in.fixed_base.data(), bytes(c.in.fixed_base));
        chunks     = make_bo(device, density, 25, c.chunks.data(), bytes(c.chunks));
        for (int axis = 0; axis < 2; axis++)
            force[axis] = make_bo(device, density, 28, nullptr, (size_t)c.num_slot_beats * sizeof(pinrec::SlotBeat));
        excess     = make_bo(device, density, 21, nullptr, sizeof(unsigned long long));
        printf("[info] memory groups: field %d, density rho %d, positions %d, force %d\n", field_solve.group_id(0),
               density.group_id(20), density.group_id(1), density.group_id(28));
    }

    double wait(xrt::run& run, const char* stage) {
        const auto start = std::chrono::steady_clock::now();
        run.start();
        const ert_cmd_state state = run.wait(LAUNCH_TIMEOUT);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        if (state != ERT_CMD_STATE_COMPLETED) { printf("FAIL [5] %s did not finish in %ld ms\n", stage, (long)LAUNCH_TIMEOUT.count()); all_done = false; }
        return ms;
    }

    xrt::run density_run(int mode, int axis, const Placer& p) {
        xrt::run run(density);
        run.set_arg(0, mode);
        run.set_arg(1, pos_x); run.set_arg(2, pos_y); run.set_arg(3, index);
        run.set_arg(4, c.num_slot_beats); run.set_arg(5, c.num_cell_beats);
        run.set_arg(6, slow); run.set_arg(7, c.in.num_slow_cells); run.set_arg(8, (int)c.in.slow.size());
        run.set_arg(9, footprints); run.set_arg(10, (int)c.in.footprints.size()); run.set_arg(11, fixed_base);
        run.set_arg(12, p.bins); run.set_arg(13, p.bin_w); run.set_arg(14, p.bin_h);
        run.set_arg(15, c.in.inv_bin_w); run.set_arg(16, c.in.inv_bin_h);
        run.set_arg(17, c.in.fixed_scale); run.set_arg(18, c.in.rho_unit); run.set_arg(19, c.in.overflow_cap);
        run.set_arg(20, rho_view); run.set_arg(21, excess);
        run.set_arg(22, axis_view[axis]); run.set_arg(23, p.density_weight);
        run.set_arg(24, (int)c.chunks.size()); run.set_arg(25, chunks);
        run.set_arg(26, c.filler_beat_offset); run.set_arg(27, c.num_filler_beats);
        run.set_arg(28, force[axis]);
        return run;
    }

    // The chain, back to back on the device; `memory` and `forces` get what it wrote. Meow.
    StageTimes run_chain(const Placer& p, Memory& memory, std::vector<pinrec::SlotBeat> forces[2]) {
        StageTimes t;
        std::vector<float> nan_fill(memory.size() * LANES, NAN);   // so a region the chain never wrote cannot pass
        field.write(nan_fill.data());
        field.sync(XCL_BO_SYNC_BO_TO_DEVICE);
        // And the forces: a beat outside the walk must still be NaN afterwards (check [3]). Meow.
        const std::vector<float> nan_forces((size_t)c.num_slot_beats * LANES, NAN);
        for (int axis = 0; axis < 2; axis++) {
            force[axis].write(nan_forces.data(), nan_forces.size() * sizeof(float), 0);
            force[axis].sync(XCL_BO_SYNC_BO_TO_DEVICE);
        }
        xrt::run deposit = density_run(MODE_DEPOSIT, 0, p);
        t.deposit = wait(deposit, "deposit");
        xrt::run solve(field_solve);
        for (int port = 0; port < 4; port++) solve.set_arg(port, field);
        solve.set_arg(4, c.forward_scale);
        t.field = wait(solve, "field");
        for (int axis = 0; axis < 2; axis++) {
            xrt::run gather = density_run(MODE_GATHER, axis, p);
            t.gather[axis] = wait(gather, axis ? "gather y" : "gather x");
        }
        field.sync(XCL_BO_SYNC_BO_FROM_DEVICE);
        field.read(memory.data());
        for (int axis = 0; axis < 2; axis++) {
            forces[axis].resize(c.num_slot_beats);
            force[axis].sync(XCL_BO_SYNC_BO_FROM_DEVICE);
            force[axis].read(forces[axis].data(), forces[axis].size() * sizeof(pinrec::SlotBeat), 0);
        }
        return t;
    }
};
#else
// The device in g++: the kernel tops' own code, the AIE replaced by efield_aie_standin. Meow.
struct Model {
    const ChainInputs& c;
    bool fft_in_double = false;
    bool mutant_rho_transposed = false;
    long streams_bad = 0;

    void deposit(const Placer& p, Memory& memory) {
        unsigned long long excess = 0;
        density_CU_top(MODE_DEPOSIT, c.pos_x.data(), c.pos_y.data(), c.index.data(), c.num_slot_beats, c.num_cell_beats,
                           c.in.slow.data(), c.in.num_slow_cells, (int)c.in.slow.size(), c.in.footprints.data(),
                           (int)c.in.footprints.size(), c.in.fixed_base.data(), p.bins, p.bin_w, p.bin_h, c.in.inv_bin_w,
                           c.in.inv_bin_h, c.in.fixed_scale, c.in.rho_unit, c.in.overflow_cap,
                           &memory[(size_t)efield::RHO * efield::MATRIX_BEATS], &excess, nullptr, 0, 0, nullptr, 0, 0,
                           nullptr);
        if (mutant_rho_transposed) {
            const std::vector<float> copy = untiled(memory, efield::RHO);
            std::vector<float> transposed(MATRIX_FLOATS);
            for (int col = 0; col < efield::GRID; col++)
                for (int row = 0; row < efield::GRID; row++) transposed[(size_t)row * efield::GRID + col] = copy[(size_t)col * efield::GRID + row];
            fieldtile::to_tiles(transposed.data(), region(memory, efield::RHO), efield::GRID);
        }
    }
    void field(Memory& memory) {
        efield_test::AieStandin standin;
        standin.in_double = fft_in_double;
        efield_test::run_efield(memory, c.forward_scale, standin);
        bool frames_ok = true;
        for (int lane = 0; lane < efield::LANES; lane++)
            frames_ok &= standin.frames[lane] == (long)efield::NUM_PASSES * efield::GRID / efield::LANES;
        streams_bad += !frames_ok || standin.leftover_beats() != 0 || standin.protocol_errors != 0;
    }
    void gather(const Placer& p, Memory& memory, int field_region, std::vector<pinrec::SlotBeat>& force) {
        pinrec::SlotBeat nan_beat;
        for (int j = 0; j < LANES; j++) nan_beat.v[j] = NAN;
        force.assign(c.num_slot_beats, nan_beat);   // a beat outside the walk must stay NaN (check [3]). Meow.
        unsigned long long unused = 0;
        density_CU_top(MODE_GATHER, c.pos_x.data(), c.pos_y.data(), c.index.data(), c.num_slot_beats, c.num_cell_beats,
                           c.in.slow.data(), c.in.num_slow_cells, (int)c.in.slow.size(), c.in.footprints.data(),
                           (int)c.in.footprints.size(), c.in.fixed_base.data(), p.bins, p.bin_w, p.bin_h, c.in.inv_bin_w,
                           c.in.inv_bin_h, c.in.fixed_scale, c.in.rho_unit, c.in.overflow_cap, nullptr, &unused,
                           &memory[(size_t)field_region * efield::MATRIX_BEATS], p.density_weight, (int)c.chunks.size(),
                           c.chunks.data(), c.filler_beat_offset, c.num_filler_beats, force.data());
    }
    StageTimes run_chain(const Placer& p, Memory& memory, std::vector<pinrec::SlotBeat> forces[2]) {
        StageTimes t;
        auto timed = [](auto&& f) {
            const auto start = std::chrono::steady_clock::now();
            f();
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        };
        std::fill(&memory[0].v[0], &memory[0].v[0] + memory.size() * LANES, NAN);
        t.deposit = timed([&] { deposit(p, memory); });
        t.field = timed([&] { field(memory); });
        for (int axis = 0; axis < 2; axis++)
            t.gather[axis] = timed([&] { gather(p, memory, axis ? efield::EY : efield::EX, forces[axis]); });
        return t;
    }
};
#endif

double rel_rms(const std::vector<float>& got, const std::vector<float>& want, const std::vector<long>& over = {}) {
    double err = 0, norm = 0;
    auto add = [&](size_t i) {
        const double d = (double)got[i] - want[i];
        err += std::isfinite(got[i]) ? d * d : INFINITY;
        norm += (double)want[i] * want[i];
    };
    if (over.empty()) for (size_t i = 0; i < want.size(); i++) add(i);
    else for (long i : over) add((size_t)i);
    return std::sqrt(err / norm);
}

// The per-slot force image of one axis: the gather writes each beat at its own slot beat (COMBINE's walk), and the
// buffer was NaN before it, so a beat it never writes stays NaN. Meow.
std::vector<float> slot_image(const ChainInputs&, long num_slots, const std::vector<pinrec::SlotBeat>& beats) {
    std::vector<float> image(num_slots, NAN);
    for (long s = 0; s < num_slots && s / LANES < (long)beats.size(); s++) image[s] = beats[s / LANES].v[s % LANES];
    return image;
}

struct Golden {
    std::vector<float> rho, field[2], force[2];
};

// sw_flat's forces on `field` (both axes), by swapping it into the placer's efield. Meow.
void separable_forces(Placer& p, const std::vector<float> field[2], const std::vector<long>& movable, std::vector<float> out[2]) {
    const std::vector<Gradient> saved = p.efield;
    for (size_t bin = 0; bin < p.efield.size(); bin++) p.efield[bin] = Gradient(field[0][bin], field[1][bin]);
    for (int axis = 0; axis < 2; axis++) out[axis].assign(p.layout.num_slots, 0.0f);
    for (long s : movable) {
        const Gradient f = p.separable_force(s, p.density_weight);
        out[0][s] = f.x;
        out[1][s] = f.y;
    }
    p.efield = saved;
}

struct Verdicts {
    bool ok = true;
    void check(bool pass, const char* fmt, ...) __attribute__((format(printf, 3, 4))) {
        va_list args;
        va_start(args, fmt);
        printf("%s ", pass ? "ok  " : "FAIL");
        vprintf(fmt, args);
        printf("\n");
        va_end(args);
        ok &= pass;
    }
};

// [1]-[4] on one run of the chain. Returns the x-axis force rel_rms (the mutants' measure). Meow.
double check_chain(Verdicts& v, Placer& p, const ChainInputs& c, const Golden& g, const std::vector<long>& movable,
                   Memory& memory, std::vector<pinrec::SlotBeat> beats[2], const std::string& label, double field_bound) {
    const std::vector<float> rho = untiled(memory, efield::RHO);
    long rho_differ = 0;
    for (size_t bin = 0; bin < MATRIX_FLOATS; bin++) rho_differ += !same_bits(rho[bin], g.rho[bin]);
    v.check(rho_differ == 0, "[1] %s rho: %ld of %zu bins differ from sw_flat", label.c_str(), rho_differ, MATRIX_FLOATS);

    std::vector<float> field[2] = {untiled(memory, efield::EX), untiled(memory, efield::EY)};
    const double rr_x = rel_rms(field[0], g.field[0]), rr_y = rel_rms(field[1], g.field[1]);
    v.check(rr_x < field_bound && rr_y < field_bound, "[2] %s field vs field_solve: rel_rms Ex %.3e  Ey %.3e  (bound %.0e)",
            label.c_str(), rr_x, rr_y, field_bound);

    std::vector<float> own[2];
    separable_forces(p, field, movable, own);
    double force_rr[2];
    for (int axis = 0; axis < 2; axis++) {
        const std::vector<float> got = slot_image(c, p.layout.num_slots, beats[axis]);
        std::vector<char> is_movable(p.layout.num_slots, 0);
        for (long s : movable) is_movable[s] = 1;
        long differ = 0, nonzero_other = 0, first_bad = -1;
        for (long beat : c.walk)
            for (int j = 0; j < LANES; j++) {
                const long s = beat * LANES + j;
                if (is_movable[s] && !same_bits(got[s], own[axis][s])) { differ++; if (first_bad < 0) first_bad = s; }
                if (!is_movable[s] && !same_bits(got[s], 0.0f)) nonzero_other++;
            }
        long outside = 0, written_off_walk = 0;
        for (long s : movable) outside += std::isnan(got[s]);
        std::vector<char> in_walk(beats[axis].size(), 0);
        for (long beat : c.walk) in_walk[beat] = 1;
        for (size_t beat = 0; beat < beats[axis].size(); beat++)
            if (!in_walk[beat]) for (int j = 0; j < LANES; j++) written_off_walk += !std::isnan(beats[axis][beat].v[j]);
        v.check(differ == 0 && nonzero_other == 0 && outside == 0 && written_off_walk == 0 &&
                beats[axis].size() == (size_t)c.num_slot_beats,
                "[3] %s gather %c vs separable_force on the device's field: %ld of %zu slots differ, %ld other lanes "
                "nonzero, %ld outside the walk, %ld written off it%s", label.c_str(), "xy"[axis], differ, movable.size(),
                nonzero_other, outside, written_off_walk,
                first_bad >= 0 ? (std::string("; slot ") + std::to_string(first_bad)).c_str() : "");
        force_rr[axis] = rel_rms(got, g.force[axis], movable);
        v.check(force_rr[axis] < BOUND_FORCE, "[4] %s force %c vs sw_flat: rel_rms %.3e over %zu slots (bound %.0e)",
                label.c_str(), "xy"[axis], force_rr[axis], movable.size(), BOUND_FORCE);
    }
    return force_rr[0];
}

} // namespace

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IOLBF, 0);
#ifdef CHAIN_XRT
    if (argc < 4) { fprintf(stderr, "usage: density_chain <config.toml> <iterations> <xclbin> [runs=3]\n"); return 2; }
#else
    if (argc < 2) { fprintf(stderr, "usage: density_chain <config.toml> [iterations=30]\n"); return 2; }
#endif
    PlacerConfig cfg = read_placer_config(argv[1]);
    cfg.dump_schedule_trace = false;
    cfg.slot_order_deposit = true;
    cfg.overflow_snapshot = true;
    cfg.fixed_base_exact = true;
    cfg.deposit_fixed = true;
    cfg.bin_index_multiply = true;
    cfg.force_separable = true;
    cfg.bins_per_row = efield::GRID;
    cfg.grid_row_cap = false;
    Placer p;
    p.setup(cfg);
    const std::string tag = p.design.name + " (grid " + std::to_string(p.bins) + ")";
    if (p.bins != efield::GRID || p.layout.first_filler_slot % LANES || p.layout.num_slots % LANES) {
        printf("FAIL %s: efield_CU is built for grid %d, and the filler tail must be beat-aligned\n", tag.c_str(), efield::GRID);
        return 1;
    }
    p.run_until(argc > 2 ? atoi(argv[2]) : 30);

    // The golden: compute_electric_fields' deposit and field solve, then the forces sw_flat's step would use. Meow.
    std::vector<std::vector<float>> density(p.bins, std::vector<float>(p.bins));
    p.deposit_fixed_point(density);
    Golden g;
    g.rho.resize(MATRIX_FLOATS);
    for (int col = 0; col < p.bins; col++) std::memcpy(&g.rho[(size_t)col * p.bins], density[col].data(), p.bins * sizeof(float));
    p.field_solve(density);
    for (int axis = 0; axis < 2; axis++) {
        g.field[axis].resize(MATRIX_FLOATS);
        for (size_t bin = 0; bin < MATRIX_FLOATS; bin++) g.field[axis][bin] = axis ? p.efield[bin].y : p.efield[bin].x;
    }
    std::vector<long> movable;
    for (long s = 0; s < p.layout.num_slots; s++)
        if (p.layout.role[s] == SlotRole::OWNED || p.layout.role[s] == SlotRole::FILLER) movable.push_back(s);
    separable_forces(p, g.field, movable, g.force);

    const ChainInputs c = make_chain_inputs(p);
    Verdicts v;
    std::vector<char> in_walk(p.layout.num_slots, 0);
    for (long beat : c.walk) for (int j = 0; j < LANES; j++) in_walk[beat * LANES + j] = 1;
    long missing = 0;
    for (long s : movable) missing += !in_walk[s];
    v.check(missing == 0 && (int)c.in.slow.size() <= plalgo::SLOW_MAX && (int)c.in.footprints.size() <= densrec::FOOTPRINT_TABLE_MAX,
            "[0] %s after %d iterations: %zu movable slots (%ld outside the walk), %zu slow, %zu footprints, lambda %.6g",
            tag.c_str(), p.iteration, movable.size(), missing, c.in.slow.size(), c.in.footprints.size(), p.density_weight);
    if (!v.ok) { printf("FAIL %s\n", tag.c_str()); return 1; }

    Memory memory((size_t)efield::NUM_REGIONS * efield::MATRIX_BEATS);
    std::vector<pinrec::SlotBeat> beats[2];
#ifdef CHAIN_XRT
    const char* bdf_env = std::getenv("XRT_DEVICE_BDF");
    const std::string bdf = bdf_env ? bdf_env : "0000:c1:00.1";
    const int runs = argc > 4 ? atoi(argv[4]) : 3;
    printf("[info] loading %s on %s\n", argv[3], bdf.c_str());
    Device device(bdf, argv[3], c);
    for (int run = 0; run < runs && device.all_done; run++) {
        const StageTimes t = device.run_chain(p, memory, beats);
        printf("[time] %s run %d: deposit %.3f ms, field %.3f ms, gather x %.3f ms, gather y %.3f ms, total %.3f ms\n",
               tag.c_str(), run, t.deposit, t.field, t.gather[0], t.gather[1], t.deposit + t.field + t.gather[0] + t.gather[1]);
        if (!device.all_done) break;
        check_chain(v, p, c, g, movable, memory, beats, tag + " card run " + std::to_string(run), BOUND_FIELD);
    }
    v.check(device.all_done, "[5] %s every launch finished", tag.c_str());
#else
    Model model{c};
    model.fft_in_double = true;
    model.run_chain(p, memory, beats);
    check_chain(v, p, c, g, movable, memory, beats, tag + " double FFT", BOUND_DOUBLE);
    model.fft_in_double = false;
    const StageTimes t = model.run_chain(p, memory, beats);
    printf("[info] %s g++ stage times: deposit %.0f ms, field %.0f ms, gather %.0f + %.0f ms\n", tag.c_str(), t.deposit,
           t.field, t.gather[0], t.gather[1]);
    check_chain(v, p, c, g, movable, memory, beats, tag + " float FFT", BOUND_FIELD);
    v.check(model.streams_bad == 0, "[5] %s AIE streams: 6 x 128 frames a lane, none left over, keep / last clean", tag.c_str());

    // The mutants: each must fail what it targets, or the check above could not see that interface break. Meow.
    {
        Model mutant{c};
        mutant.mutant_rho_transposed = true;
        Memory m((size_t)efield::NUM_REGIONS * efield::MATRIX_BEATS);
        std::fill(&m[0].v[0], &m[0].v[0] + m.size() * LANES, NAN);
        mutant.deposit(p, m);
        mutant.field(m);
        const double rr = rel_rms(untiled(m, efield::EX), g.field[0]);
        v.check(rr > BOUND_FIELD, "[6] %s mutant (rho transposed into RHO): Ex rel_rms %.3e, must exceed %.0e", tag.c_str(), rr, BOUND_FIELD);
    }
    {
        Memory m = memory;
        float* ex = region(m, efield::EX);
        for (size_t tile = 0; tile < MATRIX_FLOATS / (fieldtile::TILE * fieldtile::TILE); tile++) {
            // fieldtile's beat (col % 32) * 2 + k % 2 holds rows 16k..; within a tile that is column-major 32 x 32. Meow.
            float* t0 = ex + tile * fieldtile::TILE * fieldtile::TILE;
            for (int a = 0; a < fieldtile::TILE; a++)
                for (int b = a + 1; b < fieldtile::TILE; b++) std::swap(t0[a * fieldtile::TILE + b], t0[b * fieldtile::TILE + a]);
        }
        std::vector<pinrec::SlotBeat> mutant_beats;
        model.gather(p, m, efield::EX, mutant_beats);
        const double rr = rel_rms(slot_image(c, p.layout.num_slots, mutant_beats), g.force[0], movable);
        v.check(rr > BOUND_FORCE, "[7] %s mutant (Ex tiles transposed): x force rel_rms %.3e, must exceed %.0e", tag.c_str(), rr, BOUND_FORCE);
    }
    {
        std::vector<pinrec::SlotBeat> mutant_beats;
        model.gather(p, memory, efield::EY, mutant_beats);
        const double rr = rel_rms(slot_image(c, p.layout.num_slots, mutant_beats), g.force[0], movable);
        v.check(rr > BOUND_FORCE, "[8] %s mutant (x gather reads EY): x force rel_rms %.3e, must exceed %.0e", tag.c_str(), rr, BOUND_FORCE);
    }
#endif
    printf("%s %s\n", v.ok ? "PASS" : "FAIL", tag.c_str());
    return v.ok ? 0 : 1;
}
