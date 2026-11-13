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

## Builds
| run | change vs | WNS | failing | near < 0.1 | congestion | LUT | FF | DSP | URAM | BRAM |
|---|---|---|---|---|---|---|---|---|---|---|
| bd_base | — | pending | | | | | | | | |

## Gates (baseline, 2026-11-12)
- pending

## Questions for Mark
- (none yet)
