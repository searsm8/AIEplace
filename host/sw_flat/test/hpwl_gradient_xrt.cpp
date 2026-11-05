// hpwl_gradient_xrt -- #45: hpwl_gradient_CU as a Vitis kernel (pl/ `make xclbin`), driven through XRT, vs
// the same CU run in g++ on the same inputs. BIT FOR BIT.
//
//   hpwl_gradient_xrt <kernel.xclbin> <config.toml> [iterations=30]
//   hpwl_gradient_xrt <kernel.xclbin> synthetic [capacity=1536]
//
// A config must turn on the PL arithmetic (wa_sums = "tree", grad_merge = "stream", hpwl = "fixed",
// wa_exp = "lut"; test/hpwl_gradient_xrt.sh appends them). Positions: the initial placement plus
// `iterations` steps, as in record_stream_check. `synthetic` is the RTL co-sim's design instead
// (pl/synth/hpwl_gradient_CU/cosim/cosim_tb.cpp: ~1200 cells, 16 chunks at 1536), small enough for
// hw_emu, where a real benchmark is hours of RTL simulation. Then, per axis, one kernel run:
//   [1] IMAGE     the device's whole grad image equals the g++ CU's, bit for bit (both start NaN, so
//                 a slot the device never writes cannot pass)
//   [2] HPWL      the device's hpwl_total_fixed equals the g++ CU's
//   [3] GOLDEN    (config only) every OWNED slot equals sw_flat's own gradient: record_stream_check's
//                 claim, carried across the device path
//   [4] COUNTERS  (a kernel built with COUNTERS=1) per-chunk stage cycles from its log, asserted by
//                 pl/test/hpwl_counters_check.hpp: where the time went, on each of COUNTER_RUNS runs
// The borrowed exchange around the CU is iteration_update_CU's (#47 B4 = A), here its golden:
// borrowed_fusion.hpp's fused_send on the inputs, fused_merge on the device image before [3].
// Emulation (sw_emu / hw_emu) is chosen by XCL_EMULATION_MODE, as for any XRT host. Meow.

#include "placer/placer.hpp"

#include "../../../pl/test/tier1_stub.hpp"   // PL_TIER1_STUB + hls::stream stand-in, BEFORE the module
#include "modules/hpwl_gradient_CU.hpp"
#include "borrowed_fusion.hpp"
#include "../../../pl/test/wa_gradient_golden.hpp"
#include "../../../pl/test/hpwl_counters_check.hpp"

#include "xrt/xrt_bo.h"
#include "xrt/xrt_device.h"
#include "xrt/xrt_kernel.h"
#include "experimental/xrt_xclbin.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

constexpr int COUNTERS_ARG = 17;   // the kernel's last argument, when it has one
constexpr int COUNTER_RUNS = 5;

// Everything one kernel call reads, in the form both the g++ CU and the device take. Meow.
struct AxisInputs {
    packer::ChunkedDevice dev;
    std::vector<pinrec::RecordBeat> records;
    std::vector<pinrec::SlotBeat> pos;
    std::vector<float> exp_lut;
    float inv_gamma = 0, inv_lut_step = 0;
};

struct AxisResult {
    std::vector<pinrec::SlotBeat> grad;
    int64_t hpwl_fixed = -1;
    double kernel_ms = 0;
    std::vector<plalgo::CounterEntry> counter_log;   // empty when the kernel has no counters
};

AxisInputs make_inputs(const packer::Chunked& ch, packer::ChunkedDevice dev, std::vector<float> exp_lut, float inv_gamma, float inv_lut_step)
{
    AxisInputs in;
    in.dev = std::move(dev);
    in.records.resize(in.dev.records.size() / pinrec::LANES);
    std::memcpy(in.records.data(), in.dev.records.data(), in.dev.records.size() * sizeof(uint32_t));
    const auto parcels = sw_flat::borrowed_parcels(ch);
    std::vector<float> pos_slots = in.dev.slot_images;
    for (int j = 0; j < ch.num_chunks; j++) sw_flat::fused_send(ch, j, parcels[j], pos_slots);
    in.pos.resize(pos_slots.size() / pinrec::LANES);
    std::memcpy(in.pos.data(), pos_slots.data(), pos_slots.size() * sizeof(float));
    in.exp_lut = std::move(exp_lut);
    in.inv_gamma = inv_gamma;
    in.inv_lut_step = inv_lut_step;
    return in;
}

AxisInputs placer_inputs(const sw_flat::Placer& placer, int axis)
{
    std::vector<float> node_pos(placer.design.num_nodes());
    for (int node = 0; node < placer.design.num_nodes(); node++) {
        const long slot = placer.layout.home_slot[node];
        const sw_flat::Position p = slot < 0 ? sw_flat::Position(placer.design.node_x[node], placer.design.node_y[node])
                                             : placer.next.probe_pos[slot];
        node_pos[node] = axis ? p.y : p.x;
    }
    return make_inputs(placer.chunked, packer::chunked_device_arrays(placer.chunked, axis, node_pos), placer.exp_lut, placer.inv_gamma,
                       1.0f / (sw_flat::PL_LUT_STEP_NORM * placer.gamma));
}

std::vector<pinrec::SlotBeat> nan_image(size_t beats)
{
    std::vector<pinrec::SlotBeat> grad(beats);
    for (auto& beat : grad) for (float& v : beat.v) v = NAN;
    return grad;
}

AxisResult run_gpp(const AxisInputs& in)
{
    AxisResult out;
    out.grad = nan_image(in.pos.size());
    plalgo::hpwl_gradient_CU(in.dev.desc.data(), in.dev.group_ends.data(), (int)in.dev.desc.size(), in.records.data(), in.records.data(),
                             in.pos.data(), in.dev.macro_beats.data(), in.dev.macro_offsets.data(),
                             in.dev.offset_table.data(), (int)in.dev.offset_table.size(), in.exp_lut.data(),
                             (int)in.exp_lut.size(), out.grad.data(), in.dev.offset_bits, in.inv_gamma, in.inv_lut_step,
                             out.hpwl_fixed);
    return out;
}

// One buffer per pointer argument, in the kernel's argument order. XRT rejects a zero-size bo, so an
// empty array (no macro pins) gets a few words that the CU never reads. Meow.
template <typename T>
xrt::bo to_device(const xrt::device& device, const xrt::kernel& kernel, int arg, const std::vector<T>& host)
{
    const size_t bytes = std::max<size_t>(host.size() * sizeof(T), 64);
    xrt::bo bo(device, bytes, kernel.group_id(arg));
    if (!host.empty()) bo.write(host.data(), host.size() * sizeof(T), 0);
    bo.sync(XCL_BO_SYNC_BO_TO_DEVICE);
    return bo;
}

AxisResult run_xrt(const xrt::device& device, xrt::kernel& kernel, const AxisInputs& in, bool has_counters)
{
    AxisResult out;
    out.grad = nan_image(in.pos.size());
    xrt::bo chunks       = to_device(device, kernel, 0, in.dev.desc);
    xrt::bo group_ends   = to_device(device, kernel, 1, in.dev.group_ends);
    xrt::bo records      = to_device(device, kernel, 3, in.records);
    xrt::bo pos          = to_device(device, kernel, 5, in.pos);
    xrt::bo macro_beats  = to_device(device, kernel, 6, in.dev.macro_beats);
    xrt::bo macro_offsets = to_device(device, kernel, 7, in.dev.macro_offsets);
    xrt::bo offset_table = to_device(device, kernel, 8, in.dev.offset_table);
    xrt::bo exp_lut      = to_device(device, kernel, 10, in.exp_lut);
    xrt::bo grad         = to_device(device, kernel, 12, out.grad);
    xrt::bo hpwl_total   = to_device(device, kernel, 16, std::vector<int64_t>{-1});
    xrt::bo counters;
    xrt::run run(kernel);
    int arg = 0;
    for (const xrt::bo* bo : {&chunks, &group_ends}) run.set_arg(arg++, *bo);
    run.set_arg(arg++, (int)in.dev.desc.size());
    // records twice: the kernel reads alternate 4 KB blocks of it on two ports (record_fetch.hpp). Meow.
    for (const xrt::bo* bo : {&records, &records, &pos, &macro_beats, &macro_offsets, &offset_table}) run.set_arg(arg++, *bo);
    run.set_arg(arg++, (int)in.dev.offset_table.size());
    run.set_arg(arg++, exp_lut);
    run.set_arg(arg++, (int)in.exp_lut.size());
    run.set_arg(arg++, grad);
    run.set_arg(arg++, in.dev.offset_bits);
    run.set_arg(arg++, in.inv_gamma);
    run.set_arg(arg++, in.inv_lut_step);
    run.set_arg(arg++, hpwl_total);
    if (has_counters) {
        out.counter_log.assign(plalgo::MAX_COUNTER_ENTRIES + 1, plalgo::CounterEntry{});
        counters = to_device(device, kernel, COUNTERS_ARG, out.counter_log);
        run.set_arg(COUNTERS_ARG, counters);
    }

    const auto start = std::chrono::steady_clock::now();
    run.start();
    run.wait();
    out.kernel_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

    grad.sync(XCL_BO_SYNC_BO_FROM_DEVICE);
    grad.read(out.grad.data(), out.grad.size() * sizeof(pinrec::SlotBeat), 0);
    hpwl_total.sync(XCL_BO_SYNC_BO_FROM_DEVICE);
    hpwl_total.read(&out.hpwl_fixed, sizeof out.hpwl_fixed, 0);
    if (has_counters) {
        counters.sync(XCL_BO_SYNC_BO_FROM_DEVICE);
        counters.read(out.counter_log.data(), out.counter_log.size() * sizeof(plalgo::CounterEntry), 0);
    }
    return out;
}

// [4] for one run: the log's checks, then one line per stage, cycles against the packer's beats. The
// percentages are of the total; an overhead is the stage's cycles above one beat per cycle. Meow.
void report_counters(const AxisResult& hw, const AxisInputs& in, int axis, int run, int& failures)
{
    const char* emulation = std::getenv("XCL_EMULATION_MODE");
    const bool real_cycles = !(emulation && std::strcmp(emulation, "sw_emu") == 0);
    counters::Summary sum;
    const int violations = counters::check_counter_log(hw.counter_log.data(), in.dev.desc, real_cycles, sum);
    failures += violations;
    const char* mhz_env = std::getenv("KERNEL_MHZ");
    const double kernel_mhz = mhz_env ? atof(mhz_env) : 250.0;
    const double counted_ms = sum.total / (kernel_mhz * 1e3);
    printf("[4] COUNTERS  axis %d run %d: %s, %llu cycles = %.3f ms at %.0f MHz, host %.3f ms\n", axis, run,
           violations ? "VIOLATIONS" : "ok", (unsigned long long)sum.total, counted_ms, kernel_mhz, hw.kernel_ms);
    if (!emulation && hw.kernel_ms < counted_ms) {   // the log says the kernel ran longer than the host waited: wrong clock
        printf("FAIL counters: host %.3f ms < counted %.3f ms at %.0f MHz\n", hw.kernel_ms, counted_ms, kernel_mhz);
        failures++;
    }
    for (int s = 0; s < counters::NUM_STAGES; s++) {
        const long overhead = (long)sum.stage[s] - (long)sum.stage_beats[s];
        printf("    %-13s %10llu cycles %5.1f%%  beats %9llu  overhead %9ld  %6.3f cycles/beat\n", counters::STAGE_NAME[s],
               (unsigned long long)sum.stage[s], 100.0 * sum.stage[s] / sum.total, (unsigned long long)sum.stage_beats[s], overhead,
               sum.stage_beats[s] ? (double)sum.stage[s] / sum.stage_beats[s] : 0.0);
    }
    const char* STREAM_NAME[3] = {"DDR->A", "A->B", "B->C"};
    for (int stream = 0; stream < 3; stream++)
        printf("    probe %-7s starved %9llu  blocked %9llu  beats %9llu\n", STREAM_NAME[stream], (unsigned long long)sum.probe[3 * stream],
               (unsigned long long)sum.probe[3 * stream + 1], (unsigned long long)sum.probe[3 * stream + 2]);
}

// [1] and [2] for one axis; returns the device's grad image as floats for [3]. Meow.
std::vector<float> check_axis(const xrt::device& device, xrt::kernel& kernel, const AxisInputs& in, int axis, bool has_counters, int& failures)
{
    printf("[info]        axis %d: %zu chunks, %zu record beats, %zu slot beats (the kernel's work)\n",
           axis, in.dev.desc.size(), in.records.size(), in.pos.size());
    const AxisResult golden = run_gpp(in);
    const char* emulation = std::getenv("XCL_EMULATION_MODE");
    const int extra_runs = has_counters && !(emulation && std::strcmp(emulation, "hw_emu") == 0) ? COUNTER_RUNS - 1 : 0;
    const AxisResult hw = run_xrt(device, kernel, in, has_counters);
    if (has_counters) report_counters(hw, in, axis, 0, failures);
    for (int run = 1; run <= extra_runs; run++) {   // the spread, and each run still bit-exact
        const AxisResult again = run_xrt(device, kernel, in, has_counters);
        report_counters(again, in, axis, run, failures);
        const bool image_same = std::memcmp(again.grad.data(), golden.grad.data(), golden.grad.size() * sizeof(pinrec::SlotBeat)) == 0;
        if (!image_same || again.hpwl_fixed != golden.hpwl_fixed) { printf("FAIL run %d differs from the g++ CU\n", run); failures++; }
    }

    const float* mine = reinterpret_cast<const float*>(golden.grad.data());
    const float* theirs = reinterpret_cast<const float*>(hw.grad.data());
    const long slots = (long)golden.grad.size() * pinrec::LANES;
    long differing = 0;
    for (long slot = 0; slot < slots; slot++) differing += std::memcmp(&mine[slot], &theirs[slot], sizeof(float)) != 0;
    printf("[1] IMAGE     axis %d: %ld of %ld slots differ from the g++ CU (need 0); kernel run %.3f ms\n",
           axis, differing, slots, hw.kernel_ms);
    failures += differing != 0;

    const bool same = hw.hpwl_fixed == golden.hpwl_fixed;
    printf("[2] HPWL      axis %d: device %lld, g++ CU %lld %s\n", axis, (long long)hw.hpwl_fixed,
           (long long)golden.hpwl_fixed, same ? "" : "MISMATCH");
    failures += !same;
    return std::vector<float>(theirs, theirs + slots);
}

int run_synthetic(const xrt::device& device, xrt::kernel& kernel, bool has_counters, long capacity)
{
    fixture::SyntheticSpec spec;
    spec.cells = 1200; spec.macros = 5; spec.fixed = 20; spec.nets = 1140;
    const packer::Netlist nl = fixture::build_synthetic(20260923u, spec);
    const packer::Config cfg;
    const packer::Chunked ch = packer::encode_chunked(nl, cfg, capacity);
    if (packer::check_chunked(nl, ch, cfg)) { printf("FAIL chunked packer check\n"); return 1; }
    const golden::Lut lut = golden::make_lut();
    int failures = 0;
    for (int axis = 0; axis < 2; axis++) {
        const std::vector<float> node_pos = fixture::random_positions(nl.movable.size(), 11u + axis, golden::EXTENT);
        check_axis(device, kernel, make_inputs(ch, packer::chunked_device_arrays(ch, axis, node_pos), lut.table,
                                               1.0f / golden::GAMMA, lut.inv_step), axis, has_counters, failures);
    }
    printf("%s synthetic: %d chunks at capacity %ld, %zu nodes\n", failures ? "FAIL" : "PASS", ch.num_chunks, capacity,
           nl.movable.size());
    return failures ? 1 : 0;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: hpwl_gradient_xrt <kernel.xclbin> <config.toml> [iterations]\n"
                        "       hpwl_gradient_xrt <kernel.xclbin> synthetic [capacity]\n");
        return 2;
    }
    // `vck` also holds two U55Cs that enumerate first, so device 0 is not a VCK5000 there: pick the card
    // by PCIe BDF (e.g. 0000:c1:00.1) when XRT_DEVICE_BDF is set. Meow.
    const char* device_bdf = std::getenv("XRT_DEVICE_BDF");
    xrt::device device = device_bdf ? xrt::device(std::string(device_bdf)) : xrt::device(0);
    const xrt::uuid uuid = device.load_xclbin(argv[1]);
    xrt::kernel kernel(device, uuid, "hpwl_gradient_CU_top");
    const bool has_counters = xrt::xclbin(argv[1]).get_kernel("hpwl_gradient_CU_top").get_num_args() > COUNTERS_ARG;
    if (std::strcmp(argv[2], "synthetic") == 0) return run_synthetic(device, kernel, has_counters, argc > 3 ? atol(argv[3]) : 1536);

    const int iterations = argc > 3 ? atoi(argv[3]) : 30;
    sw_flat::PlacerConfig cfg = sw_flat::read_placer_config(argv[2]);
    cfg.dump_schedule_trace = false;
    if (!(cfg.wa_sums_tree && cfg.grad_merge_stream && cfg.hpwl_fixed && cfg.wa_exp_lut)) {
        fprintf(stderr, "hpwl_gradient_xrt: the config must set wa_sums = \"tree\", grad_merge = \"stream\", hpwl = \"fixed\", wa_exp = \"lut\"\n");
        return 2;
    }
    sw_flat::Placer placer;
    placer.setup(cfg);
    placer.run_until(iterations);
    if (placer.nan_detected) { printf("FAIL %s: NaN before iteration %d\n", placer.design.name.c_str(), iterations); return 1; }
    placer.merge_borrowed_gradients();   // as the fused_merge below does; sw_flat does it in the update. Meow.

    int failures = 0;
    std::vector<float> device_grad[2] = {check_axis(device, kernel, placer_inputs(placer, 0), 0, has_counters, failures),
                                         check_axis(device, kernel, placer_inputs(placer, 1), 1, has_counters, failures)};
    const auto parcels = sw_flat::borrowed_parcels(placer.chunked);
    for (int axis = 0; axis < 2; axis++)
        for (int j = 0; j < placer.chunked.num_chunks; j++) sw_flat::fused_merge(placer.chunked, j, parcels[j], device_grad[axis]);
    long owned = 0, differing = 0;
    for (long slot = 0; slot < placer.layout.first_filler_slot; slot++) {
        if (placer.layout.role[slot] != sw_flat::SlotRole::OWNED) continue;
        owned++;
        for (int axis = 0; axis < 2; axis++) {
            const float mine = axis ? placer.next.probe_grad[slot].y : placer.next.probe_grad[slot].x;
            differing += std::memcmp(&mine, &device_grad[axis][slot], sizeof mine) != 0;
        }
    }
    printf("[3] GOLDEN    %ld of %ld owned slots x 2 axes differ from sw_flat (need 0)\n", differing, owned);
    failures += differing != 0;

    printf("%s %s: %d chunks, %ld owned slots, iteration %d\n", failures ? "FAIL" : "PASS", placer.design.name.c_str(),
           placer.chunked.num_chunks, owned, placer.iteration);
    return failures ? 1 : 0;
}
