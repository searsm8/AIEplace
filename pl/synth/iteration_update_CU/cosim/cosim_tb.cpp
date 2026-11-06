// RTL co-simulation of iteration_update_CU_top: one COMBINE, then one STEP, on update_vectors.bin, bit for bit
// against the C module's outputs. Exists to catch what C cannot: a deadlock, or a FIFO that loses a beat, across
// the reader processes and the op lists. Run from cosim.tcl. Meow.

#include "modules/iteration_update_CU.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

using namespace plalgo;
using pinrec::SlotBeat;

extern "C" void iteration_update_CU_top(
        int mode, int axis, int num_chunks,
        const pinrec::ChunkDesc* chunks, const pinrec::FusedOwnerDesc* owners, const uint64_t* fused_ops,
        int filler_beat_offset, int num_filler_beats, const uint16_t* movable,
        const SlotBeat* force_x, const SlotBeat* force_y,
        const SlotBeat* cur_node_x, const SlotBeat* cur_node_y,
        const SlotBeat* cur_probe_x, const SlotBeat* cur_probe_y,
        const SlotBeat* cur_grad_x, const SlotBeat* cur_grad_y,
        SlotBeat* next_node_x, SlotBeat* next_node_y,
        SlotBeat* next_probe_x, SlotBeat* next_probe_y,
        const SlotBeat* next_grad_x, const SlotBeat* next_grad_y,
        SlotBeat* combined_x, SlotBeat* combined_y,
        SlotBeat* inv_precond,
        const pinrec::SlotWordBeat* slot_words, const pinrec::SlotConstants* slot_table, int num_table_rows,
        UpdateScalars scalars, float* norms);

// Every buffer holds COSIM_DEPTH elements: co-sim copies a whole m_axi depth in and out of each. Meow.
template <class T>
static std::vector<T> take(FILE* file, long* count_out = nullptr) {
    long count = 0;
    if (fread(&count, sizeof count, 1, file) != 1 || count > COSIM_DEPTH * (long)(sizeof(SlotBeat) / sizeof(T))) { printf("FAIL: vector size %ld\n", count); exit(1); }
    std::vector<T> values(COSIM_DEPTH * (sizeof(SlotBeat) / sizeof(T)) + 1);
    if ((long)fread(values.data(), sizeof(T), count, file) != count) { printf("FAIL: short read\n"); exit(1); }
    if (count_out) *count_out = count;
    return values;
}

static long image_beats = 0;

static std::vector<SlotBeat> take_beats(FILE* file) {
    long count = 0;
    std::vector<float> image = take<float>(file, &count);
    std::vector<SlotBeat> beats(COSIM_DEPTH);
    std::memcpy(beats.data(), image.data(), count * sizeof(float));
    image_beats = count / pinrec::LANES;
    return beats;
}

static int check(const char* name, const std::vector<SlotBeat>& device, const std::vector<SlotBeat>& expected) {
    long differ = 0;
    long lanes = 0;
    for (long b = 0; b < image_beats; b++) {
        differ += std::memcmp(&device[b], &expected[b], sizeof(SlotBeat)) != 0;
        for (int j = 0; j < pinrec::LANES; j++)
            if (std::memcmp(&device[b].v[j], &expected[b].v[j], sizeof(float))) {
                if (++lanes <= 14) printf("  %s beat %ld lane %d device %g want %g\n", name, b, j, device[b].v[j], expected[b].v[j]);
            }
    }
    if (lanes) printf("  %s %ld lanes differ\n", name, lanes);
    printf("%-12s %ld beats differ\n", name, differ);
    return differ != 0;
}

int main() {
    FILE* file = fopen("update_vectors.bin", "rb");
    if (!file) { printf("FAIL: no update_vectors.bin\n"); return 1; }
    int scalars[3];
    UpdateScalars sc;
    if (fread(scalars, sizeof(int), 3, file) != 3 || fread(&sc, sizeof sc, 1, file) != 1) return 1;
    std::vector<pinrec::ChunkDesc> chunks = take<pinrec::ChunkDesc>(file);
    std::vector<pinrec::FusedOwnerDesc> owners = take<pinrec::FusedOwnerDesc>(file);
    std::vector<uint64_t> ops = take<uint64_t>(file);
    std::vector<uint16_t> movable = take<uint16_t>(file);
    std::vector<pinrec::SlotWordBeat> words = take<pinrec::SlotWordBeat>(file);
    long num_table_rows = 0;
    std::vector<pinrec::SlotConstants> table = take<pinrec::SlotConstants>(file, &num_table_rows);
    std::vector<SlotBeat> force[2], node[2], probe[2], grad[2], next_probe[2], next_grad[2];
    for (auto* arrays : {force, node, probe, grad, next_probe, next_grad})
        for (int a = 0; a < 2; a++) arrays[a] = take_beats(file);
    std::vector<SlotBeat> inv_precond = take_beats(file);
    std::vector<SlotBeat> want_grad[2], want_node[2], want_probe[2];
    for (auto* arrays : {want_grad, want_node, want_probe})
        for (int a = 0; a < 2; a++) arrays[a] = take_beats(file);
    std::vector<SlotBeat> want_ipw = take_beats(file);
    // One norms buffer through both calls, as in DDR: STEP forms its step from what COMBINE wrote and the
    // seeded previous STEP's pos norm (#44). want_norms: the whole buffer after each call. Meow.
    float norms[COSIM_DEPTH], want_norms[2][NUM_NORMS];
    if (fread(norms, sizeof(float), NUM_NORMS, file) != NUM_NORMS || fread(want_norms, sizeof(float), 2 * NUM_NORMS, file) != 2 * NUM_NORMS) return 1;
    fclose(file);

    // next_grad and combined are one buffer on the device, but co-sim copies each argument apart. Meow.
    std::vector<SlotBeat> combined[2] = {next_grad[0], next_grad[1]};
    std::vector<SlotBeat> next_node[2] = {std::vector<SlotBeat>(COSIM_DEPTH), std::vector<SlotBeat>(COSIM_DEPTH)};
    for (int a = 0; a < 2; a++) {
        const float not_a_number = NAN;
        for (long b = 0; b < COSIM_DEPTH; b++) for (int j = 0; j < pinrec::LANES; j++) next_node[a][b].v[j] = not_a_number;
    }

    int failed = 0;
    for (int mode = UPDATE_COMBINE; mode <= UPDATE_STEP; mode++) {
        for (int axis = 0; axis < (mode == UPDATE_COMBINE ? 2 : 1); axis++)   // COMBINE: x, then y (#48)
        iteration_update_CU_top(mode, axis, scalars[0], chunks.data(), owners.data(), ops.data(), scalars[1], scalars[2], movable.data(),
                                force[0].data(), force[1].data(), node[0].data(), node[1].data(), probe[0].data(), probe[1].data(),
                                grad[0].data(), grad[1].data(), next_node[0].data(), next_node[1].data(), next_probe[0].data(), next_probe[1].data(),
                                next_grad[0].data(), next_grad[1].data(), combined[0].data(), combined[1].data(), inv_precond.data(),
                                words.data(), table.data(), (int)num_table_rows, sc, norms);
        for (int n = 0; n < NUM_NORMS; n++) {
            const bool differ = std::memcmp(&norms[n], &want_norms[mode][n], sizeof(float)) != 0;
            printf("mode %d norm %d device %.9g want %.9g%s\n", mode, n, norms[n], want_norms[mode][n], differ ? " DIFFERS" : "");
            failed += differ;
        }
        // Checked before STEP: co-sim copies every buffer back after each call, so STEP's call would write
        // C's combined over the RTL's and hide a wrong COMBINE (it did, 2026-11-02..04). Meow.
        if (mode == UPDATE_COMBINE) {
            failed += check("combined_x", combined[0], want_grad[0]);
            failed += check("combined_y", combined[1], want_grad[1]);
        }
    }
    failed += check("next_node_x", next_node[0], want_node[0]);
    failed += check("next_node_y", next_node[1], want_node[1]);
    failed += check("next_probe_x", next_probe[0], want_probe[0]);
    failed += check("next_probe_y", next_probe[1], want_probe[1]);
    failed += check("inv_precond", inv_precond, want_ipw);
    printf(failed ? "FAIL: iteration_update_CU co-sim\n" : "PASS: iteration_update_CU co-sim\n");
    return failed != 0;
}
