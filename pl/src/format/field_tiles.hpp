#ifndef FIELD_TILES_HPP
#define FIELD_TILES_HPP

// field_tiles.hpp -- the DDR layout of the electric field Ex, Ey: efield_CU writes it, density_force_CU reads it.
//
// The field is grid x grid floats, bin (col, row). Each column's rows are 16 to a beat, as in rho_DDR. The beats
// are grouped into 32 x 32 tiles, each tile 64 consecutive beats (4 KB). The tiles go in column-band order: band b
// holds columns 32b .. 32b + 31, and its tiles run row tile 0, 1, ... A tile lists its 32 columns in order, two
// beats each (rows 32t .. +15, then +16 .. +31).
//
// Why tiles: efield_CU writes each pass transposed. In column order a transposed band lands as 2-beat pieces 4 KB
// apart, which DDR serves one lonely write at a time (14.4 ms of a 3.3 ms solve, REPORT_45_field_compare). In tiles
// a transposed band is 32 whole tiles, each one 64-beat burst, and the next pass still reads a band as one burst.
// EXPLAINER_45_field_ddr_20261124.md. Meow.

#include "format/pin_record.hpp"

#include <cstddef>

namespace fieldtile {

constexpr int TILE       = 32;                                    // bins a tile side
constexpr int TILE_BEATS = TILE * TILE / pinrec::LANES;           // 64

// The beat holding bin column `col`, rows 16k .. 16k + 15. Meow.
inline size_t beat_of(int col, int k, int grid) {
    return (size_t)(col / TILE) * (grid / TILE) * TILE_BEATS + (size_t)(k / 2) * TILE_BEATS + (col % TILE) * 2 + k % 2;
}

// Host and test side: a column-order field (bin = col * grid + row) to tiles and back. Meow.
inline void to_tiles(const float* column_order, float* tiled, int grid) {
    for (int col = 0; col < grid; col++)
        for (int k = 0; k < grid / pinrec::LANES; k++)
            for (int j = 0; j < pinrec::LANES; j++)
                tiled[beat_of(col, k, grid) * pinrec::LANES + j] = column_order[(size_t)col * grid + k * pinrec::LANES + j];
}
inline void from_tiles(const float* tiled, float* column_order, int grid) {
    for (int col = 0; col < grid; col++)
        for (int k = 0; k < grid / pinrec::LANES; k++)
            for (int j = 0; j < pinrec::LANES; j++)
                column_order[(size_t)col * grid + k * pinrec::LANES + j] = tiled[beat_of(col, k, grid) * pinrec::LANES + j];
}

} // namespace fieldtile

#endif
