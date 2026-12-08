# REPORT #45 — the density gather's force math: tried on the AIE, kept on the PL (2026-12-03)

Branch `claude/aie-gather-math-e0fbf2` (from `pl_algo` 20fa960). Not merged. Meow.

## Outcome
- **The gather stays on the PL** (Mark, 12-03). The AIE version (split B) works bit for bit but its tiles are ~5x
  too slow for the lanes they would serve, and it saves at most ~14 K LUT for 12 PLIOs. Kept in the tree as a
  recorded no-go (`aie/gather_weights/`, `density_force_aie_CU.hpp`); nothing wires it into a kernel.
- **What landed instead (`e6f8a29`):** the gather's float compares became integer compares on the float bits.
  Bit-exact on all 44 designs; **density_force_CU −7.4 K LUT (82.4 K → 75.0 K, −9 %)**, DSP/BRAM/URAM unchanged
  (Vivado OOC synthesis, 4 ns). **Routed (density_CU_top, 250 MHz): −6.2 K LUT, WNS 0.000 → +0.006 ns, near-critical
  paths 5,866 → 270, timing congestion level 6 → 5.**

## The math
Per cell and axis (x shown): from the cell's footprint (half width, and half width clamped to at least a bin),
`lo = x + half − half_clamped`, `hi = lo + 2·half_clamped`; window `lo_bin = max((int)(lo·inv_bin), 0)`,
`hi_bin = min((int)(hi·inv_bin), grid−1)`; for j = 0..3, `edge = (lo_bin+j)·bin`,
`ow_j = min(hi, edge+bin) − max(lo, edge)` inside the window, else 0. Then the PL reads the 4x4 field from the
URAM banks and forms `F = (λ·weight) · Σ ow_i · (Σ oh_j · E_ij)`, masked to ow > 0, oh > 0.

## Step 0 sizing (go, split B) — unchanged from the 12-01 handoff
Where the gather's fabric was (routed `bd_gather_pb4`, build02, Nov 17): gather_prepare 19.4 K LUT / 72 DSP, of
which 96 fcmp 9.1 K, 16 fptosi 2.6 K, edge muxes 2.4 K; gather_columns 28.5 K / 128 DSP (20.3 K the bank crossbar);
gather_finish 4.0 K / 20; slow_forces 8.6 K / 37.

| split | PL -> AIE / cell | AIE -> PL / cell | PLIOs (128-bit) | per PLIO |
|---|---|---|---|---|
| A all math (field to the AIE) | 16 + 7 | 1 | ~19 in + 1 out | ~0.7 K LUT |
| **B** weights (x, y, idx in; corner + ow[4] + oh[4] out) | 3 | 9 | **4 in + 8 out** | **~1.4 K LUT** |
| C MACs only | 16 + 9 | 1 | ~20 in + 1 out | ~0.25 K LUT |

B's out streams: 4.75 words a cell over 2 PLIOs = 210 M cells/s a lane vs 200 M needed (1.05x).

## The AIE build (split B) — what exists
- Contract `pl/src/format/gather_weights_format.hpp` (`gatherw::cell_answer` is the golden: footprint_window +
  window_overlaps' float ops in order; `(int)` by a 1.5·2^23 round-then-step).
- `aie/gather_weights/`: `GatherWeightsTile` (8 cells a vector op, batches of 4 packets = 64 cells),
  `GatherWeightsLane<T>` = pktsplit -> T tiles -> pktmerge A (ow) + B (oh). `graph_hw.cpp`: 4 lanes x 5 tiles.
- **AIE resources it would claim** (for combining the three AIE pieces): tiles **columns 0-11, rows 6-7**; PLIOs
  **gw_in0..3 + gw_out0..7, 128-bit**, shim columns 0-11. Not used now.
- PL side `pl/src/modules/density_force_aie_CU.hpp`: gather_send -> packer x4 -> AIE -> unpacker x4 (reorder by seq,
  32 slots) -> gather_assemble -> gather_columns / gather_finish unchanged. Route kit `pl/synth/density_CU_aie/`.

### Verified (tolerance 0, all asserted)
| check | result |
|---|---|
| truncation by magic vs `(int)` | 0 of 836 K differ |
| model vs footprint_window + window_overlaps, all walk cells of mgc_fft_a / adaptec1 / bigblue4 (grid 1024) | 0 of 61,600 / 371,008 / 5,055,360 |
| x86sim, 2 tiles, real cells | bit-exact on all 3 designs for each kernel version through `909b4e4`; the last (`1c36913`) on mgc_fft_a only (others stopped at the no-go) |
| aiesim (cycle-accurate) | bit-exact, out-of-order distance 0-1 |
| `check-density-force-aie` (model in the loop) | 3/3, 0 slots differ; mutants E+1ulp, slow drop, ow[0]x1.5 caught |

### Why it is a no-go
- **Throughput.** aiesim, best measured version: ~2,300 cycles per 16-cell packet (~140 cycles a cell, ~9 M
  cells/s a tile at 1.25 GHz). A lane needs 200 M cells/s: ~22 tiles a lane, ~90 in all, vs the 24 free tiles. With
  5 tiles a lane the gather would run ~5x slower than today. History: 2,904 -> 2,727 (registers) -> 3,158 (float
  indices; scalar `(int)` is a ~27-cycle library call on AIE1) -> 2,319 (vector 2^23 trick) -> batched, loop still
  unpipelined (374 bundles, 71 spills). AIE1 has no vector float<->int and no vector gather, which this math needs.
- **Saving.** At most ~14 K LUT + 67 DSP leave the PL (~7 % of density_CU_top; DSP not scarce), minus the packers,
  reorder buffers and FIFOs each of the 12 PLIOs adds back.
- **No routed number.** The 250 MHz standalone route hung 21 h in Vivado global placement (I/O, D-state processes on
  build02: 341680, 342106, 342153, 773503, 773545 cannot be killed); directories moved aside under
  `~/density_CU_aie/build/` (`*_hung_20261201`, `*_stale_fifo16`). Cancelled at the no-go.
- Liveness, for the record: with batches a tile answers only whole rounds, so a lane must hold a round (16 x 4 x 5 =
  320 cells) beyond assemble before send blocks: cell FIFO 512, beat FIFO 1024. Reasoned, not co-simulated.

## The PL change that landed: integer compares on the float bits
- `float_less(a, b)` compares `key(f) = sign ? −|bits| : |bits|` as int32: equal to `a < b` on every non-NaN pair,
  and −0 / +0 both key 0, so a tie picks the same operand as the float compare. `float_positive(v)` = bits as int32
  > 0 = `v > 0.0f` on every non-NaN float. NaN never reaches these (finite positions; a diverged run is stopped).
- Used in `overlap_between` (shared with the deposit's producers, `bin_density_CU.hpp`) and the gather's ow/oh > 0
  masks in gather_prepare and gather_finish (`density_force_CU.hpp`). The deposit's own masks and slow_forces are
  untouched.

| check | result |
|---|---|
| pl tier-1 `[10] COMPARE` (new, `bin_density_CU_test`) | float_positive exhaustive over 2^32; float_less on specials (±0, denormals, ±inf, extremes) + 200 M random pairs, half a few ulps apart: 0 mismatches |
| pl tier-1, all 8 harnesses | PASS |
| `make check-density-force` (force vs separable_force, both axes, grid ≤ 1024, mutants) | **44/44 bit-exact** |
| `make check-bin-density` (rho, overflow excess, shuffled order) | **44/44 bit-exact** |

Vivado OOC synthesis of `density_force_CU_top` (4 lanes), 4 ns, build02 (`pl/synth/density_force_CU/ooc_ab.sh`,
`/pub/scratch/msears/gather_ab_20261203_0950/`): before = `909b4e4`'s pl/src, after = `e6f8a29`.

| block | LUT before | LUT after | DSP |
|---|---|---|---|
| gather_prepare | 25,531 | **19,595** (−5.9 K) | 72 |
| gather_finish | 4,466 | **3,294** (−1.2 K) | 20 |
| gather_columns | 31,561 | 31,237 | 128 |
| **density_force_CU_top** | **82,377** | **74,995 (−7.4 K, −9 %)** | 268 |

Registers 94.8 K -> 87.7 K; BRAM 86.5, URAM 136 unchanged; post-synth WNS +0.474 ns both. An fcmp synthesized to
67 LUT here (56 instances before, 40 after; the rest are slow_forces' and other non-gather compares).

### Routed: density_CU_top alone, 250 MHz (2026-12-04)
build02, `pl/synth/density_CU/route/send.sh` with PBLOCKS=1 POST_PHYS_OPT=1, identical recipe both sides:
`/pub/scratch/msears/gather_int_before2_20261204` (`909b4e4`) and `gather_int_after_20261204` (`e6f8a29`).
(The first "before" run died in place_design on an NFS write error, `Common 17-10`; rerun as `before2`.)

| | before (float compares) | after (integer compares) |
|---|---|---|
| WNS / WHS | **0.000** / 0.000 | **+0.006** / +0.011 |
| failing / near (< 0.1 ns) | 0 / **5,866** | 0 / **270** |
| worst path | gather_columns (gather_passes) | gmem0 load unit -> rho URAM |
| congestion, global / timing | 5 / **6** (64x64) | 5 / **5** (32x32) |
| CLB LUT | 188,555 | **182,352 (−6.2 K)** |
| FF | 219,064 | 211,571 |
| SLICE | 40,875 | 39,987 |
| DSP / BRAM36 / URAM | 501 / 118 / 136 | 501 / 118 / 136 |

| block (routed LUT) | before | after |
|---|---|---|
| gather_prepare | 23,648 | **19,751 (−3.9 K)** |
| gather_finish | 3,958 | 3,071 |
| gather_columns | 29,550 | 29,517 |
| deposit_region | 94,691 | 93,446 (−1.2 K; the shared `overlap_between`) |
| slow_forces | 8,830 | 8,982 |

Congestion leaders. **Before:** deposit_region / produce_cells and gather_columns (the bank crossbar) shared the
level-5 windows, and timing congestion reached level 6. **After:** drain_banks (54-98 % of the window) and
deposit_region with gather_columns (~33 %). Neither run has gather_prepare among a window's leaders. The routed
saving (−6.2 K) is smaller than OOC synthesis's −7.4 K for the force CU alone; Vivado optimizes the in-context
build differently. The timing gain is the larger effect: the design went from exactly at the limit with 5.9 K
near-critical paths to positive slack with 270.

## Not covered
- Card run: none (vck busy).
- One route each side; Vivado placement varies run to run, so the WNS difference (6 ps) is within noise. The
  near-critical count and congestion level are the steadier signals.

## Follow-ups
- Same trick elsewhere: the deposit's ow/oh > 0 masks (`bin_density_CU.hpp` producers) and slow_forces' compares.
- The 16 fptosi (2.6 K) could go the way of `to_fixed_by_shift`; small.
