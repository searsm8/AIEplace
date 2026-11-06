// Writes top_vectors.bin for cosim_tb.cpp: iteration_update_CU_test's chunked fixture (K=4, capacity 3600), with
// hpwl_gradient_CU's per-axis inputs built from the same chunked netlist, and the C top's outputs for two launches:
// COMBINE alone, then the host's swap, then STEP, HPWL, COMBINE. The C top is make check-top's, which holds it to
// sw_flat bit for bit. Build recipe in cosim.tcl. Meow.

#define main iteration_update_test_main
#include "iteration_update_CU_test.cpp"
#undef main
#include "wa_gradient_golden.hpp"
#include "top.cpp"

#include <utility>

template <class T>
static void put(FILE* file, const std::vector<T>& values) {
    const long count = (long)values.size();
    fwrite(&count, sizeof count, 1, file);
    fwrite(values.data(), sizeof(T), values.size(), file);
}

// The device's per-iteration buffers, [axis]. Meow.
struct Buffers { std::vector<SlotBeat> node[2], probe[2], grad[2]; };

int main(int argc, char** argv) {
    fixture::SyntheticSpec spec;
    spec.max_large_degree = pinrec::MAX_LARGE_NET_DEGREE;
    packer::Netlist nl = fixture::build_synthetic(20260922u, spec);
    fixture::add_large_net_cases(nl);
    const Fixture f = make_fixture(nl, 3600, 1, 200, 77u);

    // hpwl's inputs, both axes. Fixed and macro pins take their slots from random node positions; the movable and
    // borrowed slots are the fixture's. Gamma wide enough that the fixture's 0..20000 positions reach the table. Meow.
    std::mt19937 rng(91u);
    std::uniform_real_distribution<float> place(0.0f, 20000.0f);
    packer::ChunkedDevice dev[2];
    for (int a = 0; a < 2; a++) {
        std::vector<float> node_pos(nl.movable.size());
        for (float& p : node_pos) p = place(rng);
        dev[a] = packer::chunked_device_arrays(f.ch, a, node_pos, true);
    }
    std::vector<pinrec::ChunkDesc> chunks = dev[0].desc;
    for (pinrec::ChunkDesc d : dev[1].desc) {
        d.record_beat_offset += (int32_t)(dev[0].records.size() / LANES);
        d.macro_beat_offset += (int32_t)dev[0].macro_beats.size();
        chunks.push_back(d);
    }
    std::vector<uint32_t> words = dev[0].records;
    words.insert(words.end(), dev[1].records.begin(), dev[1].records.end());
    std::vector<pinrec::RecordBeat> records(words.size() / LANES);
    std::memcpy(records.data(), words.data(), words.size() * sizeof(uint32_t));
    std::vector<pinrec::MacroBeat> macro_beats = dev[0].macro_beats;
    macro_beats.insert(macro_beats.end(), dev[1].macro_beats.begin(), dev[1].macro_beats.end());
    std::vector<SlotBeat> macro_offsets = dev[0].macro_offsets;
    macro_offsets.insert(macro_offsets.end(), dev[1].macro_offsets.begin(), dev[1].macro_offsets.end());
    std::vector<float> offset_table = dev[0].offset_table;
    offset_table.insert(offset_table.end(), dev[1].offset_table.begin(), dev[1].offset_table.end());
    const golden::Lut lut = golden::make_lut();
    const float gamma = 600.0f, inv_gamma = 1.0f / gamma, inv_lut_step = 1.0f / (golden::PLACE_STEP_NORM * gamma);
    std::vector<int32_t> borrowed(f.borrowed_slots.begin(), f.borrowed_slots.end());

    Buffers cur, next;
    std::vector<SlotBeat> force[2];
    for (int a = 0; a < 2; a++) {
        std::vector<float> cp = f.cur_probe[a], np = f.next_probe[a];
        for (long s = 0; s < f.chunk_slots; s++)
            if (!f.movable[s] && std::find(f.borrowed_slots.begin(), f.borrowed_slots.end(), s) == f.borrowed_slots.end())
                cp[s] = np[s] = dev[a].slot_images[s];
        force[a] = to_beats(f.force[a]);
        cur.node[a] = to_beats(f.cur_node[a]);  cur.probe[a] = to_beats(cp);  cur.grad[a] = to_beats(f.cur_grad[a]);
        // After the swap this is STEP's u_k, so it needs real positions where the fixture's next node is NaN. Meow.
        std::vector<float> nn(f.num_slots, NAN);
        for (long s : f.movable_slots) nn[s] = place(rng);
        next.node[a] = to_beats(nn);  next.probe[a] = to_beats(np);  next.grad[a] = to_beats(f.next_grad[a]);
    }
    std::vector<SlotBeat> inv_precond = to_beats(f.inv_precond);
    float norms[NUM_NORMS];
    std::fill_n(norms, NUM_NORMS, NAN);
    norms[NORM_POS] = 2.9e4f;
    UpdateScalars step_sc = f.sc;
    step_sc.step_from_norms = 1;
    step_sc.step_length = NAN;
    const UpdateScalars combine_sc = f.sc;
    int64_t hpwl[2] = {-1, -1};

    FILE* file = fopen(argv[1], "wb");
    const int scalars[8] = {f.ch.num_chunks, (int)f.filler_beat_offset, (int)f.num_filler_beats, (int)f.constants.table.size(),
                            (int)dev[0].offset_table.size(), (int)dev[1].offset_table.size(), lut.size, dev[0].offset_bits};
    fwrite(scalars, sizeof(int), 8, file);
    const float floats[2] = {inv_gamma, inv_lut_step};
    fwrite(floats, sizeof(float), 2, file);
    fwrite(&step_sc, sizeof step_sc, 1, file);
    fwrite(&combine_sc, sizeof combine_sc, 1, file);
    put(file, chunks); put(file, dev[0].group_ends); put(file, records); put(file, macro_beats); put(file, macro_offsets);
    put(file, offset_table); put(file, lut.table); put(file, f.fused.owners); put(file, f.fused.ops); put(file, f.movable_mask);
    put(file, f.constants.words); put(file, f.constants.table); put(file, borrowed);
    for (int a = 0; a < 2; a++) put(file, force[a]);
    for (const Buffers* b : {&cur, &next}) for (auto* arrays : {b->node, b->probe, b->grad}) for (int a = 0; a < 2; a++) put(file, arrays[a]);
    put(file, inv_precond);
    fwrite(norms, sizeof(float), NUM_NORMS, file);

    auto launch = [&](int first_phase) {
        top(first_phase, NUM_PHASES, f.ch.num_chunks, chunks.data(), dev[0].group_ends.data(), records.data(), records.data(),
            macro_beats.data(), macro_offsets.data(), offset_table.data(), scalars[4], scalars[5], lut.table.data(), lut.size,
            dev[0].offset_bits, inv_gamma, inv_lut_step, hpwl, f.fused.owners.data(), f.fused.ops.data(), (int)f.filler_beat_offset,
            (int)f.num_filler_beats, f.movable_mask.data(), force[0].data(), force[1].data(),
            cur.node[0].data(), cur.node[1].data(), cur.probe[0].data(), cur.probe[1].data(), cur.grad[0].data(), cur.grad[1].data(),
            next.node[0].data(), next.node[1].data(), next.probe[0].data(), next.probe[1].data(), next.grad[0].data(), next.grad[1].data(),
            next.grad[0].data(), next.grad[1].data(), inv_precond.data(), f.constants.words.data(), f.constants.table.data(),
            (int)f.constants.table.size(), step_sc, combine_sc, norms);
    };
    launch(PHASE_COMBINE_X);
    for (int a = 0; a < 2; a++) put(file, next.grad[a]);
    fwrite(norms, sizeof(float), NUM_NORMS, file);
    for (int a = 0; a < 2; a++) { std::swap(cur.node[a], next.node[a]); std::swap(cur.probe[a], next.probe[a]); std::swap(cur.grad[a], next.grad[a]); }
    launch(PHASE_STEP);
    for (auto* arrays : {next.node, next.probe, next.grad}) for (int a = 0; a < 2; a++) put(file, arrays[a]);
    put(file, inv_precond);
    fwrite(norms, sizeof(float), NUM_NORMS, file);
    fwrite(hpwl, sizeof(int64_t), 2, file);
    fclose(file);

    long most = 0;
    for (long n : {(long)chunks.size(), (long)records.size(), (long)macro_beats.size(), (long)f.fused.ops.size(), (long)(f.num_slots / LANES),
                   (long)(offset_table.size() + lut.table.size() + dev[0].group_ends.size())}) most = std::max(most, n);
    printf("%d chunks, %ld slot beats, %zu record beats (both axes), %zu borrowed; largest buffer %ld elements; "
           "HPWL %lld %lld; STEP's step %.9e\n", f.ch.num_chunks, f.num_slots / LANES, records.size(), borrowed.size(), most,
           (long long)hpwl[0], (long long)hpwl[1], norms[NORM_STEP_LENGTH]);
    return 0;
}
