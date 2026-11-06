# REPORT #48: force gather — field-read conflicts and the first `density_force_CU` (2026-11-06)

**Summary.** Plan steps 2 and 3 of [[PLAN_48_density_force_20261106.md]] are done, and step 4's C-synthesis
has run (results below).
- **Read conflicts (step 2).** Two lanes never conflict: 2.0 cells/cycle, checked on every design. Four lanes
  issued in order give **3.4–3.7** cells/cycle at iteration 30, and out of order **3.6–4.0**. Eight lanes give
  only 4.3–5.3 in order, and 5.4–7.2 with a 64-cell reorder window. Every 4-lane figure is within 10% of
  the ideal 4.0, so four lanes need no out-of-order issue. Eight lanes would need it, and still lose up to
  a third. At iteration 1, when the cells are still clumped, four lanes give only 2.6–3.0.
- **CU (step 3).** `pl/src/modules/density_force_CU.hpp` uses 2 lanes, a static port per lane and no
  scheduler. It is **bit-exact against `separable_force` on both axes**: `make -C host/sw_flat
  check-density-force` passes on **44/44** designs. Mutants are caught: E one ulp up, a slow
  slot dropped, and the bin-by-bin summation order.
- **C-synth (step 4, standalone):** II=1 on `walk_steps` and `load_field_beats`. But **118 DSP** (53 are free), **172 K LUT** (19%), and an estimated Fmax of **200 MHz** against the 300 MHz target. The 2-lane gather alone does not fit the budget yet.

## 1. The read-conflict model (plan step 2)

`host/sw_flat/model/gather_read_model.cpp`, run with `make -C host/sw_flat gather-read-model`
(`model/gather_read_model.sh`, logs in `build/gather_read_runs/`). It runs sw_flat_place with the device's
density settings (deposit = "fixed", bin_index = "multiply", B', separable) to iteration N on the D6
config, grid ≤ 1024. Then it streams the fast slots (OWNED and FILLER that pass fits_window) in COMBINE's walk order (ascending
slot: each chunk's owned beats, then the filler tail). Each cell reads the bins of its window, one per bank
(64 banks, 8×8-interleaved, 2 ports each). The padded positions read nothing.
- **in-order:** each cycle, take cells in stream order while every bank each one reads still has a
  free port. The first cell that doesn't fit waits for the next cycle.
- **ooo-W:** each cycle, scan the W oldest unissued cells, oldest first, and issue any that fit, up to
  L of them. The output still has to leave in slot order, so W is the reorder buffer this would need.

Cells per cycle (the ideal is L). Reads per cell are 5.8–5.9 on all four designs, so with every one of
the 128 ports busy the banks could serve ~22 cells/cycle. The banks are not what limits this; the
overlap between neighbouring windows is.

**Iteration 30 (the plan's point):**

| design | grid | fast cells | slow | L=2 | L=4 in-order | L=4 ooo-16 | L=4 ooo-64 | L=8 in-order | L=8 ooo-16 | L=8 ooo-64 |
|---|---|---|---|---|---|---|---|---|---|---|
| ispd2005/bigblue4 | 1024 | 5,054,688 | 74 | 2.000 | 3.729 | 3.947 | 3.955 | 5.295 | 6.876 | 7.176 |
| ispd2005/adaptec1 | 512 | 370,962 | 9 | 2.000 | 3.457 | 3.702 | 3.727 | 4.520 | 5.674 | 5.989 |
| mms/adaptec2 | 1024 | 604,958 | 956 | 2.000 | 3.372 | 3.617 | 3.652 | 4.302 | 5.245 | 5.444 |
| mms/newblue2 | 1024 | 938,375 | 4,933 | 2.000 | 3.539 | 3.790 | 3.814 | 4.722 | 6.024 | 6.356 |

**The same at iteration 1 and iteration 300** (`ITERATION=1|300`), to show how much the numbers depend on
how far placement has got:

| design | it | L=4 in-order | L=4 ooo-64 | L=8 in-order | L=8 ooo-64 |
|---|---|---|---|---|---|
| bigblue4 | 1 | 3.000 | 3.243 | 3.566 | 4.227 |
| bigblue4 | 300 | 3.805 | 3.990 | 5.614 | 7.681 |
| adaptec1 | 1 | 2.601 | 2.655 | 2.905 | 3.103 |
| adaptec1 | 300 | 3.696 | 3.994 | 5.132 | 7.428 |
| mms/adaptec2 | 1 | 2.958 | 3.103 | 3.514 | 4.007 |
| mms/adaptec2 | 300 | 3.543 | 3.838 | 4.727 | 6.341 |
| mms/newblue2 | 1 | 2.839 | 2.971 | 3.301 | 3.717 |
| mms/newblue2 | 300 | 3.633 | 3.942 | 4.933 | 6.926 |

**What decides the lane count.**
- Out-of-order issue buys little at 4 lanes: ≤ 0.3 cells/cycle, plus a reorder buffer and a scan over the
  window. In-order is the right scheduler there.
- At 8 lanes, in-order loses 30–45% of the lanes, and even a 64-cell window does not reach 8. Eight lanes
  pay off only with out-of-order issue.
- Early iterations are the worst case: the cells sit on top of each other, so consecutive windows share
  banks. Iteration 1 at 4 lanes is 2.6–3.0. Those iterations are few.
- COMBINE takes 8 slots/cycle (16 lanes at II=2), so at 2 lanes the gather paces COMBINE at a quarter of
  its rate. bigblue4: ~5.05 M cells / 2 ≈ 2.5 M cycles per axis (8.4 ms at 300 MHz), against ~0.6 M cycles of
  COMBINE. At 4 lanes in order (3.73) that is ~1.36 M cycles, 4.5 ms.
- Lanes cost DSP (C-synth section), and the budget has 53 DSP free. **Recommendation: build 2 lanes now**
  (always conflict-free, no arbiter), and **move to 4 lanes in order** once the DSP budget allows.
  The model says that gets ~1.8×. That choice is Mark's.

The model counts only bank-port conflicts. It assumes a cell's 16 values arrive together. Its lookahead
ignores the reorder buffer's own cost and any pipeline bubbles at segment boundaries (≤ 4 segments).

## 2. `density_force_CU` (plan step 3)

`pl/src/modules/density_force_CU.hpp`, one axis per call:
- **load_field:** E_a goes from DDR (col-major beats) into the 64-bank layout, `rho_word`s holding float
  bits. That is bin_density_CU's `load_base` walk, so in step 4 the gather can run on bin_density_CU's own
  `rho_URAM`.
- **slow_forces:** the wide footprints first. Each slow slot is summed per bank-aligned 4×4 tile, tile column then tile
  row, each tile's chain from zero, then the tiles are added in that order and the sum multiplied by `(λ·w)`.
  The results go into `slow_BRAM` (≤ SLOW_MAX = 8192; the most on any design is 4,933, mms).
- **walk:** COMBINE's segment walk (`chunks[k].slot_beat_offset`, `first_borrowed_slot / 16`, then the
  filler tail). Two lanes per cycle, 8 cycles per beat. A fast cell runs the padded 4×4 chain. A slow slot
  takes its value from `slow_BRAM`: the list is ascending, so the next entry is the only one that can
  match. Any other lane emits 0.
- **The chain** is `separable_force`'s, term for term:
  `F = 0; for col { s = 0; for row s += oh·E; F += ow·s }; force = (λ·w)·F`.
  Padding positions take ow = oh = 0 and E = 0 (selected, never read, so URAM garbage can't make a NaN).
  This is exact because a chain that starts at +0 never holds −0, so adding a ±0 product changes no bits.
- **Ports:** each lane reads all 64 banks once per cycle (a constant bank index, a per-lane address, the
  deposit's fill turned around), so HLS sees two reads per true-dual-port bank. A 64:1 select per window
  position then picks the value.

**Bug check on the golden:** none found. `separable_force` was not changed.

### Verification — `make -C host/sw_flat check-density-force`
`host/sw_flat/test/density_force_check.cpp` plus `test/density_force_check.sh`, the 44 designs at grid ≤ 1024,
30 iterations in, both axes. Verdicts:
- [1] every OWNED/FILLER force is bit-equal to `separable_force(slot, density_weight)`, every other lane is
  0, and the beat count is COMBINE's;
- [2] every movable slot and every slow slot lies in the walk; the slow count fits SLOW_MAX;
- [3] mutant: every bin of E one ulp up. More than half the forces must change. Observed: 41,800 of 61,568
  (fft_a), 260,825 of 371,033 (mms/adaptec1). A *single*-bin nudge was tried first and missed on
  mms/adaptec1: the bin was on the window's edge and its change was lost in the sum's rounding. That
  was a weak mutant, not a weak check;
- [4] mutant: the last slow slot dropped from the list. Its force must change;
- [5] the bin-by-bin sum (`force_sum = "bins"`) must differ from the CU somewhere. It does, on 55%
  (fft_a) and 59% (mms/adaptec1) of slots, so the check really does tell summation orders apart.

Result: **44 of 44 PASS** (log `host/sw_flat/build/density_force_44.txt`, per design in
`build/density_force_logs/`).

## 3. C-synthesis (plan step 4, standalone)

`pl/synth/density_force_CU/` (`density_force_CU_top.cpp`, `synth_check.tcl`; VC1902, 3.33 ns). This is the
gather on its own, with its own 128-URAM field. It is not yet inside `bin_density_CU`.

Run: `vitis_hls -f synth_check.tcl`, 6 min (log `run.log`, report `synth_check_prj/sol1/syn/report/`).

| loop | II | depth | notes |
|---|---|---|---|
| walk_steps | 1 | 39 | 2 cells/cycle, 8 cycles per beat |
| load_field_beats | 1 | 4 | one beat per cycle, 0.22 ms at 1024 |
| slow_tiles | 1 (!) | 40 | a loop-carried float add at II=1: see below |
| load_table | 2 | 76 | two gmem3 reads per entry (20 B over 512 b); ≤ 128 entries, harmless |

| | BRAM_18K | DSP | FF | LUT | URAM |
|---|---|---|---|---|---|
| density_force_CU_top | 32 | **118** | 154 K | **172 K** (19%) | 64 (est.) |

- **DSP 118** for 2 lanes, ~59 per lane: the 20-deep chain (20 mul + 20 add), the window, and the 8 overlap
  lengths. The budget has 53 free, so this needs the AIE plan's B + C or the WA move, as the plan said.
  One cheap saving: form λ·w once per footprint entry at `load_table`, not per cell. That gives the same
  bits, since it is the same product.
- **LUT 172 K**: mostly the two lanes' 64:1 selects (16 positions × 32 bits) and the 64 per-bank address
  muxes. Inside bin_density_CU (57% LUT already) this is the plan's challenge 5.
- **Timing:** estimated 4.99 ns (200 MHz) against 3.33 ns. The critical path starts at the slow_BRAM
  read in walk_steps, then the slot compare and the lane select. Fix: register the next two slow entries
  one cycle ahead. Vivado has to confirm before anything else changes.
- **URAM 64 is an HLS estimate:** it narrowed each bank to 16K × 32 (only 32 bits are written). That
  cannot fit one 288 Kb URAM, so expect 128, the same as bin_density_CU's. Inside bin_density_CU the
  array is shared, so the gather adds 0 URAM.
- **slow_tiles at II=1 needs co-sim.** `total += tile` is loop-carried. II=1 means HLS either used the
  DSP58 floating-point accumulator or reassociated. If it reassociated, the wide footprints' bits change.
  The same applies to whether the chain's multiply-adds became fused fmadds. RTL co-sim against
  `check-density-force` vectors decides both.

## Open
- Co-sim (slow_tiles II=1 and possible fmadd fusion), then Vivado timing.
- Move the gather inside `bin_density_CU` (share `rho_URAM`, ports, window logic), then co-sim, to prove
  the multiply-adds round like the C (no fused fmadd).
- The lane count: 2 now. 4 in-order if DSP allows (Mark).
- Step 5, the stream into COMBINE, is out of scope here.
