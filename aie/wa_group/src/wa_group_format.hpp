#ifndef AIE_WA_GROUP_FORMAT_HPP
#define AIE_WA_GROUP_FORMAT_HPP

// wa_group_format.hpp -- the packet contract between the PL pump and the wa_group AIE tiles.
// Plain C++ with no AIE or HLS headers, so the PL, the g++ model and the harness share it.
//
// Everything travels as 32-bit words in packets (AIE packet switching: one PLIO feeds several tiles
// through a pktsplit, the answers come back through a pktmerge). Every packet is a whole number of
// 128-bit PLIO beats, because TLAST is per beat on the PL side. Every packet starts with a head beat:
//
//   word 0   AIE packet header (stream-switch route; the tile reads it and drops it)
//   word 1   command: degree d (1..MAX_DEGREE) = one group; CMD_CONFIG; CMD_END
//   word 2   tag: opaque to the tile, echoed in the answer (the PL's group id)
//   word 3   for CMD_CONFIG the LUT size; else 0
//
// CMD_CONFIG body:  [inv_gamma, inv_lut_step, 0, 0] then the LUT, lut_size floats padded to a beat
//                   (lut[i] = exp(-i * step)). No answer. Sent to every tile whenever gamma changes.
// group body:       d pin vectors of 8 floats: lane n of vector j = position of pin j of net n.
//                   A group is 8 nets of one degree d, one net per lane, so every reduction over a
//                   net's pins is an elementwise vector op over successive vectors. A group with
//                   fewer than 8 nets pads lanes with position 0 (exp(0) = 1, nothing overflows).
// group answer:     head beat [header, d, tag, 0], d gradient vectors (pin j of net n, same order),
//                   then one HPWL vector (max - min per net).
// CMD_END           ends the kernel call (simulation only; on the card the tiles run forever). Meow.

namespace wagroup {

constexpr int VEC        = 8;     // AIE1 fp32 vector lanes
constexpr int BEAT       = 4;     // 32-bit words per 128-bit PLIO beat
constexpr int HEAD_WORDS = 4;
constexpr int MAX_DEGREE = 96;    // ignore_net_degree: the largest net the placer keeps
constexpr int LUT_MAX    = 256;   // the PL's GRAD_LUT_MAX; every host table is 242 entries

constexpr int CMD_END    = 0;
constexpr int CMD_CONFIG = -1;

constexpr int lut_words(int lut_size) { return (lut_size + BEAT - 1) / BEAT * BEAT; }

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
constexpr int      RECIP_STEPS = 4;

} // namespace wagroup

#endif // AIE_WA_GROUP_FORMAT_HPP
