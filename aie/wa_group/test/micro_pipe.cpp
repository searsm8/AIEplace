// micro_pipe.cpp -- compile-only probes of which loop shapes chess software-pipelines on AIE1
// (test/micro_pipe.sh). Not part of the kernel; kept as the record of what was tried. Meow.
#include <adf.h>
#include "aie_api/aie.hpp"

// A: the gradient loop as in the kernel: 3 loads, ~10 fp ops, 1 store, 7 vector invariants
void probe_a(const v8float* __restrict x, const v8float* __restrict ap, const v8float* __restrict am, v8float* __restrict out,
             int n, v8float ig, v8float bp, v8float bm, v8float ibp, v8float ibm, v8float ncp, v8float cmg) {
    const v8float ones = aie::broadcast<float, 8>(1.0f);
    for (int v = 0; v < n; v++) chess_loop_range(4, 16) chess_prepare_for_pipelining {
        const v8float xg = fpmul(x[v], ig);
        const v8float plus = fpmul(fpmac(ncp, fpadd(ones, xg), bp), fpmul(ap[v], ibp));
        const v8float mf = fpmac(cmg, fpsub(ones, xg), bm);
        out[v] = fpmsc(plus, mf, fpmul(am[v], ibm));
    }
}

// B: the same with the invariants coming from memory each iteration (as the small-block pass reads its group terms)
void probe_b(const v8float* __restrict x, const v8float* __restrict ap, const v8float* __restrict am, v8float* __restrict out,
             int n, const v8float* __restrict terms) {
    const v8float ones = aie::broadcast<float, 8>(1.0f);
    for (int v = 0; v < n; v++) chess_loop_range(4, 16) chess_prepare_for_pipelining {
        const v8float xg = fpmul(x[v], terms[0]);
        const v8float plus = fpmul(fpmac(terms[5], fpadd(ones, xg), terms[1]), fpmul(ap[v], terms[3]));
        const v8float mf = fpmac(terms[6], fpsub(ones, xg), terms[2]);
        out[v] = fpmsc(plus, mf, fpmul(am[v], terms[4]));
    }
}

// C: a tiny elementwise loop (2 loads, 1 fpmul, 1 store): does any fp loop pipeline?
void probe_c(const v8float* __restrict x, const v8float* __restrict y, v8float* __restrict out, int n) {
    for (int v = 0; v < n; v++) chess_loop_range(4, 16) chess_prepare_for_pipelining
        out[v] = fpmul(x[v], y[v]);
}

// D: C through the aie API (aie::mul -> accum -> to_vector)
void probe_d(const float* __restrict x, const float* __restrict y, float* __restrict out, int n) {
    for (int v = 0; v < n; v++) chess_loop_range(4, 16) chess_prepare_for_pipelining {
        aie::store_v(out + 8 * v, aie::mul(aie::load_v<8>(x + 8 * v), aie::load_v<8>(y + 8 * v)).to_vector<float>());
    }
}

// E: C with a longer chain (5 dependent fp ops)
void probe_e(const v8float* __restrict x, v8float* __restrict out, int n, v8float k) {
    for (int v = 0; v < n; v++) chess_loop_range(4, 16) chess_prepare_for_pipelining
        out[v] = fpmul(fpadd(fpmul(fpadd(fpmul(x[v], k), k), k), k), k);
}

// A kernel that calls every probe, so aiecompiler builds them (micro_graph.cpp). Meow.
void micro_kernel2(int n);
void micro_kernel3(int n);
alignas(32) static v8float buf_x[16], buf_a[16], buf_b[16], buf_o[16], terms[8];
void micro_kernel(input_stream<int32>* __restrict in, output_stream<int32>* __restrict out) {
    const int n = readincr(in);
    const v8float k = aie::broadcast<float, 8>(1.5f);
    probe_a(buf_x, buf_a, buf_b, buf_o, n, k, k, k, k, k, k, k);
    probe_b(buf_x, buf_a, buf_b, buf_o, n, terms);
    probe_c(buf_x, buf_a, buf_o, n);
    probe_d((const float*)buf_x, (const float*)buf_a, (float*)buf_o, n);
    probe_e(buf_x, buf_o, n, k);
    micro_kernel2(n);
    micro_kernel3(n);
    writeincr(out, (int32)ext_elem(buf_o[0], 0));
}

// F, G: A and E unrolled by 4 (independent pin-vectors interleaved by the list scheduler)
void probe_f(const v8float* __restrict x, const v8float* __restrict ap, const v8float* __restrict am, v8float* __restrict out,
             int n, v8float ig, v8float bp, v8float bm, v8float ibp, v8float ibm, v8float ncp, v8float cmg) {
    const v8float ones = aie::broadcast<float, 8>(1.0f);
    for (int v = 0; v < n; v++) chess_loop_range(16, 16) chess_unroll_loop(4) {
        const v8float xg = fpmul(x[v], ig);
        const v8float plus = fpmul(fpmac(ncp, fpadd(ones, xg), bp), fpmul(ap[v], ibp));
        const v8float mf = fpmac(cmg, fpsub(ones, xg), bm);
        out[v] = fpmsc(plus, mf, fpmul(am[v], ibm));
    }
}
void probe_g(const v8float* __restrict x, v8float* __restrict out, int n, v8float k) {
    for (int v = 0; v < n; v++) chess_loop_range(16, 16) chess_unroll_loop(4)
        out[v] = fpmul(fpadd(fpmul(fpadd(fpmul(x[v], k), k), k), k), k);
}
void micro_kernel2(int n) {
    const v8float k = aie::broadcast<float, 8>(1.5f);
    probe_f(buf_x, buf_a, buf_b, buf_o, n, k, k, k, k, k, k, k);
    probe_g(buf_x, buf_o, n, k);
}

// H: probe_e's chain with the running value always in the z / accumulator slot and the constant as the
// x (buffer) operand, so no result has to move into ya / yd. I: H unrolled by 4.
void probe_h(const v8float* __restrict x, v8float* __restrict out, int n, v8float k) {
    for (int v = 0; v < n; v++) chess_loop_range(4, 16) chess_prepare_for_pipelining
        out[v] = fpmul(k, fpadd(fpmul(k, fpadd(fpmul(k, x[v]), k)), k));
}
void probe_i(const v8float* __restrict x, v8float* __restrict out, int n, v8float k) {
    for (int v = 0; v < n; v++) chess_loop_range(16, 16) chess_unroll_loop(4)
        out[v] = fpmul(k, fpadd(fpmul(k, fpadd(fpmul(k, x[v]), k)), k));
}
void micro_kernel3(int n) {
    const v8float k = aie::broadcast<float, 8>(1.5f);
    probe_h(buf_x, buf_o, n, k);
    probe_i(buf_x, buf_o, n, k);
}
