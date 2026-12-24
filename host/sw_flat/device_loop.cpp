// device_loop.cpp -- the device-resident run of the top (device_loop.hpp). Built with -DDEVICE_LOOP_XRT it can also
// drive the `top` kernel through XRT; without it only the g++ model of top() is available. Meow.

#include "device_loop.hpp"

#include "../../pl/test/tier1_stub.hpp"   // PL_TIER1_STUB + hls::stream stand-in, BEFORE the modules
#include "top.cpp"
#include "borrowed_fusion.hpp"
#include "density_inputs.hpp"
#include "step_constants.hpp"
#include "modules/iteration_update/bb_step.hpp"
#include "format/wa_fixed_scalars.hpp"   // TopArgs holds the fixed CU's scalars in both builds
#ifdef PL_WA_FIXED
#include "wa_fixed_device.hpp"
#endif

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
    MOVABLE, FORCE_X, FORCE_Y, ZERO_FORCE, INV_PRECOND, SLOT_WORDS, SLOT_TABLE, NORMS,
    FOOTPRINT_IDX, SLOW_SLOTS, FOOTPRINTS, FIXED_BASE, RHO, OVERFLOW_EXCESS, FIELD, SCRATCH_X, SCRATCH_Y, STATE_BASE,
    NUM_BUFFERS = STATE_BASE + 2 * NUM_FIELDS
};
Buffer state_buffer(int set, int field) { return Buffer(STATE_BASE + set * NUM_FIELDS + field); }

struct TopArgs {
    int phase_mask = 0;
    float inv_gamma = 0, inv_lut_step = 0;   // the float gradient CU
    pinrec::WaFixedScalars wa{};             // the R24n36 one
    plalgo::UpdateScalars step{};
    float force_lambda = 0;
    int current_set = 0;
    bool zero_force = false;                 // force_x / force_y = the zeros: field off, or lambda_0's WL-only COMBINE
    bool combined_scratch = false;           // COMBINE writes the scratch buffers, not next's gradient (lambda_0)
};

// THE kernel interface: top()'s arguments in order (pl/src/top.cpp). Both backends bind from this one list,
// and buffer allocation reads its memory groups from it, so a port added to or dropped from top is an edit
// here only. `ref` maps a Buffer to what the backend passes: a pointer (model) or an xrt::bo. Meow.
template <class Ref>
auto top_arguments(const TopArgs& a, const TopConstants& c, Ref&& ref)
{
    auto cur  = [&](int field) { return ref(state_buffer(a.current_set, field)); };
    auto next = [&](int field) { return ref(state_buffer(1 - a.current_set, field)); };
    return std::tuple_cat(
        std::make_tuple(
            a.phase_mask, c.num_chunks,
            ref(CHUNKS), ref(GROUP_ENDS),
            ref(RECORDS), ref(RECORDS),   // hpwl reads alternate 4 KB blocks of the records on two ports
            ref(MACRO_BEATS), ref(MACRO_OFFSETS), ref(OFFSET_TABLE), c.offset_table_size_x, c.offset_table_size_y,
            ref(EXP_LUT), c.lut_size, c.offset_bits),
#ifdef PL_WA_FIXED
        std::make_tuple((unsigned int)a.wa.lut_mult_lo, (int)a.wa.lut_shift, (unsigned long long)a.wa.d_sat,
                        (int)a.wa.d_shift, (int)a.wa.pos_frac),
#else
        std::make_tuple(a.inv_gamma, a.inv_lut_step),
#endif
        std::make_tuple(
            ref(HPWL_TOTALS), ref(OWNERS), ref(FUSED_OPS),
            c.filler_beat_offset, c.num_filler_beats, ref(MOVABLE),
            ref(a.zero_force ? ZERO_FORCE : FORCE_X), ref(a.zero_force ? ZERO_FORCE : FORCE_Y),
            cur(NODE_X), cur(NODE_Y), cur(PROBE_X), cur(PROBE_Y), cur(GRAD_X), cur(GRAD_Y),
            next(NODE_X), next(NODE_Y), next(PROBE_X), next(PROBE_Y), next(GRAD_X), next(GRAD_Y),
            a.combined_scratch ? ref(SCRATCH_X) : next(GRAD_X),   // combined_x, combined_y: COMBINE writes over next's gradient
            a.combined_scratch ? ref(SCRATCH_Y) : next(GRAD_Y),
            ref(INV_PRECOND), ref(SLOT_WORDS), ref(SLOT_TABLE), c.num_table_rows,
            a.step.step_length, a.step.momentum_coeff, a.step.lambda_area_coef, a.step.precond_enabled, a.step.step_from_norms,
            ref(NORMS),
            ref(FOOTPRINT_IDX), ref(SLOW_SLOTS), c.num_slow_cells, c.num_slow, ref(FOOTPRINTS), c.num_footprints, ref(FIXED_BASE),
            c.grid_bins, c.bin_w, c.bin_h, c.inv_bin_w, c.inv_bin_h, c.fixed_scale, c.rho_unit, c.overflow_cap,
            c.num_slot_beats, c.num_cell_beats, ref(RHO), ref(OVERFLOW_EXCESS), ref(FIELD), a.force_lambda));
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
// XCL_EMULATION_MODE it is the emulator. Every scalar is its own port (top.cpp: sw_emu cannot pass a struct). Meow.
class XrtBackend : public TopBackend {
    xrt::device device;
    xrt::uuid uuid;
    xrt::kernel kernel;
    xrt::run run;
    std::array<xrt::bo, NUM_BUFFERS> bos;
public:
    XrtBackend(const std::string& xclbin, const TopConstants& constants)
        : device(std::getenv("XRT_DEVICE_BDF") ? xrt::device(std::string(std::getenv("XRT_DEVICE_BDF"))) : xrt::device(0)),
          uuid(device.load_xclbin(xclbin)), kernel(device, uuid, "top"), run(kernel) {
        int table_size = 0;
        for_each_indexed(top_arguments(TopArgs{}, constants, [](Buffer b) { return b; }), [&](int, const auto&) { table_size++; });
        const int kernel_args = (int)xrt::xclbin(xclbin).get_kernel("top").get_num_args();
        if (kernel_args != table_size) {
            fprintf(stderr, "device_loop: %s's top has %d arguments, the binding table %d: update top_arguments\n",
                    xclbin.c_str(), kernel_args, table_size);
            exit(2);
        }
    }
    // XRT rejects a zero-size bo, so an empty array (no macro pins) gets a few bytes the kernel never reads. Meow.
    void allocate(Buffer buffer, size_t bytes, int first_arg) override {
        bos[buffer] = xrt::bo(device, std::max<size_t>(bytes, 64), kernel.group_id(first_arg));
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
        for_each_indexed(top_arguments(a, c, [&](Buffer b) { return bos[b]; }), [&](int index, auto& value) { run.set_arg(index, value); });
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

// One launch's own arguments; everything else is the design's (TopConstants) or the schedule's (read from the host). Meow.
struct DeviceLoop::Launch {
    int phase_mask = 0;
    float step_length = NAN;
    int step_from_norms = 0;
    float force_lambda = 0;
    bool zero_force = false, combined_scratch = false;
};

DeviceLoop::DeviceLoop(Placer& host_placer, const std::string& xclbin, Mutant mutant_kind)
    : host(host_placer), xclbin_path(xclbin), mutant(mutant_kind), norms(plalgo::NUM_NORMS, 0.0f)
{
    const PlacerConfig& cfg = host.cfg;
    if (!cfg.grad_merge_stream || !cfg.wa_sums_tree || !cfg.hpwl_fixed || !cfg.wa_exp_lut || !cfg.reductions_lanes || !cfg.combine_per_axis) {
        fprintf(stderr, "device_loop: the top is sw_flat with wa_sums = \"tree\", grad_merge = \"stream\", hpwl = \"fixed\", "
                        "wa_exp = \"lut\", reductions = \"lanes\", combine = \"per_axis\"\n");
        exit(2);
    }
#ifdef PL_WA_FIXED
    if (!cfg.wa_fixed || cfg.wa_widths.find("name=" WA_FIXED_WIDTHS_NAME ",") != 0) {
        fprintf(stderr, "device_loop: this build needs wa_arith = \"fixed\" and the " WA_FIXED_WIDTHS_NAME " wa_widths\n");
        exit(2);
    }
#else
    if (cfg.wa_fixed) { fprintf(stderr, "device_loop: the float build needs float wa_arith (build the _fixed binaries)\n"); exit(2); }
#endif
    field_on = !cfg.field_off;
    if (field_on && (!cfg.deposit_fixed || !cfg.bin_index_multiply || !cfg.force_separable || !cfg.overflow_snapshot)) {
        fprintf(stderr, "device_loop: with the field on, needs deposit = \"fixed\", bin_index = \"multiply\", force_sum = \"separable\", "
                        "overflow_map = \"snapshot\" (the density CU's arithmetic)\n");
        exit(2);
    }
    if (field_on && (host.bins > densrec::GRID_MAX || host.bins % LANES || host.layout.first_filler_slot % LANES ||
                     host.chunked.num_chunks > plalgo::GATHER_CHUNKS_MAX)) {
        fprintf(stderr, "device_loop: grid %d, filler tail or %d chunks outside the density CU's range\n", host.bins, host.chunked.num_chunks);
        exit(2);
    }
}

DeviceLoop::~DeviceLoop() = default;

// The design (records, tables, step constants, density inputs) and the initial state, once. Fixed pins sit in both
// probe sets: hpwl reads them from whichever is next and STEP never writes them. Set 0 starts as [next]. Meow.
void DeviceLoop::upload()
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

    // The density CU's inputs. With the field off DEPOSIT and GATHER never run, so the grid buffers stay tiny. Meow.
    const DensityInputs density = make_density_inputs(host);
    std::vector<densrec::FootprintBeat> footprint_idx(num_slots / LANES);
    for (long s = 0; s < num_slots; s++) footprint_idx[s / LANES].idx[s % LANES] = density.index[s];
    const long grid_bins_sq = field_on ? (long)host.bins * host.bins : LANES;
    rho_image.assign(grid_bins_sq, 0.0f);
    field_image.assign(2 * grid_bins_sq, 0.0f);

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
    backend = make_backend(xclbin_path, constants);

    // Each buffer in the memory group of the first argument it is bound to, over every binding the loop uses. Meow.
    std::array<int, NUM_BUFFERS> first_arg;
    first_arg.fill(-1);
    TopArgs variants[2];
    variants[1].zero_force = variants[1].combined_scratch = true;
    for (const TopArgs& v : variants)
        for_each_indexed(top_arguments(v, constants, [](Buffer b) { return b; }), [&](int index, const auto& value) {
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
    put(RHO, rho_image.data(), bytes_of(rho_image));
    put(OVERFLOW_EXCESS, &overflow_excess, sizeof overflow_excess);
    put(FIELD, field_image.data(), bytes_of(field_image));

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
    printf("[info] %d chunks, %zu movable, %zu fixed-pin slots, %zu record beats per axis, field %s; upload %.1f MB in %.3f s\n",
           constants.num_chunks, movable.size(), fixed_pins.size(), dev[0].records.size() / LANES, field_on ? "on" : "off",
           upload_bytes / 1e6, upload_seconds);
}

// One launch of top with the host's schedule scalars, then the scalars the host's schedule reads back. Meow.
void DeviceLoop::launch(const Launch& l)
{
    TopArgs args;
    args.phase_mask = l.phase_mask;
    args.inv_gamma = host.inv_gamma;
    args.inv_lut_step = 1.0f / (PL_LUT_STEP_NORM * host.gamma);
#ifdef PL_WA_FIXED
    if (l.phase_mask & PHASES_HPWL) args.wa = wa_fixed_scalars(host.gamma, PL_LUT_STEP_NORM, host.die_w, host.die_h, host.exp_lut.size());
#endif
    args.step.step_length = l.step_length;
    args.step.momentum_coeff = host.momentum_coeff;
    args.step.lambda_area_coef = host.precond_coef * host.density_weight;   // update_precond_weights' product
    args.step.precond_enabled = host.cfg.enable_preconditioning;
    args.step.step_from_norms = l.step_from_norms;
    args.force_lambda = l.force_lambda;
    args.current_set = current_set;
    args.zero_force = !field_on || l.zero_force;
    args.combined_scratch = l.combined_scratch;

    LaunchTimes t;
    t.iteration = host.iteration;
    t.phase_mask = l.phase_mask;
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
    if (l.phase_mask & phase_bit(PHASE_DEPOSIT)) backend->read(OVERFLOW_EXCESS, &overflow_excess, sizeof overflow_excess);
    t.scalars_us = micros_since(start);
    launch_times.push_back(t);
}

void DeviceLoop::launch_a(float step_length, int step_from_norms)
{
    Launch l;
    l.phase_mask = field_on ? PHASES_A : PHASES_FIELD_OFF;
    l.step_length = step_length;
    l.step_from_norms = step_from_norms;
    launch(l);
}

void DeviceLoop::launch_b(float force_lambda)
{
    Launch l;
    l.phase_mask = PHASES_B;
    l.force_lambda = force_lambda;
    launch(l);
}

// The host's half of the field solve, until the AI Engine FFT: rho back, Placer::field_solve, E_x then E_y down. Meow.
void DeviceLoop::solve_field()
{
    const auto start = std::chrono::steady_clock::now();
    const int bins = host.bins;
    const long bins_sq = (long)bins * bins;
    backend->read(RHO, rho_image.data(), bytes_of(rho_image));
    std::vector<std::vector<float>> map(bins, std::vector<float>(bins));
    for (int col = 0; col < bins; col++)
        for (int row = 0; row < bins; row++) map[col][row] = rho_image[(long)col * bins + row];
    std::vector<Gradient> field(bins_sq);
    host.field_solve(map, field);
    // The gather reads efield_CU's 32 x 32 tile layout (format/field_tiles.hpp), not column order. Meow.
    std::vector<float> column_x(bins_sq), column_y(bins_sq);
    for (long bin = 0; bin < bins_sq; bin++) { column_x[bin] = field[bin].x; column_y[bin] = field[bin].y; }
    fieldtile::to_tiles(column_x.data(), field_image.data(), bins);
    fieldtile::to_tiles(column_y.data(), field_image.data() + bins_sq, bins);
    backend->write(FIELD, field_image.data(), bytes_of(field_image));
    launch_times.back().field_us += micros_since(start);
}

// The cache_state / restore_state of Placer, as a kernel-argument swap: nothing moves. Meow.
void DeviceLoop::swap_state() { current_set ^= 1; }

// The next probe positions, both axes: the host's deposit (field off) and the best-solution snapshots. Meow.
void DeviceLoop::read_positions()
{
    for (int a = 0; a < 2; a++) backend->read(state_buffer(1 - current_set, PROBE_X + a), probe_image[a].data(), state_bytes);
    for (long s : host.movable_slots) host.next.probe_pos[s] = Position(probe_image[0][s], probe_image[1][s]);
}

// initialize_density_weight, once: the golden sums |gx| + |gy| per slot, COMBINE sums each axis, so its norms cannot
// give lambda_0's bits. The host reads back the lambda = density_weight forces (GATHER x, y alone) and the merged WL
// gradient (a COMBINE with zero force into the scratch buffers, so next's gradient keeps its un-merged WL value for
// the real COMBINE) and runs the golden's own sum. HANDOFF_45_full_top_20261117.md 1.1. Meow.
void DeviceLoop::initial_density_weight()
{
    Launch gather;
    gather.phase_mask = PHASES_GATHER;
    gather.force_lambda = host.density_weight;
    launch(gather);
    Launch wl_only;
    wl_only.phase_mask = PHASES_COMBINE;
    wl_only.zero_force = wl_only.combined_scratch = true;
    launch(wl_only);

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

// Placer::initialization, with the device doing every per-slot pass. On the host: the initial placement (its random
// draws are the golden's), the field solve, lambda_0's sums and every scalar of the schedule. Meow.
void DeviceLoop::initialization()
{
    host.initialize_placement();
    host.send_borrowed_positions();
    upload();

    if (field_on) {
        // Iteration zero's gradient and deposit, the field, lambda_0; then estimate_initial_step's combine_gradients
        // (GATHER + COMBINE at lambda_0). Meow.
        Launch zero;
        zero.phase_mask = PHASES_HPWL | phase_bit(PHASE_DEPOSIT);
        launch(zero);
        solve_field();
        initial_density_weight();
        ++host.iteration;
        launch_b(host.density_weight);
    } else {
        // Iteration zero's gradient, its borrowed merge, and estimate_initial_step's combine_gradients (with a zero
        // force, the gradient as it is). initialize_density_weight: no force, so no weight; its two L1 norms only reach
        // density_force_fraction, which is 0 / (gwl + 1e-8) while the force is 0; COMBINE's per-axis gwl stands in. Meow.
        Launch zero;
        zero.phase_mask = PHASES_HPWL | PHASES_COMBINE;
        launch(zero);
        host.density_weight = 0.0f;
        host.last_gwl_L1 = plalgo::combine_norm(norms.data(), plalgo::NORM_GWL);
        host.last_gden_L1 = plalgo::combine_norm(norms.data(), plalgo::NORM_GDEN);
        ++host.iteration;
    }

    // estimate_initial_step: cache, one trial step, its gradient (and deposit, field, gather) and combine, the BB
    // estimate, restore. The trial STEP also does update_precond_weights. Meow.
    swap_state();
    host.momentum_coeff = 0.0f;
    launch_a(host.initial_trial_step(), 0);
    if (field_on) { solve_field(); launch_b(host.density_weight); }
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

    // take_step: step 1 with the estimate, then iteration 1's gradient (and, field on, its deposit). Meow.
    host.advance_momentum();
    swap_state();
    launch_a(host.step_length, 0);
}

// Placer::iteration_update up to the step, for the iteration launch A computed. The schedule reads HPWL and overflow,
// never COMBINE, so with the field on it runs before launch B (the gather and COMBINE at the lambda from before the
// schedule moved it); the norms only fill the trace and the next STEP's BB step (formed on the device). Meow.
bool DeviceLoop::close_iteration()
{
    LaunchTimes& t = launch_times.back();
    const StopReason row_stop_reason = host.stop_reason;

    float overflow;
    if (field_on) {
        overflow = host.overflow_from_excess(overflow_excess);
        solve_field();
        // record_iteration_results snapshots the probe positions only below 5x the overflow threshold (the rollback
        // tracker's bound; the others need the threshold itself), so only then do they come back. Meow.
        if (overflow < 5.0f * host.cfg.overflow_threshold) {
            const auto start = std::chrono::steady_clock::now();
            read_positions();
            t.positions_us = micros_since(start);
        }
    } else {
        auto start = std::chrono::steady_clock::now();
        read_positions();
        t.positions_us = micros_since(start);
        start = std::chrono::steady_clock::now();
        if (host.cfg.overflow_snapshot) { host.compute_electric_fields(); overflow = host.snapshot_overflow; }
        else overflow = host.compute_overflow(true);
        t.overflow_us = micros_since(start);
    }

    auto start = std::chrono::steady_clock::now();
    const float force_lambda = host.density_weight;
    host.record_iteration_results(hpwl_from_fixed(hpwl_totals), overflow);
    host.update_schedule();
    const bool stop = host.check_convergence();
    double schedule_us = micros_since(start);
    if (field_on) launch_b(mutant == Mutant::LAMBDA_AFTER_SCHEDULE ? host.density_weight : force_lambda);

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

// The rest of Placer::iteration_update and the next iteration's launch A. STEP forms its BB step from the norms
// buffer and rewrites the preconditioner; its |a1|, |a2| come back for kappa. Meow.
void DeviceLoop::next_iteration()
{
    ++host.iteration;
    if (mutant != Mutant::STALE_MOMENTUM) host.advance_momentum();
    if (!(mutant == Mutant::SKIP_SWAP && host.iteration == 3)) swap_state();
    launch_a(NAN, 1);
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
