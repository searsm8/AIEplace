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

## Status (2026-11-12, evening)
- **No routed build yet: the build server tunnel was closed all session** (`ssh build` times out; Mark to run
  `wsl ssh -fN build`). Everything below is local: gates, C-synthesis, co-simulation. The routed baseline is still
  step 1 and must be launched first: `REV=5730eda bash pl/synth/bin_density_CU/route/send.sh bd_base` (5730eda =
  the flow scripts, CU unchanged from pl_algo 16cd980).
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
| run | change vs | WNS | failing | near < 0.1 | congestion | LUT | FF | DSP | URAM | BRAM |
|---|---|---|---|---|---|---|---|---|---|---|
| bd_base | — | not launched (tunnel) | | | | | | | | |

## Gates (baseline, 2026-11-12, pl_algo 16cd980)
- `make -C pl test`: PASS (5/5). `make -C host/sw_flat check-bin-density`: 44/44 PASS.

## Questions for Mark
1. **The amount's product order.** `(ow * oh) * weight` is 32 fmul per producer; `ow * (oh * weight)` with the
   4 row factors shared would be 4 + 16 = 20: −12 DSP per producer, **−96 DSP** in all. It changes one rounding per
   amount, so the golden (`sw_flat` `deposit = "fixed"`) would move with it and drift would need measuring.
   Conservative option taken: not done.
