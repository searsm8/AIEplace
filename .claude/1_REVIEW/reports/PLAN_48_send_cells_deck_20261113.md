# PLAN #48: slide deck brief, "send cells, not deposits" for `bin_density_CU`

*2026-11-13. Branch `claude/bin-density-cu-4fbfc0`. A short deck (8 slides) proposing a restructure of the deposit so
it routes. Slide by slide, enough to build the .pptx; the .pptx is not built. An idea, not a measured design: every
number below is either measured (marked) or a hand estimate (marked "est."). Meow.*

**Figures:** one exists: `.claude/2_ARTIFACTS/48_routed/place_map_bd_tiles_20261113.png` (routed die view). The
others are block diagrams to draw (described per slide).

**Sources:** [[HANDOFF_48_bin_density_routed_20261112.md]] (routed builds, utilization by structure, congestion
windows, die view), `pl/src/modules/bin_density_CU.hpp` (the 4-producer CU, commit 0a321cf),
[[PLAN_48_bin_density_deck_20261030.md]] (the earlier deck: banks, interleave, FIFOs).

## Slides

### 1. Title
- **Title:** Send cells, not deposits: making the density deposit routable
- **Key message:** The deposit's arithmetic fits; its wiring does not. Move the last step of the arithmetic to the
  memory, and the wires shrink about 6×.
- **Bullets:** TODO #48; `bin_density_CU` on the VCK5000; 4 producers × 64 URAM banks.

### 2. What the deposit does (recap)
- **Key message:** Every cell adds its overlap area into up to 4 × 4 bins; the bins live in 64 URAM banks.
- **Diagram:** a cell's 4 × 4 window over the bin grid; bin (col, row) colour-coded by bank 8·(col mod 8) + row mod 8.
- **Bullets:**
  - Cyclic (low-order) interleave in 2-D: any window up to 8 × 8 hits 64 different banks, so one cell never collides
    with itself.
  - Each bank does one read-add-write per cycle: 64 bin updates per cycle in all.
  - A cell touches ~5.9 bins on average (measured, bank-fifo-model): the banks could take ~11 cells per cycle.

### 3. Today: producers compute everything and route each deposit
- **Key message:** A producer turns one cell into up to 16 deposits and sends each to the FIFO of the bank that owns
  its bin.
- **Diagram:** 4 producers on the left, 64 banks on the right, a full mesh between them through 4 × 64 = 256 FIFOs
  (one per producer-bank pair, so two producers can hit one bank in the same cycle).
- **Bullets:**
  - Per producer per cell: window, 4 + 4 overlaps, 16 amounts `ow[c] · (oh[r] · weight)`, 16 roundings to fixed point.
  - Each deposit is 49 bits (16-bit address, 32-bit amount, `last`): 4 × 64 × 49 = **12,544 wires** into the banks
    (25,088 at 8 producers).
  - The "fill": each of 64 bank outputs selects one of the 16 amounts: ~15 K LUT per producer (est.).

### 4. Why it doesn't route
- **Key message:** The banks are pinned to two URAM columns, so every producer's 64 outputs funnel into two strips.
- **Figure:** `place_map_bd_tiles_20261113.png`.
- **Bullets (measured, routed alone at 250 MHz, 8 producers):**
  - Congestion level 7 (global and timing) in every build; the router gives up optimizing timing; 48 K-79 K failing
    endpoints, WNS −1.0 to −2.0 ns.
  - The 128 URAMs sit in two columns spanning nearly the full die height; the level-7 windows are the bands between
    the producers (red) and those columns.
  - In the level-7 windows 62-69 % of the cells are the bank FIFOs' level, 21-24 % `drain_banks`.
  - Producers are 67 % of the CU's 250 K LUT; the fill is most of each producer.
- **Notes:** 4 producers (build `bd_p4`, routing) halves the mesh; whether that alone reaches level 5 is open. This
  deck is the plan if it does not, or to buy margin for the force gather.

### 5. The idea: bank-column units
- **Key message:** Broadcast a compact "prepared cell" to 8 units that sit beside the URAMs; each unit makes only its
  own deposits.
- **Diagram:** 4 producers → 4 broadcast lanes running along the two URAM columns → 8 bank-column units, 4 per URAM
  column; each unit owns the 8 banks of one bank column (col mod 8 = c), i.e. 16 URAMs, placed next to them.
- **Bullets:**
  - Producers keep the window, the overlaps and the weight: they send `col_lo, row_lo`, `ow[0..3]`,
    `oh·weight[0..3]` and validity, ~284 bits per cell (est.).
  - A 4-wide window covers at most one column with col mod 8 = c, so **a unit makes at most 4 deposits per cell,
    into 4 different banks of its 8**: column j = (c − col_lo) mod 8 if j < 4, rows r = 0..3.
  - The per-bank FIFOs (one per lane) move inside the units: same count (4 × 64), but 1 unit wide, not die wide.

### 6. Inside a unit
- **Key message:** A unit is a small, local version of today's producer-plus-bank path.
- **Diagram:** one unit: 4 lane inputs → "is my column in the window?" → 4 multiplies `ow[j] · ohw[r]` and 4
  roundings per lane → 4 × 8 local FIFOs → 8 banks with today's read-add-write and forwarding.
- **Bullets:**
  - The same float expression and the same rounding as today, so the map stays **bit-exact** (the bank adds are
    integers: order and grouping never matter).
  - The forwarding (depth 6) and the `read_nb` drain are unchanged; co-simulation re-proves them.
  - The broadcast lanes are pipelined trunks with a stall back to the reader (skid buffers, no combinational
    back-pressure across the die).

### 7. What it costs
- **Key message:** ~6× fewer wires into the URAM columns, for ~64 more DSP; throughput unchanged.
- **Table:**

  | | today, 4 producers | send cells, 4 lanes |
  |---|---|---|
  | wires into the URAM columns | 12,544 point to point (measured design) | ~2 × 1,140 broadcast trunk (est.) |
  | FIFOs | 256, die wide | 256, inside 8 units |
  | DSP | 4 × 38 = 152 (C-synth) | 4 × 22 + 8 × 16 = 216 (est.) |
  | fill LUT | ~15 K per producer (est.) | none; each unit's column select is 8:1 on 4 lanes (est. small) |
  | cells per cycle | ≤ 4 (one per lane) | ≤ 4, same bank-FIFO behaviour |
  | bit-exact | yes | yes |
- **Notes:** The extra DSP is the 16 amount multiplies per lane being provisioned in every unit (each unit must take
  4 cells a cycle, though only half the units are active for a given cell). 8 producers' worth today is 304 DSP.

### 8. Risks and next steps
- **Risks:**
  - The units still need 4 deposits × 4 lanes per cycle into 8 banks: per-unit FIFO congestion is local but real.
  - A stalled unit stalls a whole lane (as a full FIFO stalls a producer today): same throughput in the model, but
    the stall must be registered, not combinational (the lesson of the gradient CU).
  - Floorplanning 8 units onto two URAM columns is a new constraint (Pblocks).
- **Next steps:** (1) read `bd_p4`; if it lands at ≤ 5, stop here. (2) Otherwise build the units: sw_flat needs no
  change (same golden), `check-bin-density` and co-simulation gate it, then route alone.
