# HANDOFF #48 — bin_density_CU routed alone at 250 MHz, then cheaper (2026-11-12)

Running draft (becomes `REPORT_48_bin_density_routed_<date>.md` when the work closes). Branch
`claude/bin-density-cu-4fbfc0`, fast-forwarded to `pl_algo` 16cd980 on 2026-11-12. Meow.

## Brief, in order
1. Route the current CU alone at 250 MHz: WNS, failing / near (< 0.1 ns) endpoints by start/end, congestion
   (Route 35-448 / 35-581), Vivado LUT / FF / DSP / BRAM / URAM by hierarchy. The baseline.
2. Reduce what the baseline shows is expensive, one change per routed build, bit-exact gates before and after.
3. Macro tiles (bank-fifo-model first, then the CU), so a large cell no longer runs at II = 7.
4. 4-lane force gather folded into the CU, `slow_BRAM` path fixed, co-sim; then route the combined kernel.

## Known before this work
| source | LUT | FF | DSP | URAM | BRAM | timing |
|---|---|---|---|---|---|---|
| C-synth (10-29) | 517 K | | 689 | 128 | | 2.571 ns est. |
| Vivado synth OOC, 3.33 ns (11-04, read_nb) | 295,849 | 212,703 | 687 | 128 | 86 | 2.883 ns, WNS +0.447 |

From [[REPORT_48_fold_banked_into_cu_20261029.md]]: `deposit_region` is 260 K LUT / 657 DSP of that (the 8
producers + 512 FIFOs + 64 banks); quote Vivado's LUT, csynth's is ~1.75× it.

## Flow (new, tracked)
- `pl/synth/bin_density_CU/route/send.sh <run> [kernel_hz] [hls_hz]` (in WSL, from the worktree root, with
  `GIT_DIR` set): ships `pl/` + `host/sw_flat/` to `build:/pub/scratch/msears/<run>` and launches `build.sh` under
  `krenew -K 30`. Defaults: link 250 MHz, HLS 300 MHz (3.33 ns, the clock every earlier synth of this CU used).
- `build.sh`: `make -C pl xclbin TARGET=hw KERNEL=bin_density_CU_top KERNEL_SRC=… HW_DIR=build/hw_bin_density`
  (no Makefile change: command-line overrides), `no_bufg.tcl`, `skipTimingCheckAndFrequencyScaling`; then
  `analyze.tcl` → `worst.txt` (+ `.util`, `.hier`, `.congestion`), `near.csv`; `group_near.py near.csv` folds it.
- No NoC QoS overlay (the gradient CU's `noc_qos.tcl`): it changes bandwidth, not the route under study.

## Status (2026-11-13)
- **Routed alone at 250 MHz, every build fails on routing congestion, level 7** (Route 35-448 and 35-581 both 7,
  and 35-447 "congestion is preventing the router from routing all nets"). Not a few slow paths: 48 K to 79 K
  failing endpoints. Builds on `build02` (build01 refused logins from 2026-11-12 22:51); `send.sh` targets it.
- **Where:** the congested windows (report_design_analysis, routed `bd_tiles`) are the crossbar: in the two level-7
  router windows 62-69 % of the cells sit directly under `deposit_region`, i.e. the 512 `bank_FIFO_*` instances (the
  only cells at that level), plus `drain_banks` (21-24 %); the windows hold 65-100 % of the URAM and span Y50-Y209,
  most of the die's height. The level-5/6 windows name the producers' `produce_cells` pipelines and `drain_banks`.
  So: 8 producers each drive 64 FIFOs × 49 bits (3,136 signals, 25 K in all) to banks pinned on the URAM columns.
- **What is expensive (routed Vivado, by structure, `hier_groups.py`):** the producers are 67 % of the kernel's LUT,
  21.7 K each; by hand count ~15 K of that is the fill (64 bank outputs × 49 bits × a 16:1 select), i.e. the
  producer half of the same crossbar. The C-synth "517 K LUT" is not real: routed it is 258 K (bd_diet), 250 K (tiles).
- **Die view** (`.claude/2_ARTIFACTS/48_routed/place_map_bd_tiles_20261113.png`; `route/place_dump.tcl`,
  `window_map.sh`, `window_tiles.tcl`, `place_map.py`): the 128 URAMs (64 banks) sit in **two thin columns**, at RPM
  x ≈ 4,600 and x ≈ 6,200, each spanning nearly the full die height (y ≈ 3,500..23,000); 4 more near x ≈ 3,000.
  `drain_banks` (green) hugs those columns; the producers (red, 350 K cells) spread over x ≈ 1,500..5,600. The three
  level-7 router windows are wide horizontal bands, x ≈ 1,500..6,000 × y ≈ 4,500..17,000: the area the crossbar
  crosses going east into the URAM columns. The device fixes where the banks are, so any all-to-all
  producer -> bank scheme must funnel ~25 K signals into two narrow columns.
- **bd_p4 (4 producers) routed at level 6 / 6, not <= 5** (row below). Mark chose the structural fix (2026-11-13):
  **bank-column units** ("send cells, not deposits", [[PLAN_48_send_cells_deck_20261113.md]]), building as `bd_units`.
  Step 4 (4-lane gather) is on hold until the deposit alone routes.
- **TARGET MET (bd_units2, 2026-11-14): the deposit routes alone at 250 MHz, WNS +0.121 ns, 0 failing, congestion level 4** (was 6 at bd_p4, 7 at baseline), **113 K LUT (baseline 275 K), 244 DSP (baseline 687)**. The structure: bank-column units ("send cells, not deposits", [[PLAN_48_send_cells_deck_20261113.md]], Mark 2026-11-13): each producer sends a `PreparedCell` (window corner, `ow[4]`, `ohw[4] = oh * weight`, column and row masks; ~285 bits) down its lane's chain of 8 units (`deposit_unit<c>`); unit c passes it on and makes its at most 4 deposits into banks 8c..8c+7, `to_fixed_by_shift(ow[dc] * ohw[dr])` as before. `bank_FIFO[lane][unit][bank_row]` never leaves a bank column; `drain_banks` unchanged. Gates (4588cce): `make -C pl test` PASS; `check-bin-density` 44/44; negative control (unit column + 1) FAILs; RTL co-sim depth 6 PASS, depth 1 FAILs (130 of 4096 bins). Routed DSP 244 vs bd_p4 228 (+16, not the +64 C-synth suggested: bd_p4 predates the product order). Pre-converting ow / ohw to fixed before the broadcast is not bit-exact (the golden rounds the float product once): a golden change, not taken.
- **Next:** step 4 (4-lane force gather folded into the CU), held until the deposit routed alone: that condition is now met.
- The worktree had no benchmark data: `host/benchmarks/{ispd2005,ispd2015,mms,ispd2019}` are now symlinks to the
  main checkout's (gitignored), which `check-bin-density` needs.

## Where a producer's 81 DSP go (C-synth, 10-28 producer report, per producer)
| ops | DSP | what |
|---|---|---|
| 32 fmul | 32 | the 16 amounts, `(ow * oh) * weight`, the golden's product order |
| 8 fmul + 8 fadd | 16 | bin edges `col * bin_w`, `+ bin_w` (4 columns + 4 rows) |
| 8 fsub (+ 32 fcmp, LUT) | 8 | the overlaps `min(...) - max(...)` |
| 4 fmul | 4 | bin index `(int)(edge * inv_bin_w)` |
| 2 fadd, 2 fsub, 2 fmadd | 6 | window corners `x + half_w - half_cw`, `xl + 2 * half_cw` |
| 16 to_fixed | 16 (+ ~600 LUT each) | `(uint32)(u + 0.5f)`: the fadd is the DSP; HLS's generic float->int is two 79-bit barrel shifters, ~580 LUT |
8 producers = 648 of the CU's 689 (C-synth) / 687 (Vivado).

## Changes (local gates; none routed yet)
| commit | change | gates |
|---|---|---|
| b6e401b | **edge tables**: the reader computes each bin's edges once per region (`deal_edges`, 2 fmul + 2 fadd), every producer keeps a per-axis copy, 4 banks × 256 in BRAM, and looks its 4 + 4 up: −16 DSP per producer, bit for bit the same floats. **`to_fixed_by_shift`**: the conversion as one 32-bit right shift of the mantissa; equal to the cast on every float in range (new `bin_density_CU_test` [9], exhaustive, 1.3 G values; negative control: off-by-one shift differs on 277 M) | pl test PASS, check-bin-density 44/44 |
| e0ff005 | **3 m_axi ports instead of 7** (top wrapper only): one per stream `deal_beats` reads each cycle; the others share by phase | interface only |
| (next) | **macro tiles** (step 3), below | pl test PASS, check-bin-density 44/44, negative control, co-sim pending |

**C-synth of b6e401b (local, 3.33 ns): DSP 689 → 436, LUT 517 K → 443 K (csynth; Vivado's is ~0.57×), BRAM 0 → 128
(the edge tables), URAM 128.** A producer is 81 → 50 DSP (20 fmul, 18 fmadd, 10 fsub, 2 fadd). The extra −16 beyond
the edges: with `to_fixed` inlined, HLS fuses each amount's `* weight` with its `+ 0.5f` into an `fmadd` primitive
(1 DSP). That is bit-exact only if the primitive rounds the product before the add, as C does; the window corners
already used it and passed co-sim, and this version's co-sim (with the tiles) is the check. All loops II = 1 except
`deal_table` II = 2 (128 entries, once per region) and `slow_rows` II = 7 (gone with the tiles). HLS's estimate
misses in `drain_banks` (4.854 ns, the module wrapper; unchanged code): Vivado met it before (2.883 ns); the routed
builds decide.

## Macro tiles (step 3)
- **Bit-exact by construction**: the bank adds are integers, so the order and grouping of a bin's amounts never
  matter; each amount is the golden's own float expression (edges from the table, the same overlap, the same
  product, `to_fixed`). `deposit_slow` (one bin per 7 cycles, its own 64-way bank select on the URAM ports) is gone.
- **Reader** (`deal_slots`), after the cell beats: the wide slots of the phase in chunks of 256 — `find_wide`
  (II = 2: `slow_slots` and `pos_y` share a port) reads position and footprint and windows it as the producer will;
  `expand_wide` (II = 1) deals one vertical **tile pair** per cycle round robin over the 8 producers, with the next
  entry read one cycle ahead so the BRAM read is not in the recurrence. Then `end` to every producer.
- **Producer**: a tile clips its window to the tile's 4 × 4 bins (4 compares); the loop now ends on the reader's
  `end` (it no longer knows its slot count, since the tile count depends on the positions).
- Model (`bank-fifo-model <toml> 300 50`, iterations 0..300 every 50th, phase-1 positions; cycles per iteration,
  cell phase + filler phase; excludes `find_wide`'s 2 cycles per wide slot):

  | design | wide slots | bins/tile | fast cells | slow path today (7/bin) | tiles @1 | **@2 (built)** | @8 |
  |---|---|---|---|---|---|---|---|
  | ispd2005/adaptec2 | 829 | 4.2 | 274,143 | 65,436 (+24 %) | 2,202 | **1,116** | 551 |
  | ispd2005/bigblue3 | 2,541 | 4.5 | 929,509 | 231,065 (+25 %) | 7,321 | **3,696** | 1,674 |
  | ispd2005/bigblue4 | 74 | 4.1 | 2,247,403 | 5,385 | 188 | **96** | 52 |
  | mms/adaptec2 | 956 | 14.3 | 304,705 | 4,656,125 (15×) | 46,489 | **23,259** | 21,684 |
  | mms/newblue2 | 4,933 | 12.3 | 458,607 | 4,123,857 (9×) | 48,035 | **24,072** | 20,073 |

  Two tiles per cycle is within ~10 % of the bank-limited ceiling on MMS; the wide cells go from up to 15× the
  cell deposit to ≤ 8 % of it (MMS) and ≤ 0.4 % (ISPD). Also fixed there: the cell windows were computed with `bin_w` passed as `inv_bin_w` since the
  multiply index landed (10-27), so the model's masks had been wrong.
- Negative control: tile rows clipped one bin low → `bin_density_CU_test` FAIL.

## Builds
All alone at 250 MHz (HLS 300 MHz), `build02`, launched 2026-11-12 23:30 EST, done 2026-11-13 ~15:05 CET.
Congestion = Route 35-448 global / 35-581 timing; all four also logged 35-447 (router gave up on congestion).

| run | source | change vs previous | WNS (ns) | failing | near < 0.1 | congestion | LUT | FF | DSP | URAM | BRAM tiles |
|---|---|---|---|---|---|---|---|---|---|---|---|
| bd_base | 5730eda | — (pl_algo CU) | −1.982 | 73,278 | 87,401 | 7 / 7 | 274,836 | 212,452 | 687 | 128 | |
| bd_diet | b6e401b | edge tables + `to_fixed_by_shift` | −1.040 | 79,344 | 92,943 | 7 / 7 | 258,032 | 175,673 | 434 | 128 | 107 |
| bd_ports | e0ff005 | 7 → 3 m_axi ports | −2.331 | (analysis Tcl error after WNS) | | 7 / 7 | | | | | |
| bd_tiles | daddc3e | macro tiles, no deposit_slow | −1.005 | 48,229 | 61,054 | 7 / 7 | 250,382 | 168,597 | 428 | 128 | 98 |
| **bd_p4** | 94143f0 | 4 producers (gates 44/44; co-sim depth 6 PASS, depth 1 FAILs) | **−0.519** | **13,891** | 19,097 | **6 / 6** (35-447 still) | **147,089** | 117,087 | 228 | 128 | 66 |
| **bd_units2** | 4588cce (+ e660025 license) | bank-column units, 4 lanes x 8 (co-sim depth 6 PASS, depth 1 FAILs) | **+0.121** | **0** | **0** | **level 4** (router: global 8x8, long 16x16; no 35-448/581/447) | **113,438** | 135,716 | 244 | 128 | 66 |
| bd_gather | ac96348 | + 4-lane bank-column gather, mode arg, one rho_URAM (gates 44/44, gather co-sim PASS) | −0.172 | 6,576 | 12,585 | **6 / 6** (35-447 back) | 186,813 | 218,200 | 501 | 128 | 134 |
| bd_gather_pb | d7c3a63 | + Pblocks, whole clock regions | | | | | | | | | | (impl ERROR: HDPR-23, a nested Pblock must lie inside the dynamic region)
| bd_gather_pb2 | d333528 | + Pblocks cut to the dynamic region, URAMs and deposit units | | | | | | | | | | (place ERROR: units' FIFO carry chains straddle the Pblock edge, Place 30-305 x 100)
| **bd_gather_pb3** | 61f53ff (design ac96348) | + Pblocks, URAMs only (bank column -> clock region) | **−0.011** | **71** | 2,689 | **5 / 5** (no 35-447) | 186,712 | 218,332 | 501 | 128 | 134 |
| **bd_gather_pb4** | bea464e (design ac96348) | + post-route phys_opt (AggressiveExplore) | **0.000** | **0** | 2,658 | **5 / 5** (no 35-447) | 186,712 | 218,332 | 501 | 128 | 134 |
| bd_units | 4588cce | same; link died: no Synthesis license (non-login shell lacked XILINXD_LICENSE_FILE) | | | | | | | | | |

**bd_units2 by structure** (LUT / FF / DSP, `hier_groups.py`): producers 20,889 / 21,104 / 88; bank-column units 23,541 / 16,539 / 128; cell chain FIFOs 6,667 / 18,941 / 0; bank FIFOs 13,701 / 1,536 / 0; drain_banks 18,361 / 40,629 / 0; reader 6,269 / 8,443 / 6; slot/edge/table FIFOs 2,062 / 4,224 / 0; m_axi + control 5,990 / 7,874 / 0; CU other 15,762 / 15,192 / 22. Worst path: `load_base` address register -> rho_URAM (+0.121 ns), not the deposit.

**bd_p4 by structure** (LUT / FF / DSP): 4 producers 86,071 / 37,631 / 200; 256 bank FIFOs 12,136 / 1,872 / 0
(6,400 SRL); drain_banks 18,399 / 40,627 / 0; reader 6,271 / 8,443 / 6; m_axi + control 6,014 / 7,888 / 0; rest
15,569 / 15,300 / 22. Halving the producers cut the kernel to 147 K LUT (−41 %), congestion one level (7 → 6), WNS
−1.0 → −0.52, TNS −15.7 K → −3.0 K, failing 48 K → 13.9 K. **Not routable yet: level 6 and Route 35-447.** Built
before the product order (0a321cf), so its producers are 50 DSP each; at 38 the CU is ~180 DSP.

By structure (`hier_groups.py`, routed):

| | bd_base LUT / FF / DSP | bd_diet LUT / FF / DSP | bd_tiles LUT / FF / DSP |
|---|---|---|---|
| 8 producers | 190,246 / 115,831 / 656 | 173,975 / 75,580 / 400 | 171,034 / 73,566 / 400 |
| 512 bank FIFOs (12,800 SRL) | 19,234 / 3,104 / 0 | 17,661 / 3,152 / 0 | 17,335 / 3,120 / 0 |
| drain_banks | 29,803 / 53,384 / 0 | 30,358 / 53,374 / 0 | 28,848 / 53,373 / 0 |
| reader deal_slots | 1,165 / 2,354 / 1 | 1,490 / 3,199 / 4 | 6,378 / 8,448 / 6 |
| m_axi + control | 9,035 / 11,879 / 0 | 9,038 / 11,946 / 0 | 5,992 / 7,934 / 0 |
| CU rest (load_base, reduce, drain, slow) | 22,562 / 21,735 / 30 | 21,923 / 21,753 / 30 | 17,175 / 15,234 / 22 |

- **The C-synth 517 K LUT was never real**: routed, the base CU is 275 K (31 % of the chip), as Vivado synth said (296 K).
- The diet's DSP cut is real after routing: **687 → 434** (−253), and LUT −17 K, FF −37 K.
- WNS −2.0 → −1.0 with the diet, but failing endpoints rose (73 K → 79 K): at level 7, single-build differences are
  noise around a design that does not route. The ports build (−2.3) is read the same way: not a result.
- Worst path in every build: producer `inc` / FSM register → a bank FIFO's SRL input, i.e. across the crossbar.

### Options to get the deposit to congestion ≤ 5 (estimates)
| option | what changes | crossbar wires | LUT (est.) | throughput cost (model, private FIFOs) |
|---|---|---|---|---|
| **A. 4 producers** (built: bd_p4) | `BIN_PRODUCERS 4`; 4 slots per deal, tile quads, 4:1 merge per bank | 25 K → 12.5 K; 512 → 256 FIFOs | −85 K producers, −9 K FIFOs | bigblue4 6.22 → 3.96 slots/cycle (+2.1 ms/iter, ~+10 %); adaptec2 +0.24 ms |
| B. narrow update + log rotation | `inc` 32 → 24 b (cap F at 23: no-op on all 44, max F is 23), addr 16 → 14 b; fill as a 2-D barrel rotation instead of 64 × 16:1 | −20 % | ~−5 K per producer | none; needs a host rule (F ≤ 23) |
| C. two-stage crossbar by bank column | producers → 8 column hubs (a window column's 4 amounts + row) → 8 banks each | ~−60 % long wires | similar | none in steady state; new forwarding/co-sim, the most work |
| D. a slower clock for this CU alone | its own clock domain, CDC on 3 ports + the scalars | unchanged | — | ×0.8 deposit; does not address 35-447 (wire demand, not delay) |
Floorplanning alone cannot localize a full crossbar: every producer talks to all 64 banks on the URAM columns.
A was built first because it is one constant and halves the dominant structure; B is the follow-up if A lands at 6.

## Gates (baseline, 2026-11-12, pl_algo 16cd980)
- `make -C pl test`: PASS (5/5). `make -C host/sw_flat check-bin-density`: 44/44 PASS.

## Product order `ow * (oh * weight)` (Mark, 2026-11-13: yes)
- The weight folds into the 4 row factors once: 4 + 16 multiplies per cell instead of 32. Golden: sw_flat
  `for_each_overlap<WEIGHT_ON_ROWS = true>`, used ONLY by `deposit_fixed_point` (deposit = "fixed"); the float
  deposit, the fixed base and the force gather keep sw_only's `(ow * oh) * weight`.
- Gates: pl test PASS; check-bin-density 44/44; check-placer bit-identical to sw_only (fft_a, pci_bridge32_b);
  check-overflow-map 44/44; RTL co-sim (4 producers) depth 6 PASS, depth 1 FAILs.
- C-synth (co-sim project): a producer is **38 DSP** (8 fmul, 18 fmadd, 10 fsub, 2 fadd), was 50: −12 per producer.
- Drift, `sum_order_drift.py ... --variants pl+Bprime+fixed+mul`, D6, vs base; **in noise on 4/4**
  (`.claude/2_ARTIFACTS/48_routed/drift_weight_on_rows_20261113.md`):

  | design | new order | noise band | old order (10-27 report) |
  |---|---|---|---|
  | ispd2015/mgc_fft_a | −0.043 % | −0.451..+0.038 % | +0.011 % |
  | ispd2015/mgc_pci_bridge32_b | +0.423 % | −0.312..+1.760 % | −0.017 % |
  | ispd2005/adaptec1 | −0.003 % | −0.026..+0.023 % | +0.004 % |
  | ispd2005/bigblue4 | −0.004 % | −0.010..+0.007 % | −0.002 % |

  base rows identical to 10-27's, so the old-order column is the same code path's measurement.

## Step 4: the force gather folded in (started 2026-11-14)

### (1) What 4 deposit lanes cost against 8 (bank-fifo-model, private FIFOs `{64,4,4,1}` vs `{64,8,8,1}`, FIFO depth 32, whole run every 4th iteration; `.claude/2_ARTIFACTS/48_routed/bank_model_lanes_*_20261114.txt`)
| design | slots per iteration | 4 lanes: slots/cycle, cycles | 8 lanes: slots/cycle, cycles | 4 lanes cost per iteration |
|---|---|---|---|---|
| adaptec1 (grid 512) | 388,896 | 3.70, 105 K | 5.86, 66 K | +39 K cycles, **+0.16 ms** at 250 MHz |
| bigblue4 (grid 1024) | 5,502,432 | 4.23, 1.30 M | 7.48, 0.74 M | +0.57 M cycles, **+2.3 ms** at 250 MHz |

The deposit runs once per iteration (cells and fillers), so this is per iteration. (The model's "fast cells (CU, 64 banks x
8 producers)" line prints config index `{64,8,1,1}`, a stale label; the table above is slots / speedup.) Meow.

**8 lanes x 8 units: plausible, not likely at <= 5 without a build.** What the units removed is the die-wide crossbar; what is
left sits beside the URAM columns and scales with the lanes: bank FIFOs 4 x 64 -> 8 x 64 (13.7 K -> ~27 K LUT), drain_banks'
per-bank pick 4:1 -> 8:1 (18 K -> ~25 K), 32 -> 64 units (23.5 K -> 47 K), 4 -> 8 trunks of ~285 bits along each column. That
is ~+60 K LUT, most of it in the band next to the two URAM columns, where bd_tiles' level-7 windows were (then the FIFOs were
62-69 % of those windows' cells). bd_units2 is at level 4 with 4 lanes; doubling the column-side logic is a guess of 5-6.
DSP +128 (units) + 88 (producers). Recommendation: stay at 4 lanes unless the deposit's +2.3 ms on bigblue4 becomes the
iteration's bottleneck; if it is tried, build it alone first.

### (2) The gather, kept inside a bank column (design, before building)
Today's 2-lane gather reads all 64 banks per lane and picks each window position with a 64:1 select (172 K LUT C-synth): the
same all-to-all as the deposit's old fill. The banks must stay in one process (a shared URAM in a dataflow region, and a
per-bank arbiter that blocks on one lane's full FIFO, deadlocks the others), so the structure is:
- `slow_feeder` -> per-lane slow streams (lane = (slot % 16) / 4), ascending, a sentinel at the end: a lane compares its
  slot against one registered candidate. **This is the slow_BRAM fix**: no BRAM read in the walk's loop recurrence.
- `gather_prepare`: COMBINE's walk, one quad per cycle (lane l takes slots 4l..4l+3 of each beat, one per cycle): per lane
  the window, `ow`/`oh` from per-lane bin-edge tables (the deposit's `window_overlaps`), `lambda * weight` from a per-lane
  table copy pre-multiplied (same product, once per entry), masks `ow > 0`, `oh > 0`, and the quad's conflict flag (some bank
  read by 3-4 of its lanes).
- `gather_columns` (owns the field URAM): a quad takes 1 cycle, or 2 (lanes 0-1, then 2-3) on a conflict. Per bank, its two
  ports go to the first two lanes that read it (a 4:2 address pick, local). Per lane per bank column u: the column sum
  `s = 0; for dr: s += oh[dr] * E[(row_lo + dr) % 8]` over that column's own 8 banks. Only 8 column sums x 32 bits per lane
  leave the columns.
- `gather_finish`: `total = 0; for dc: total += ow[dc] * s[(col_lo + dc) % 8]; force = (lambda * weight) * total`: the
  golden's chain term for term (`separable_force`); skipped terms are the padding's +-0, exact as before. One beat per 4 quads.
- `slow_forces` (before the walk, unchanged order) reads aligned 4 x 4 tiles: a tile always hits the same 16 banks, picked by
  tile-column and tile-row parity (2:1), not 64:1.

**Throughput (gather_read_model `quad`, iteration 30, every slot of every beat):** 3.02-3.21 cells/cycle, **1.55-1.73x
today's 2 lanes**; bigblue4 1.59 M cycles per axis (6.3 ms at 250 MHz) vs 2.75 M. Ideal in-order issue would be 3.4-3.7: the
1-or-2-cycle rule gives ~15 % of that up for a scheduler with no recurrence.

**Size, 4 lanes (estimates before C-synth):**
| part | DSP | LUT |
|---|---|---|
| column chains, 4 lanes x 8 columns x 4 multiply-adds | 128 | ~15 K (row 8:1 selects, port 2:1) |
| prepare, 4 lanes (window + 8 overlap subtracts each) | ~60 | ~20 K |
| finish, 4 lanes (4 multiply-adds + 1 multiply) | ~20 | ~4 K |
| per-bank port picks, FIFOs, slow tiles, walk | ~10 | ~15 K |
| **gather** | **~220** | **~55 K** |
| + deposit (bd_units2, routed) | 244 | 113 K |
| **combined kernel** | **~460** | **~170 K** |

Today's 2-lane gather alone was 118 DSP / 172 K LUT (C-synth). The column-local chains cost +64 DSP over the same
4 lanes done with one 8:1 select into a 16-deep chain per lane (~130 DSP, but 4 x 576 bits from the columns into each lane):
the deposit's trade again, locality over DSP. Meow.


### (3) Built (2026-11-14, local; route waiting on build02)
`pl/src/modules/density_force_CU.hpp` rewritten as above (`slow_feeder`, `gather_prepare`, `gather_columns`, `gather_finish`,
`tile_sum`; `window_sum` kept as the reference); the deposit's overlap code is now `window_overlaps`, shared; `bin_density` and
`density_force` take the caller's banks. **Combined kernel:** `bin_density_CU_top` gets `mode` (0 deposit, 1 gather one axis),
one static `rho_URAM` for both, the gather's inputs on the deposit's three read ports and the forces on a fourth (`gmem3`).
Gates: `make -C pl test` PASS; `check-bin-density` 44/44; `check-density-force` **44/44** (its E and slow-drop mutants caught);
`check-separable-force` PASS; code negative control (the two ports' lanes swapped) FAILs adaptec1, 348,530 of 370,971 forces.
**RTL co-sim** (`pl/synth/density_force_CU/cosim/gather_cosim.tcl`, grid 64: 32 walked beats of 36 (borrowed beats skipped),
45 conflicting quads and 83 clean, 4 slow slots incl. two in one lane on consecutive quads, random mixed-sign field): **0 of 512
forces differ, PASS** (so no multiply-add fused into one rounding). C-synth (co-sim project), every loop II = 1:

| part | DSP | LUT | FF |
|---|---|---|---|
| gather_columns | 128 | 44,916 | 22,380 |
| gather_prepare | 72 | 37,939 | 51,661 |
| gather_finish | 20 | 4,646 | 8,189 |
| slow_forces (tiles) | 45 | 21,214 | 13,464 |
| **gather, total** | **269** | **147,870** | 121,134 |

C-synth LUT ran ~2x routed on the deposit (517 K vs 275 K). The estimate missed slow_forces (45 DSP: its own overlaps and chain)
and prepare (72 vs ~60). Next: route the combined kernel alone at 250 MHz (`send.sh bd_gather`) once build02 answers. Meow.


### (4) bd_gather routed (2026-11-15): congestion 6, WNS −0.172 ns, 6,576 failing -- the gather's column process
Combined kernel alone at 250 MHz, ac96348: LUT 187 K (deposit 107 K + gather 58 K + slow tiles 8.6 K + rest), DSP 501
(deposit 233, gather region 220, slow tiles 37), BRAM 134 tiles, URAM 128 (shared, as planned). Router 35-447 is back.
By hierarchy: `gather_columns` 28.6 K LUT / 128 DSP, `gather_prepare` 23.8 K / 72, `gather_finish` 4.0 K / 20, slow tiles
8.6 K / 37; the deposit's rows are bd_units2's to within 1 %.
**Where:** every level-5/6 router window names `gather_columns`' pipeline first (45-73 % of the window's cells; then
`gather_prepare` 7-18 %, `drain_banks` 16-17 %). The two level-6 windows (North, global and long) are X17-49 x Y39-230:
the full height of the URAM columns. Worst path: the deposit's `load_base` pipeline enable -> rho_URAM (an enable fanned
out to every bank; it was the worst path, +0.121, in bd_units2 too).
**Why (reading, not measured):** the reads stay in a bank column, but `gather_columns` is ONE pipeline (the URAM must have
one owner in a dataflow region), so each lane's request (corner, masks, oh: ~4 x 156 bits) fans out from one register
to all 8 column chains and 64 port pickers, and 4 x 8 x 32 bits of column sums come back -- with no register on the
way. A bank column's 8 banks are not one place: they are 16 URAMs somewhere along two die-height columns. The deposit
crossed the same distance through a chain of FIFO hops (one register per unit); the gather crosses it in one wire.
**Options:**
- **A. Per-column processes with their own banks:** split rho_URAM into 8 arrays (one per bank column), so 8 gather
  units (and the deposit's drain) can each own theirs, chained like the deposit's units (registered hops). Needs a small
  HLS feasibility test first (a dataflow process per sub-array of one partitioned array, or 8 separate arrays threaded
  through load_base / overflow / drain / load_field / slow tiles). The structural fix; the most work.
- **B. Pblocks:** pin each bank column's 16 URAMs and its logic into one region. No code change; a new floorplan
  constraint in the link (the deck's risk); may not suffice while one pipeline spans 8 regions.
- **C. Accept ~240 MHz for this kernel** (WNS −0.172 ns ≈ 4.17 ns): the cheapest; congestion 6 still risks the full design.
Meow.


### (5) Option B, Pblocks (Mark 2026-11-15): congestion 5, 71 failing at −0.011 ns
\`pl/synth/bin_density_CU/pblocks.tcl\` (\`PBLOCKS=1 send.sh\`): one Pblock per clock region, X1Y3 {bank columns 0,1}, X1Y2 {2,3},
X3Y2 {4}, X3Y3 {5}, X3Y1 {6}, X1Y1 {7}, each the dynamic region's own ranges cut to that clock region (HDPR-23), holding only
the bank column's 16 URAMs. Why: unconstrained, Vivado scattered the banks of every bank column over ~70 URAM site rows in
columns X1/X2 (uram_geo.tcl dump of bd_gather), because in the netlist every bank hangs off the same shared logic
(drain_banks, gather_columns, load_base / drain / overflow, the 4-user address selects): wirelength cannot tell which bank
goes with which. Bank instance names (HLS): bank 0 \`rho_URAM_U\`, 1..9 \`rho_URAM_28_U\`..\`_36_U\`, 10..63
\`p_ZZ18bin_density_CU_topE8rho_URAM_<b>_U\`, inferred from the bin_density module's port order; the script stops the build
if a Pblock misses a bank. **bd_gather_pb3:** WNS −0.172 -> **−0.011 ns**, failing 6,576 -> **71**, congestion 6 -> **5** (router
windows <= 32x32, no 35-447). All 71 failing endpoints are inside \`gather_prepare\`'s walk, from one register (the beat index
delayed 20 cycles in an SRL, \`beat59_reg..._srl20\`) to the row-edge and float-unit inputs, 5 levels, 86 % route delay. The
flow runs phys_opt only before routing: next \`bd_gather_pb4\` = the same with post-route phys_opt (\`POST_PHYS_OPT=1\`). If that
does not close it, the code fix is in gather_prepare (register the beat index per lane instead of one 20-deep SRL). Meow.


### (6) bd_gather_pb4: the combined kernel routes alone at 250 MHz -- WNS 0.000, 0 failing, congestion 5 (2026-11-17)
Same placement constraints as pb3 plus post-route \`phys_opt_design -directive AggressiveExplore\` (\`POST_PHYS_OPT=1\`). Vivado's
own summary and our analyze.tcl on \`top_wrapper_postroute_physopt.dcp\` agree: **WNS 0.000 ns, TNS 0, WHS +0.006, 0 failing**
(2,658 endpoints under 0.1 ns), router congestion level 5 (32x32), no 35-447. **186.7 K LUT, 218 K FF, 501 DSP, 134 BRAM tiles,
128 URAM** for deposit + gather together, against the deposit-only baseline's 275 K LUT / 687 DSP (bd_base). By structure
(LUT / DSP): deposit producers 20.9 K / 88, units 24.2 K / 128, cell chains 6.7 K, bank FIFOs 13.8 K, drain_banks 18.9 K;
gather_columns 28.5 K / 128, gather_prepare 23.9 K / 72, gather_finish 4.0 K / 20, slow tiles 8.7 K / 37.
**Margin is zero.** The worst path is still gather_prepare's 20-deep beat-index shift register fanning out; registering the
beat index per lane is the code fix if margin is needed when the rest of the design joins. Note build.sh before 9467abf
analyzed \`*_routed.dcp\`, i.e. before post-route phys_opt; pb4 was re-analyzed by hand (worst_physopt.txt on build02). Meow.

## Questions for Mark
- (none open; the product order was answered 2026-11-13)
