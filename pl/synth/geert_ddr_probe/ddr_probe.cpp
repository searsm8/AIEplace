// ddr_probe.cpp -- Geert's field solve (origin/geert a36dce8, vck5000/pl/src/v4_density_accelerator_96lanes) with
// everything but its DDR traffic removed: the same 8 passes, the same 6 read and 6 write m_axi ports, the same loops,
// II and addresses, no AIE and no arithmetic. If this alone takes ~4.7 ms on the card, DDR access sets his time,
// not his AIE lanes or his PL compute (#45, REPORT_45_field_compare). Reads and writes are not coupled through an
// AIE here, so they overlap at least as well as in his design: this time is a lower bound on his DDR time.
//
// enable: bit 0 runs the reads, bit 1 the writes. Each pass's read workers XOR what they read into sink[pass], so
// the host can check that the reads happened (with writes off, DDR does not change and the XOR is exact). Meow.

#include <ap_int.h>
#include <hls_stream.h>

typedef ap_uint<512> ddr;

namespace {

constexpr unsigned N = 1024;                    // MATRIX_DIMENSION
constexpr unsigned WORDS = 64;                  // DDR_WORDS_PER_MATRIX_DIMENSION
constexpr unsigned REGION = N * N / 16;         // REGION_DDR_WORDS
constexpr unsigned WORKERS = 6;                 // NUM_MM2S_WORKERS, NUM_S2MM_WORKERS
constexpr int NUM_PASSES = 8;

// His DensityState sequence (density_accelerator.cpp): source region, destination region, and whether the pass
// takes his DCT loops (mm2s_dct_tile / s2mm_dct_tile) or his IDCT loops (all other modes). Meow.
constexpr unsigned PASS_SRC[NUM_PASSES] = {0, 1, 2, 1, 2, 1, 2, 1};
constexpr unsigned PASS_DST[NUM_PASSES] = {1, 2, 1, 3, 1, 4, 1, 5};
constexpr bool PASS_DCT[NUM_PASSES] = {true, true, false, false, false, false, false, false};

// mm2s_dct_tile's read: one word a row at a 4 KB stride, II=1; mm2s_idct_tile's: word n and word N-n, II=2. The
// mirror word goes in half-swapped, so reading it twice (as n and as N-n) does not cancel in the XOR. Meow.
template <unsigned W>
void read_worker(const ddr* mem, unsigned base, bool dct, bool enable, hls::stream<ddr>& out) {
    ddr acc = 0;
    if (enable) {
        for (unsigned tile = W; tile < WORDS; tile += WORKERS) {
            if (dct) {
            DCT_READ:
                for (unsigned n = 0; n < N; ++n) {
#pragma HLS PIPELINE II=1
                    const unsigned logical = n < N / 2 ? 2 * n : 2 * N - 1 - 2 * n;
                    acc ^= mem[base + logical * WORDS + tile];
                }
            } else {
            IDCT_READ:
                for (unsigned n = 0; n < N; ++n) {
#pragma HLS PIPELINE II=2
                    acc ^= mem[base + n * WORDS + tile];
                    if (n != 0) {
                        const ddr mirror = mem[base + (N - n) * WORDS + tile];
                        const ddr swapped = (mirror.range(255, 0), mirror.range(511, 256));
                        acc ^= swapped;
                    }
                }
            }
        }
    }
    out.write(acc);
}

// s2mm_dct_tile's write: each cycle one word to row tile*16 + (n & 15), column block (n >> 4) - 1, then a 16-word
// drain; s2mm_idct_tile's: a 1024-cycle receive (here a local fill, at his pace), then 16 rows of 64 consecutive
// words. Meow.
template <unsigned W>
void write_worker(ddr* mem, unsigned base, bool dct, bool enable) {
    if (!enable) return;
    for (unsigned tile = W; tile < WORDS; tile += WORKERS) {
        if (dct) {
        DCT_WRITE:
            for (unsigned n = 0; n < N; ++n) {
#pragma HLS PIPELINE II=1
                const unsigned slot = n & 15, block = n >> 4;
                if (block != 0) mem[base + (tile * 16 + slot) * WORDS + block - 1] = ddr(n);
            }
        DCT_DRAIN:
            for (unsigned lane = 0; lane < 16; ++lane) {
#pragma HLS PIPELINE II=1
                mem[base + (tile * 16 + lane) * WORDS + WORDS - 1] = ddr(lane);
            }
        } else {
            unsigned received[WORDS];
        IDCT_RECEIVE:
            for (unsigned n = 0; n < N; ++n) {
#pragma HLS PIPELINE II=1
                received[n % WORDS] = n;
            }
        IDCT_WRITE_LANE:
            for (unsigned lane = 0; lane < 16; ++lane) {
            IDCT_WRITE_BLOCK:
                for (unsigned block = 0; block < WORDS; ++block) {
#pragma HLS PIPELINE II=1
                    mem[base + (tile * 16 + lane) * WORDS + block] = ddr(received[block] + lane);
                }
            }
        }
    }
}

void collect(hls::stream<ddr>& a0, hls::stream<ddr>& a1, hls::stream<ddr>& a2, hls::stream<ddr>& a3,
             hls::stream<ddr>& a4, hls::stream<ddr>& a5, ddr* sink, int pass) {
    sink[pass] = a0.read() ^ a1.read() ^ a2.read() ^ a3.read() ^ a4.read() ^ a5.read();
}

void probe_pass(const ddr* r0, const ddr* r1, const ddr* r2, const ddr* r3, const ddr* r4, const ddr* r5,
                ddr* w0, ddr* w1, ddr* w2, ddr* w3, ddr* w4, ddr* w5, ddr* sink, int pass, bool reads, bool writes) {
#pragma HLS INLINE off
#pragma HLS DATAFLOW
    const unsigned src = PASS_SRC[pass] * REGION, dst = PASS_DST[pass] * REGION;
    const bool dct = PASS_DCT[pass];
    hls::stream<ddr> x0, x1, x2, x3, x4, x5;
    read_worker<0>(r0, src, dct, reads, x0);
    read_worker<1>(r1, src, dct, reads, x1);
    read_worker<2>(r2, src, dct, reads, x2);
    read_worker<3>(r3, src, dct, reads, x3);
    read_worker<4>(r4, src, dct, reads, x4);
    read_worker<5>(r5, src, dct, reads, x5);
    write_worker<0>(w0, dst, dct, writes);
    write_worker<1>(w1, dst, dct, writes);
    write_worker<2>(w2, dst, dct, writes);
    write_worker<3>(w3, dst, dct, writes);
    write_worker<4>(w4, dst, dct, writes);
    write_worker<5>(w5, dst, dct, writes);
    collect(x0, x1, x2, x3, x4, x5, sink, pass);
}

} // namespace

extern "C" void ddr_probe(const ddr* mem_read0, const ddr* mem_read1, const ddr* mem_read2, const ddr* mem_read3,
                          const ddr* mem_read4, const ddr* mem_read5, ddr* mem_write0, ddr* mem_write1,
                          ddr* mem_write2, ddr* mem_write3, ddr* mem_write4, ddr* mem_write5, ddr* sink, int enable) {
// His interface pragmas, port for port (density_accelerator.cpp): one bundle each, HLS's default burst and
// outstanding settings. Meow.
#pragma HLS INTERFACE m_axi port=mem_read0  bundle=gmem_r0
#pragma HLS INTERFACE m_axi port=mem_read1  bundle=gmem_r1
#pragma HLS INTERFACE m_axi port=mem_read2  bundle=gmem_r2
#pragma HLS INTERFACE m_axi port=mem_read3  bundle=gmem_r3
#pragma HLS INTERFACE m_axi port=mem_read4  bundle=gmem_r4
#pragma HLS INTERFACE m_axi port=mem_read5  bundle=gmem_r5
#pragma HLS INTERFACE m_axi port=mem_write0 bundle=gmem_w0
#pragma HLS INTERFACE m_axi port=mem_write1 bundle=gmem_w1
#pragma HLS INTERFACE m_axi port=mem_write2 bundle=gmem_w2
#pragma HLS INTERFACE m_axi port=mem_write3 bundle=gmem_w3
#pragma HLS INTERFACE m_axi port=mem_write4 bundle=gmem_w4
#pragma HLS INTERFACE m_axi port=mem_write5 bundle=gmem_w5
#pragma HLS INTERFACE m_axi port=sink       bundle=gmem_sink
    const bool reads = enable & 1, writes = enable & 2;
PASSES:
    for (int pass = 0; pass < NUM_PASSES; pass++)
        probe_pass(mem_read0, mem_read1, mem_read2, mem_read3, mem_read4, mem_read5, mem_write0, mem_write1,
                   mem_write2, mem_write3, mem_write4, mem_write5, sink, pass, reads, writes);
}
