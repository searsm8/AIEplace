#ifndef SW_FLAT_STEP_CONSTANTS_HPP
#define SW_FLAT_STEP_CONSTANTS_HPP

// step_constants -- the host fills iteration_update_CU's slot table and words (format/slot_constants.hpp).
// Rows are keyed on (width, height) bits, so area and the die ranges cannot differ inside a row. A slot that
// is not movable keeps word 0: STEP masks it. Meow.

#include "format/slot_constants.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <utility>
#include <vector>

namespace sw_flat {

struct StepConstants {
    std::vector<pinrec::SlotConstants> table;
    std::vector<pinrec::SlotWordBeat>  words;   // per beat
};

// width / height / pins by slot; `movable` holds every OWNED and FILLER slot. clamp_size, die: x then y. Meow.
inline StepConstants build_step_constants(long num_slots, const std::vector<long>& movable, const std::vector<float>& width,
                                          const std::vector<float>& height, const std::vector<float>& pins,
                                          const float clamp_size[2], const float die[2]) {
    auto bits_of = [](float value) { uint32_t b; std::memcpy(&b, &value, sizeof b); return b; };
    StepConstants out;
    out.words.assign(num_slots / pinrec::LANES, pinrec::SlotWordBeat{});
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> row_of;
    for (long slot : movable) {
        const auto key = std::make_pair(bits_of(width[slot]), bits_of(height[slot]));
        auto it = row_of.find(key);
        if (it == row_of.end()) {
            it = row_of.emplace(key, (uint32_t)out.table.size()).first;
            pinrec::SlotConstants row;
            pinrec::die_range(width[slot], clamp_size[0], die[0], row.die_lo_x, row.die_hi_x);
            pinrec::die_range(height[slot], clamp_size[1], die[1], row.die_lo_y, row.die_hi_y);
            row.area = width[slot] * height[slot];
            out.table.push_back(row);
        }
        const uint32_t pin_count = (uint32_t)pins[slot];
        if (out.table.size() > (size_t)pinrec::SLOT_TABLE_ROWS || pin_count >> pinrec::SLOT_WORD_PIN_BITS) {
            fprintf(stderr, "build_step_constants: %zu rows or %u pins do not fit the device's table\n", out.table.size(), pin_count);
            exit(1);
        }
        out.words[slot / pinrec::LANES].word[slot % pinrec::LANES] = it->second << pinrec::SLOT_WORD_PIN_BITS | pin_count;
    }
    return out;
}

} // namespace sw_flat

#endif // SW_FLAT_STEP_CONSTANTS_HPP
