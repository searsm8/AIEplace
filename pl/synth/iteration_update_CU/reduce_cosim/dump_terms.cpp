// Writes norm_terms.bin for reduce_tb.cpp: every beat's grad, gwl and gden lane terms from one COMBINE on the
// co-sim fixture, then the C module's three norms. The terms come from a copy of iteration_update_CU.hpp with one
// logging line before the three add_beat calls (after them, lane_tree has summed the terms in place) (reduce_cosim.tcl's recipe makes it). Meow.

#include <cstdio>
static FILE* term_log = nullptr;

#define main iteration_update_test_main
#include "iteration_update_CU_test.cpp"
#undef main

int main(int argc, char** argv) {
    fixture::SyntheticSpec spec;
    spec.max_large_degree = pinrec::MAX_LARGE_NET_DEGREE;
    packer::Netlist nl = fixture::build_synthetic(20260922u, spec);
    fixture::add_large_net_cases(nl);
    const Fixture f = make_fixture(nl, 3600, 1, 200, 77u);
    term_log = fopen(argv[1], "wb");
    const DeviceOut combined = run_device(f, UPDATE_COMBINE, f.fused.owners, f.fused.ops);
    fwrite(combined.norms, sizeof(float), 3, term_log);
    printf("terms written, %ld bytes; C norms (x) %.9g %.9g %.9g\n", ftell(term_log), combined.norms[0], combined.norms[1], combined.norms[2]);
    fclose(term_log);
    return 0;
}
