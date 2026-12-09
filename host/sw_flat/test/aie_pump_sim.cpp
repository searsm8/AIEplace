// aie_pump_sim -- #45: where the AIE WA gradient's time goes. A cycle-stepped model of hpwl_gradient_aie_CU (the PL
// pump) and the wa_group tiles on one design's real record stream, axis 0, against the card's measured time.
//
//   aie_pump_sim <config.toml> [measured_ms] [key=value ...]
//
// The record stream is the packer's, cut into packets exactly as issue_loop cuts it (8-beat small blocks from each
// degree group's start, one packet per large net, pads not sent). Each PL cycle (250 MHz) the model steps:
//   upstream   record beats into issue at 1 per UP_CPB cycles (one records port: build K's 1.178)
//   issue      one beat a cycle into its packet's PLIO send FIFO (depth 16) and the ring (1024); fixed PLIO rotation
//   serializer one 128-bit beat a cycle per PLIO into the array's stream path (STREAM_BUF words of buffering)
//   tile       reads its packet (IO_CPW AIE cycles a word), computes, writes its answer through the PLIO's pktmerge,
//              one packet at a time per merge; AIE at 1.25 GHz = 5 AIE cycles a PL cycle
//   receiver   one answer beat a cycle; releases rows in the issue rotation into rows[p] (depth 4); a full rows[p]
//              with a row to release stalls the whole receiver, receive included (answer_receiver's blocking write)
//   scatter    the ring head, once its row is in rows[head.plio]; one a cycle
// Tile cost per packet is fitted to aiesim's per-call cycles (TILE_CALIBRATION); the fit is asserted. The fixed part
// of a launch (load, drain, launch) is build L's measured bigblue4 split scaled by slot beats.
//
// Verdict (exit status), each a claim the report rests on:
//   [1] the tile cost fit reproduces every aiesim calibration row within FIT_TOL
//   [2] the packet cut accounts for every record beat
//   [3] the simulated beat loop is no faster than any static lower bound (the model is self-consistent)
//   [4] with measured_ms: doubling tile compute moves the beat loop by < COMPUTE_TOL (the path is I/O-bound)
//   [5] with measured_ms: the model is a lower bound of the card (model <= card); the fraction it explains is [info]
// Anything printed [info] is not a verdict. Meow.

#include "placer/placer.hpp"
#include "beat_packer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <string>
#include <vector>

namespace {

using pinrec::LANES;
constexpr int VEC = 8, MAX_BLOCK_BEATS = 8;
constexpr double CAL_IO_CPW = 2.0;    // the calibration run's stream rate (aiesim output beats 6.4 ns apart = 2 AIE cycles a word)
constexpr double COMPUTE_TOL = 0.05;  // [4]: doubling tile compute moves the beat loop by less than this
constexpr int STEADY_PACKETS_PER_TILE = 50;   // [4] is asserted only past this (adaptec1 120, bigblue4 1092; fft_a 8.6)

// aiesim, 2026-12-02 (/pub/scratch/msears/wa_group_run_20261202_153534, kernel as merged), 2 tiles on adaptec1 packets:
// small_block / large_net cycles per call (func), min over calls of that shape. {degree or 0, beats or span, cycles}. Meow.
struct CalRow { int degree, beats, cycles; };
const CalRow TILE_CALIBRATION[] = {
    {2, 8, 4919}, {3, 8, 4286}, {4, 8, 4323}, {5, 8, 3992}, {5, 6, 3909}, {6, 8, 3271}, {6, 5, 3119}, {7, 8, 3654},
    {7, 2, 1809}, {8, 8, 4029}, {8, 2, 1993}, {9, 8, 2542}, {10, 8, 2732}, {10, 3, 2460}, {11, 8, 2924}, {11, 4, 2710},
    {12, 8, 3102}, {13, 8, 3307}, {13, 3, 3042}, {14, 8, 3494}, {14, 7, 3477}, {15, 8, 3673}, {16, 8, 3862},
    {16, 5, 3716}, {2, 1, 769}, {3, 7, 4255}, {4, 6, 3302},
    {0, 2, 1220}, {0, 3, 1631}, {0, 4, 2041}, {0, 5, 2449}, {0, 6, 2863},
};
constexpr double FIT_TOL = 0.08;   // worst |rel| of the fitted tile cost against a calibration row

int nets_per_beat(int degree) { return LANES / degree; }
int small_groups(int degree, int beats) { return (beats * nets_per_beat(degree) + VEC - 1) / VEC; }

struct Packet {
    bool large;
    int  degree_or_span, beats;
    int  plio, tile;
    int  in_words, out_words;   // as the tile reads / writes them (head beat and counts included)
    double compute;             // AIE cycles between the last read and the first write
};

struct Params {
    int    plios = 4, tiles_per_plio = 28, ring = 1024, send_depth = 16, rows_depth = 4, stream_buf = 16;
    double up_cpb = 1.178;          // PL cycles per record beat upstream (build K, one records port, NoC QoS)
    double aie_per_pl = 5.0;        // 1.25 GHz / 250 MHz
    double io_cpw = 2.0;            // AIE cycles per stream word read or written by the tile (aiesim output spacing)
    double compute_scale = 1.0;     // what-if: tile compute faster / slower
    bool   decoupled_release = false;   // what-if: the receiver keeps receiving while its release waits
    bool   free_rotation = false;       // what-if: any idle tile of the PLIO takes the next packet (no fixed rotation)
};

// Linear least squares, tiny normal equations.
std::vector<double> lsq(const std::vector<std::vector<double>>& rows, const std::vector<double>& y) {
    const int n = (int)rows[0].size();
    std::vector<std::vector<double>> a(n, std::vector<double>(n + 1, 0));
    for (size_t r = 0; r < rows.size(); r++)
        for (int i = 0; i < n; i++) {
            for (int j = 0; j < n; j++) a[i][j] += rows[r][i] * rows[r][j];
            a[i][n] += rows[r][i] * y[r];
        }
    for (int i = 0; i < n; i++) {
        int piv = i;
        for (int k = i + 1; k < n; k++) if (std::fabs(a[k][i]) > std::fabs(a[piv][i])) piv = k;
        std::swap(a[i], a[piv]);
        for (int k = 0; k < n; k++) if (k != i) {
            const double f = a[k][i] / a[i][i];
            for (int j = i; j <= n; j++) a[k][j] -= f * a[i][j];
        }
    }
    std::vector<double> x(n);
    for (int i = 0; i < n; i++) x[i] = a[i][n] / a[i][i];
    return x;
}

struct TileCost {
    std::vector<double> small_coef, large_coef;   // small: 1, words, pin-vectors, groups; large: 1, span
    static std::vector<double> small_features(int degree, int beats) {
        const int groups = small_groups(degree, beats);
        return {1.0, (double)beats * LANES, (double)groups * degree, (double)groups};
    }
    double small(int degree, int beats) const {
        const auto f = small_features(degree, beats);
        double c = 0;
        for (size_t i = 0; i < f.size(); i++) c += f[i] * small_coef[i];
        return c;
    }
    double large(int span) const { return large_coef[0] + large_coef[1] * span; }
};

bool fit_tile_cost(TileCost& cost) {
    std::vector<std::vector<double>> small_rows, large_rows;
    std::vector<double> small_y, large_y;
    for (const CalRow& r : TILE_CALIBRATION) {
        if (r.degree) { small_rows.push_back(TileCost::small_features(r.degree, r.beats)); small_y.push_back(r.cycles); }
        else          { large_rows.push_back({1.0, (double)r.beats}); large_y.push_back(r.cycles); }
    }
    cost.small_coef = lsq(small_rows, small_y);
    cost.large_coef = lsq(large_rows, large_y);
    double worst = 0;
    for (const CalRow& r : TILE_CALIBRATION) {
        const double model = r.degree ? cost.small(r.degree, r.beats) : cost.large(r.beats);
        worst = std::max(worst, std::fabs(model - r.cycles) / r.cycles);
    }
    const bool ok = worst < FIT_TOL;
    printf("%s [1] tile cost fit: small = %.0f + %.2f/word + %.1f/pin-vector + %.0f/group, large = %.0f + %.0f/span AIE cycles; "
           "worst |rel| vs aiesim %.3f (bound %.2f)\n", ok ? "ok  " : "FAIL", cost.small_coef[0], cost.small_coef[1],
           cost.small_coef[2], cost.small_coef[3], cost.large_coef[0], cost.large_coef[1], worst, FIT_TOL);
    return ok;
}

struct Chunk {
    std::vector<Packet> packets;
    std::vector<int> ring;   // per record beat: its packet, or -1 for a pad (not sent, scattered as nothing)
    long slot_beats = 0;
};

// issue_loop's cut: a beat's group from the chunk's group ends; small blocks of min(8, to group end) beats; one
// packet per large net (span beats); pads go on the ring only. Meow.
Chunk cut_packets(const packer::ChunkedDevice& dev, int k, const Params& prm, const TileCost& cost, int tile_next[]) {
    Chunk c;
    const pinrec::ChunkDesc& d = dev.desc[k];
    const int32_t* ends = &dev.group_ends[k * pinrec::NUM_GROUP_ENDS];
    c.slot_beats = d.num_slot_beats;
    int open = -1, left = 0, plio = 0;
    for (int b = 0; b < d.num_beats; b++) {
        int group = 0;
        for (int g = 0; g < pinrec::NUM_GROUP_ENDS; g++) group += b >= ends[g];
        const bool large = group >= pinrec::NET_DEGREES_PROCESSED;
        const uint32_t* rec = &dev.records[(size_t)(d.record_beat_offset + b) * LANES];
        if (large && rec[0] == pinrec::EMPTY_RECORD) { c.ring.push_back(-1); continue; }
        if (left == 0) {
            Packet p{};
            p.large = large;
            p.degree_or_span = large ? group - pinrec::NET_DEGREES_PROCESSED + 2 : group + pinrec::MIN_NET_DEGREE;
            p.beats = large ? p.degree_or_span : std::min(MAX_BLOCK_BEATS, ends[group] - b);
            p.plio = plio;
            p.tile = tile_next[plio];
            tile_next[plio] = (tile_next[plio] + 1) % prm.tiles_per_plio;
            plio = (plio + 1) % prm.plios;
            p.in_words = 4 + p.beats * LANES + (large ? 4 : 0);
            p.out_words = 4 + p.beats * LANES + (large ? 4 : 8 * small_groups(p.degree_or_span, p.beats));
            const double total = large ? cost.large(p.beats) : cost.small(p.degree_or_span, p.beats);
            p.compute = std::max(0.0, total - CAL_IO_CPW * (p.in_words + p.out_words));
            open = (int)c.packets.size();
            left = p.beats;
            c.packets.push_back(p);
        }
        c.ring.push_back(open);
        left--;
    }
    return c;
}

struct SimResult { long cycles = 0; double tile_busy = 0, read_wait = 0, write_wait = 0; long issue_stall_ring = 0, issue_stall_send = 0,
                   receiver_stall = 0, scatter_idle = 0; };

// One chunk's beat loop, PL cycle by PL cycle. Meow.
SimResult simulate(const Chunk& c, const Params& prm) {
    SimResult res;
    const int P = prm.plios, T = prm.tiles_per_plio, n_pk = (int)c.packets.size(), n_beats = (int)c.ring.size();
    // Per PLIO, the packets in issue order (the rotation the receiver releases in).
    std::vector<std::vector<int>> plio_packets(P);
    for (int i = 0; i < n_pk; i++) plio_packets[c.packets[i].plio].push_back(i);

    // issue / upstream
    int issued = 0;   // record beats issued
    double up_credit = 0;
    std::vector<int> packet_beats_issued(n_pk, 0);
    // send FIFOs: entries (beats) per PLIO, as counts of entries waiting, in order of plio_packets
    std::vector<std::deque<int>> send(P);   // packet index per entry
    // serializer: PLIO beats of the current entry still to send; words in the stream path, per packet in order
    std::vector<int> ser_beats_left(P, 0), ser_packet(P, -1);
    std::vector<std::deque<std::pair<int, double>>> stream(P);   // (packet, words) in the stream path
    std::vector<double> stream_words(P, 0);
    std::vector<size_t> next_read(P, 0);   // index into plio_packets: the packet the stream's head belongs to
    // tiles
    enum Phase { IDLE, READ, COMPUTE, WAIT_MERGE, WRITE };
    std::vector<Phase> phase(P * T, IDLE);
    std::vector<int> tile_packet(P * T, -1);
    std::vector<double> tile_left(P * T, 0);
    std::vector<std::deque<int>> merge_queue(P);   // tiles waiting for the merge, by arrival
    std::vector<int> merge_owner(P, -1);
    std::vector<double> out_words(P, 0);           // answer words in the output path not yet received
    struct Answer { int packet; double avail, received; };      // words written and not yet received; words received
    std::vector<std::deque<Answer>> out_path(P);
    // receivers
    std::vector<std::vector<int>> rows_landed(P);   // per position in plio_packets: rows landed
    for (int p = 0; p < P; p++) rows_landed[p].assign(plio_packets[p].size(), 0);
    std::vector<size_t> release_pos(P, 0);
    std::vector<int> release_row(P, 0);
    std::vector<int> rows_fifo(P, 0);
    std::vector<std::deque<int>> rx_order(P);   // packets whose answers are in the output path, in arrival order
    // ring / scatter
    std::deque<int> ring;   // packet or -1, per beat
    int scattered = 0;
    std::vector<size_t> plio_pos_of(n_pk);
    for (int p = 0; p < P; p++) for (size_t i = 0; i < plio_packets[p].size(); i++) plio_pos_of[plio_packets[p][i]] = i;
    std::vector<int> rows_popped(n_pk, 0);
    const double word_rate = prm.aie_per_pl / prm.io_cpw;   // stream words a tile moves per PL cycle

    long cycle = 0;
    while (scattered < n_beats) {
        cycle++;
        if (cycle > 400L * n_beats + 1000000) { fprintf(stderr, "aie_pump_sim: no progress (deadlock in the model)\n"); exit(3); }
        // ---- scatter (consumes what the previous cycle left) ----
        if (!ring.empty()) {
            const int pk = ring.front();
            if (pk < 0) { ring.pop_front(); scattered++; }
            else if (rows_fifo[c.packets[pk].plio] > 0) { rows_fifo[c.packets[pk].plio]--; rows_popped[pk]++; ring.pop_front(); scattered++; }
            else res.scatter_idle++;
        }
        // ---- receivers ----
        for (int p = 0; p < P; p++) {
            const bool have_release = release_pos[p] < plio_packets[p].size() &&
                                      rows_landed[p][release_pos[p]] > release_row[p];
            if (have_release && rows_fifo[p] >= prm.rows_depth && !prm.decoupled_release) { res.receiver_stall++; continue; }
            if (have_release && rows_fifo[p] < prm.rows_depth) {
                rows_fifo[p]++;
                const int pk = plio_packets[p][release_pos[p]];
                if (++release_row[p] == c.packets[pk].beats) { release_pos[p]++; release_row[p] = 0; }
            }
            // receive one 128-bit answer beat
            double room = 4.0;
            while (room > 1e-9 && !out_path[p].empty() && out_path[p].front().avail > 1e-9) {
                Answer& front = out_path[p].front();
                const double take = std::min(room, front.avail);
                front.avail -= take; front.received += take; room -= take; out_words[p] -= take;
                const int pk = front.packet;
                const Packet& pkt = c.packets[pk];
                // rows land as the gradient words arrive, after the head beat: floor((received - 4) / 16)
                const int rows = (int)std::min<double>(pkt.beats, std::max(0.0, std::floor((front.received - 4 + 1e-9) / LANES)));
                rows_landed[p][plio_pos_of[pk]] = std::max(rows_landed[p][plio_pos_of[pk]], rows);
                if (front.received >= pkt.out_words - 1e-9) out_path[p].pop_front();
            }
        }
        // ---- tiles ----
        for (int p = 0; p < P; p++) {
            // the merge serves one tile's answer at a time
            if (merge_owner[p] < 0 && !merge_queue[p].empty()) {
                merge_owner[p] = merge_queue[p].front(); merge_queue[p].pop_front();
                phase[merge_owner[p]] = WRITE;
                out_path[p].push_back({tile_packet[merge_owner[p]], 0, 0});
            }
            for (int t = 0; t < T; t++) {
                const int id = p * T + t;
                switch (phase[id]) {
                case IDLE: {
                    // the stream head belongs to this tile's next packet?
                    if (!stream[p].empty() && c.packets[stream[p].front().first].tile == t) {
                        phase[id] = READ; tile_packet[id] = stream[p].front().first; tile_left[id] = c.packets[tile_packet[id]].in_words;
                    } else res.read_wait += 1.0 / (P * T);
                } /* fallthrough */
                case READ:
                    if (phase[id] == READ) {
                        double rate = word_rate;
                        while (rate > 1e-9 && !stream[p].empty() && stream[p].front().first == tile_packet[id] && tile_left[id] > 1e-9) {
                            auto& front = stream[p].front();
                            const double take = std::min({rate, front.second, tile_left[id]});
                            front.second -= take; stream_words[p] -= take; tile_left[id] -= take; rate -= take;
                            if (front.second <= 1e-9) stream[p].pop_front();
                        }
                        res.tile_busy += 1.0 / (P * T);
                        if (tile_left[id] <= 1e-9) { phase[id] = COMPUTE; tile_left[id] = c.packets[tile_packet[id]].compute * prm.compute_scale; }
                    }
                    break;
                case COMPUTE:
                    res.tile_busy += 1.0 / (P * T);
                    tile_left[id] -= prm.aie_per_pl;
                    if (tile_left[id] <= 0) { phase[id] = WAIT_MERGE; merge_queue[p].push_back(id); }
                    break;
                case WAIT_MERGE:
                    res.write_wait += 1.0 / (P * T);
                    break;
                case WRITE: {
                    if (tile_left[id] <= 0) tile_left[id] = c.packets[tile_packet[id]].out_words;
                    // the output path holds at most STREAM_BUF words beyond what the receiver takes
                    const double room = std::max(0.0, prm.stream_buf + 4 - out_words[p]);
                    const double take = std::min({word_rate, tile_left[id], room});
                    out_path[p].back().avail += take; out_words[p] += take; tile_left[id] -= take;
                    res.tile_busy += 1.0 / (P * T);
                    if (tile_left[id] <= 1e-9) { phase[id] = IDLE; merge_owner[p] = -1; tile_left[id] = 0; }
                    break;
                }
                }
            }
        }
        // ---- serializers: one PLIO beat a cycle into the stream path ----
        for (int p = 0; p < P; p++) {
            if (ser_beats_left[p] == 0 && !send[p].empty()) {
                const int pk = send[p].front(); send[p].pop_front();
                const Packet& pkt = c.packets[pk];
                const bool first = ser_packet[p] != pk;
                const bool last = ++packet_beats_issued[pk] == pkt.beats;   // entries serialized so far
                ser_beats_left[p] = (first ? 1 : 0) + 4 + (last && pkt.large ? 1 : 0);
                ser_packet[p] = pk;
            }
            if (ser_beats_left[p] > 0 && stream_words[p] + 4 <= prm.stream_buf + 4) {
                if (stream[p].empty() || stream[p].back().first != ser_packet[p]) stream[p].push_back({ser_packet[p], 0});
                stream[p].back().second += 4; stream_words[p] += 4;
                ser_beats_left[p]--;
            }
        }
        // ---- issue ----
        up_credit = std::min(up_credit + 1.0 / prm.up_cpb, 2.0);
        if (issued < n_beats && up_credit >= 1.0) {
            const int pk = c.ring[issued];
            if ((int)ring.size() >= prm.ring) res.issue_stall_ring++;
            else if (pk >= 0 && (int)send[c.packets[pk].plio].size() >= prm.send_depth) res.issue_stall_send++;
            else {
                ring.push_back(pk);
                if (pk >= 0) send[c.packets[pk].plio].push_back(pk);
                issued++; up_credit -= 1.0;
            }
        }
    }
    (void)T;
    res.cycles = cycle;
    return res;
}

}  // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: aie_pump_sim <config.toml> [measured_ms] [key=value ...]\n"); return 2; }
    double measured_ms = 0;
    Params prm;
    for (int a = 2; a < argc; a++) {
        std::string arg = argv[a];
        const size_t eq = arg.find('=');
        if (eq == std::string::npos) { measured_ms = atof(argv[a]); continue; }
        const std::string key = arg.substr(0, eq);
        const double v = atof(arg.c_str() + eq + 1);
        if (key == "plios") prm.plios = (int)v;
        else if (key == "tiles") prm.tiles_per_plio = (int)v;
        else if (key == "ring") prm.ring = (int)v;
        else if (key == "rows_depth") prm.rows_depth = (int)v;
        else if (key == "stream_buf") prm.stream_buf = (int)v;
        else if (key == "up_cpb") prm.up_cpb = v;
        else if (key == "io_cpw") prm.io_cpw = v;
        else if (key == "compute_scale") prm.compute_scale = v;
        else if (key == "decoupled") prm.decoupled_release = v != 0;
        else { fprintf(stderr, "unknown key %s\n", key.c_str()); return 2; }
    }
    int failures = 0;
    TileCost cost;
    failures += !fit_tile_cost(cost);

    sw_flat::PlacerConfig cfg = sw_flat::read_placer_config(argv[1]);
    cfg.dump_schedule_trace = false;
    sw_flat::Placer placer;
    placer.setup(cfg);
    std::vector<float> node_pos(placer.design.num_nodes());
    for (int node = 0; node < placer.design.num_nodes(); node++) node_pos[node] = placer.design.node_x[node];
    const packer::ChunkedDevice dev = packer::chunked_device_arrays(placer.chunked, 0, node_pos);

    int tile_next[64] = {};
    long beats = 0, pads = 0, packets = 0, pin_lanes = 0, slot_beats = 0;
    double tile_cycles = 0, in_words = 0, out_words = 0;
    std::map<std::string, long> hist;
    std::vector<Chunk> chunks;
    for (int k = 0; k < (int)dev.desc.size(); k++) {
        std::fill(tile_next, tile_next + 64, 0);   // every chunk restarts the rotation
        chunks.push_back(cut_packets(dev, k, prm, cost, tile_next));
        const Chunk& c = chunks.back();
        beats += (long)c.ring.size(); slot_beats += c.slot_beats;
        for (int pk : c.ring) pads += pk < 0;
        for (const Packet& p : c.packets) {
            packets++;
            tile_cycles += p.compute * prm.compute_scale + prm.io_cpw * (p.in_words + p.out_words);
            in_words += p.in_words; out_words += p.out_words;
            char key[32];
            snprintf(key, sizeof key, p.large ? "L span %d" : "S d%02d", p.degree_or_span);
            hist[key] += p.beats;
            if (!p.large) hist[std::string(key) + (p.beats == MAX_BLOCK_BEATS ? " full" : " short")]++;
        }
        const uint32_t* rec = &dev.records[(size_t)dev.desc[k].record_beat_offset * LANES];
        for (long w = 0; w < (long)dev.desc[k].num_beats * LANES; w++) pin_lanes += rec[w] != pinrec::EMPTY_RECORD;
        if ((long)c.ring.size() != dev.desc[k].num_beats) { printf("FAIL [2] chunk %d: ring %zu != %d beats\n", k, c.ring.size(), dev.desc[k].num_beats); failures++; }
    }
    printf("[info] %s: %zu chunks, %ld record beats (%ld pads), %ld packets, %ld pin lanes (%.1f %% of lanes), %ld slot beats\n",
           placer.design.name.c_str(), dev.desc.size(), beats, pads, packets, pin_lanes, 100.0 * pin_lanes / (beats * LANES), slot_beats);
    printf("[info] record beats by packet kind:");
    for (auto& [key, n] : hist) if (key.find("full") == std::string::npos && key.find("short") == std::string::npos) printf(" %s:%ld", key.c_str(), n);
    printf("\n");

    // Fixed part of a launch: build L, bigblue4 axis 0, 163,552 slot beats: load 208,688 + drain 204,129 + other 842 PL
    // cycles, host 4.260 ms vs 4.177 kernel. Scaled by slot beats; launch overhead as measured. Meow.
    const double fixed_cycles = (208688.0 + 204129.0) / 163552.0 * slot_beats + 842.0;
    const double launch_ms = 4.260 - 4.177;

    // Static bounds on the beat loop, PL cycles.
    const int lanes = prm.plios * prm.tiles_per_plio;
    const double bound_compute = tile_cycles / lanes / prm.aie_per_pl;
    const double bound_plio_in = in_words * prm.io_cpw / prm.aie_per_pl / prm.plios;   // a tile reads one word per io_cpw
    const double bound_plio_out = out_words * prm.io_cpw / prm.aie_per_pl / prm.plios;
    const double bound_upstream = beats * prm.up_cpb;
    printf("[info] beat-loop lower bounds (PL cycles): tile work %.0f (%.2f c/beat over %d tiles), PLIO in %.0f (%.2f), PLIO out %.0f (%.2f), "
           "upstream %.0f (%.2f)\n", bound_compute, bound_compute / beats, lanes, bound_plio_in, bound_plio_in / beats, bound_plio_out,
           bound_plio_out / beats, bound_upstream, bound_upstream / beats);

    auto run_model = [&](const Params& run) {
        SimResult total;
        for (const Chunk& c : chunks) {
            const SimResult r = simulate(c, run);
            total.cycles += r.cycles; total.tile_busy += r.tile_busy;
            total.read_wait += r.read_wait; total.write_wait += r.write_wait; total.issue_stall_ring += r.issue_stall_ring;
            total.issue_stall_send += r.issue_stall_send; total.receiver_stall += r.receiver_stall; total.scatter_idle += r.scatter_idle;
        }
        return total;
    };
    const SimResult total = run_model(prm);
    const double model_ms = (total.cycles + fixed_cycles) * 4e-6 + launch_ms;
    printf("[info] model beat loop %ld cycles (%.2f c/beat); tiles busy %.0f %% (idle waiting for input %.0f %%, waiting for the merge %.0f %%);"
           " issue stalled on ring %ld, on a send FIFO %ld; receiver stalls %ld; scatter idle %ld\n",
           total.cycles, (double)total.cycles / beats, 100.0 * total.tile_busy / total.cycles, 100.0 * total.read_wait / total.cycles,
           100.0 * total.write_wait / total.cycles, total.issue_stall_ring, total.issue_stall_send, total.receiver_stall, total.scatter_idle);
    printf("[info] model launch: beat loop %.3f ms + load/drain %.3f ms + launch %.3f ms = %.3f ms\n", total.cycles * 4e-6,
           fixed_cycles * 4e-6, launch_ms, model_ms);
    const double best_bound = std::max({bound_compute, bound_plio_in, bound_plio_out, bound_upstream});
    const bool consistent = total.cycles >= 0.99 * best_bound;
    printf("%s [3] beat loop %ld cycles >= the largest static bound %.0f\n", consistent ? "ok  " : "FAIL", total.cycles, best_bound);
    failures += !consistent;
    if (measured_ms > 0) {
        Params slow = prm;
        slow.compute_scale = 2 * prm.compute_scale;
        const long slow_cycles = run_model(slow).cycles;
        const double moved = (double)slow_cycles / total.cycles - 1;
        const bool io_bound = std::fabs(moved) < COMPUTE_TOL;
        // A design with few packets a tile is mostly pipeline fill and drain, where one tile's compute is on the path. Meow.
        const bool steady = packets >= STEADY_PACKETS_PER_TILE * lanes;
        printf("%s [4] tile compute x2: beat loop %ld -> %ld cycles (%+.1f %%, bound %.0f %%): %s%s\n",
               !steady ? "[info]" : io_bound ? "ok  " : "FAIL", total.cycles, slow_cycles, 100 * moved, 100 * COMPUTE_TOL,
               io_bound ? "I/O-bound, not compute-bound" : "compute matters",
               steady ? "" : " (not asserted: under STEADY_PACKETS_PER_TILE packets a tile, fill and drain dominate)");
        failures += steady && !io_bound;
        const bool lower = model_ms <= measured_ms;
        const double card_beat_loop = (measured_ms - launch_ms) / 4e-6 - fixed_cycles;
        printf("%s [5] model %.3f ms <= card %.3f ms; the model explains %.0f %% of the card's time, %.0f %% of its beat loop "
               "(card %.2f c/beat, model %.2f)\n", lower ? "ok  " : "FAIL", model_ms, measured_ms, 100 * model_ms / measured_ms,
               100 * total.cycles / card_beat_loop, card_beat_loop / beats, (double)total.cycles / beats);
        failures += !lower;
    }
    printf("%s %s\n", failures ? "FAIL" : "PASS", placer.design.name.c_str());
    return failures ? 1 : 0;
}
