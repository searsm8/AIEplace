// Writes update_vectors.bin for cosim_tb.cpp: tier 1's chunked fixture (K=4, capacity 3600) with both calls'
// outputs from the C module, which tier 1 holds to the golden bit for bit. The TB cannot build this itself: the
// packer needs C++20 and vitis_hls compiles the TB as C++14. Build recipe in cosim.tcl. Meow.

#define main iteration_update_test_main
#include "iteration_update_CU_test.cpp"
#undef main

template <class T>
static void put(FILE* file, const std::vector<T>& values) {
    const long count = (long)values.size();
    fwrite(&count, sizeof count, 1, file);
    fwrite(values.data(), sizeof(T), values.size(), file);
}

int main(int argc, char** argv) {
    fixture::SyntheticSpec spec;
    spec.max_large_degree = pinrec::MAX_LARGE_NET_DEGREE;
    packer::Netlist nl = fixture::build_synthetic(20260922u, spec);
    fixture::add_large_net_cases(nl);
    const Fixture f = make_fixture(nl, 3600, 1, 200, 77u);
    const DeviceOut combined = run_device(f, UPDATE_COMBINE, f.fused.owners, f.fused.ops);
    const DeviceOut stepped = run_device(f, UPDATE_STEP, f.fused.owners, f.fused.ops);

    FILE* file = fopen(argv[1], "wb");
    const int scalars[3] = {f.ch.num_chunks, (int)f.filler_beat_offset, (int)f.num_filler_beats};
    fwrite(scalars, sizeof(int), 3, file);
    fwrite(&f.sc, sizeof f.sc, 1, file);
    put(file, f.dev.desc);
    put(file, f.fused.owners);
    put(file, f.fused.ops);
    put(file, f.movable_mask);
    put(file, f.constants.words);
    put(file, f.constants.table);
    const std::vector<float>* inputs[] = {&f.force[0], &f.force[1], &f.cur_node[0], &f.cur_node[1], &f.cur_probe[0], &f.cur_probe[1],
                                          &f.cur_grad[0], &f.cur_grad[1], &f.next_probe[0], &f.next_probe[1], &f.next_grad[0], &f.next_grad[1],
                                          &f.inv_precond};
    for (const std::vector<float>* input : inputs) put(file, *input);
    const std::vector<float>* expected[] = {&combined.grad[0], &combined.grad[1], &stepped.node[0], &stepped.node[1],
                                            &stepped.probe[0], &stepped.probe[1], &stepped.inv_precond};
    for (const std::vector<float>* output : expected) put(file, *output);
    fwrite(combined.norms, sizeof(float), 4, file);
    fwrite(stepped.norms, sizeof(float), 4, file);
    fclose(file);
    printf("%d chunks, %zu beats, %zu ops, %zu table rows\n", f.ch.num_chunks, f.force[0].size() / LANES, f.fused.ops.size(), f.constants.table.size());
    return 0;
}
