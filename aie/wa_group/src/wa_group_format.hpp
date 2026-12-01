#ifndef AIE_WA_GROUP_FORMAT_HPP
#define AIE_WA_GROUP_FORMAT_HPP

// wa_group_format.hpp -- the stream contract between the PL and the wa_group AIE tile.
// Plain C++ with no AIE or HLS headers, so the PL, the g++ model and the harness share it.
//
// One tile call is one stream of float vectors (8 floats each, one per vector lane):
//
//   config vector      [0] inv_gamma       [1] inv_lut_step      [2] lut_size
//   LUT vectors        ceil(lut_size / 8) vectors: lut[i] = exp(-i * step), i < lut_size
//   then, per group:
//     group vector     [0] degree d (1..MAX_DEGREE); 0 ends the call
//     d pin vectors    lane n of vector j = absolute position of pin j of net n of the group
//
// A group is 8 nets of one degree d, one net per lane, so every reduction over a net's pins is
// an elementwise vector add over successive vectors. A group with fewer than 8 nets is padded
// with lanes whose position is 0 in every vector (exp(0) = 1, so nothing overflows); the PL
// drops those lanes' results.
//
// The tile answers, per group, with d gradient vectors (pin j of net n, in the same order) then
// one HPWL vector (max - min of each net). The config and LUT vectors are not answered. Meow.

namespace wagroup {

constexpr int VEC        = 8;     // AIE1 fp32 vector lanes
constexpr int MAX_DEGREE = 96;    // ignore_net_degree: the largest net the placer keeps
constexpr int LUT_MAX    = 256;   // the PL's GRAD_LUT_MAX; every host table is 242 entries

constexpr int CONFIG_INV_GAMMA    = 0;
constexpr int CONFIG_INV_LUT_STEP = 1;
constexpr int CONFIG_LUT_SIZE     = 2;

constexpr int lut_vectors(int lut_size) { return (lut_size + VEC - 1) / VEC; }

// 1/x for a positive normal x: the seed is the integer trick RECIP_MAGIC - bits(x) (relative error
// < 12 %), refined by RECIP_STEPS Newton steps r = r (2 - x r). Built only from integer subtract and
// fp32 multiply/subtract, so the g++ model and the tile agree bit for bit; aie::inv's hardware seed
// could not be reproduced off the array. The harness bounds its error against a true divide. Meow.
constexpr unsigned RECIP_MAGIC = 0x7EF311C7u;
constexpr int      RECIP_STEPS = 4;

} // namespace wagroup

#endif // AIE_WA_GROUP_FORMAT_HPP
