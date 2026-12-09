#ifndef AIE_WA_GROUP_FORMAT_HPP
#define AIE_WA_GROUP_FORMAT_HPP

// wa_group_format.hpp -- the packet contract between the PL pump and the wa_group AIE tiles.
// Plain C++ with no AIE or HLS headers, so the PL, the g++ model and the harness share it.
//
// The PL sends pin positions in the pin-record stream's own order (format/pin_record.hpp: 16 lanes a
// beat, small nets of one degree packed whole into a beat, large nets one per beat run) and gets the
// gradients back in the same order, so its gather and scatter-add stay the hpwl_gradient_CU's. The
// TILE regroups the pins into net-per-lane vectors (8 nets, pin j of each in vector j) as it reads
// them, by a per-degree address table: the stream is one 32-bit word per cycle either way.
//
// Everything travels as 32-bit words in packets (AIE packet switching: one PLIO feeds several tiles
// through a pktsplit, the answers come back through a pktmerge). Every packet is a whole number of
// 128-bit PLIO beats, because TLAST is per beat on the PL side. Head beat of every packet:
//
//   word 0   AIE packet header (stream-switch route; the tile reads it and drops it)
//   word 1   command
//   word 2   tag: opaque to the tile, echoed in the answer (the PL's reorder-buffer row)
//   word 3   argument
//
//   CMD_SMALL   arg = degree d (2..16) | beats << 8.  Body: `beats` record beats of 16 words, all of
//               degree d (bubbles included), beats <= MAX_BLOCK_BEATS. EMPTY lanes carry 0.
//               Answer: head, the same beats of gradients (EMPTY lanes 0), then 8 HPWL words per
//               group of 8 nets the block holds (dead nets 0).
//   CMD_LARGE   arg = span s (2..MAX_SPAN). Body: the net's s real beats (pads dropped), then a counts beat
//               [counts 0-3, counts 4-7, 0, 0]: each beat's live lanes as bytes (pins start at lane 0, packer
//               rule L3). The counts come last because the PL knows them only once it has read the net's
//               last beat. Answer: head, s gradient beats, [HPWL, 0, 0, 0].
//   CMD_CONFIG  arg = lut_size. Body [inv_gamma, inv_lut_step, 0, 0] then the LUT padded to a beat
//               (lut[i] = exp(-i * step)). No answer. Sent to every tile whenever gamma changes.
//   CMD_FLUSH   no body; the tile answers with the head beat alone. The pump sends one to every tile at a
//               chunk's end: a PLIO's answer receiver stops once all its tiles have answered it.
//   CMD_END     ends the kernel call (simulation only; on the card the tiles run forever). Meow.

namespace wagroup {

constexpr int VEC        = 8;     // AIE1 fp32 vector lanes
constexpr int BEAT       = 4;     // 32-bit words per 128-bit PLIO beat
constexpr int HEAD_WORDS = 4;
constexpr int LANES      = 16;    // pinrec::LANES: record lanes per record beat
constexpr int MIN_DEGREE = 2;
constexpr int MAX_SMALL  = 16;    // small nets: degree 2..16, packed whole into a beat
constexpr int MAX_SPAN   = 8;     // pinrec::MAX_SPAN: a large net's real beats
constexpr int MAX_DEGREE = 96;    // ignore_net_degree: the largest net the placer keeps
constexpr int LUT_MAX    = 256;   // the PL's GRAD_LUT_MAX; every host table is 242 entries

constexpr int CMD_END    = 0;
constexpr int CMD_SMALL  = 1;
constexpr int CMD_LARGE  = 2;
constexpr int CMD_FLUSH  = 3;
constexpr int CMD_CONFIG = -1;

constexpr int lut_words(int lut_size) { return (lut_size + BEAT - 1) / BEAT * BEAT; }

// A small-net block: up to 8 consecutive beats of one degree. A degree-d beat holds m = 16 / d nets
// (lanes k*d .. k*d+d-1, packer rule B2), so 8 beats hold 8m nets = m whole groups of 8, and m * d <= 16
// pin-vectors: 9..16 for every degree, enough for the tile to pipeline its loops. Meow.
constexpr int nets_per_beat(int degree) { return LANES / degree; }
constexpr int MAX_BLOCK_BEATS = 8;
constexpr int MAX_BLOCK_WORDS = MAX_BLOCK_BEATS * LANES;   // 128, also MAX_SPAN * LANES

// Where the tile puts record word w (beat w / 16, lane w % 16) of a degree-d block: group g = n / 8,
// pin j, vector lane n % 8 of the net n = beat * m + lane / d, at g * 8d + j * 8 + n % 8. Lanes past
// m * d hold no net and go to `dump` (a slot past the groups). Meow.
inline int small_word_index(int degree, int word, int dump) {
    const int beat = word / LANES, lane = word % LANES, m = nets_per_beat(degree);
    if (lane >= m * degree) return dump;
    const int net = beat * m + lane / degree, pin = lane % degree;
    return (net / VEC) * VEC * degree + pin * VEC + net % VEC;
}

// The tile's exp table: entry k (16 B) = {value, slope} for LUT index k - 1, so index -1 exists:
//   entry 0 = {1, 0}, entry k = {lut[k-1], lut[k] - lut[k-1]} (1 <= k < lut_size), entry lut_size = {0, 0}.
// See wa_group_model.hpp lut_exp_index for why index -1 and the zero entry are there. Meow.
constexpr int PAIR_FLOATS = 4;

// Magic constants for float -> integer without a conversion instruction (AIE1 has none in the vector
// unit; aie::to_fixed called a software routine). Adding ROUND_MAGIC = 2^23 to h in [0, 2^22) rounds h
// to an integer k (fp32 ulp is 1 in [2^23, 2^24)). t - OFFSET_SHIFT = k + 2^19 exactly, whose ulp is
// 1/16, so its bits minus OFFSET_MAGIC_BITS are 16 k: the byte offset of table entry k. Meow.
constexpr float    ROUND_MAGIC       = 8388608.0f;              // 2^23
constexpr float    OFFSET_SHIFT      = 8388608.0f - 524288.0f;  // 2^23 - 2^19, exact
constexpr unsigned OFFSET_MAGIC_BITS = 0x49000000u;             // bits of 2^19

// 1/x for a positive normal x: the seed is the integer trick RECIP_MAGIC - bits(x) (relative error
// < 12 %), refined by RECIP_STEPS Newton steps r = r (2 - x r). Built only from integer subtract and
// fp32 multiply/subtract, so the g++ model and the tile agree bit for bit; aie::inv's hardware seed
// could not be reproduced off the array. The harness bounds its error against a true divide. Meow.
constexpr unsigned RECIP_MAGIC = 0x7EF311C7u;
constexpr int      RECIP_STEPS = 3;   // 2 ULP of a true divide; 4 steps gave 1 ULP for 25 more bundles a group. Meow.

} // namespace wagroup

#endif // AIE_WA_GROUP_FORMAT_HPP
