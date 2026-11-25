// efield_ddr_probe2.cpp -- efield_CU's DDR traffic at 5a0f79a (pl/src/modules/efield_CU.hpp) with everything else
// removed, on one or two port pairs, to find why the second pair costs ~0.4 ms of stalls on the card (#45):
//   reads   per band a DATAFLOW of two read processes (band halves, 1,024-beat bursts) into depth-4 FIFOs and a consumer,
//           as send_pass -> read_band_from_DDR x2 -> unpack_band
//   writes  per band one II=1 loop of 32 64-beat tiles, hls::burst_maxi, responses 8 tiles late, as write_band_to_DDR
// enable bits:
//   1 reads, 2 writes
//   4 two port pairs (band halves on rd0 / rd1, alternate tiles on wr0 / wr1); else everything on rd0 and wr0
//   8 lockstep reads: one consumer takes a beat a cycle alternately from each half's FIFO, as unpack_band, so a pause
//     on either port stalls both. Else free: one consumer per half at II=2, the same beat a cycle in total, uncoupled.
// No AIE, no arithmetic. Meow.

#include <ap_int.h>
#include <hls_burst_maxi.h>
#include <hls_stream.h>

typedef ap_uint<512> ddr;

// Bursts in flight per port; build.sh sets them (RD_OUTSTANDING / WR_OUTSTANDING) to test smaller port buffers. Meow.
#ifndef PROBE_RD_OUTSTANDING
#define PROBE_RD_OUTSTANDING 16
#endif
#ifndef PROBE_WR_OUTSTANDING
#define PROBE_WR_OUTSTANDING 32
#endif

namespace efield_probe2 {

constexpr unsigned MATRIX_BEATS = 1024 * 1024 / 16;
constexpr unsigned NUM_BANDS = 32, BAND_BEATS = 2048, TILES = 32, TILE_BEATS = 64;
constexpr int NUM_PASSES = 6;
constexpr int RESPONSE_LAG_TILES = 8;
// pass_spec (efield_CU.hpp): RHO = 0, SCRATCH = 1, EX = 2, EY = 3. Meow.
constexpr unsigned PASS_SRC[NUM_PASSES] = {0, 1, 3, 1, 3, 1};
constexpr unsigned PASS_DST[NUM_PASSES] = {1, 3, 1, 2, 1, 3};

// read_band_from_DDR: one contiguous burst of `beats` beats. Meow.
static void read_half(const ddr* field_rd, unsigned first_beat, unsigned beats, hls::stream<ddr>& out) {
READ_BEATS:
    for (unsigned i = 0; i < beats; i++) {
#pragma HLS PIPELINE II=1
        out.write(field_rd[first_beat + i]);
    }
}

// unpack_band's consumption order. One port: the lo FIFO holds the whole band. Meow.
static void consume_lockstep(hls::stream<ddr>& lo, hls::stream<ddr>& hi, bool two_ports, ddr& acc) {
    ddr x = 0;
CONSUME:
    for (unsigned k = 0; k < BAND_BEATS; k++) {
#pragma HLS PIPELINE II=1
        x ^= (two_ports && (k & 1)) ? hi.read() : lo.read();
    }
    acc = x;
}

static void consume_free(hls::stream<ddr>& in, unsigned beats, ddr& acc) {
    ddr x = 0;
CONSUME:
    for (unsigned k = 0; k < beats; k++) {
#pragma HLS PIPELINE II=2
        x ^= in.read();
    }
    acc = x;
}

// Two band readers, not one with a branch: a DATAFLOW region with conditionally called processes is not a dataflow.
// Meow.
static void read_band_lockstep(const ddr* field_rd0, const ddr* field_rd1, unsigned band, bool two_ports, ddr& acc) {
#pragma HLS INLINE off
#pragma HLS DATAFLOW
    hls::stream<ddr> lo("lo"), hi("hi");
#pragma HLS STREAM variable=lo depth=4
#pragma HLS STREAM variable=hi depth=4
    const unsigned half = BAND_BEATS / 2;
    read_half(field_rd0, band, two_ports ? half : BAND_BEATS, lo);
    read_half(field_rd1, band + half, two_ports ? half : 0, hi);
    consume_lockstep(lo, hi, two_ports, acc);
}

static void read_band_free(const ddr* field_rd0, const ddr* field_rd1, unsigned band, bool two_ports, ddr& acc_lo,
                           ddr& acc_hi) {
#pragma HLS INLINE off
#pragma HLS DATAFLOW
    hls::stream<ddr> lo("lo"), hi("hi");
#pragma HLS STREAM variable=lo depth=4
#pragma HLS STREAM variable=hi depth=4
    const unsigned half = BAND_BEATS / 2;
    read_half(field_rd0, band, two_ports ? half : BAND_BEATS, lo);
    read_half(field_rd1, band + half, two_ports ? half : 0, hi);
    consume_free(lo, two_ports ? half : BAND_BEATS, acc_lo);
    consume_free(hi, two_ports ? half : 0, acc_hi);
}

static void read_pass(const ddr* field_rd0, const ddr* field_rd1, unsigned src, bool enable, bool two_ports,
                      bool lockstep, hls::stream<ddr>& out) {
    ddr acc = 0;
    if (enable)
        for (unsigned tr = 0; tr < NUM_BANDS; tr++) {
            ddr acc_lo = 0, acc_hi = 0;
            if (lockstep) read_band_lockstep(field_rd0, field_rd1, src + tr * BAND_BEATS, two_ports, acc_lo);
            else          read_band_free(field_rd0, field_rd1, src + tr * BAND_BEATS, two_ports, acc_lo, acc_hi);
            acc ^= acc_lo ^ acc_hi;
        }
    out.write(acc);
}

// write_band_to_DDR: tile (t, tr) at band t's slot tr. One port: every tile on wr0, responses still 8 tiles late. Meow.
static void write_band(hls::burst_maxi<ddr> field_wr0, hls::burst_maxi<ddr> field_wr1, unsigned dst, unsigned tr,
                       bool two_ports) {
WRITE_BEATS:
    for (unsigned k = 0; k < BAND_BEATS; k++) {
#pragma HLS PIPELINE II=1
        const unsigned t = k / TILE_BEATS, i = k % TILE_BEATS;
        const bool on_wr1 = two_ports && (t & 1);
        if (i == 0) {
            const unsigned tile_beat = dst + t * BAND_BEATS + tr * TILE_BEATS;
            if (on_wr1) field_wr1.write_request(tile_beat, TILE_BEATS);
            else        field_wr0.write_request(tile_beat, TILE_BEATS);
        }
        const ddr out = ddr(tr * TILES + t + i);
        if (on_wr1) field_wr1.write(out);
        else        field_wr0.write(out);
        if (i == TILE_BEATS - 1 && t >= RESPONSE_LAG_TILES) {
            if (on_wr1) field_wr1.write_response();
            else        field_wr0.write_response();
        }
    }
DRAIN:
    for (int n = 0; n < RESPONSE_LAG_TILES; n++) {
        if (two_ports && (n & 1)) field_wr1.write_response();
        else                      field_wr0.write_response();
    }
}

static void write_pass(hls::burst_maxi<ddr> field_wr0, hls::burst_maxi<ddr> field_wr1, unsigned dst, bool enable,
                       bool two_ports) {
    if (!enable) return;
    for (unsigned tr = 0; tr < NUM_BANDS; tr++) write_band(field_wr0, field_wr1, dst, tr, two_ports);
}

static void collect(hls::stream<ddr>& in, ddr* sink, int pass) { sink[pass] = in.read(); }

static void probe_pass(const ddr* field_rd0, const ddr* field_rd1, hls::burst_maxi<ddr> field_wr0,
                       hls::burst_maxi<ddr> field_wr1, ddr* sink, int pass, bool reads, bool writes, bool two_ports,
                       bool lockstep) {
#pragma HLS INLINE off
#pragma HLS DATAFLOW
    hls::stream<ddr> acc;
    read_pass(field_rd0, field_rd1, PASS_SRC[pass] * MATRIX_BEATS, reads, two_ports, lockstep, acc);
    write_pass(field_wr0, field_wr1, PASS_DST[pass] * MATRIX_BEATS, writes, two_ports);
    collect(acc, sink, pass);
}

} // namespace efield_probe2

// Ports and pragmas as efield_CU_top.cpp at 5a0f79a. Meow.
extern "C" void efield_ddr_probe2(const ddr* field_rd0, const ddr* field_rd1, hls::burst_maxi<ddr> field_wr0,
                                  hls::burst_maxi<ddr> field_wr1, ddr* sink, int enable) {
#pragma HLS INTERFACE m_axi port=field_rd0 bundle=gmem0 offset=slave depth=262144 max_read_burst_length=64 num_read_outstanding=PROBE_RD_OUTSTANDING
#pragma HLS INTERFACE m_axi port=field_wr0 bundle=gmem1 offset=slave depth=262144 max_write_burst_length=64 num_write_outstanding=PROBE_WR_OUTSTANDING
#pragma HLS INTERFACE m_axi port=field_rd1 bundle=gmem2 offset=slave depth=262144 max_read_burst_length=64 num_read_outstanding=PROBE_RD_OUTSTANDING
#pragma HLS INTERFACE m_axi port=field_wr1 bundle=gmem3 offset=slave depth=262144 max_write_burst_length=64 num_write_outstanding=PROBE_WR_OUTSTANDING
#pragma HLS INTERFACE m_axi port=sink bundle=gmem4
    const bool reads = enable & 1, writes = enable & 2, two_ports = enable & 4, lockstep = enable & 8;
PASSES:
    for (int pass = 0; pass < efield_probe2::NUM_PASSES; pass++)
        efield_probe2::probe_pass(field_rd0, field_rd1, field_wr0, field_wr1, sink, pass, reads, writes, two_ports,
                                  lockstep);
}
