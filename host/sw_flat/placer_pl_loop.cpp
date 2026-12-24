// placer_pl_loop.cpp -- the placement loop on the placer_pl xclbin (placer_pl_loop.hpp). Built with -DPLACER_PL_XRT it
// can also drive the four kernels through XRT; without it only their g++ models are available. Meow.

#include "placer_pl_loop.hpp"

#include "../../pl/test/tier1_stub.hpp"   // PL_TIER1_STUB + hls::stream stand-in, BEFORE the modules
#include "update_CU.cpp"
#include "hpwl_gradient_pl.cpp"
#include "../../pl/synth/density_CU/density_CU_top.cpp"
#include "borrowed_fusion.hpp"
#include "density_inputs.hpp"
#include "efield_model.hpp"
#include "step_constants.hpp"
#include "format/field_tiles.hpp"
#include "modules/iteration_update/bb_step.hpp"
#include "format/wa_fixed_scalars.hpp"   // Args holds the fixed CU's scalars in both builds
#ifdef PL_WA_FIXED
#include "wa_fixed_device.hpp"
#endif
#ifdef FULL_CARD
#include "wa_mover_model.hpp"
#endif

#ifdef PLACER_PL_XRT
#include "xrt/xrt_bo.h"
#include "xrt/xrt_device.h"
#include "xrt/xrt_kernel.h"
#include "experimental/xrt_xclbin.h"
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <tuple>
#include <type_traits>

namespace sw_flat::placer_pl {

const char* stage_name(Stage stage)
{
    static const char* NAMES[] = {"step", "hpwl", "deposit", "field", "gather_x", "gather_y", "combine"};
    return NAMES[(int)stage];
}

namespace {

using pinrec::LANES;
using pinrec::SlotBeat;

// K_HPWL_Y: FULL_CARD's y launch of the gradient kernel, an xrt::run of its own so it can wait in the queue. Meow.
enum Kernel { K_PLACER, K_HPWL, K_DENSITY, K_FIELD, K_HPWL_Y, NUM_KERNELS };
#ifdef FULL_CARD
constexpr int HPWL_LAUNCHES = 2;
constexpr const char* KERNEL_NAMES[NUM_KERNELS] = {"update_CU", "hpwl_gradient_aie_CU_top", "density_CU_top", "efield_aie_CU_top",
                                                   "hpwl_gradient_aie_CU_top"};
#else
constexpr int HPWL_LAUNCHES = 1;
constexpr const char* KERNEL_NAMES[NUM_KERNELS] = {"update_CU", "hpwl_gradient_pl", "density_CU_top", "efield_CU_top", nullptr};
#endif
constexpr const char* KERNEL_LABELS[NUM_KERNELS] = {"update", "gradient", "density", "field", "gradient"};   // PlacerPlLoop::lockstep
Kernel hpwl_kernel(int axis) { return axis ? K_HPWL_Y : K_HPWL; }
Kernel kernel_of(Stage stage)
{
    switch (stage) {
    case Stage::HPWL: return K_HPWL;
    case Stage::DEPOSIT: case Stage::GATHER_X: case Stage::GATHER_Y: return K_DENSITY;
    case Stage::FIELD: return K_FIELD;
    default: return K_PLACER;
    }
}

// The device buffers. Two state sets hold [current] and [next]; which is which is the host's swap. FIELD is efield_CU's
// 16 MB field_DDR; the *_VIEW buffers are its regions (XRT sub-buffers), so the deposit drains rho where the field
// solve reads it and the gathers read Ex, Ey where it wrote them. Meow.
enum Field { NODE_X, NODE_Y, PROBE_X, PROBE_Y, GRAD_X, GRAD_Y, NUM_FIELDS };
enum Buffer : int {
    CHUNKS, GROUP_ENDS, RECORDS, MACRO_BEATS, MACRO_OFFSETS, OFFSET_TABLE, EXP_LUT, HPWL_TOTALS, OWNERS, FUSED_OPS,
    MOVABLE, FORCE_X, FORCE_Y, ZERO_FORCE, INV_PRECOND, SLOT_WORDS, SLOT_TABLE, NORMS, SCRATCH_X, SCRATCH_Y,
    FOOTPRINT_IDX, SLOW_SLOTS, FOOTPRINTS, FIXED_BASE, OVERFLOW_EXCESS, FIELD,
    RHO_VIEW, SCRATCH_VIEW, EX_VIEW, EY_VIEW,
    WA_CHUNKS_X, WA_CHUNKS_Y, OFFSET_TABLE_Y, HPWL_TOTAL_Y,   // FULL_CARD: the one-axis gradient kernel's
    STATE_BASE,
    NUM_BUFFERS = STATE_BASE + 2 * NUM_FIELDS
};
bool is_view(Buffer b) { return b >= RHO_VIEW && b <= EY_VIEW; }
Buffer state_buffer(int set, int field) { return Buffer(STATE_BASE + set * NUM_FIELDS + field); }

constexpr int MODE_DEPOSIT_ARG = MODE_DEPOSIT, MODE_GATHER_ARG = MODE_GATHER;   // density_CU_top.cpp's modes

} // namespace

struct PlacerPlLoop::Args {
    int phase_mask = 0;
    int axis = 0;                            // the FULL_CARD gradient launch's
    float inv_gamma = 0, inv_lut_step = 0;   // the float gradient CU
    pinrec::WaFixedScalars wa{};             // the R24n36 one
    plalgo::UpdateScalars step{};
    int current_set = 0;
    bool zero_force = false;                 // force_x / force_y = the zeros: lambda_0's WL-only COMBINE
    bool combined_scratch = false;           // COMBINE writes the scratch buffers, not next's gradient (lambda_0)
    int density_mode = 0;
    float force_lambda = 0;
    Buffer rho_out = RHO_VIEW, field_in = EX_VIEW, force_out = FORCE_X;
};

namespace {

using Args = PlacerPlLoop::Args;

// THE kernel interfaces, each kernel's arguments in order. Both backends bind from these lists and buffer allocation
// reads its memory groups from them, so a port added to or dropped from a kernel is an edit here only. `ref` maps a
// Buffer to what the backend passes: a pointer (model) or an xrt::bo. Meow.
template <class Ref>
auto placer_arguments(const Args& a, const Constants& c, Ref&& ref)   // pl/src/update_CU.cpp
{
    auto cur  = [&](int field) { return ref(state_buffer(a.current_set, field)); };
    auto next = [&](int field) { return ref(state_buffer(1 - a.current_set, field)); };
    return std::make_tuple(
        a.phase_mask, c.num_chunks, ref(CHUNKS), ref(OWNERS), ref(FUSED_OPS),
        c.filler_beat_offset, c.num_filler_beats, ref(MOVABLE),
        ref(a.zero_force ? ZERO_FORCE : FORCE_X), ref(a.zero_force ? ZERO_FORCE : FORCE_Y),
        cur(NODE_X), cur(NODE_Y), cur(PROBE_X), cur(PROBE_Y), cur(GRAD_X), cur(GRAD_Y),
        next(NODE_X), next(NODE_Y), next(PROBE_X), next(PROBE_Y), next(GRAD_X), next(GRAD_Y),
        a.combined_scratch ? ref(SCRATCH_X) : next(GRAD_X),   // combined_x, combined_y: COMBINE writes over next's gradient
        a.combined_scratch ? ref(SCRATCH_Y) : next(GRAD_Y),
        ref(INV_PRECOND), ref(SLOT_WORDS), ref(SLOT_TABLE), c.num_table_rows,
        a.step.step_length, a.step.momentum_coeff, a.step.lambda_area_coef, a.step.precond_enabled, a.step.step_from_norms,
        ref(NORMS));
}

#ifdef FULL_CARD
// hpwl_gradient_aie_CU_top at af43960 (pl/synth/full_card/build.sh's MOVERS): args 0-15, one axis; its 8 AIE streams
// follow and are wired by the link. Chunk descriptors in that commit's layout (WaMoverChunkDesc). Meow.
template <class Ref>
auto hpwl_arguments(const Args& a, const Constants& c, Ref&& ref)
{
    auto next = [&](int field) { return ref(state_buffer(1 - a.current_set, field + a.axis)); };
    return std::make_tuple(
        ref(a.axis ? WA_CHUNKS_Y : WA_CHUNKS_X), ref(GROUP_ENDS), c.num_chunks, ref(RECORDS), next(PROBE_X),
        ref(MACRO_BEATS), ref(MACRO_OFFSETS), ref(a.axis ? OFFSET_TABLE_Y : OFFSET_TABLE),
        a.axis ? c.offset_table_size_y : c.offset_table_size_x, ref(EXP_LUT), c.lut_size, next(GRAD_X), c.offset_bits,
        a.inv_gamma, a.inv_lut_step, ref(a.axis ? HPWL_TOTAL_Y : HPWL_TOTALS));
}
#else
// pl/src/hpwl_gradient_pl.cpp: the next probe positions into the next gradient. Meow.
template <class Ref>
auto hpwl_arguments(const Args& a, const Constants& c, Ref&& ref)
{
    auto next = [&](int field) { return ref(state_buffer(1 - a.current_set, field)); };
    return std::tuple_cat(
        std::make_tuple(
            c.num_chunks, ref(CHUNKS), ref(GROUP_ENDS),
            ref(RECORDS), ref(RECORDS),   // the gradient reads alternate 4 KB blocks of the records on two ports
            ref(MACRO_BEATS), ref(MACRO_OFFSETS), ref(OFFSET_TABLE), c.offset_table_size_x, c.offset_table_size_y,
            ref(EXP_LUT), c.lut_size, c.offset_bits),
#ifdef PL_WA_FIXED
        std::make_tuple((unsigned int)a.wa.lut_mult_lo, (int)a.wa.lut_shift, (unsigned long long)a.wa.d_sat,
                        (int)a.wa.d_shift, (int)a.wa.pos_frac),
#else
        std::make_tuple(a.inv_gamma, a.inv_lut_step),
#endif
        std::make_tuple(next(PROBE_X), next(PROBE_Y), next(GRAD_X), next(GRAD_Y), ref(HPWL_TOTALS)));
}
#endif

// pl/synth/density_CU/density_CU_top.cpp: the next probe positions (STEP wrote them); chunks' first num_chunks entries
// are the x axis's, whose slot offsets are both axes'. Meow.
template <class Ref>
auto density_arguments(const Args& a, const Constants& c, Ref&& ref)
{
    auto next = [&](int field) { return ref(state_buffer(1 - a.current_set, field)); };
    return std::make_tuple(
        a.density_mode, next(PROBE_X), next(PROBE_Y), ref(FOOTPRINT_IDX), c.num_slot_beats, c.num_cell_beats,
        ref(SLOW_SLOTS), c.num_slow_cells, c.num_slow, ref(FOOTPRINTS), c.num_footprints, ref(FIXED_BASE),
        c.grid_bins, c.bin_w, c.bin_h, c.inv_bin_w, c.inv_bin_h, c.fixed_scale, c.rho_unit, c.overflow_cap,
        ref(a.rho_out), ref(OVERFLOW_EXCESS), ref(a.field_in), a.force_lambda, c.num_chunks, ref(CHUNKS),
        c.filler_beat_offset, c.num_filler_beats, ref(a.force_out));
}

// efield_CU_top's m_axi and scalar arguments (its 16 AIE streams are wired by the link, never set). Meow.
template <class Ref>
auto field_arguments(const Args&, const Constants& c, Ref&& ref)
{
    return std::make_tuple(ref(FIELD), ref(FIELD), ref(FIELD), ref(FIELD), c.forward_scale);
}

template <class F>
void for_each_kernel_arguments(const Args& a, const Constants& c, F&& f)
{
    auto id = [](Buffer b) { return b; };
    f(K_PLACER, placer_arguments(a, c, id));
    f(K_HPWL, hpwl_arguments(a, c, id));
#ifdef FULL_CARD
    Args y = a;
    y.axis = 1;
    f(K_HPWL_Y, hpwl_arguments(y, c, id));
#endif
    f(K_DENSITY, density_arguments(a, c, id));
    f(K_FIELD, field_arguments(a, c, id));
}

template <class Tuple, class F>
void for_each_indexed(Tuple&& tuple, F&& f)
{
    std::apply([&](auto&... value) { int index = 0; (f(index++, value), ...); }, tuple);
}

double micros_since(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
}

} // namespace

class Backend {
public:
    virtual ~Backend() = default;
    virtual void allocate(Buffer buffer, size_t bytes, Kernel kernel, int arg) = 0;
    virtual void view(Buffer view, Buffer parent, size_t offset, size_t bytes) = 0;
    virtual void write(Buffer buffer, const void* src, size_t bytes) = 0;
    virtual void read(Buffer buffer, void* dst, size_t bytes) = 0;
    virtual void bind(Kernel kernel, const Args& args, const Constants& constants) = 0;
    virtual void start(Kernel kernel) = 0;
    virtual void wait(Kernel kernel) = 0;
    long stream_faults = 0;   // the model's AIE stand-in only
    long lockstep_launches = 0, lockstep_failures = 0;   // LockstepBackend only
};

namespace {

// The four kernels compiled into this process: the same C++ their v++ kernels are built from, the AIE FFT a
// software stand-in (efield_model). start() runs a kernel to its end, so a launch left running (HPWL) is already done
// when the next one starts. Meow.
class ModelBackend : public Backend {
    // A buffer as a kernel's parameter type: any pointer, or the stub's burst_maxi. Meow.
    struct HostRef {
        void* data;
        template <class T> operator T*() const { return static_cast<T*>(data); }
        template <class T> operator hls::burst_maxi<T>() const { return hls::burst_maxi<T>(static_cast<const T*>(data)); }
    };
    std::vector<SlotBeat> memory[NUM_BUFFERS];   // SlotBeat: 64-byte units, aligned for every element type
    Buffer parent_of[NUM_BUFFERS];
    size_t offset_of[NUM_BUFFERS] = {};
    Args args;
    Constants constants;
    HostRef ref(Buffer b) {
        if (is_view(b)) return HostRef{memory[parent_of[b]].data() + offset_of[b] / sizeof(SlotBeat)};
        return HostRef{memory[b].data()};
    }
public:
    void allocate(Buffer buffer, size_t bytes, Kernel, int) override {
        memory[buffer].assign((bytes + sizeof(SlotBeat) - 1) / sizeof(SlotBeat) + 1, SlotBeat{});
    }
    void view(Buffer v, Buffer parent, size_t offset, size_t) override { parent_of[v] = parent; offset_of[v] = offset; }
    void write(Buffer buffer, const void* src, size_t bytes) override { if (bytes) std::memcpy(ref(buffer).data, src, bytes); }
    void read(Buffer buffer, void* dst, size_t bytes) override { if (bytes) std::memcpy(dst, ref(buffer).data, bytes); }
    void bind(Kernel, const Args& a, const Constants& c) override { args = a; constants = c; }
    void start(Kernel kernel) override {
        auto r = [&](Buffer b) { return ref(b); };
        if (kernel == K_PLACER) std::apply(::update_CU, placer_arguments(args, constants, r));   // the kernel, not this namespace
#ifdef FULL_CARD
        else if (kernel == K_HPWL || kernel == K_HPWL_Y) std::apply(wa_mover_model, hpwl_arguments(args, constants, r));
#else
        else if (kernel == K_HPWL) std::apply(hpwl_gradient_pl, hpwl_arguments(args, constants, r));
#endif
        else if (kernel == K_DENSITY) std::apply(density_CU_top, density_arguments(args, constants, r));
        else stream_faults += efield_model(static_cast<SlotBeat*>(ref(FIELD).data), constants.forward_scale);
    }
    void wait(Kernel) override {}
};

#ifdef PLACER_PL_XRT
// The four kernels of placer_pl.xclbin. XRT_DEVICE_BDF picks the card (vck: device 0 is a U55C); under
// XCL_EMULATION_MODE it is the emulator. Every scalar is its own port (sw_emu cannot pass a struct). Meow.
class XrtBackend : public Backend {
    xrt::device device;
    xrt::uuid uuid;
    xrt::kernel kernels[NUM_KERNELS];
    xrt::run runs[NUM_KERNELS];
    std::array<xrt::bo, NUM_BUFFERS> bos;
public:
    XrtBackend(const std::string& xclbin, const Constants& constants)
        : device(std::getenv("XRT_DEVICE_BDF") ? xrt::device(std::string(std::getenv("XRT_DEVICE_BDF"))) : xrt::device(0)),
          uuid(device.load_xclbin(xclbin)) {
        const xrt::xclbin info(xclbin);
        for (int k = 0; k < NUM_KERNELS; k++) {
            if (k == K_HPWL_Y && HPWL_LAUNCHES == 1) continue;
            kernels[k] = xrt::kernel(device, uuid, KERNEL_NAMES[k]);
            runs[k] = xrt::run(kernels[k]);
        }
        // The all-m_axi kernels: the binding table must have every argument. Meow.
        for_each_kernel_arguments(Args{}, constants, [&](Kernel k, auto&& table) {
            if (k == K_FIELD || (HPWL_LAUNCHES == 2 && (k == K_HPWL || k == K_HPWL_Y))) return;   // the AIE movers have streams too
            const int table_size = (int)std::tuple_size_v<std::decay_t<decltype(table)>>;
            const int kernel_args = (int)info.get_kernel(KERNEL_NAMES[k]).get_num_args();
            if (kernel_args != table_size) {
                fprintf(stderr, "placer_pl_loop: %s's %s has %d arguments, the binding table %d\n", xclbin.c_str(), KERNEL_NAMES[k],
                        kernel_args, table_size);
                exit(2);
            }
        });
    }
    // XRT rejects a zero-size bo, so an empty array (no macro pins) gets a few bytes the kernel never reads. Meow.
    void allocate(Buffer buffer, size_t bytes, Kernel kernel, int arg) override {
        bos[buffer] = xrt::bo(device, std::max<size_t>(bytes, 64), kernels[kernel].group_id(arg));
    }
    void view(Buffer v, Buffer parent, size_t offset, size_t bytes) override { bos[v] = xrt::bo(bos[parent], bytes, offset); }
    void write(Buffer buffer, const void* src, size_t bytes) override {
        if (!bytes) return;
        bos[buffer].write(src, bytes, 0);
        bos[buffer].sync(XCL_BO_SYNC_BO_TO_DEVICE, bytes, 0);
    }
    void read(Buffer buffer, void* dst, size_t bytes) override {
        if (!bytes) return;
        bos[buffer].sync(XCL_BO_SYNC_BO_FROM_DEVICE, bytes, 0);
        bos[buffer].read(dst, bytes, 0);
    }
    void bind(Kernel kernel, const Args& a, const Constants& c) override {
        auto r = [&](Buffer b) { return bos[b]; };
        auto set = [&](auto&& table) { for_each_indexed(table, [&](int index, auto& value) { runs[kernel].set_arg(index, value); }); };
        if (kernel == K_PLACER) set(placer_arguments(a, c, r));
        else if (kernel == K_HPWL || kernel == K_HPWL_Y) set(hpwl_arguments(a, c, r));
        else if (kernel == K_DENSITY) set(density_arguments(a, c, r));
        else set(field_arguments(a, c, r));
    }
    void start(Kernel kernel) override { runs[kernel].start(); }
    void wait(Kernel kernel) override {
        if (runs[kernel].wait(std::chrono::milliseconds(20000)) != ERT_CMD_STATE_COMPLETED) {
            fprintf(stderr, "placer_pl_loop: %s did not finish in 20 s\n", KERNEL_NAMES[kernel]);
            exit(3);
        }
    }
};
#endif

// PlacerPlLoop::lockstep. The loop's memory is the model's; before a checked launch the device's copy of every buffer
// the kernel is given is overwritten with it, and after it every one of them is compared, so a stray write shows
// too. Not compared: the padding slots of the borrowed copies' rows, where STEP writes whatever its ring last held
// (no pin reads them). One launch in flight at a time (serial_gradient). Meow.
class LockstepBackend : public Backend {
    std::unique_ptr<Backend> device;
    ModelBackend model;
    std::string label;
    Mutant mutant;
    const std::vector<sw_flat::SlotRole>& role;
    size_t buffer_bytes[NUM_BUFFERS] = {};
    std::vector<Buffer> bound;
    bool on_device = false;

    std::vector<uint32_t> words(Backend& from, Buffer b) {
        std::vector<uint32_t> out((buffer_bytes[b] + 3) / 4);
        from.read(b, out.data(), buffer_bytes[b]);
        return out;
    }
    void compare_field() {
        for (Buffer view : {RHO_VIEW, EX_VIEW, EY_VIEW}) {   // SCRATCH is the solve's own
            const std::vector<uint32_t> got = words(*device, view), want = words(model, view);
            double err = 0, norm = 0;
            for (size_t i = 0; i < want.size(); i++) {
                float g, w;
                std::memcpy(&g, &got[i], 4); std::memcpy(&w, &want[i], 4);
                err += std::isfinite(g) ? ((double)g - w) * ((double)g - w) : INFINITY;
                norm += (double)w * w;
            }
            const double rel_rms = std::sqrt(err / norm);
            const bool ok = view == RHO_VIEW ? got == want : rel_rms < LOCKSTEP_FIELD_BOUND;
            printf("%s [K] %-24s %s: rel_rms %.3e (%s)\n", ok ? "ok  " : "FAIL", KERNEL_NAMES[K_FIELD],
                   view == RHO_VIEW ? "rho" : view == EX_VIEW ? "Ex" : "Ey", rel_rms, view == RHO_VIEW ? "untouched" : "bound 2e-05");
            lockstep_failures += !ok;
        }
    }
    void compare_bits(Kernel kernel) {
        long differ = 0, total = 0;
        for (Buffer b : bound) {
            const std::vector<uint32_t> got = words(*device, b), want = words(model, b);
            const bool probe = b >= STATE_BASE && ((b - STATE_BASE) % NUM_FIELDS == PROBE_X || (b - STATE_BASE) % NUM_FIELDS == PROBE_Y);
            long here = 0;
            double worst = 0;
            for (size_t i = 0; i < want.size(); i++) {
                if (got[i] == want[i] || (probe && role[i] == sw_flat::SlotRole::EMPTY)) continue;
                here++;
                float g, w;
                std::memcpy(&g, &got[i], 4); std::memcpy(&w, &want[i], 4);
                worst = std::max(worst, std::fabs((double)g - w) / std::fabs((double)w));
            }
            if (here) printf("     buffer %d: %ld of %zu words differ, worst relative (as float) %.3e\n", (int)b, here, want.size(), worst);
            differ += here;
            total += (long)want.size();
        }
        printf("%s [K] %-24s %ld of %ld words differ over %zu buffers\n", differ ? "FAIL" : "ok  ", KERNEL_NAMES[kernel], differ, total,
               bound.size());
        lockstep_failures += differ != 0;
    }
public:
    LockstepBackend(std::unique_ptr<Backend> device_backend, std::string kernel_label, Mutant mutant_kind, const std::vector<sw_flat::SlotRole>& slot_role)
        : device(std::move(device_backend)), label(std::move(kernel_label)), mutant(mutant_kind), role(slot_role) {}
    void allocate(Buffer b, size_t bytes, Kernel k, int arg) override { buffer_bytes[b] = bytes; device->allocate(b, bytes, k, arg); model.allocate(b, bytes, k, arg); }
    void view(Buffer v, Buffer parent, size_t offset, size_t bytes) override { buffer_bytes[v] = bytes; device->view(v, parent, offset, bytes); model.view(v, parent, offset, bytes); }
    void write(Buffer b, const void* src, size_t bytes) override { model.write(b, src, bytes); }
    void read(Buffer b, void* dst, size_t bytes) override { model.read(b, dst, bytes); }
    void bind(Kernel kernel, const Args& a, const Constants& c) override {
        model.bind(kernel, a, c);
        on_device = label == "all" || label == KERNEL_LABELS[kernel];
        if (!on_device) return;
        bound.clear();
        for_each_kernel_arguments(a, c, [&](Kernel k, auto&& table) {
            if (k != kernel) return;
            for_each_indexed(table, [&](int, const auto& value) {
                if constexpr (std::is_same_v<std::decay_t<decltype(value)>, Buffer>)
                    if (std::find(bound.begin(), bound.end(), value) == bound.end()) bound.push_back(value);
            });
        });
        for (Buffer b : bound) device->write(b, words(model, b).data(), buffer_bytes[b]);
        Args device_args = a;
        if (mutant == Mutant::LOCKSTEP_LAMBDA) device_args.force_lambda *= 2;
        device->bind(kernel, device_args, c);
    }
    void start(Kernel kernel) override { if (on_device) device->start(kernel); model.start(kernel); }
    void wait(Kernel kernel) override {
        if (!on_device) return;
        device->wait(kernel);
        lockstep_launches++;
        if (kernel == K_FIELD) compare_field();
        else compare_bits(kernel);
        stream_faults = model.stream_faults;
    }
};

std::unique_ptr<Backend> make_backend(const std::string& xclbin, const Constants& constants)
{
    if (xclbin.empty()) return std::make_unique<ModelBackend>();
#ifdef PLACER_PL_XRT
    return std::make_unique<XrtBackend>(xclbin, constants);
#else
    (void)constants;
    fprintf(stderr, "placer_pl_loop: built without XRT (-DPLACER_PL_XRT), cannot load %s\n", xclbin.c_str());
    exit(2);
#endif
}

template <class T>
size_t bytes_of(const std::vector<T>& v) { return v.size() * sizeof(T); }

} // namespace

PlacerPlLoop::PlacerPlLoop(Placer& host_placer, const std::string& xclbin, FieldSolve solve, Mutant mutant_kind)
    : host(host_placer), xclbin_path(xclbin), field_solve(solve), mutant(mutant_kind), norms(plalgo::NUM_NORMS, 0.0f)
{
    const PlacerConfig& cfg = host.cfg;
    if (!cfg.grad_merge_stream || !cfg.wa_sums_tree || !cfg.hpwl_fixed || !cfg.wa_exp_lut || !cfg.reductions_lanes || !cfg.combine_per_axis) {
        fprintf(stderr, "placer_pl_loop: placer_pl is sw_flat with wa_sums = \"tree\", grad_merge = \"stream\", hpwl = \"fixed\", "
                        "wa_exp = \"lut\", reductions = \"lanes\", combine = \"per_axis\"\n");
        exit(2);
    }
#ifdef PL_WA_FIXED
    if (!cfg.wa_fixed || cfg.wa_widths.find("name=R24n36,") != 0) {
        fprintf(stderr, "placer_pl_loop: the R24n36 build needs wa_arith = \"fixed\" and the R24n36 wa_widths\n");
        exit(2);
    }
#else
    if (cfg.wa_fixed) { fprintf(stderr, "placer_pl_loop: the float build (full_card too) needs float wa_arith (build the _fixed binaries)\n"); exit(2); }
#endif
    if (cfg.field_off || !cfg.deposit_fixed || !cfg.bin_index_multiply || !cfg.force_separable || !cfg.overflow_snapshot) {
        fprintf(stderr, "placer_pl_loop: needs the field on with deposit = \"fixed\", bin_index = \"multiply\", force_sum = "
                        "\"separable\", overflow_map = \"snapshot\" (the density CU's arithmetic)\n");
        exit(2);
    }
    const bool grid_ok = field_solve == FieldSolve::DEVICE ? host.bins == FIELD_GRID : host.bins <= FIELD_GRID && host.bins % 32 == 0;
    if (!grid_ok || host.layout.first_filler_slot % LANES || host.chunked.num_chunks > plalgo::GATHER_CHUNKS_MAX) {
        fprintf(stderr, "placer_pl_loop: grid %d (efield_CU: %d; a host field solve: a multiple of 32 up to it), filler tail or "
                        "%d chunks outside the density CU's range\n", host.bins, FIELD_GRID, host.chunked.num_chunks);
        exit(2);
    }
}

PlacerPlLoop::~PlacerPlLoop() = default;

// The design (records, tables, step constants, density inputs) and the initial state, once. Fixed pins sit in both
// probe sets: hpwl reads them from whichever is next and STEP never writes them. Set 0 starts as [next]. Meow.
void PlacerPlLoop::upload()
{
    const auto start = std::chrono::steady_clock::now();
    const SlotLayout& L = host.layout;
    num_slots = L.num_slots;
    state_bytes = (size_t)num_slots * sizeof(float);

    std::vector<float> node_pos(host.design.num_nodes());
    packer::ChunkedDevice dev[2];
#ifdef PL_WA_FIXED
    std::vector<int32_t> offset_q[2];   // and dev's macro offsets and fixed-pin slots, rewritten in Q.P. Meow.
#endif
    for (int a = 0; a < 2; a++) {
        for (int node = 0; node < host.design.num_nodes(); node++) node_pos[node] = a ? host.design.node_y[node] : host.design.node_x[node];
        dev[a] = packer::chunked_device_arrays(host.chunked, a, node_pos, true);
#ifdef PL_WA_FIXED
        offset_q[a] = wa_fixed_device_tables(host.chunked, a, node_pos, wa_fixed_pos_frac(host.die_w, host.die_h), dev[a]);
#endif
    }
    if (dev[0].group_ends != dev[1].group_ends) { fprintf(stderr, "placer_pl_loop: group_ends differ between the axes\n"); exit(1); }
    // Records, macro beats, macro offsets and the offset table hold both axes, x then y; chunks[num_chunks + k]
    // locates chunk k's y records and macro beats. Meow.
    std::vector<pinrec::ChunkDesc> chunks = dev[0].desc;
    for (pinrec::ChunkDesc d : dev[1].desc) {
        d.record_beat_offset += (int32_t)(dev[0].records.size() / LANES);
        d.macro_beat_offset += (int32_t)dev[0].macro_beats.size();
        chunks.push_back(d);
    }
    std::vector<uint32_t> records = dev[0].records;
    records.insert(records.end(), dev[1].records.begin(), dev[1].records.end());
    std::vector<pinrec::MacroBeat> macro_beats = dev[0].macro_beats;
    macro_beats.insert(macro_beats.end(), dev[1].macro_beats.begin(), dev[1].macro_beats.end());
    std::vector<SlotBeat> macro_offsets = dev[0].macro_offsets;
    macro_offsets.insert(macro_offsets.end(), dev[1].macro_offsets.begin(), dev[1].macro_offsets.end());
#ifdef PL_WA_FIXED
    std::vector<int32_t> offset_table = offset_q[0];
    offset_table.insert(offset_table.end(), offset_q[1].begin(), offset_q[1].end());
    const std::vector<int32_t> exp_lut = wa_fixed_exp_lut(host.exp_lut.size(), PL_LUT_STEP_NORM);
#else
    std::vector<float> offset_table = dev[0].offset_table;
    offset_table.insert(offset_table.end(), dev[1].offset_table.begin(), dev[1].offset_table.end());
    const std::vector<float>& exp_lut = host.exp_lut;
#endif

    const FusedDevice fused = fused_device_ops(host.chunked);
    std::vector<uint16_t> movable_mask(num_slots / LANES, 0);
    std::vector<long> movable, fixed_pins;
    for (long s = 0; s < num_slots; s++) {
        if (L.role[s] == SlotRole::OWNED || L.role[s] == SlotRole::FILLER) {
            movable_mask[s / LANES] |= (uint16_t)(1u << (s % LANES));
            movable.push_back(s);
        }
        if (L.role[s] == SlotRole::FIXED_PIN) fixed_pins.push_back(s);
    }
    std::vector<float> pins(num_slots, 0.0f);
    for (int i = 0; i < (int)host.reduce_slots.size(); i++) pins[host.reduce_slots[i]] = i < host.filler_start ? host.num_pins[host.reduce_slots[i]] : 0.0f;
    const float die_size[2] = {(float)host.die_w, (float)host.die_h};
    const bool clamp = host.cfg.enable_density_clamp;
    const float clamp_size[2] = {clamp ? host.bin_w * (float)M_SQRT2 : 0.0f, clamp ? host.bin_h * (float)M_SQRT2 : 0.0f};
    const StepConstants step_constants = build_step_constants(num_slots, movable, L.width, L.height, pins, clamp_size, die_size);
    const std::vector<SlotBeat> zero_force(num_slots / LANES, SlotBeat{});

    const DensityInputs density = make_density_inputs(host);
    std::vector<densrec::FootprintBeat> footprint_idx(num_slots / LANES);
    for (long s = 0; s < num_slots; s++) footprint_idx[s / LANES].idx[s % LANES] = density.index[s];

    constants.num_chunks = host.chunked.num_chunks;
    constants.offset_table_size_x = (int)dev[0].offset_table.size();
    constants.offset_table_size_y = (int)dev[1].offset_table.size();
    constants.lut_size = (int)exp_lut.size();
    constants.offset_bits = dev[0].offset_bits;
    constants.filler_beat_offset = (int)(L.first_filler_slot / LANES);
    constants.num_filler_beats = (int)((num_slots - L.first_filler_slot) / LANES);
    constants.num_table_rows = (int)step_constants.table.size();
    constants.num_slow_cells = density.num_slow_cells;
    constants.num_slow = (int)density.slow.size();
    constants.num_footprints = (int)density.footprints.size();
    constants.grid_bins = host.bins;
    constants.num_slot_beats = (int)(num_slots / LANES);
    constants.num_cell_beats = constants.filler_beat_offset;
    constants.bin_w = host.bin_w;
    constants.bin_h = host.bin_h;
    constants.inv_bin_w = density.inv_bin_w;
    constants.inv_bin_h = density.inv_bin_h;
    constants.fixed_scale = density.fixed_scale;
    constants.rho_unit = density.rho_unit;
    constants.overflow_cap = density.overflow_cap;
    constants.forward_scale = host.cfg.dct_normalize ? 1.0f / ((float)FIELD_GRID * FIELD_GRID) : 1.0f;   // density_chain's
    backend = make_backend(xclbin_path, constants);
    if (!lockstep.empty()) {
        if (std::none_of(KERNEL_LABELS, KERNEL_LABELS + NUM_KERNELS, [&](const char* l) { return lockstep == l; }) && lockstep != "all") {
            fprintf(stderr, "placer_pl_loop: lockstep is all, update, gradient, density or field, not %s\n", lockstep.c_str());
            exit(2);
        }
        backend = std::make_unique<LockstepBackend>(std::move(backend), lockstep, mutant, host.layout.role);
        serial_gradient = true;
    }

    // Each buffer in the memory group of the first (kernel, argument) it is bound to, over every binding the loop uses. Meow.
    std::array<std::pair<Kernel, int>, NUM_BUFFERS> first_arg;
    first_arg.fill({K_PLACER, -1});
    Args variants[2];
    variants[1].zero_force = variants[1].combined_scratch = true;
    variants[1].field_in = EY_VIEW;
    variants[1].force_out = FORCE_Y;
    for (const Args& v : variants)
        for_each_kernel_arguments(v, constants, [&](Kernel k, auto&& table) {
            for_each_indexed(table, [&](int index, const auto& value) {
                if constexpr (std::is_same_v<std::decay_t<decltype(value)>, Buffer>)
                    if (first_arg[value].second < 0) first_arg[value] = {k, index};
            });
        });

    auto put = [&](Buffer buffer, const void* data, size_t bytes) {
        if (first_arg[buffer].second < 0) { fprintf(stderr, "placer_pl_loop: buffer %d is bound to no argument\n", (int)buffer); exit(1); }
        backend->allocate(buffer, bytes, first_arg[buffer].first, first_arg[buffer].second);
        if (data) backend->write(buffer, data, bytes);
        upload_bytes += data ? (long)bytes : 0;
    };
    put(CHUNKS, chunks.data(), bytes_of(chunks));
#ifdef FULL_CARD
    for (int a = 0; a < 2; a++) {
        const pinrec::ChunkDesc* axis_chunks = chunks.data() + a * constants.num_chunks;
        std::vector<WaMoverChunkDesc> desc(constants.num_chunks, WaMoverChunkDesc{});
        if (mutant == Mutant::WA_CHUNK_STRIDE) std::memcpy(desc.data(), axis_chunks, constants.num_chunks * sizeof(pinrec::ChunkDesc));
        else
            for (int k = 0; k < constants.num_chunks; k++) {
                const pinrec::ChunkDesc& d = axis_chunks[k];
                desc[k] = {d.record_beat_offset, d.num_beats, d.slot_beat_offset, d.num_slot_beats, d.first_private_slot,
                           d.first_borrowed_slot, d.first_fixed_slot, d.macro_beat_offset, d.num_macro_beats, 0, 0};
            }
        put(a ? WA_CHUNKS_Y : WA_CHUNKS_X, desc.data(), bytes_of(desc));
    }
    put(OFFSET_TABLE_Y, dev[1].offset_table.data(), bytes_of(dev[1].offset_table));
    put(HPWL_TOTAL_Y, &hpwl_totals[1], sizeof hpwl_totals[1]);
#endif
    put(GROUP_ENDS, dev[0].group_ends.data(), bytes_of(dev[0].group_ends));
    put(RECORDS, records.data(), bytes_of(records));
    put(MACRO_BEATS, macro_beats.data(), bytes_of(macro_beats));
    put(MACRO_OFFSETS, macro_offsets.data(), bytes_of(macro_offsets));
    put(OFFSET_TABLE, offset_table.data(), bytes_of(offset_table));
    put(EXP_LUT, exp_lut.data(), bytes_of(exp_lut));
    put(HPWL_TOTALS, hpwl_totals, sizeof hpwl_totals);
    put(OWNERS, fused.owners.data(), bytes_of(fused.owners));
    put(FUSED_OPS, fused.ops.data(), bytes_of(fused.ops));
    put(MOVABLE, movable_mask.data(), bytes_of(movable_mask));
    put(FORCE_X, zero_force.data(), bytes_of(zero_force));
    put(FORCE_Y, zero_force.data(), bytes_of(zero_force));
    put(ZERO_FORCE, zero_force.data(), bytes_of(zero_force));
    put(SCRATCH_X, zero_force.data(), bytes_of(zero_force));
    put(SCRATCH_Y, zero_force.data(), bytes_of(zero_force));
    put(SLOT_WORDS, step_constants.words.data(), bytes_of(step_constants.words));
    put(SLOT_TABLE, step_constants.table.data(), bytes_of(step_constants.table));
    put(NORMS, norms.data(), bytes_of(norms));
    put(FOOTPRINT_IDX, footprint_idx.data(), bytes_of(footprint_idx));
    put(SLOW_SLOTS, density.slow.data(), bytes_of(density.slow));
    put(FOOTPRINTS, density.footprints.data(), bytes_of(density.footprints));
    put(FIXED_BASE, density.fixed_base.data(), bytes_of(density.fixed_base));
    put(OVERFLOW_EXCESS, &overflow_excess, sizeof overflow_excess);
    const size_t matrix_bytes = (size_t)FIELD_MATRIX_BEATS * sizeof(SlotBeat);
    {
        const std::vector<float> zeros(NUM_FIELD_REGIONS * matrix_bytes / sizeof(float), 0.0f);
        put(FIELD, zeros.data(), bytes_of(zeros));
    }
    const Buffer views[NUM_FIELD_REGIONS] = {RHO_VIEW, SCRATCH_VIEW, EX_VIEW, EY_VIEW};
    for (int r = 0; r < NUM_FIELD_REGIONS; r++) backend->view(views[r], FIELD, r * matrix_bytes, matrix_bytes);

    std::vector<float> inv_precond(num_slots, NAN);
    for (long s : movable) inv_precond[s] = 1.0f / host.precond_weight[s];
    put(INV_PRECOND, inv_precond.data(), state_bytes);

    const SlotState* sets[2] = {&host.next, &host.current};
    for (int set = 0; set < 2; set++)
        for (int a = 0; a < 2; a++) {
            auto image = [&](const auto& values, bool with_fixed) {
                std::vector<float> out(num_slots, NAN);
                for (long s = 0; s < (long)values.size() && s < num_slots; s++) out[s] = a ? values[s].y : values[s].x;
                if (with_fixed) for (long s : fixed_pins) out[s] = dev[a].slot_images[s];
                return out;
            };
            const std::vector<float> node = image(sets[set]->node_pos, false), probe = image(sets[set]->probe_pos, true),
                                     grad = image(sets[set]->probe_grad, false);
            put(state_buffer(set, NODE_X + a), node.data(), state_bytes);
            put(state_buffer(set, PROBE_X + a), probe.data(), state_bytes);
            put(state_buffer(set, GRAD_X + a), grad.data(), state_bytes);
        }
    current_set = 1;
    probe_image[0].resize(num_slots);
    probe_image[1].resize(num_slots);
    upload_seconds = micros_since(start) * 1e-6;
    printf("[info] %d chunks, %zu movable, %zu fixed-pin slots, %zu record beats per axis, %zu slow, field solve %s; upload %.1f MB in %.3f s\n",
           constants.num_chunks, movable.size(), fixed_pins.size(), dev[0].records.size() / LANES, density.slow.size(),
           field_solve == FieldSolve::DEVICE ? "device" : "host", upload_bytes / 1e6, upload_seconds);
}

HostTimes& PlacerPlLoop::host_time()
{
    if (iteration_times.empty() || iteration_times.back().iteration != host.iteration) {
        iteration_times.emplace_back();
        iteration_times.back().iteration = host.iteration;
    }
    return iteration_times.back();
}

// One launch: bind, start, wait, then the scalars the host reads after it. Meow.
void PlacerPlLoop::run_kernel(Stage stage, const Args& args)
{
    const Kernel kernel = kernel_of(stage);
    LaunchTimes t;
    t.iteration = host.iteration;
    t.stage = stage;
    auto start = std::chrono::steady_clock::now();
    backend->bind(kernel, args, constants);
    t.bind_us = micros_since(start);
    start = std::chrono::steady_clock::now();
    backend->start(kernel);
    backend->wait(kernel);
    t.run_us = t.wait_us = micros_since(start);
    start = std::chrono::steady_clock::now();
    if (stage == Stage::DEPOSIT) backend->read(OVERFLOW_EXCESS, &overflow_excess, sizeof overflow_excess);
    if (kernel == K_PLACER) backend->read(NORMS, norms.data(), bytes_of(norms));
    t.scalars_us = micros_since(start);
    launch_times.push_back(t);
}

// HPWL reads only the next probe positions, which nothing writes until the next STEP, and writes only the next
// gradient and its totals, which only COMBINE and the schedule read: so it runs beside the deposit, the field and the
// gathers, and wait_hpwl comes before either reader. Meow.
void PlacerPlLoop::start_hpwl()
{
    Args a;
    a.inv_gamma = host.inv_gamma;
    a.inv_lut_step = 1.0f / (PL_LUT_STEP_NORM * host.gamma);
#ifdef PL_WA_FIXED
    a.wa = wa_fixed_scalars(host.gamma, PL_LUT_STEP_NORM, host.die_w, host.die_h, host.exp_lut.size());
#endif
    a.current_set = current_set;
    hpwl_launch = LaunchTimes{};
    hpwl_launch.iteration = host.iteration;
    hpwl_launch.stage = Stage::HPWL;
    hpwl_start = std::chrono::steady_clock::now();
    for (int axis = 0; axis < HPWL_LAUNCHES; axis++) {
        const auto start = std::chrono::steady_clock::now();
        a.axis = axis;
        backend->bind(hpwl_kernel(axis), a, constants);
        hpwl_launch.bind_us += micros_since(start);
        backend->start(hpwl_kernel(axis));
        if (serial_gradient) backend->wait(hpwl_kernel(axis));
    }
    hpwl_running = true;
    if (serial_gradient) wait_hpwl();
}

void PlacerPlLoop::wait_hpwl()
{
    if (!hpwl_running) return;
    const auto blocked = std::chrono::steady_clock::now();
    if (!serial_gradient)
        for (int axis = 0; axis < HPWL_LAUNCHES; axis++) backend->wait(hpwl_kernel(axis));
    hpwl_launch.run_us = micros_since(hpwl_start) - hpwl_launch.bind_us;
    hpwl_launch.wait_us = serial_gradient ? hpwl_launch.run_us : micros_since(blocked);
    hpwl_running = false;
    const auto start = std::chrono::steady_clock::now();
    backend->read(HPWL_TOTALS, hpwl_totals, sizeof hpwl_totals);
    if (HPWL_LAUNCHES == 2) backend->read(HPWL_TOTAL_Y, &hpwl_totals[1], sizeof hpwl_totals[1]);
    hpwl_launch.scalars_us = micros_since(start);
    launch_times.push_back(hpwl_launch);
    if (record_gradients) {
        gradient_records.emplace_back();
        for (int a = 0; a < 2; a++) {
            gradient_records.back()[a].resize(num_slots);
            backend->read(state_buffer(1 - current_set, GRAD_X + a), gradient_records.back()[a].data(), state_bytes);
        }
    }
}

// The deposit into RHO and the field solve from it: efield_CU_top, or the host's Placer::field_solve on the device's
// rho (FieldSolve::HOST, the bit-exact gate). Meow.
void PlacerPlLoop::deposit_and_field()
{
    Args deposit;
    deposit.current_set = current_set;
    deposit.density_mode = MODE_DEPOSIT_ARG;
    deposit.rho_out = mutant == Mutant::RHO_REGION && field_solves == 2 ? SCRATCH_VIEW : RHO_VIEW;
    run_kernel(Stage::DEPOSIT, deposit);

    const int bins = host.bins;
    const long bins_sq = (long)bins * bins;
    if (field_solve == FieldSolve::DEVICE) {
        if (!(mutant == Mutant::STALE_FIELD && field_solves == 3)) run_kernel(Stage::FIELD, Args{});
    } else {
        const auto start = std::chrono::steady_clock::now();
        std::vector<float> rho(bins_sq), rho_tiled(bins_sq);
        backend->read(RHO_VIEW, rho_tiled.data(), bytes_of(rho_tiled));
        fieldtile::from_tiles(rho_tiled.data(), rho.data(), bins);
        std::vector<std::vector<float>> map(bins, std::vector<float>(bins));
        for (int col = 0; col < bins; col++)
            for (int row = 0; row < bins; row++) map[col][row] = rho[(long)col * bins + row];
        std::vector<Gradient> field(bins_sq);
        host.field_solve(map, field);
        std::vector<float> column[2] = {std::vector<float>(bins_sq), std::vector<float>(bins_sq)}, tiled(bins_sq);
        for (long bin = 0; bin < bins_sq; bin++) { column[0][bin] = field[bin].x; column[1][bin] = field[bin].y; }
        const Buffer views[2] = {EX_VIEW, EY_VIEW};
        for (int a = 0; a < 2; a++) {
            fieldtile::to_tiles(column[a].data(), tiled.data(), bins);
            if (!(mutant == Mutant::STALE_FIELD && field_solves == 3)) backend->write(views[a], tiled.data(), bytes_of(tiled));
        }
        host_time().field_us += micros_since(start);
    }
    if (record_fields) {
        FieldRecord r;
        r.rho.resize(bins_sq);
        std::vector<float> tiled(bins_sq);
        backend->read(RHO_VIEW, tiled.data(), bytes_of(tiled));
        fieldtile::from_tiles(tiled.data(), r.rho.data(), bins);
        std::vector<float> column[2] = {std::vector<float>(bins_sq), std::vector<float>(bins_sq)};
        const Buffer views[2] = {EX_VIEW, EY_VIEW};
        for (int a = 0; a < 2; a++) {
            backend->read(views[a], tiled.data(), bytes_of(tiled));
            fieldtile::from_tiles(tiled.data(), column[a].data(), bins);
        }
        r.field.resize(bins_sq);
        for (long bin = 0; bin < bins_sq; bin++) r.field[bin] = Gradient(column[0][bin], column[1][bin]);
        field_records.push_back(std::move(r));
    }
    field_solves++;
}

// STEP on update_CU (unless `with_step` is false: iteration zero), then HPWL started on hpwl_gradient_pl and left
// running while the deposit, the field and the gathers run. The gathers' lambda is the one from before the schedule
// moves it, which is why they need not wait for the schedule, nor for the HPWL it reads. Meow.
void PlacerPlLoop::step_launches(bool with_step, float step_length, int step_from_norms)
{
    const bool hpwl_first = mutant == Mutant::HPWL_BEFORE_STEP && host.iteration == 3;
    if (hpwl_first) { start_hpwl(); wait_hpwl(); }
    if (with_step) {
        Args a;
        a.phase_mask = phase_bit(PHASE_STEP);
        a.step.step_length = step_length;
        a.step.momentum_coeff = host.momentum_coeff;
        a.step.lambda_area_coef = host.precond_coef * host.density_weight;   // update_precond_weights' product
        a.step.precond_enabled = host.cfg.enable_preconditioning;
        a.step.step_from_norms = step_from_norms;
        a.current_set = current_set;
        run_kernel(Stage::STEP, a);
    }
    if (!hpwl_first) start_hpwl();
    deposit_and_field();
    gathers(host.density_weight);
}

// One axis of the force gather, at `force_lambda`, into force_x or force_y at their slots. Meow.
void PlacerPlLoop::gather(int axis, float force_lambda)
{
    const bool swap = mutant == Mutant::GATHER_AXES_SWAPPED && host.iteration == 2;
    Args a;
    a.current_set = current_set;
    a.density_mode = MODE_GATHER_ARG;
    a.force_lambda = force_lambda;
    a.field_in = axis ? EY_VIEW : EX_VIEW;
    a.force_out = (axis != swap) ? FORCE_Y : FORCE_X;
    run_kernel(axis ? Stage::GATHER_Y : Stage::GATHER_X, a);
}

void PlacerPlLoop::combine(bool zero_force, bool combined_scratch)
{
    wait_hpwl();   // COMBINE reads the gradient
    Args a;
    a.phase_mask = PHASES_COMBINE;
    a.current_set = current_set;
    a.zero_force = zero_force;
    a.combined_scratch = combined_scratch;
    run_kernel(Stage::COMBINE, a);
}

void PlacerPlLoop::gathers(float force_lambda)
{
    gather(0, force_lambda);
    gather(1, force_lambda);
}

// The cache_state / restore_state of Placer, as a kernel-argument swap: nothing moves. Meow.
void PlacerPlLoop::swap_state() { current_set ^= 1; }

// The next probe positions, both axes, for the best-solution snapshots. Meow.
void PlacerPlLoop::read_positions()
{
    for (int a = 0; a < 2; a++) backend->read(state_buffer(1 - current_set, PROBE_X + a), probe_image[a].data(), state_bytes);
    for (long s : host.movable_slots) host.next.probe_pos[s] = Position(probe_image[0][s], probe_image[1][s]);
}

// initialize_density_weight, once: the golden sums |gx| + |gy| per slot, COMBINE sums each axis, so its norms cannot
// give lambda_0's bits. The host reads back the lambda = density_weight forces (step_launches' gathers) and the merged WL
// gradient (a COMBINE with zero force into the scratch buffers, so next's gradient keeps its un-merged WL value for
// the real COMBINE) and runs the golden's own sum. HANDOFF_45_full_top_20261117.md 1.1. Meow.
void PlacerPlLoop::initial_density_weight()
{
    combine(true, true);

    std::vector<float> force[2], wl[2];
    const Buffer force_buffers[2] = {FORCE_X, FORCE_Y}, wl_buffers[2] = {SCRATCH_X, SCRATCH_Y};
    for (int a = 0; a < 2; a++) {
        force[a].resize(num_slots);
        wl[a].resize(num_slots);
        backend->read(force_buffers[a], force[a].data(), state_bytes);
        backend->read(wl_buffers[a], wl[a].data(), state_bytes);
    }
    for (long s : host.movable_slots) host.next.probe_grad[s] = Gradient(wl[0][s], wl[1][s]);
    std::vector<Gradient> forces(host.reduce_slots.size());
    for (size_t i = 0; i < forces.size(); i++) forces[i] = Gradient(force[0][host.reduce_slots[i]], force[1][host.reduce_slots[i]]);
    host.initialize_density_weight(forces);
}

// Placer::initialization, with the device doing every per-slot pass and the field. On the host: the initial placement
// (its random draws are the golden's), lambda_0's sums and every scalar of the schedule. Meow.
void PlacerPlLoop::initialization()
{
    host.initialize_placement();
    host.send_borrowed_positions();
    upload();

    // Iteration zero's gradient, deposit, field and gathers, lambda_0; then estimate_initial_step's combine_gradients
    // (the gathers again, and COMBINE, at lambda_0). Meow.
    step_launches(false, NAN, 0);
    initial_density_weight();
    ++host.iteration;
    gathers(host.density_weight);
    combine(false, false);

    // estimate_initial_step: cache, one trial step, its gradient, deposit, field, gathers and combine, the BB
    // estimate, restore. The trial STEP also does update_precond_weights. Meow.
    swap_state();
    host.momentum_coeff = 0.0f;
    step_launches(true, host.initial_trial_step(), 0);
    combine(false, false);
    host.set_precond_norms(norms[plalgo::STEP_NORMS + 0], norms[plalgo::STEP_NORMS + 1]);
    host.last_gwl_L1 = plalgo::combine_norm(norms.data(), plalgo::NORM_GWL);
    host.last_gden_L1 = plalgo::combine_norm(norms.data(), plalgo::NORM_GDEN);
    host.last_pos_norm_sq = norms[plalgo::NORM_POS];
    host.last_grad_norm_sq = plalgo::combine_norm(norms.data(), plalgo::NORM_GRAD);
    host.step_length = plalgo::bb_step_length(host.last_pos_norm_sq, host.last_grad_norm_sq);
    if (!(host.step_length > 0.0f)) {
        fprintf(stderr, "sw_flat: initial BB step estimate is %g: raise init_step_seed (TODO #23)\n", host.step_length);
        exit(1);
    }
    if (mutant != Mutant::NO_RESTORE) swap_state();

    // take_step: step 1 with the estimate, then iteration 1's gradient, deposit, field and gathers. Meow.
    host.advance_momentum();
    swap_state();
    step_launches(true, host.step_length, 0);
}

// Placer::iteration_update up to the step, for the iteration step_launches computed. The schedule reads HPWL and
// overflow, never COMBINE, so it runs before it; the norms only fill the trace and the next STEP's BB step (formed on
// the device). Meow.
bool PlacerPlLoop::close_iteration()
{
    wait_hpwl();   // the schedule reads the HPWL
    HostTimes& t = host_time();
    const StopReason row_stop_reason = host.stop_reason;

    const float overflow = host.overflow_from_excess(overflow_excess);
    // record_iteration_results snapshots the probe positions only below 5x the overflow threshold (the rollback
    // tracker's bound; the others need the threshold itself), so only then do they come back. Meow.
    if (overflow < 5.0f * host.cfg.overflow_threshold) {
        const auto start = std::chrono::steady_clock::now();
        read_positions();
        t.positions_us = micros_since(start);
    }

    auto start = std::chrono::steady_clock::now();
    host.record_iteration_results(hpwl_from_fixed(hpwl_totals), overflow);
    host.update_schedule();
    const bool stop = host.check_convergence();
    double schedule_us = micros_since(start);
    if (mutant == Mutant::LAMBDA_AFTER_SCHEDULE) gathers(host.density_weight);
    combine(false, false);

    start = std::chrono::steady_clock::now();
    host.last_gwl_L1 = plalgo::combine_norm(norms.data(), plalgo::NORM_GWL);
    host.last_gden_L1 = plalgo::combine_norm(norms.data(), plalgo::NORM_GDEN);
    host.last_grad_norm_sq = plalgo::combine_norm(norms.data(), plalgo::NORM_GRAD);
    host.last_pos_norm_sq = norms[plalgo::NORM_POS];
    host.step_length = plalgo::bb_step_length(host.last_pos_norm_sq, host.last_grad_norm_sq);
    host.dump_schedule_trace(row_stop_reason);
    t.schedule_us = schedule_us + micros_since(start);
    if (stop) return true;
    // Placer stops on a NaN partial; the device reports none, but a NaN gradient reaches COMBINE's sums. Meow.
    if (std::isnan(host.last_gwl_L1) || std::isnan(host.last_grad_norm_sq)) { host.stop_reason = StopReason::NAN_PARTIALS; return true; }
    return false;
}

// The rest of Placer::iteration_update and the next iteration's STEP .. gathers. STEP forms its BB step from the norms
// buffer and rewrites the preconditioner; its |a1|, |a2| come back for kappa. Meow.
void PlacerPlLoop::next_iteration()
{
    ++host.iteration;
    if (mutant != Mutant::STALE_MOMENTUM) host.advance_momentum();
    if (!(mutant == Mutant::SKIP_SWAP && host.iteration == 3)) swap_state();
    step_launches(true, NAN, 1);
    if (mutant == Mutant::STALE_MOMENTUM) host.advance_momentum();
    host.set_precond_norms(norms[plalgo::STEP_NORMS + 0], norms[plalgo::STEP_NORMS + 1]);
}

void PlacerPlLoop::run(int max_iterations)
{
    initialization();
    while (!close_iteration() && host.iteration < max_iterations) next_iteration();
}

void PlacerPlLoop::read_state(DeviceState& current, DeviceState& next, std::vector<float>& inv_precond) const
{
    DeviceState* sets[2] = {&current, &next};
    for (int which = 0; which < 2; which++) {
        const int set = which ? 1 - current_set : current_set;
        for (int a = 0; a < 2; a++) {
            std::vector<float>* fields[3] = {&sets[which]->node[a], &sets[which]->probe[a], &sets[which]->grad[a]};
            const int ids[3] = {NODE_X + a, PROBE_X + a, GRAD_X + a};
            for (int f = 0; f < 3; f++) {
                fields[f]->resize(num_slots);
                backend->read(state_buffer(set, ids[f]), fields[f]->data(), state_bytes);
            }
        }
    }
    inv_precond.resize(num_slots);
    backend->read(INV_PRECOND, inv_precond.data(), state_bytes);
}

long PlacerPlLoop::stream_faults() const { return backend ? backend->stream_faults : 0; }
long PlacerPlLoop::lockstep_launches() const { return backend ? backend->lockstep_launches : 0; }
long PlacerPlLoop::lockstep_failures() const { return backend ? backend->lockstep_failures : 0; }

} // namespace sw_flat::placer_pl
