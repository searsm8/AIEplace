// RTL co-simulation of the partial top (pl/src/top.cpp) on top_vectors.bin: launch A = COMBINE alone, the host's
// swap, launch B = STEP, HPWL x, y, COMBINE; bit for bit against the C top. Each launch's outputs are checked right
// after it: co-sim copies every buffer back after each call, so a later call would hide an earlier one's
// (noteToSelf 2026-11-04). Run from cosim.tcl. Meow.

#include "modules/iteration_update_CU.hpp"

#include <hls_burst_maxi.h>

#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

using namespace plalgo;
using pinrec::SlotBeat;

enum { PHASE_STEP = 0, PHASE_COMBINE_X = 3, NUM_TOP_PHASES = 5 };   // [PHASE_COMBINE_X, NUM_TOP_PHASES) is both COMBINEs (#48)

extern "C" void top(
        int first_phase, int end_phase, int num_chunks,
        const pinrec::ChunkDesc* chunks, const int32_t* group_ends,
        hls::burst_maxi<pinrec::RecordBeat> records, hls::burst_maxi<pinrec::RecordBeat> records_b,
        const pinrec::MacroBeat* macro_beats, const SlotBeat* macro_offsets, const float* offset_table,
        int offset_table_size_x, int offset_table_size_y,
        const float* exp_lut, int lut_size, int offset_bits, float inv_gamma, float inv_lut_step, int64_t* hpwl_totals,
        const pinrec::FusedOwnerDesc* owners, const uint64_t* fused_ops,
        int filler_beat_offset, int num_filler_beats, const uint16_t* movable,
        const SlotBeat* force_x, const SlotBeat* force_y,
        const SlotBeat* cur_node_x, const SlotBeat* cur_node_y, const SlotBeat* cur_probe_x, const SlotBeat* cur_probe_y,
        const SlotBeat* cur_grad_x, const SlotBeat* cur_grad_y,
        SlotBeat* next_node_x, SlotBeat* next_node_y, SlotBeat* next_probe_x, SlotBeat* next_probe_y,
        SlotBeat* next_grad_x, SlotBeat* next_grad_y, SlotBeat* combined_x, SlotBeat* combined_y, SlotBeat* inv_precond,
        const pinrec::SlotWordBeat* slot_words, const pinrec::SlotConstants* slot_table, int num_table_rows,
        UpdateScalars step_scalars, UpdateScalars combine_scalars, float* norms);

// Every buffer holds COSIM_DEPTH elements: co-sim copies a whole m_axi depth in and out of each. Meow.
template <class T>
static std::vector<T> take(FILE* file, long* count_out = nullptr) {
    long count = 0;
    if (fread(&count, sizeof count, 1, file) != 1 || count > COSIM_DEPTH) { printf("FAIL: vector size %ld\n", count); exit(1); }
    std::vector<T> values(COSIM_DEPTH + 1);
    if ((long)fread(values.data(), sizeof(T), count, file) != count) { printf("FAIL: short read\n"); exit(1); }
    if (count_out) *count_out = count;
    return values;
}

struct Buffers { std::vector<SlotBeat> node[2], probe[2], grad[2]; };

static std::vector<long> movable_slots, borrowed_slots;

// Bit for bit on the slots the call writes and the next one reads: movable, plus borrowed for the probe copies. Meow.
static int check(const char* name, const std::vector<SlotBeat>& device, const std::vector<SlotBeat>& expected, bool with_borrowed) {
    long lanes = 0, total = 0;
    auto compare = [&](long s) {
        const float d = device[s / pinrec::LANES].v[s % pinrec::LANES], e = expected[s / pinrec::LANES].v[s % pinrec::LANES];
        total++;
        if (std::memcmp(&d, &e, sizeof d) && ++lanes <= 8) printf("  %s slot %ld device %g want %g\n", name, s, d, e);
    };
    for (long s : movable_slots) compare(s);
    if (with_borrowed) for (long s : borrowed_slots) compare(s);
    printf("%-14s %ld of %ld slots differ\n", name, lanes, total);
    return lanes != 0;
}
static int check_norms(const char* launch, const float* device, const float* expected, int first, int end) {
    int failed = 0;
    for (int n = first; n < end; n++) {
        const bool differ = std::memcmp(&device[n], &expected[n], sizeof(float)) != 0;
        printf("%s norm %d device %.9g want %.9g%s\n", launch, n, device[n], expected[n], differ ? " DIFFERS" : "");
        failed += differ;
    }
    return failed;
}

int main() {
    FILE* file = fopen("top_vectors.bin", "rb");
    if (!file) { printf("FAIL: no top_vectors.bin\n"); return 1; }
    int sc[8];
    float floats[2];
    UpdateScalars step_sc, combine_sc;
    if (fread(sc, sizeof(int), 8, file) != 8 || fread(floats, sizeof(float), 2, file) != 2 ||
        fread(&step_sc, sizeof step_sc, 1, file) != 1 || fread(&combine_sc, sizeof combine_sc, 1, file) != 1) return 1;
    const int num_chunks = sc[0], filler_beat_offset = sc[1], num_filler_beats = sc[2], num_table_rows = sc[3];
    std::vector<pinrec::ChunkDesc> chunks = take<pinrec::ChunkDesc>(file);
    std::vector<int32_t> group_ends = take<int32_t>(file);
    std::vector<pinrec::RecordBeat> records = take<pinrec::RecordBeat>(file);
    std::vector<pinrec::MacroBeat> macro_beats = take<pinrec::MacroBeat>(file);
    std::vector<SlotBeat> macro_offsets = take<SlotBeat>(file);
    std::vector<float> offset_table = take<float>(file);
    std::vector<float> exp_lut = take<float>(file);
    std::vector<pinrec::FusedOwnerDesc> owners = take<pinrec::FusedOwnerDesc>(file);
    std::vector<uint64_t> ops = take<uint64_t>(file);
    long num_beats = 0;
    std::vector<uint16_t> movable = take<uint16_t>(file, &num_beats);
    std::vector<pinrec::SlotWordBeat> words = take<pinrec::SlotWordBeat>(file);
    std::vector<pinrec::SlotConstants> table = take<pinrec::SlotConstants>(file);
    long num_borrowed = 0;
    std::vector<int32_t> borrowed = take<int32_t>(file, &num_borrowed);
    for (long b = 0; b < num_beats; b++) for (int j = 0; j < pinrec::LANES; j++) if ((movable[b] >> j) & 1) movable_slots.push_back(b * pinrec::LANES + j);
    borrowed_slots.assign(borrowed.begin(), borrowed.begin() + num_borrowed);
    std::vector<SlotBeat> force[2] = {take<SlotBeat>(file), take<SlotBeat>(file)};
    Buffers cur, next;
    for (Buffers* b : {&cur, &next}) for (auto* arrays : {b->node, b->probe, b->grad}) for (int a = 0; a < 2; a++) arrays[a] = take<SlotBeat>(file);
    std::vector<SlotBeat> inv_precond = take<SlotBeat>(file);
    float norms[COSIM_DEPTH];
    if (fread(norms, sizeof(float), NUM_NORMS, file) != NUM_NORMS) return 1;
    std::vector<SlotBeat> want_a_grad[2] = {take<SlotBeat>(file), take<SlotBeat>(file)};
    float want_a_norms[NUM_NORMS], want_b_norms[NUM_NORMS];
    if (fread(want_a_norms, sizeof(float), NUM_NORMS, file) != NUM_NORMS) return 1;
    Buffers want_b;
    for (auto* arrays : {want_b.node, want_b.probe, want_b.grad}) for (int a = 0; a < 2; a++) arrays[a] = take<SlotBeat>(file);
    std::vector<SlotBeat> want_b_ipw = take<SlotBeat>(file);
    int64_t want_hpwl[2], hpwl[COSIM_DEPTH];
    if (fread(want_b_norms, sizeof(float), NUM_NORMS, file) != NUM_NORMS || fread(want_hpwl, sizeof(int64_t), 2, file) != 2) return 1;
    fclose(file);

    // combined is next_grad's buffer on the device; co-sim copies each argument apart, so the TB carries it over. Meow.
    std::vector<SlotBeat> combined[2];
    auto launch = [&](int first_phase) {
        for (int a = 0; a < 2; a++) combined[a] = next.grad[a];
        top(first_phase, NUM_TOP_PHASES, num_chunks, chunks.data(), group_ends.data(), records.data(), records.data(), macro_beats.data(),
            macro_offsets.data(), offset_table.data(), sc[4], sc[5], exp_lut.data(), sc[6], sc[7], floats[0], floats[1], hpwl,
            owners.data(), ops.data(), filler_beat_offset, num_filler_beats, movable.data(), force[0].data(), force[1].data(),
            cur.node[0].data(), cur.node[1].data(), cur.probe[0].data(), cur.probe[1].data(), cur.grad[0].data(), cur.grad[1].data(),
            next.node[0].data(), next.node[1].data(), next.probe[0].data(), next.probe[1].data(), next.grad[0].data(), next.grad[1].data(),
            combined[0].data(), combined[1].data(), inv_precond.data(), words.data(), table.data(), num_table_rows, step_sc, combine_sc, norms);
        for (int a = 0; a < 2; a++) next.grad[a] = combined[a];
    };

    int failed = 0;
    printf("--- launch A: COMBINE ---\n");
    launch(PHASE_COMBINE_X);
    failed += check("A combined_x", next.grad[0], want_a_grad[0], false);
    failed += check("A combined_y", next.grad[1], want_a_grad[1], false);
    failed += check_norms("A", norms, want_a_norms, 0, STEP_NORMS);
    for (int a = 0; a < 2; a++) { std::swap(cur.node[a], next.node[a]); std::swap(cur.probe[a], next.probe[a]); std::swap(cur.grad[a], next.grad[a]); }
    printf("--- launch B: STEP, HPWL, COMBINE ---\n");
    launch(PHASE_STEP);
    failed += check("B next_node_x", next.node[0], want_b.node[0], false);
    failed += check("B next_node_y", next.node[1], want_b.node[1], false);
    failed += check("B next_probe_x", next.probe[0], want_b.probe[0], true);
    failed += check("B next_probe_y", next.probe[1], want_b.probe[1], true);
    failed += check("B inv_precond", inv_precond, want_b_ipw, false);
    failed += check("B combined_x", next.grad[0], want_b.grad[0], false);
    failed += check("B combined_y", next.grad[1], want_b.grad[1], false);
    failed += check_norms("B", norms, want_b_norms, 0, NUM_NORMS);
    for (int a = 0; a < 2; a++) {
        printf("B hpwl axis %d device %lld want %lld%s\n", a, (long long)hpwl[a], (long long)want_hpwl[a], hpwl[a] != want_hpwl[a] ? " DIFFERS" : "");
        failed += hpwl[a] != want_hpwl[a];
    }
    printf(failed ? "FAIL: top co-sim\n" : "PASS: top co-sim\n");
    return failed != 0;
}
