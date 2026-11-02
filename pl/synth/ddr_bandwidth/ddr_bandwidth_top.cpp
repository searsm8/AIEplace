// ddr_bandwidth_top -- measures sustained DDR bandwidth at the CUs' port shape: 512-bit m_axi at the
// default burst length, one bundle per sequential stream. 13 read and 5 write ports, STEP's mix; COMBINE's
// is the subset 11 + 2. Every enabled port runs flat out and independently, so a run's time is its slowest
// port's. Read checksums prove the data crossed the port. Driven by host/sw_flat/test/ddr_bandwidth_xrt.cpp. Meow.

#include <ap_int.h>
#include <hls_stream.h>

typedef ap_uint<512> Beat;
typedef ap_uint<32>  Word;

static void read_port(const Beat* mem_DDR, int beats, hls::stream<Word>& checksum) {
    Word running = 0;
read_beats:
    for (int i = 0; i < beats; i++) {
#pragma HLS PIPELINE II=1
        const Beat in = mem_DDR[i];
        running ^= in.range(31, 0);
    }
    checksum.write(running);
}

static void write_port(Beat* mem_DDR, int beats, int port) {
write_beats:
    for (int i = 0; i < beats; i++) {
#pragma HLS PIPELINE II=1
        Beat out = 0;
        out.range(31, 0) = Word(i) ^ (Word(port) << 24);
        mem_DDR[i] = out;
    }
}

static void write_checksums(hls::stream<Word> checksum[13], ap_uint<32>* checksums_DDR) {
write_sums:
    for (int p = 0; p < 13; p++) {
#pragma HLS PIPELINE II=1
        checksums_DDR[p] = checksum[p].read();
    }
}

static void run_ports(const Beat* r0, const Beat* r1, const Beat* r2, const Beat* r3, const Beat* r4, const Beat* r5, const Beat* r6,
                      const Beat* r7, const Beat* r8, const Beat* r9, const Beat* r10, const Beat* r11, const Beat* r12,
                      Beat* w0, Beat* w1, Beat* w2, Beat* w3, Beat* w4, ap_uint<32>* checksums_DDR,
                      int n0, int n1, int n2, int n3, int n4, int n5, int n6, int n7, int n8, int n9, int n10, int n11, int n12,
                      int m0, int m1, int m2, int m3, int m4) {
#pragma HLS DATAFLOW
    hls::stream<Word> checksum[13];
#pragma HLS STREAM variable=checksum depth=2
    read_port(r0, n0, checksum[0]);
    read_port(r1, n1, checksum[1]);
    read_port(r2, n2, checksum[2]);
    read_port(r3, n3, checksum[3]);
    read_port(r4, n4, checksum[4]);
    read_port(r5, n5, checksum[5]);
    read_port(r6, n6, checksum[6]);
    read_port(r7, n7, checksum[7]);
    read_port(r8, n8, checksum[8]);
    read_port(r9, n9, checksum[9]);
    read_port(r10, n10, checksum[10]);
    read_port(r11, n11, checksum[11]);
    read_port(r12, n12, checksum[12]);
    write_port(w0, m0, 0);
    write_port(w1, m1, 1);
    write_port(w2, m2, 2);
    write_port(w3, m3, 3);
    write_port(w4, m4, 4);
    write_checksums(checksum, checksums_DDR);
}

extern "C" void ddr_bandwidth_top(const Beat* r0, const Beat* r1, const Beat* r2, const Beat* r3, const Beat* r4, const Beat* r5, const Beat* r6,
                                  const Beat* r7, const Beat* r8, const Beat* r9, const Beat* r10, const Beat* r11, const Beat* r12,
                                  Beat* w0, Beat* w1, Beat* w2, Beat* w3, Beat* w4, ap_uint<32>* checksums_DDR,
                                  int beats, int num_reads, int num_writes) {
#pragma HLS INTERFACE m_axi port=r0  bundle=gmem0  offset=slave
#pragma HLS INTERFACE m_axi port=r1  bundle=gmem1  offset=slave
#pragma HLS INTERFACE m_axi port=r2  bundle=gmem2  offset=slave
#pragma HLS INTERFACE m_axi port=r3  bundle=gmem3  offset=slave
#pragma HLS INTERFACE m_axi port=r4  bundle=gmem4  offset=slave
#pragma HLS INTERFACE m_axi port=r5  bundle=gmem5  offset=slave
#pragma HLS INTERFACE m_axi port=r6  bundle=gmem6  offset=slave
#pragma HLS INTERFACE m_axi port=r7  bundle=gmem7  offset=slave
#pragma HLS INTERFACE m_axi port=r8  bundle=gmem8  offset=slave
#pragma HLS INTERFACE m_axi port=r9  bundle=gmem9  offset=slave
#pragma HLS INTERFACE m_axi port=r10 bundle=gmem10 offset=slave
#pragma HLS INTERFACE m_axi port=r11 bundle=gmem11 offset=slave
#pragma HLS INTERFACE m_axi port=r12 bundle=gmem12 offset=slave
#pragma HLS INTERFACE m_axi port=w0  bundle=gmem13 offset=slave
#pragma HLS INTERFACE m_axi port=w1  bundle=gmem14 offset=slave
#pragma HLS INTERFACE m_axi port=w2  bundle=gmem15 offset=slave
#pragma HLS INTERFACE m_axi port=w3  bundle=gmem16 offset=slave
#pragma HLS INTERFACE m_axi port=w4  bundle=gmem17 offset=slave
#pragma HLS INTERFACE m_axi port=checksums_DDR bundle=gmem18 offset=slave
    const auto reads = [&](int p) { return p < num_reads ? beats : 0; };
    const auto writes = [&](int p) { return p < num_writes ? beats : 0; };
    run_ports(r0, r1, r2, r3, r4, r5, r6, r7, r8, r9, r10, r11, r12, w0, w1, w2, w3, w4, checksums_DDR,
              reads(0), reads(1), reads(2), reads(3), reads(4), reads(5), reads(6), reads(7), reads(8), reads(9), reads(10), reads(11), reads(12),
              writes(0), writes(1), writes(2), writes(3), writes(4));
}
