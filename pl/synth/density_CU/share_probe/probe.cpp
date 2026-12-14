// probe.cpp -- does Vitis HLS build ONE instance of a DATAFLOW function called from both branches of a mode
// switch (and twice in one branch)? The premise of sharing density's front end between deposit and gather. Meow.
#include <hls_stream.h>

static void produce(int mode, const int* in, int n, hls::stream<int>& a_out, hls::stream<int>& b_out) {
    for (int i = 0; i < n; i++) {
#pragma HLS PIPELINE II=1
        const int v = in[i] * in[i] + 3;
        if (mode == 0) a_out.write(v); else b_out.write(v);
    }
    a_out.write(-1);
    b_out.write(-1);
}
static void sink(hls::stream<int>& s, int* out) {
    int sum = 0;
    for (;;) {
#pragma HLS PIPELINE II=1
        const int v = s.read();
        if (v < 0) break;
        sum += v;
    }
    *out += sum;
}
static void region(int mode, const int* in, int n, int* a, int* b) {
#pragma HLS DATAFLOW
    hls::stream<int> a_FIFO, b_FIFO;
    produce(mode, in, n, a_FIFO, b_FIFO);
    sink(a_FIFO, a);
    sink(b_FIFO, b);
}
extern "C" void probe_top(int mode, const int* in, int n, int* a, int* b) {
#pragma HLS INTERFACE m_axi port=in bundle=gmem0
#pragma HLS INTERFACE m_axi port=a bundle=gmem1
#pragma HLS INTERFACE m_axi port=b bundle=gmem2
#pragma HLS ALLOCATION function instances=region limit=1
    if (mode == 0) {
        region(0, in, n, a, b);
        region(0, in + n, n, a, b);
    } else {
        region(1, in, n, a, b);
    }
}
