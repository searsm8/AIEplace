#ifndef PL_FORMAT_SLOT_CONSTANTS_HPP
#define PL_FORMAT_SLOT_CONSTANTS_HPP

// slot_constants -- what never changes per slot, for iteration_update_CU's STEP: a table with one row per
// distinct (width, height) and one 32-bit word per slot, so 6 per-slot DDR arrays become 1. At most 105 rows
// and 14,002 pins on the 44 designs (REPORT_45_update_traffic_20261102.md). Filled by the host,
// host/sw_flat/step_constants.hpp. Meow.

#include "format/pin_record.hpp"

namespace pinrec {

constexpr int SLOT_TABLE_ROWS = 128;
constexpr int SLOT_WORD_PIN_BITS = 24;   // every count below 2^24 is exact in a float

struct SlotConstants { float die_lo_x, die_hi_x, die_lo_y, die_hi_y, area; };
struct SlotWordBeat  { uint32_t word[LANES]; };   // one 512-bit DDR beat: table row << PIN_BITS | pins

// enforce_die_boundaries' range for a lower-left coordinate, one axis. die: sw_flat's int die size as float;
// clamp_size: bin * (float)M_SQRT2, or 0 with enable_density_clamp off. Meow.
inline void die_range(float size, float clamp_size, float die, float& lo, float& hi) {
    const float expanded = size < clamp_size ? clamp_size : size;
    lo = 0.5f * (expanded - size);
    hi = die - 0.5f * (expanded + size);
    if (lo > hi) lo = hi = 0.5f * (die - size);
}

} // namespace pinrec

#endif // PL_FORMAT_SLOT_CONSTANTS_HPP
