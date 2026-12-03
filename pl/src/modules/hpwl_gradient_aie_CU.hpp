#ifndef PL_HPWL_GRADIENT_AIE_CU_HPP
#define PL_HPWL_GRADIENT_AIE_CU_HPP

// hpwl_gradient_aie_CU -- hpwl_gradient_CU with the WA math on AI Engine tiles (#45, aie/wa_group).
// The PL only moves data: it gathers each record beat's 16 pin positions exactly as hpwl_CU does,
// streams them to the tiles in the record stream's own order (format/wa_group_format.hpp), and
// scatter-adds the gradients that come back, in the same record order, exactly as wa_gradient does.
// Same arguments and chunk loop as hpwl_gradient_CU, plus the PLIO streams.
//
// Per chunk, a DATAFLOW region of twelve processes:
//   read_records         DDR -> record beats (one burst read)
//   gather_beats         record beat -> its 16 pin positions (pos_URAM + pin offset)
//   issue_loop           gathered beat -> a PLIO's packet FIFO (blocks of up to 8 beats of one degree, or one
//                        large net, per packet; PLIOs and tiles round robin) and the ring, in record order
//   plio_serializer x4   packet FIFO -> 128-bit PLIO beats (head, 4 data beats, large-net counts)
//   answer_receiver x4   one PLIO's answer beats -> its reorder buffer -> rows in issue order; HPWL quantized
//   scatter_loop         the oldest ring entry, once its row is back -> merge -> grad_URAM; credit to issue
// The scatter follows the record stream's order, whatever order the tiles finish in, so the
// packer's bank rule (B4) and hazard spacing (B5, L6) hold for it as they do in hpwl_gradient_CU,
// and every gradient sums in the same order on every run. Meow.

#ifndef PL_TIER1_STUB   // tier-1 harnesses supply an hls::stream stand-in
#include <hls_stream.h>
#include <ap_axi_sdata.h>
#endif
#include "format/wa_group_format.hpp"
#include "modules/hpwl_gradient/slot_arrays.hpp"
#include "modules/hpwl_gradient/record_gather.hpp"

namespace plalgo {

#ifndef PL_AIE_TILES_PER_PLIO
#define PL_AIE_TILES_PER_PLIO 6   // must match the graph (aie/wa_group/src/graph_hw.cpp WA_TILES_PER_PLIO; the route passes 28)
#endif
constexpr int AIE_PLIOS          = 4;                       // 16 floats a cycle = 4 x 128-bit PLIO
// Behind each pktsplit the tiles take packet ids 0..K-1, in an order the compiler picks (split.out[0] got id 4,
// 2026-12-01): any order works, the pump only needs every id to reach one tile. Answers are matched by tag. Meow.
constexpr int AIE_TILES_PER_PLIO = PL_AIE_TILES_PER_PLIO;
constexpr int RB_ROW_BITS        = 8;
constexpr int RB_ROWS            = 1 << RB_ROW_BITS;        // reorder-buffer rows (record beats) per PLIO
constexpr int RB_READY_WORDS     = RB_ROWS / 64;
constexpr int RING_BITS         = 10;
constexpr int RING_BEATS         = 1 << RING_BITS;          // record beats between issue and scatter
// A reorder-buffer row is read only this many iterations after it was written, so
// the BRAM write has landed whatever stages HLS puts the read and the write in. Meow.
constexpr int READ_LAG           = 4;
constexpr int SEND_FIFO_DEPTH    = 2 * wagroup::MAX_BLOCK_BEATS;   // two whole packets per PLIO

// ---- 128-bit PLIO beats ----
#ifdef PL_TIER1_STUB
struct PlioBeat { uint32_t data[wagroup::BEAT]; bool last; };
static inline uint32_t beat_word(const PlioBeat& beat, int i) { return beat.data[i]; }
static inline PlioBeat make_beat(uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3, bool last) {
    return PlioBeat{{w0, w1, w2, w3}, last};
}
#else
typedef ap_axiu<128, 0, 0, 0> PlioBeat;
static inline uint32_t beat_word(const PlioBeat& beat, int i) {
#pragma HLS INLINE
    return beat.data.range(32 * i + 31, 32 * i);
}
static inline PlioBeat make_beat(uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3, bool last) {
#pragma HLS INLINE
    PlioBeat beat;
    beat.data.range(31, 0) = w0; beat.data.range(63, 32) = w1; beat.data.range(95, 64) = w2; beat.data.range(127, 96) = w3;
    beat.keep = -1; beat.strb = -1; beat.last = last;
    return beat;
}
#endif

// The scatter's adds at latency 1, as wa_gradient's gradient_add: the grad_URAM read-add-write must
// fit HAZARD_DISTANCE. Meow.
static inline float scatter_add(float a, float b) {
#pragma HLS INLINE
    const float sum = a + b;
#pragma HLS BIND_OP variable=sum op=fadd impl=primitivedsp latency=1
    return sum;
}

static inline uint32_t float_word(float value) {
#pragma HLS INLINE
    union { float f; uint32_t u; } bits;
    bits.f = value;
    return bits.u;
}
static inline float word_float(uint32_t word) {
#pragma HLS INLINE
    union { float f; uint32_t u; } bits;
    bits.u = word;
    return bits.f;
}

// AIE packet header for a PL-generated packet: destination id, type 0, source row/column all ones,
// odd parity in bit 31 (as the Vitis packet-switching examples build it). Meow.
static inline uint32_t aie_packet_header(uint32_t id) {
#pragma HLS INLINE
    const uint32_t header = (id & 0x1Fu) | (0x1Fu << 16) | (0x7Fu << 21);
    uint32_t ones = 0;
    for (int b = 0; b < 31; b++) ones += (header >> b) & 1u;
    return header | ((ones & 1u) ? 0u : 0x80000000u);
}

// One record beat on its way to a PLIO: the serializer adds the head beat on a packet's first entry
// and a large net's counts beat after its last. `flush` is a CMD_FLUSH head beat alone; `end` closes the
// chunk (no PLIO output). Meow.
struct SendEntry {
    float    pos[pinrec::LANES];
    uint32_t header, command, tag, argument;
    uint32_t counts_low, counts_high;   // a large net's live lanes per beat, bytes (valid on its last entry)
    bool     first, last, large, flush, end;
};

// A record beat waiting for its gradients: which PLIO took it, and whether it was sent at all (a
// large-net pad is not, packer rule L7). Meow.
struct RingEntry {
    pinrec::RecordBeat record;
    uint8_t plio;
    bool    sent;
};

static void read_records(const pinrec::RecordBeat* records_DDR, int num_beats, hls::stream<pinrec::RecordBeat>& records) {
    // One sequential burst of the chunk's record beats. Meow.
read_records:
    for (int b = 0; b < num_beats; b++) {
#pragma HLS PIPELINE II=1
        records.write(records_DDR[b]);
    }
}

// A record beat with its 16 pin positions gathered and where it sits in the stream: everything the pump loop
// needs, so the URAM gather and the group lookup stay out of its loop (a send FIFO's full test and write sat
// several stages apart around the gather: HLS 200-880, II=3). Meow.
struct GatheredBeat {
    pinrec::RecordBeat record;
    float   pos[pinrec::LANES];   // EMPTY lanes 0
    uint8_t live;                 // non-EMPTY lanes (a large-net beat's count, packer rule L3)
    uint8_t degree_or_span;       // small: degree 2..16; large: span 2..8
    uint8_t block_beats;          // small: beats from here to the group end, at most MAX_BLOCK_BEATS
    bool    large, pad;
};

static void gather_beats(hls::stream<pinrec::RecordBeat>& records, int num_beats, const int group_end_REG[pinrec::NUM_GROUP_ENDS],
                         const float pos_URAM[pinrec::BANKS][ROWS_PER_BANK], const float offset_BRAM[pinrec::LANES][OFFSET_TABLE_MAX],
                         int offset_bits, hls::stream<GatheredBeat>& gathered) {
    // Record beat -> its pin positions (hpwl_CU's bank-major gather) and its place in the stream, one a cycle. Meow.
gather_beats:
    for (int b = 0; b < num_beats; b++) {
#pragma HLS PIPELINE II=1
        GatheredBeat out;
        out.record = records.read();
        const int group = resolve_group(b, group_end_REG);   // record_gather.hpp
        out.large = group >= pinrec::NET_DEGREES_PROCESSED;
        out.pad = out.large && out.record.r[0] == pinrec::EMPTY_RECORD;
        out.degree_or_span = (uint8_t)(out.large ? group - pinrec::NET_DEGREES_PROCESSED + 2 : group + pinrec::MIN_NET_DEGREE);
        const int to_end = group_end_REG[group] - b;
        out.block_beats = (uint8_t)(to_end < wagroup::MAX_BLOCK_BEATS ? to_end : wagroup::MAX_BLOCK_BEATS);
        const DecodedLanes d = decode_lanes(out.record, offset_bits);
        float pin_pos[pinrec::LANES];
#pragma HLS ARRAY_PARTITION variable=pin_pos complete dim=0
        gather_pin_positions(d, pos_URAM, offset_BRAM, pin_pos);   // record_gather.hpp
        int live = 0;
        for (int i = 0; i < pinrec::LANES; i++) {
            out.pos[i] = d.empty[i] ? 0.0f : pin_pos[i];
            live += d.empty[i] ? 0 : 1;
        }
        out.live = (uint8_t)live;
        gathered.write(out);
    }
}

// Entry -> PLIO beats, one per cycle: [head] 4 x 4 positions [counts]. TLAST on a small block's last
// data beat or a large net's counts beat. Meow.
static void plio_serializer(hls::stream<SendEntry>& entries, hls::stream<PlioBeat>& to_aie) {
    SendEntry entry;
    // The positions in registers: left in entry, HLS kept them in a RAM and its 16 stores per entry held the loop
    // at II=12 (route 7, 2026-12-03). Meow.
    float pos[pinrec::LANES];
#pragma HLS ARRAY_PARTITION variable=pos complete dim=0
    int beat = 0, beats = 0;
    bool done = false;
serialize:
    while (!done) {
#pragma HLS PIPELINE II=1
        if (beat == 0) {
            entry = entries.read();
            for (int i = 0; i < pinrec::LANES; i++) pos[i] = entry.pos[i];
            beats = entry.flush ? 1 : (entry.first ? 1 : 0) + 4 + (entry.last && entry.large ? 1 : 0);
        }
        if (entry.end) {
            done = true;
        } else {
            const int data = beat - (entry.first ? 1 : 0);   // -1 head, 0..3 positions, 4 counts
            PlioBeat out;
            if (entry.flush) {
                out = make_beat(entry.header, entry.command, 0, 0, true);
            } else if (data < 0) {
                out = make_beat(entry.header, entry.command, entry.tag, entry.argument, false);
            } else if (data < 4) {
                out = make_beat(float_word(pos[4 * data]), float_word(pos[4 * data + 1]),
                                float_word(pos[4 * data + 2]), float_word(pos[4 * data + 3]),
                                entry.last && !entry.large && data == 3);
            } else {
                out = make_beat(entry.counts_low, entry.counts_high, 0, 0, true);
            }
            to_aie.write(out);
            beat = beat + 1 == beats ? 0 : beat + 1;
        }
    }
}

// 16 / degree from a table: a runtime divide in the answer parser cost the pump loop II=2 (HLS 200-880). Meow.
static inline int nets_per_beat_rom(int degree) {
#pragma HLS INLINE
    static const uint8_t NETS[32] = {0, 0, 8, 5, 4, 3, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1};   // degree <= 16
    return NETS[degree & 31];
}

// Pump state that outlives a chunk: where the tile round robins stand. Meow.
struct PumpCursor {
    int plio = 0;
    int tile[AIE_PLIOS] = {0, 0, 0, 0};
};

// One record beat's 16 gradients, released in issue order by a PLIO's answer receiver. Meow.
struct RowBeat { float g[pinrec::LANES]; };

// One PLIO's answers, in its own process so the pump loop stays small (with the four parsers, the reorder
// buffers and the scatter in one loop, HLS spent 16-23 h scheduling it, 2026-12-01). Answers land in this PLIO's
// reorder buffer at the row their tag names, in whatever order the tiles finish; rows leave in issue order, one a
// cycle, to the scatter. HPWL words are quantized and summed here. The chunk ends for this receiver when all
// AIE_TILES_PER_PLIO tiles have answered the pump's CMD_FLUSH and every row it received has left. Meow.
static void answer_receiver(hls::stream<PlioBeat>& from_aie, hls::stream<RowBeat>& rows, hls::stream<int64_t>& hpwl_out) {
    float rb[wagroup::BEAT][RB_ROWS][wagroup::BEAT];   // [column beat][row][word]: a PLIO beat writes one column
#pragma HLS ARRAY_PARTITION variable=rb complete dim=1
#pragma HLS ARRAY_PARTITION variable=rb complete dim=3
    // Row-ready flags packed 64 to a word: as RB_ROWS partitioned bools under three variable indexes a cycle,
    // HLS took 16.7 h and 13 GB to schedule this loop, once per receiver (route 6, 2026-12-02). Meow.
    uint64_t ready[RB_READY_WORDS];
#pragma HLS ARRAY_PARTITION variable=ready complete dim=0
    for (int r = 0; r < RB_READY_WORDS; r++) ready[r] = 0;
    // a completed row waits READ_LAG iterations before it is readable (READ_LAG note above)
    int  lag_row[READ_LAG];
    bool lag_valid[READ_LAG];
#pragma HLS ARRAY_PARTITION variable=lag_row complete dim=0
#pragma HLS ARRAY_PARTITION variable=lag_valid complete dim=0
    for (int s = 0; s < READ_LAG; s++) lag_valid[s] = false;

    int state = 0;   // 0 head, 1 gradient rows, 2 HPWL beats
    int row_base = 0, rows_left = 0, row = 0, column = 0, hpwl_beats = 0;
    int rb_read = 0, received = 0, released = 0, flushes = 0;
    bool head_ready = false;   // ready[rb_read], kept as a register: the release tests one bit
    int64_t hpwl_sum = 0;
    bool done = false;
receive:
    while (!done) {
#pragma HLS PIPELINE II=1
#pragma HLS DEPENDENCE variable=rb type=inter dependent=false
        // exit on the counts as they stood at the start of the iteration (one idle iteration at the end)
        done = flushes == AIE_TILES_PER_PLIO && released == received;

        const bool landed_valid = lag_valid[READ_LAG - 1];
        const int  landed_row   = lag_row[READ_LAG - 1];
        if (landed_valid && landed_row == rb_read) head_ready = true;
        for (int s = READ_LAG - 1; s > 0; s--) { lag_row[s] = lag_row[s - 1]; lag_valid[s] = lag_valid[s - 1]; }
        lag_valid[0] = false;

        if (!from_aie.empty()) {
            const PlioBeat beat = from_aie.read();
            if (state == 0) {
                const uint32_t command = beat_word(beat, 1), argument = beat_word(beat, 3);
                if (command == (uint32_t)wagroup::CMD_FLUSH) {
                    flushes++;
                } else {
                    row_base = (int)beat_word(beat, 2);
                    row = 0; column = 0;
                    if (command == (uint32_t)wagroup::CMD_SMALL) {
                        const int degree = (int)(argument & 0xFF), beats = (int)(argument >> 8);
                        rows_left = beats;
                        hpwl_beats = 2 * ((beats * nets_per_beat_rom(degree) + wagroup::VEC - 1) >> 3);   // 8 words a group
                    } else {
                        rows_left = (int)argument;
                        hpwl_beats = 1;
                    }
                    state = 1;
                }
            } else if (state == 1) {
                const int at = (row_base + row) & (RB_ROWS - 1);
                for (int w = 0; w < wagroup::BEAT; w++) rb[column][at][w] = word_float(beat_word(beat, w));
                if (column == wagroup::BEAT - 1) {
                    lag_row[0] = at; lag_valid[0] = true;
                    received++;
                    column = 0;
                    row++;
                    if (row == rows_left) state = 2;
                } else {
                    column++;
                }
            } else {
                for (int w = 0; w < wagroup::BEAT; w++) hpwl_sum += pinrec::hpwl_to_fixed(word_float(beat_word(beat, w)));
                if (--hpwl_beats == 0) state = 0;
            }
        }

        // blocking write, no full() test: the test and the write sat stages apart around the row read (HLS
        // 200-880). A full rows stream stalls this receiver only while its row waits at the scatter. Meow.
        const bool release = head_ready;
        if (release) {
            RowBeat out;
            for (int c = 0; c < wagroup::BEAT; c++)
                for (int w = 0; w < wagroup::BEAT; w++) out.g[c * wagroup::BEAT + w] = rb[c][rb_read][w];
            rows.write(out);
        }
        // The landing row's set and the released row's clear are applied to every word side by side, and the next
        // head bit is read from the old flags: chained through one word, they were the loop's critical path
        // (4.6 ns estimated at 250 MHz). Meow.
        const int next_read = (rb_read + 1) & (RB_ROWS - 1);
        const bool next_ready = ((ready[next_read >> 6] >> (next_read & 63)) & 1) || (landed_valid && landed_row == next_read);
        for (int w = 0; w < RB_READY_WORDS; w++) {
            const uint64_t set_mask   = landed_valid && (landed_row >> 6) == w ? uint64_t(1) << (landed_row & 63) : 0;
            const uint64_t clear_mask = release && (rb_read >> 6) == w ? uint64_t(1) << (rb_read & 63) : 0;
            ready[w] = (ready[w] | set_mask) & ~clear_mask;
        }
        if (release) {
            rb_read = next_read;
            head_ready = next_ready;   // a register's next value: off the release's path
            released++;
        }
    }
    hpwl_out.write(hpwl_sum);
}

// The pump is two processes joined by the ring (record beats in issue order) and the freed stream (the PLIO of
// each scattered row: issue's credit back). In one loop, issue's choice (open a packet? which PLIO? room?) and
// scatter's (is the head's row back?) chained through one pipeline enable: 13-16 logic levels, 5.5-6.0 ns routed
// against 4.0 at 250 MHz (route 7 and its kernel-only runs, 2026-12-03). Meow.

// Issue: the next gathered beat into its packet's send FIFO (blocks of up to 8 beats of one degree, or one large
// net, per packet; PLIOs and tiles round robin; a PLIO takes a packet only while its reorder buffer has room), and
// onto the ring; after the last beat, a CMD_FLUSH to every tile. Meow.
static void issue_loop(hls::stream<GatheredBeat>& gathered, int num_beats, hls::stream<SendEntry> send[AIE_PLIOS],
                       hls::stream<RingEntry>& ring, hls::stream<uint8_t>& freed, PumpCursor& cursor) {
    // reorder-buffer rows each PLIO can still take; a scattered row comes back through `freed`
    int credit[AIE_PLIOS] = {RB_ROWS, RB_ROWS, RB_ROWS, RB_ROWS};
#pragma HLS ARRAY_PARTITION variable=credit complete dim=0
    int rb_write[AIE_PLIOS] = {0, 0, 0, 0};
#pragma HLS ARRAY_PARTITION variable=rb_write complete dim=0

    GatheredBeat pending;
    bool have_pending = false;
    int issue_pos = 0, flushes_sent = 0, sent_beats = 0, returned_beats = 0;
    // `packet_open` and `issue_plio` are settled the cycle before they are used: the issue test starts from
    // flip-flops, not from a compare on packet_left and a PLIO mux. Meow.
    bool packet_open = false;
    int packet_left = 0, packet_plio = 0;   // beats left in the open small block / large net (counted by real beats)
    uint32_t packet_header_word = 0, packet_tag = 0, packet_argument = 0;
    int large_done = 0;
    uint64_t large_counts = 0;
    // the tile round robins in registers for the loop: through the by-reference cursor they were a memory
    // and broke II=1 (HLS 200-880). Meow.
    int tile_next[AIE_PLIOS];
#pragma HLS ARRAY_PARTITION variable=tile_next complete dim=0
    for (int p = 0; p < AIE_PLIOS; p++) tile_next[p] = cursor.tile[p];
    int plio_next = cursor.plio;
    int issue_plio = plio_next;
    constexpr int ALL_FLUSHES = AIE_PLIOS * AIE_TILES_PER_PLIO;

    bool done = false;
issue:
    while (!done) {
#pragma HLS PIPELINE II=1
        done = issue_pos == num_beats && flushes_sent == ALL_FLUSHES;
        int returned_plio = -1;
        if (!freed.empty()) { returned_plio = freed.read(); returned_beats++; }

        int taken_plio = -1;
        if (have_pending) {
            const bool large = pending.large;
            if (pending.pad) {
                if (!ring.full()) {
                    ring.write(RingEntry{pending.record, 0, false});
                    issue_pos++;
                    have_pending = false;
                }
            } else {
                const bool opens = !packet_open;
                const int p = issue_plio;
                const int beats = large ? pending.degree_or_span : pending.block_beats;   // span, or this block's beats
                const bool room = !ring.full() && !send[p].full() && (!opens || credit[p] >= beats);
                if (room) {
                    if (opens) {
                        const int tile = tile_next[p];
                        packet_plio = p;
                        packet_left = beats;
                        packet_header_word = aie_packet_header((uint32_t)tile);
                        packet_tag = (uint32_t)rb_write[p];
                        packet_argument = large ? (uint32_t)beats : (uint32_t)(pending.degree_or_span | beats << 8);
                        rb_write[p] = (rb_write[p] + beats) & (RB_ROWS - 1);
                        tile_next[p] = tile + 1 == AIE_TILES_PER_PLIO ? 0 : tile + 1;
                        plio_next = p + 1 == AIE_PLIOS ? 0 : p + 1;
                        large_done = 0;
                        large_counts = 0;
                    }
                    SendEntry entry;
                    for (int i = 0; i < pinrec::LANES; i++) entry.pos[i] = pending.pos[i];
                    const uint64_t counts = large_counts | (uint64_t)pending.live << (8 * large_done);
                    entry.header = packet_header_word;
                    entry.command = large ? (uint32_t)wagroup::CMD_LARGE : (uint32_t)wagroup::CMD_SMALL;
                    entry.tag = packet_tag;
                    entry.argument = packet_argument;
                    entry.counts_low = (uint32_t)counts;
                    entry.counts_high = (uint32_t)(counts >> 32);
                    entry.first = opens;
                    entry.last = packet_left == 1;
                    entry.large = large;
                    entry.flush = false;
                    entry.end = false;
                    send[p].write(entry);
                    ring.write(RingEntry{pending.record, (uint8_t)p, true});
                    large_counts = counts;
                    large_done++;
                    packet_open = packet_left != 1;
                    if (packet_left == 1) issue_plio = plio_next;
                    packet_left--;
                    taken_plio = p;
                    issue_pos++;
                    sent_beats++;
                    have_pending = false;
                }
            }
        } else if (issue_pos == num_beats && flushes_sent < ALL_FLUSHES) {
            // one CMD_FLUSH per tile, PLIO by PLIO in turn: each receiver ends when all its tiles have answered
            const int p = flushes_sent & (AIE_PLIOS - 1), tile = flushes_sent >> 2;
            if (!send[p].full()) {
                SendEntry entry = {};
                entry.header = aie_packet_header((uint32_t)tile);
                entry.command = (uint32_t)wagroup::CMD_FLUSH;
                entry.flush = true;
                send[p].write(entry);
                flushes_sent++;
            }
        }
        if (!have_pending && issue_pos < num_beats && !gathered.empty()) { pending = gathered.read(); have_pending = true; }

        for (int p = 0; p < AIE_PLIOS; p++)
            credit[p] += (returned_plio == p ? 1 : 0) - (taken_plio == p ? 1 : 0);
    }
    for (int p = 0; p < AIE_PLIOS; p++) {
        SendEntry end_entry = {};
        end_entry.end = true;
        send[p].write(end_entry);
    }
    // scatter returns a credit for every beat sent; take the rest so it never blocks on a full `freed`
drain_credits:
    while (returned_beats < sent_beats) {
#pragma HLS PIPELINE II=1
        freed.read();
        returned_beats++;
    }
    for (int p = 0; p < AIE_PLIOS; p++) cursor.tile[p] = tile_next[p];
    cursor.plio = plio_next;
}

// Scatter: the oldest ring entry, once its PLIO's receiver has released its row: merge, then scatter-add into
// grad_URAM, as wa_gradient (packer rules B3, B4). It follows the record stream's order, whatever order the tiles
// finish in. Meow.
static void scatter_loop(hls::stream<RingEntry>& ring, int num_beats, int offset_bits, hls::stream<RowBeat> rows[AIE_PLIOS],
                         hls::stream<uint8_t>& freed, hls::stream<int64_t> hpwl_in[AIE_PLIOS],
                         float grad_URAM[pinrec::BANKS][ROWS_PER_BANK], int first_fixed_slot, int64_t& chunk_hpwl_fixed) {
    // The oldest entry is held in `head`: indexed in BRAM, the scatter's advance waited on the read (HLS 200-880
    // on scatter_pos at 400 MHz). Meow.
    RingEntry head;
    bool have_head = false;
    int scatter_pos = 0;
    bool done = false;
scatter:
    while (!done) {
#pragma HLS PIPELINE II=1
#pragma HLS DEPENDENCE variable=grad_URAM type=inter direction=RAW distance=pinrec::HAZARD_DISTANCE dependent=true
        // exit on the count as it stood at the start of the iteration (one idle iteration at the end)
        done = scatter_pos == num_beats;
        bool row_there[AIE_PLIOS];
#pragma HLS ARRAY_PARTITION variable=row_there complete dim=0
        for (int p = 0; p < AIE_PLIOS; p++) row_there[p] = !rows[p].empty();
        const bool scatter_now = have_head && head.sent && row_there[head.plio];
        const bool consumed = have_head && (!head.sent || row_there[head.plio]);
        if (scatter_now) {
            const int p = head.plio;
            RowBeat row;
            if (p == 0) row = rows[0].read();
            else if (p == 1) row = rows[1].read();
            else if (p == 2) row = rows[2].read();
            else row = rows[3].read();
            freed.write((uint8_t)p);
            float g[pinrec::LANES];
#pragma HLS ARRAY_PARTITION variable=g complete dim=0
            for (int i = 0; i < pinrec::LANES; i++) g[i] = row.g[i];

            // ---- merge then scatter-add, as wa_gradient (packer rules B3, B4) ----
            const DecodedLanes d = decode_lanes(head.record, offset_bits);
            bool same_as_next[pinrec::LANES];
#pragma HLS ARRAY_PARTITION variable=same_as_next complete dim=0
            for (int i = 0; i < pinrec::LANES; i++)
                same_as_next[i] = i + 1 < pinrec::LANES && !d.empty[i] && d.slot_idx[i] == d.slot_idx[i + 1];
            for (int step = 1; step < pinrec::LANES; step *= 2) {
                float next_g[pinrec::LANES];
#pragma HLS ARRAY_PARTITION variable=next_g complete dim=0
                for (int i = 0; i < pinrec::LANES; i++) {
                    const bool joined = i + step < pinrec::LANES && !d.empty[i] && d.slot_idx[i] == d.slot_idx[i + step];
                    next_g[i] = joined ? scatter_add(g[i], g[i + step]) : g[i];
                }
                for (int i = 0; i < pinrec::LANES; i++) g[i] = next_g[i];
            }
            for (int b = 0; b < pinrec::BANKS; b++) {
                bool     hit = false;
                uint32_t at = 0;
                float    add = 0.0f;
                for (int i = 0; i < pinrec::LANES; i++) {
                    const bool run_head = i == 0 || !same_as_next[i - 1];
                    if (run_head && !d.empty[i] && d.slot_idx[i] < (uint32_t)first_fixed_slot && d.slot_idx[i] % pinrec::BANKS == (uint32_t)b) {
                        hit = true; at = d.slot_idx[i] / pinrec::BANKS; add = g[i];
                    }
                }
                if (hit) grad_URAM[b][at] = scatter_add(grad_URAM[b][at], add);
            }
        }
        if (consumed) { scatter_pos++; have_head = false; }
        if (!have_head && !ring.empty()) { head = ring.read(); have_head = true; }
    }
    int64_t hpwl_sum = 0;
    for (int p = 0; p < AIE_PLIOS; p++) hpwl_sum += hpwl_in[p].read();
    chunk_hpwl_fixed = hpwl_sum;
}

static void aie_beat_loop(const pinrec::RecordBeat* records_DDR, int num_beats, const int group_end_REG[pinrec::NUM_GROUP_ENDS],
                          const float pos_URAM[pinrec::BANKS][ROWS_PER_BANK], const float offset_BRAM[pinrec::LANES][OFFSET_TABLE_MAX],
                          int offset_bits, hls::stream<PlioBeat> to_aie[AIE_PLIOS], hls::stream<PlioBeat> from_aie[AIE_PLIOS],
                          float grad_URAM[pinrec::BANKS][ROWS_PER_BANK], int first_fixed_slot, PumpCursor& cursor,
                          int64_t& chunk_hpwl_fixed) {
#pragma HLS DATAFLOW
    hls::stream<pinrec::RecordBeat> records;
#pragma HLS STREAM variable=records depth=4
    hls::stream<GatheredBeat> gathered;
#pragma HLS STREAM variable=gathered depth=4
    hls::stream<SendEntry> send[AIE_PLIOS];
#pragma HLS STREAM variable=send depth=SEND_FIFO_DEPTH
    hls::stream<RowBeat> rows[AIE_PLIOS];
#pragma HLS STREAM variable=rows depth=4
    hls::stream<int64_t> hpwl[AIE_PLIOS];
#pragma HLS STREAM variable=hpwl depth=2
    hls::stream<RingEntry> ring;
#pragma HLS STREAM variable=ring depth=RING_BEATS
    hls::stream<uint8_t> freed;
#pragma HLS STREAM variable=freed depth=8
#ifdef PL_TIER1_THREADS
    ring.set_capacity(RING_BEATS);
    freed.set_capacity(8);
#endif
#ifdef PL_TIER1_THREADS   // tier 1 (test/aie_tier1_stub.hpp): the AIE answers live, so the processes must run at once
    std::thread reader([&] { read_records(records_DDR, num_beats, records); });
    std::thread gatherer([&] { gather_beats(records, num_beats, group_end_REG, pos_URAM, offset_BRAM, offset_bits, gathered); });
    std::thread serializers[AIE_PLIOS], receivers[AIE_PLIOS];
    for (int p = 0; p < AIE_PLIOS; p++) {
        serializers[p] = std::thread([&, p] { plio_serializer(send[p], to_aie[p]); });
        receivers[p] = std::thread([&, p] { answer_receiver(from_aie[p], rows[p], hpwl[p]); });
    }
    std::thread issuer([&] { issue_loop(gathered, num_beats, send, ring, freed, cursor); });
    scatter_loop(ring, num_beats, offset_bits, rows, freed, hpwl, grad_URAM, first_fixed_slot, chunk_hpwl_fixed);
    issuer.join();
    reader.join();
    gatherer.join();
    for (int p = 0; p < AIE_PLIOS; p++) { serializers[p].join(); receivers[p].join(); }
#else
    read_records(records_DDR, num_beats, records);
    gather_beats(records, num_beats, group_end_REG, pos_URAM, offset_BRAM, offset_bits, gathered);
    // written out: a loop is not a canonical DATAFLOW statement (HLS 214-114)
    static_assert(AIE_PLIOS == 4, "one receiver and one serializer call per PLIO");
    answer_receiver(from_aie[0], rows[0], hpwl[0]);
    answer_receiver(from_aie[1], rows[1], hpwl[1]);
    answer_receiver(from_aie[2], rows[2], hpwl[2]);
    answer_receiver(from_aie[3], rows[3], hpwl[3]);
    issue_loop(gathered, num_beats, send, ring, freed, cursor);
    scatter_loop(ring, num_beats, offset_bits, rows, freed, hpwl, grad_URAM, first_fixed_slot, chunk_hpwl_fixed);
    plio_serializer(send[0], to_aie[0]);
    plio_serializer(send[1], to_aie[1]);
    plio_serializer(send[2], to_aie[2]);
    plio_serializer(send[3], to_aie[3]);
#endif
}

// Every tile gets the call's gamma and LUT (CMD_CONFIG) before any group. Meow.
static void configure_tiles(const float* exp_lut_DDR, int lut_size, float inv_gamma, float inv_lut_step,
                            hls::stream<PlioBeat> to_aie[AIE_PLIOS]) {
configure_tiles:
    for (int tile = 0; tile < AIE_TILES_PER_PLIO; tile++) {
        for (int p = 0; p < AIE_PLIOS; p++)
            to_aie[p].write(make_beat(aie_packet_header((uint32_t)tile), (uint32_t)wagroup::CMD_CONFIG, 0, (uint32_t)lut_size, false));
        for (int p = 0; p < AIE_PLIOS; p++)
            to_aie[p].write(make_beat(float_word(inv_gamma), float_word(inv_lut_step), 0, 0, false));
        const int lut_beats = wagroup::lut_words(lut_size) / wagroup::BEAT;
    lut_beats:
        for (int b = 0; b < lut_beats; b++) {
#pragma HLS PIPELINE II=1
            uint32_t w[wagroup::BEAT];
            for (int i = 0; i < wagroup::BEAT; i++) w[i] = 4 * b + i < lut_size ? float_word(exp_lut_DDR[4 * b + i]) : 0u;
            for (int p = 0; p < AIE_PLIOS; p++) to_aie[p].write(make_beat(w[0], w[1], w[2], w[3], b == lut_beats - 1));
        }
    }
}

static void hpwl_gradient_aie_CU(
        const pinrec::ChunkDesc*        chunks_DDR,
        const int32_t*                  group_ends_DDR,
        int                             num_chunks,
        const pinrec::RecordBeat*       records_DDR,
        const pinrec::SlotBeat*         pos_DDR,
        const pinrec::MacroBeat*        macro_beats_DDR,
        const pinrec::SlotBeat*         macro_offsets_DDR,
        const float*                    offset_table_DDR,
        int                             offset_table_size,
        const float*                    exp_lut_DDR,
        int                             lut_size,
        pinrec::SlotBeat*               grad_DDR,
        int                             offset_bits,
        float                           inv_gamma,
        float                           inv_lut_step,
        int64_t&                        hpwl_total_fixed,
        hls::stream<PlioBeat>           to_aie[AIE_PLIOS],
        hls::stream<PlioBeat>           from_aie[AIE_PLIOS]) {

    ONCHIP_ARRAY float pos_URAM[pinrec::BANKS][ROWS_PER_BANK];
#pragma HLS ARRAY_PARTITION variable=pos_URAM complete dim=1
#pragma HLS BIND_STORAGE variable=pos_URAM type=ram_2p impl=uram

    ONCHIP_ARRAY float grad_URAM[pinrec::BANKS][ROWS_PER_BANK];
#pragma HLS ARRAY_PARTITION variable=grad_URAM complete dim=1
#pragma HLS BIND_STORAGE variable=grad_URAM type=ram_2p impl=uram

    ONCHIP_ARRAY float offset_BRAM[pinrec::LANES][OFFSET_TABLE_MAX];
#pragma HLS ARRAY_PARTITION variable=offset_BRAM complete dim=1

    int group_end_REG[pinrec::NUM_GROUP_ENDS];
#pragma HLS ARRAY_PARTITION variable=group_end_REG complete dim=0

    load_offset_table(offset_table_DDR, offset_table_size, offset_BRAM);   // record_gather.hpp
    configure_tiles(exp_lut_DDR, lut_size, inv_gamma, inv_lut_step, to_aie);

    PumpCursor cursor;
    int64_t hpwl_sum = 0;
    // For each chunk: load its positions, stream its records through the tiles, fold and drain, as
    // hpwl_gradient_CU's compute_pass. Meow.
compute_pass:
    for (int k = 0; k < num_chunks; k++) {
        const pinrec::ChunkDesc desc = chunks_DDR[k];
        const int movable_slot_beats = desc.first_fixed_slot / pinrec::LANES;
        int64_t chunk_hpwl_fixed;
        load_pos_zero_grad(pos_DDR + desc.slot_beat_offset, desc.num_slot_beats, movable_slot_beats, pos_URAM, grad_URAM);   // slot_arrays.hpp
        refresh_macro_pins(macro_beats_DDR + desc.macro_beat_offset, macro_offsets_DDR + desc.macro_beat_offset, desc.num_macro_beats, pos_URAM);
        load_group_ends(group_ends_DDR + k * pinrec::NUM_GROUP_ENDS, group_end_REG);   // record_gather.hpp
        aie_beat_loop(records_DDR + desc.record_beat_offset, desc.num_beats, group_end_REG, pos_URAM, offset_BRAM, offset_bits,
                      to_aie, from_aie, grad_URAM, desc.first_fixed_slot, cursor, chunk_hpwl_fixed);
        hpwl_sum += chunk_hpwl_fixed;
        fold_macro_pins(macro_beats_DDR + desc.macro_beat_offset, desc.num_macro_beats, grad_URAM, pos_URAM);   // slot_arrays.hpp
        drain_slot_array(grad_URAM, movable_slot_beats, grad_DDR + desc.slot_beat_offset);   // slot_arrays.hpp
    }
    hpwl_total_fixed = hpwl_sum;
}

} // namespace plalgo

#endif // PL_HPWL_GRADIENT_AIE_CU_HPP
