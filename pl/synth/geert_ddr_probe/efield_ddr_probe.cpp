// efield_ddr_probe.cpp -- efield_CU's DDR traffic (pl/src/modules/efield_CU.hpp at 4f4fab1, the tiled layout) with
// everything else removed: the same 6 passes and regions, the same two m_axi ports and pragmas (efield_CU_top.cpp),
// each band read as one 2,048-beat burst and written as 32 tiles of 64 beats. No AIE, no unpacking, no arithmetic.
// Its time is efield_CU's DDR floor: the card's 3.19 ms minus this is what the PL datapath and the AIE add (#45).
// Same enable bits and read check as ddr_probe.cpp, which it shares an xclbin with. Meow.

#include <ap_int.h>
#include <hls_stream.h>

typedef ap_uint<512> ddr;

namespace efield_probe {

constexpr unsigned MATRIX_BEATS = 1024 * 1024 / 16;
constexpr unsigned NUM_BANDS = 32, BAND_BEATS = 2048, TILES = 32, TILE_BEATS = 64;
constexpr int NUM_PASSES = 6;
// pass_spec (efield_CU.hpp): RHO = 0, SCRATCH = 1, EX = 2, EY = 3. Meow.
constexpr unsigned PASS_SRC[NUM_PASSES] = {0, 1, 3, 1, 3, 1};
constexpr unsigned PASS_DST[NUM_PASSES] = {1, 3, 1, 2, 1, 3};

// read_band_from_DDR, for every band of the pass. Meow.
void read_pass(const ddr* field_rd, unsigned src, bool enable, hls::stream<ddr>& out) {
    ddr acc = 0;
    if (enable)
        for (unsigned tr = 0; tr < NUM_BANDS; tr++) {
        READ_BEATS:
            for (unsigned i = 0; i < BAND_BEATS; i++) {
#pragma HLS PIPELINE II=1
                acc ^= field_rd[src + tr * BAND_BEATS + i];
            }
        }
    out.write(acc);
}

// write_band_to_DDR, for every band: tile (t, tr) at band t's slot tr, 64 beats. Meow.
void write_pass(ddr* field_wr, unsigned dst, bool enable) {
    if (!enable) return;
    for (unsigned tr = 0; tr < NUM_BANDS; tr++)
        for (unsigned t = 0; t < TILES; t++) {
        WRITE_BEATS:
            for (unsigned i = 0; i < TILE_BEATS; i++) {
#pragma HLS PIPELINE II=1
                field_wr[dst + t * BAND_BEATS + tr * TILE_BEATS + i] = ddr(tr * TILES + t + i);
            }
        }
}

void collect(hls::stream<ddr>& in, ddr* sink, int pass) { sink[pass] = in.read(); }

void probe_pass(const ddr* field_rd, ddr* field_wr, ddr* sink, int pass, bool reads, bool writes) {
#pragma HLS INLINE off
#pragma HLS DATAFLOW
    hls::stream<ddr> acc;
    read_pass(field_rd, PASS_SRC[pass] * MATRIX_BEATS, reads, acc);
    write_pass(field_wr, PASS_DST[pass] * MATRIX_BEATS, writes);
    collect(acc, sink, pass);
}

} // namespace efield_probe

extern "C" void efield_ddr_probe(const ddr* field_rd, ddr* field_wr, ddr* sink, int enable) {
#pragma HLS INTERFACE m_axi port=field_rd bundle=gmem0 offset=slave depth=262144 max_read_burst_length=64 num_read_outstanding=16
#pragma HLS INTERFACE m_axi port=field_wr bundle=gmem1 offset=slave depth=262144 max_write_burst_length=64 num_write_outstanding=32
#pragma HLS INTERFACE m_axi port=sink bundle=gmem2
    const bool reads = enable & 1, writes = enable & 2;
PASSES:
    for (int pass = 0; pass < efield_probe::NUM_PASSES; pass++)
        efield_probe::probe_pass(field_rd, field_wr, sink, pass, reads, writes);
}
