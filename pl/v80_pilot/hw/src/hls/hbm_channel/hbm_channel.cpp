// One HBM channel of the V80 bandwidth pilot: the VCK5000's ddr_bandwidth_top read_port/write_port
// (pl/synth/ddr_bandwidth/ddr_bandwidth_top.cpp), with each m_axi pointer replaced by the Coyote card
// stream that the shell fills from (or drains into) HBM. Coyote gives a vFPGA no AXI4-MM master, so the
// address side moves to the host's LOCAL_READ / LOCAL_WRITE requests and only the data side stays here.
// vfpga_top.svh instantiates one per channel. Meow.

#include <ap_axi_sdata.h>
#include <ap_int.h>
#include <hls_stream.h>

typedef ap_axiu<512, 0, 0, 0> CardBeat;
typedef ap_uint<32> Word;

static void read_port(hls::stream<CardBeat>& card_in, ap_uint<32> beats, Word* checksum) {
    Word running = 0;
read_beats:
    for (ap_uint<32> i = 0; i < beats; i++) {
#pragma HLS PIPELINE II=1
        const CardBeat in = card_in.read();
        running ^= in.data.range(31, 0);
    }
    *checksum = running;
}

// tlast closes each host LOCAL_WRITE request (at most 128 MB, Coyote's MAX_TRANSFER_SIZE). Meow.
static void write_port(hls::stream<CardBeat>& card_out, ap_uint<32> beats, ap_uint<32> chunk_beats, ap_uint<8> port) {
    ap_uint<32> in_chunk = 0;
write_beats:
    for (ap_uint<32> i = 0; i < beats; i++) {
#pragma HLS PIPELINE II=1
        CardBeat out;
        out.data = 0;
        out.data.range(31, 0) = Word(i) ^ (Word(port) << 24);
        out.keep = -1;
        out.strb = -1;
        out.last = (in_chunk == chunk_beats - 1) || (i == beats - 1);
        in_chunk = out.last ? ap_uint<32>(0) : ap_uint<32>(in_chunk + 1);
        card_out.write(out);
    }
}

void hbm_channel(hls::stream<CardBeat>& card_in, hls::stream<CardBeat>& card_out,
                 ap_uint<32> read_beats, ap_uint<32> write_beats, ap_uint<32> chunk_beats, ap_uint<8> port,
                 Word* checksum) {
#pragma HLS INTERFACE axis register port=card_in name=s_card_in
#pragma HLS INTERFACE axis register port=card_out name=m_card_out
#pragma HLS INTERFACE ap_none port=read_beats
#pragma HLS INTERFACE ap_none port=write_beats
#pragma HLS INTERFACE ap_none port=chunk_beats
#pragma HLS INTERFACE ap_none port=port
#pragma HLS INTERFACE ap_vld port=checksum
#pragma HLS INTERFACE ap_ctrl_hs port=return
// Read and write run side by side, so one channel can carry a read and a write at once. Meow.
#pragma HLS DATAFLOW
    read_port(card_in, read_beats, checksum);
    write_port(card_out, write_beats, chunk_beats, port);
}
