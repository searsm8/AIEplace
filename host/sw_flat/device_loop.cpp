// device_loop.cpp -- the device-resident run of the partial top (device_loop.hpp). Built with -DDEVICE_LOOP_XRT
// it can also drive the `top` kernel through XRT; without it only the g++ model of top() is available. Meow.

#include "device_loop.hpp"

#include "../../pl/test/tier1_stub.hpp"   // PL_TIER1_STUB + hls::stream stand-in, BEFORE the modules
#include "top.cpp"
#include "borrowed_fusion.hpp"
#include "step_constants.hpp"
#include "modules/iteration_update/bb_step.hpp"

#ifdef DEVICE_LOOP_XRT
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

namespace sw_flat::device {

namespace {

using pinrec::LANES;
using pinrec::SlotBeat;

// The device buffers. Two state sets hold [current] and [next]; which is which is the host's swap. Meow.
enum Field { NODE_X, NODE_Y, PROBE_X, PROBE_Y, GRAD_X, GRAD_Y, NUM_FIELDS };
enum Buffer : int {
    CHUNKS, GROUP_ENDS, RECORDS, MACRO_BEATS, MACRO_OFFSETS, OFFSET_TABLE, EXP_LUT, HPWL_TOTALS, OWNERS, FUSED_OPS,
    MOVABLE, ZERO_FORCE, INV_PRECOND, SLOT_WORDS, SLOT_TABLE, NORMS, STATE_BASE,
    NUM_BUFFERS = STATE_BASE + 2 * NUM_FIELDS
};
Buffer state_buffer(int set, int field) { return Buffer(STATE_BASE + set * NUM_FIELDS + field); }

struct TopArgs {
    int first_phase = 0, end_phase = NUM_PHASES;
    float inv_gamma = 0, inv_lut_step = 0;
    plalgo::UpdateScalars step{};
    int current_set = 0;
};

// THE kernel interface: top()'s arguments in order (pl/src/top.cpp). Both backends bind from this one list,
// and buffer allocation reads its memory groups from it, so a port added to or dropped from top is an edit
// here only. `ref` maps a Buffer to what the backend passes: a pointer (model) or an xrt::bo. Meow.
template <class Ref>
auto top_arguments(const TopArgs& a, const TopConstants& c, Ref&& ref)
{
    auto cur  = [&](int field) { return ref(state_buffer(a.current_set, field)); };
    auto next = [&](int field) { return ref(state_buffer(1 - a.current_set, field)); };
    return std::make_tuple(
        a.first_phase, a.end_phase, c.num_chunks,
        ref(CHUNKS), ref(GROUP_ENDS),
        ref(RECORDS), ref(RECORDS),   // hpwl reads alternate 4 KB blocks of the records on two ports
        ref(MACRO_BEATS), ref(MACRO_OFFSETS), ref(OFFSET_TABLE), c.offset_table_size_x, c.offset_table_size_y,
        ref(EXP_LUT), c.lut_size, c.offset_bits, a.inv_gamma, a.inv_lut_step,
        ref(HPWL_TOTALS), ref(OWNERS), ref(FUSED_OPS),
        c.filler_beat_offset, c.num_filler_beats, ref(MOVABLE),
        ref(ZERO_FORCE), ref(ZERO_FORCE),   // force_x, force_y: field = "off"
        cur(NODE_X), cur(NODE_Y), cur(PROBE_X), cur(PROBE_Y), cur(GRAD_X), cur(GRAD_Y),
        next(NODE_X), next(NODE_Y), next(PROBE_X), next(PROBE_Y), next(GRAD_X), next(GRAD_Y),
        next(GRAD_X), next(GRAD_Y),         // combined_x, combined_y: COMBINE writes over next's gradient
        ref(INV_PRECOND), ref(SLOT_WORDS), ref(SLOT_TABLE), c.num_table_rows,
        a.step, plalgo::UpdateScalars{},    // combine_scalars: unread
        ref(NORMS));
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

class TopBackend {
public:
    virtual ~TopBackend() = default;
    virtual void allocate(Buffer buffer, size_t bytes, int first_arg) = 0;
    virtual void write(Buffer buffer, const void* src, size_t bytes) = 0;
    virtual void read(Buffer buffer, void* dst, size_t bytes) = 0;
    virtual void bind(const TopArgs& args, const TopConstants& constants) = 0;
    virtual void start() = 0;
    virtual void wait() = 0;
};

namespace {

// top() compiled into this process: the same C++ the v++ sw_emu kernel is built from. Meow.
class ModelBackend : public TopBackend {
    // A buffer as top()'s parameter type: any pointer, or the stub's burst_maxi. Meow.
    struct HostRef {
        void* data;
        template <class T> operator T*() const { return static_cast<T*>(data); }
        template <class T> operator hls::burst_maxi<T>() const { return hls::burst_maxi<T>(static_cast<const T*>(data)); }
    };
    std::vector<SlotBeat> memory[NUM_BUFFERS];   // SlotBeat: 64-byte units, aligned for every element type
    TopArgs args;
    TopConstants constants;
public:
    void allocate(Buffer buffer, size_t bytes, int) override { memory[buffer].assign((bytes + sizeof(SlotBeat) - 1) / sizeof(SlotBeat) + 1, SlotBeat{}); }
    void write(Buffer buffer, const void* src, size_t bytes) override { if (bytes) std::memcpy(memory[buffer].data(), src, bytes); }
    void read(Buffer buffer, void* dst, size_t bytes) override { if (bytes) std::memcpy(dst, memory[buffer].data(), bytes); }
    void bind(const TopArgs& a, const TopConstants& c) override { args = a; constants = c; }
    void start() override {
        std::apply(top, top_arguments(args, constants, [&](Buffer b) { return HostRef{memory[b].data()}; }));
    }
    void wait() override {}
};

#ifdef DEVICE_LOOP_XRT
// The `top` kernel of an xclbin. XRT_DEVICE_BDF picks the card (vck: device 0 is a U55C); under
// XCL_EMULATION_MODE it is the emulator.
//
// sw_emu (Vitis 2022.2) cannot pass a by-value struct argument: an 8-byte one crashes the emulated CU and top's
// 20-byte UpdateScalars arrives as zeros. pl/Makefile's sw_emu kernel therefore takes step_scalars as its five
// fields and drops the unread combine_scalars (FLAT_EXTRA_ARGS more ports); seeing that port count, the binder
// expands the struct. The card's kernel takes the struct as it is. Meow.
class XrtBackend : public TopBackend {
    static constexpr int FLAT_EXTRA_ARGS = 3;
    xrt::device device;
    xrt::uuid uuid;
    xrt::kernel kernel;
    xrt::run run;
    std::array<xrt::bo, NUM_BUFFERS> bos;
    bool flat_scalars = false;
    int scalars_arg = -1;   // the table's index of step_scalars

    // A table index as this kernel's port index. Meow.
    int port(int table_index) const { return flat_scalars && table_index > scalars_arg + 1 ? table_index + FLAT_EXTRA_ARGS : table_index; }

    template <class T>
    void bind_one(int table_index, T& value) {
        if constexpr (std::is_same_v<T, plalgo::UpdateScalars>) {
            if (flat_scalars) {
                if (table_index != scalars_arg) return;   // combine_scalars: no port
                run.set_arg(table_index + 0, value.step_length);
                run.set_arg(table_index + 1, value.momentum_coeff);
                run.set_arg(table_index + 2, value.lambda_area_coef);
                run.set_arg(table_index + 3, value.precond_enabled);
                run.set_arg(table_index + 4, value.step_from_norms);
                return;
            }
        }
        run.set_arg(port(table_index), value);
    }
public:
    XrtBackend(const std::string& xclbin, const TopConstants& constants)
        : device(std::getenv("XRT_DEVICE_BDF") ? xrt::device(std::string(std::getenv("XRT_DEVICE_BDF"))) : xrt::device(0)),
          uuid(device.load_xclbin(xclbin)), kernel(device, uuid, "top"), run(kernel) {
        int table_size = 0;
        for_each_indexed(top_arguments(TopArgs{}, constants, [](Buffer b) { return b; }), [&](int index, const auto& value) {
            table_size++;
            if constexpr (std::is_same_v<std::decay_t<decltype(value)>, plalgo::UpdateScalars>)
                if (scalars_arg < 0) scalars_arg = index;
        });
        const int kernel_args = (int)xrt::xclbin(xclbin).get_kernel("top").get_num_args();
        flat_scalars = kernel_args == table_size + FLAT_EXTRA_ARGS;
        if (!flat_scalars && kernel_args != table_size) {
            fprintf(stderr, "device_loop: %s's top has %d arguments, the binding table %d: update top_arguments\n",
                    xclbin.c_str(), kernel_args, table_size);
            exit(2);
        }
    }
    // XRT rejects a zero-size bo, so an empty array (no macro pins) gets a few bytes the kernel never reads. Meow.
    void allocate(Buffer buffer, size_t bytes, int first_arg) override {
        bos[buffer] = xrt::bo(device, std::max<size_t>(bytes, 64), kernel.group_id(port(first_arg)));
    }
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
    void bind(const TopArgs& a, const TopConstants& c) override {
        for_each_indexed(top_arguments(a, c, [&](Buffer b) { return bos[b]; }), [&](int index, auto& value) { bind_one(index, value); });
    }
    void start() override { run.start(); }
    void wait() override { run.wait(); }
};
#endif

std::unique_ptr<TopBackend> make_backend(const std::string& xclbin, const TopConstants& constants)
{
    if (xclbin.empty()) return std::make_unique<ModelBackend>();
#ifdef DEVICE_LOOP_XRT
    return std::make_unique<XrtBackend>(xclbin, constants);
#else
    fprintf(stderr, "device_loop: built without XRT (-DDEVICE_LOOP_XRT), cannot load %s\n", xclbin.c_str());
    exit(2);
#endif
}

template <class T>
size_t bytes_of(const std::vector<T>& v) { return v.size() * sizeof(T); }

} // namespace

DeviceLoop::DeviceLoop(Placer& host_placer, const std::string& xclbin, Mutant mutant_kind)
    : host(host_placer), xclbin_path(xclbin), mutant(mutant_kind), norms(plalgo::NUM_NORMS, 0.0f)
{
    const PlacerConfig& cfg = host.cfg;
    if (!cfg.grad_merge_stream || !cfg.wa_sums_tree || !cfg.hpwl_fixed || !cfg.wa_exp_lut || !cfg.reductions_lanes ||
        !cfg.combine_per_axis || !cfg.field_off || cfg.wa_fixed) {
        fprintf(stderr, "device_loop: the partial top is sw_flat with wa_sums = \"tree\", grad_merge = \"stream\", hpwl = \"fixed\", "
                        "wa_exp = \"lut\", reductions = \"lanes\", combine = \"per_axis\", field = \"off\", float wa_arith\n");
        exit(2);
    }
}

DeviceLoop::~DeviceLoop() = default;

// The design (records, tables, step constants) and the initial state, once. Fixed pins sit in both probe sets:
// hpwl reads them from whichever is next and STEP never writes them. Set 0 starts as [next]. Meow.
void DeviceLoop::upload()
{
    const auto start = std::chrono::steady_clock::now();
    const SlotLayout& L = host.layout;
    num_slots = L.num_slots;
    state_bytes = (size_t)num_slots * sizeof(float);

    std::vector<float> node_pos(host.design.num_nodes());
    packer::ChunkedDevice dev[2];
    for (int a = 0; a < 2; a++) {
        for (int node = 0; node < host.design.num_nodes(); node++) node_pos[node] = a ? host.design.node_y[node] : host.design.node_x[node];
        dev[a] = packer::chunked_device_arrays(host.chunked, a, node_pos, true);
    }
    if (dev[0].group_ends != dev[1].group_ends) { fprintf(stderr, "device_loop: group_ends differ between the axes\n"); exit(1); }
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
    std::vector<float> offset_table = dev[0].offset_table;
    offset_table.insert(offset_table.end(), dev[1].offset_table.begin(), dev[1].offset_table.end());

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

    constants.num_chunks = host.chunked.num_chunks;
    constants.offset_table_size_x = (int)dev[0].offset_table.size();
    constants.offset_table_size_y = (int)dev[1].offset_table.size();
    constants.lut_size = (int)host.exp_lut.size();
    constants.offset_bits = dev[0].offset_bits;
    constants.filler_beat_offset = (int)(L.first_filler_slot / LANES);
    constants.num_filler_beats = (int)((num_slots - L.first_filler_slot) / LANES);
    constants.num_table_rows = (int)step_constants.table.size();
    backend = make_backend(xclbin_path, constants);

    // Each buffer in the memory group of the first argument it is bound to. Meow.
    std::array<int, NUM_BUFFERS> first_arg;
    first_arg.fill(-1);
    for_each_indexed(top_arguments(TopArgs{}, constants, [](Buffer b) { return b; }), [&](int index, const auto& value) {
        if constexpr (std::is_same_v<std::decay_t<decltype(value)>, Buffer>)
            if (first_arg[value] < 0) first_arg[value] = index;
    });

    auto put = [&](Buffer buffer, const void* data, size_t bytes) {
        if (first_arg[buffer] < 0) { fprintf(stderr, "device_loop: buffer %d is bound to no argument\n", (int)buffer); exit(1); }
        backend->allocate(buffer, bytes, first_arg[buffer]);
        backend->write(buffer, data, bytes);
        upload_bytes += (long)bytes;
    };
    put(CHUNKS, chunks.data(), bytes_of(chunks));
    put(GROUP_ENDS, dev[0].group_ends.data(), bytes_of(dev[0].group_ends));
    put(RECORDS, records.data(), bytes_of(records));
    put(MACRO_BEATS, macro_beats.data(), bytes_of(macro_beats));
    put(MACRO_OFFSETS, macro_offsets.data(), bytes_of(macro_offsets));
    put(OFFSET_TABLE, offset_table.data(), bytes_of(offset_table));
    put(EXP_LUT, host.exp_lut.data(), bytes_of(host.exp_lut));
    put(HPWL_TOTALS, hpwl_totals, sizeof hpwl_totals);
    put(OWNERS, fused.owners.data(), bytes_of(fused.owners));
    put(FUSED_OPS, fused.ops.data(), bytes_of(fused.ops));
    put(MOVABLE, movable_mask.data(), bytes_of(movable_mask));
    put(ZERO_FORCE, zero_force.data(), bytes_of(zero_force));
    put(SLOT_WORDS, step_constants.words.data(), bytes_of(step_constants.words));
    put(SLOT_TABLE, step_constants.table.data(), bytes_of(step_constants.table));
    put(NORMS, norms.data(), bytes_of(norms));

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
    printf("[info] %d chunks, %zu movable, %zu fixed-pin slots, %zu record beats per axis; upload %.1f MB in %.3f s\n",
           constants.num_chunks, movable.size(), fixed_pins.size(), dev[0].records.size() / LANES, upload_bytes / 1e6, upload_seconds);
}

// One launch of top over [first_phase, NUM_PHASES), with the host's schedule scalars, then the 56 bytes the
// host's schedule reads back. Meow.
void DeviceLoop::launch(int first_phase, float step_length, int step_from_norms)
{
    TopArgs args;
    args.first_phase = first_phase;
    args.inv_gamma = host.inv_gamma;
    args.inv_lut_step = 1.0f / (PL_LUT_STEP_NORM * host.gamma);
    args.step.step_length = step_length;
    args.step.momentum_coeff = host.momentum_coeff;
    args.step.lambda_area_coef = host.precond_coef * host.density_weight;   // update_precond_weights' product
    args.step.precond_enabled = host.cfg.enable_preconditioning;
    args.step.step_from_norms = step_from_norms;
    args.current_set = current_set;

    LaunchTimes t;
    t.iteration = host.iteration;
    t.first_phase = first_phase;
    auto start = std::chrono::steady_clock::now();
    backend->bind(args, constants);
    t.bind_us = micros_since(start);
    start = std::chrono::steady_clock::now();
    backend->start();
    backend->wait();
    t.run_us = micros_since(start);
    start = std::chrono::steady_clock::now();
    backend->read(HPWL_TOTALS, hpwl_totals, sizeof hpwl_totals);
    backend->read(NORMS, norms.data(), bytes_of(norms));
    t.scalars_us = micros_since(start);
    launch_times.push_back(t);
}

// The cache_state / restore_state of Placer, as a kernel-argument swap: nothing moves. Meow.
void DeviceLoop::swap_state() { current_set ^= 1; }

// TEMPORARY until bin_density_CU is in the kernel: the next probe positions, both axes, for the host's
// deposit and the best-solution snapshots. Meow.
void DeviceLoop::read_positions()
{
    for (int a = 0; a < 2; a++) backend->read(state_buffer(1 - current_set, PROBE_X + a), probe_image[a].data(), state_bytes);
    for (long s : host.movable_slots) host.next.probe_pos[s] = Position(probe_image[0][s], probe_image[1][s]);
}

// Placer::initialization, with the device doing every per-slot pass. On the host: the initial placement
// (its random draws are the golden's), lambda_0 (field = "off": 0) and every scalar of the schedule. Meow.
void DeviceLoop::initialization()
{
    host.initialize_placement();
    host.send_borrowed_positions();
    upload();

    // Iteration zero's gradient (compute_hpwl_partials), its borrowed merge, and estimate_initial_step's
    // combine_gradients (with a zero force, the gradient as it is): HPWL x, y, COMBINE x, y. Meow.
    launch(PHASE_HPWL_X, NAN, 0);
    // initialize_density_weight: no force, so no weight. Its two L1 norms only reach density_force_fraction,
    // which is 0 / (gwl + 1e-8) whatever gwl is while the force is 0; COMBINE's per-axis gwl stands in. Meow.
    host.density_weight = 0.0f;
    host.last_gwl_L1 = plalgo::combine_norm(norms.data(), plalgo::NORM_GWL);
    host.last_gden_L1 = plalgo::combine_norm(norms.data(), plalgo::NORM_GDEN);
    ++host.iteration;

    // estimate_initial_step: cache, one trial step, its gradient and combine, the BB estimate, restore. The
    // trial STEP also does update_precond_weights. Meow.
    swap_state();
    host.momentum_coeff = 0.0f;
    launch(PHASE_STEP, host.initial_trial_step(), 0);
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

    // take_step: step 1 with the estimate, then iteration 1's gradient and COMBINE. Meow.
    host.advance_momentum();
    swap_state();
    launch(PHASE_STEP, host.step_length, 0);
}

// Placer::iteration_update up to the step, for the iteration the last launch computed. The schedule reads HPWL
// and overflow, never COMBINE; the norms only fill the trace and the next STEP's BB step (formed on the
// device). Meow.
bool DeviceLoop::close_iteration()
{
    LaunchTimes& t = launch_times.back();
    const StopReason row_stop_reason = host.stop_reason;

    auto start = std::chrono::steady_clock::now();
    read_positions();
    t.positions_us = micros_since(start);

    start = std::chrono::steady_clock::now();
    float overflow;
    if (host.cfg.overflow_snapshot) { host.compute_electric_fields(); overflow = host.snapshot_overflow; }
    else overflow = host.compute_overflow(true);
    t.overflow_us = micros_since(start);

    start = std::chrono::steady_clock::now();
    host.record_iteration_results(hpwl_from_fixed(hpwl_totals), overflow);
    host.update_schedule();
    const bool stop = host.check_convergence();
    host.last_gwl_L1 = plalgo::combine_norm(norms.data(), plalgo::NORM_GWL);
    host.last_gden_L1 = plalgo::combine_norm(norms.data(), plalgo::NORM_GDEN);
    host.last_grad_norm_sq = plalgo::combine_norm(norms.data(), plalgo::NORM_GRAD);
    host.last_pos_norm_sq = norms[plalgo::NORM_POS];
    host.step_length = plalgo::bb_step_length(host.last_pos_norm_sq, host.last_grad_norm_sq);
    host.dump_schedule_trace(row_stop_reason);
    t.schedule_us = micros_since(start);
    if (stop) return true;
    // Placer stops on a NaN partial; the device reports none, but a NaN gradient reaches COMBINE's sums. Meow.
    if (std::isnan(host.last_gwl_L1) || std::isnan(host.last_grad_norm_sq)) { host.stop_reason = StopReason::NAN_PARTIALS; return true; }
    return false;
}

// The rest of Placer::iteration_update and the next iteration's device work, in one launch. STEP forms its BB
// step from the norms buffer and rewrites the preconditioner; its |a1|, |a2| come back for kappa. Meow.
void DeviceLoop::next_iteration()
{
    ++host.iteration;
    if (mutant != Mutant::STALE_MOMENTUM) host.advance_momentum();
    if (!(mutant == Mutant::SKIP_SWAP && host.iteration == 3)) swap_state();
    launch(PHASE_STEP, NAN, 1);
    if (mutant == Mutant::STALE_MOMENTUM) host.advance_momentum();
    host.set_precond_norms(norms[plalgo::STEP_NORMS + 0], norms[plalgo::STEP_NORMS + 1]);
}

void DeviceLoop::run(int max_iterations)
{
    initialization();
    while (!close_iteration() && host.iteration < max_iterations) next_iteration();
}

void DeviceLoop::read_state(DeviceState& current, DeviceState& next, std::vector<float>& inv_precond) const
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

} // namespace sw_flat::device
