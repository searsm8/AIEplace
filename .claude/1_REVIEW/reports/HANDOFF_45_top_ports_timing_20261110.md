# HANDOFF #45 — top ports and 250 MHz margin (2026-11-11, in progress)

Branch `claude/top-ports-timing-8ff0a6` (worktree `.claude/worktrees/top-ports-timing-8ff0a6`), cut from `pl_algo`
`66a4d16`. Baseline: `top_link_split_nofrp_ece777a`. Parent: [[HANDOFF_45_partial_top_20261105.md]],
[[EXPLAINER_45_update_cu_congestion_20261109.md]], [[PLAN_45_update_ports_20261102.md]].

**Kernel interface: unchanged.** Bundles and channels are pragmas; `top()`'s argument list is the same, so
`device_loop.hpp` / `top_xrt` need no change. (The XRT host must not assume one bundle per argument; it doesn't.)

## Commits
- `ff1fdf0` wiring: `merge_read_stage` (fused_ops + next_grad reads out of `merge_beats`), STEP's three DDR writes
  in writer processes, die table `ram_s2p impl=lutram`, COMBINE ring one axis. Bit-exact 4/4 checks.
- `51ac9d6` ports: 24 -> 9 bundles. check-top bit-exact.
- uncommitted: ring sharing (`RING_SLOTS`: one BRAM per (axis, bank) holds all 4 borrowers' rings). Checks running.

## Ports: the top's 24 bundles before (bigblue4 MB per iteration, approximate)
Slot array pass = 315,960 owned + filler beats x 64 B = 20.2 MB. HPWL's probe load and gradient drain cover a
chunk's movable slot beats (~10.45 MB per axis); records 40.3 MB per axis, split over the two record ports.

| bundle | arrays | phases | MB / iteration |
|---|---|---|---:|
| gmem0 | chunks, owners | all | < 0.1 |
| gmem1 | fused_ops (64-bit) | STEP, COMBINE x2 | ~1 |
| gmem2 | movable (16-bit) | STEP, COMBINE x2 | 1.9 |
| gmem3 | force_x / records | COMBINE x / HPWL x, y | 20.2 + 40.3 |
| gmem4 | force_y / records_b | COMBINE y / HPWL x, y | 20.2 + 40.3 |
| gmem5 | cur_node_x / macro_beats | STEP / HPWL | 20.2 + ~1 |
| gmem6 | cur_node_y / macro_offsets | STEP / HPWL | 20.2 + ~1 |
| gmem7, 8 | cur_probe_x, _y | STEP | 20.2 each |
| gmem9, 10 | cur_grad_x, _y | STEP, COMBINE (own axis) | 40.4 each |
| gmem11, 12 | next_node_x, _y (W) | STEP | 20.2 each |
| gmem13, 14 | next_probe_x, _y (W STEP, R HPWL) | STEP, HPWL | ~21.3 + 10.45 each |
| gmem15, 16 | next_grad_x, _y (W HPWL, R COMBINE) | HPWL, COMBINE | ~10.45 + ~11.5 each |
| gmem17 | inv_precond (W STEP, R COMBINE x2) | STEP, COMBINE | 60.6 |
| gmem18 | slot_words | STEP | 20.2 |
| gmem19 | slot_table | STEP | < 0.1 |
| gmem22 | norms, hpwl_totals | all | < 0.1 |
| gmem23, 24 | combined_x, _y (W) | COMBINE | 20.2 each |
| gmem25 | group_ends, offset_table, exp_lut (32-bit) | HPWL | < 1 |

## Ports after: 9 bundles (`top.cpp`'s comment has the table by phase and channel)
6 x 512-bit with 2-3 channels (gmem1..6), 3 narrow (gmem7 movable 16, gmem8 fused_ops 64, gmem0 tables 32);
the structs and scalars (chunks, owners, slot_table, norms, hpwl_totals) ride gmem6's spare channels.
- **Why not 7:** HLS 2022.2 bursts only an array as wide as its bundle's bus. The 7-bundle try (`tp_p7` csynth)
  lost the bursts of movable, fused_ops and the 32-bit tables (single-beat reads; `send_beats` depth 77 -> 153).
  Confirmed in isolation: `scratch_tp/narrow/` (64-bit bundle, 16/32/64-bit arrays on 3 channels: only the
  64-bit one bursts, with max_widen 64 or 16). Floor = 6 wide + one per narrow width. Going lower needs the narrow
  arrays read as 512-bit words (an argument-type and host-buffer change) or giving up the table bursts.
- **Cost per beat:** STEP binds (7 R + 5 W, DDR-limited at ~3.8 cycles/beat on bigblue4). gmem5 carries 2 reads
  in STEP (cur_grad x + y), ~0.53 beats/cycle at that pace, inside one port's ~0.85 (13.6 GB/s). Not measured
  on the card (vck booked): the DDR report's mixes put 12 ports at ~50 GB/s and 4R + 2W on 6 ports at 39.8,
  so STEP may lose up to ~20 % if 6 wide ports cannot reach 50 GB/s. HPWL keeps one stream per bundle as before.

## C-synth (2.5 ns, Vitis HLS 2022.2)
| variant | bundles | BRAM18 | DSP | FF est | LUT est | clock est | IIs | notes |
|---|---:|---:|---:|---:|---:|---:|---|---|
| baseline `ece777a` | 24 | 760 | 1,118 | 724.8 K | 595.3 K | 2.876 | | |
| p7 (ports only, 7 bundles) | 7 | 760 | 1,118 | 869.0 K | 604.0 K | 2.876 | same | narrow bursts lost: rejected |
| w1 (wiring only) | 24 | **632** | 1,118 | 735.8 K | 600.4 K | 2.876 | same | merge_beats D 108 -> 34; all bursts kept |
| pw9 (wiring + 9 bundles) | 9 | | | | | | | in the link's v++ -c |
| rg (pw9 + shared ring) | 9 | | | | | | | `tp_rg` csynth running |

## Builds (routed, 250 MHz, same flow as the baseline)
| run | change | WNS | failing | within 0.1 ns | congestion g/t | LUT | REG | BRAM tiles | run dir |
|---|---|---|---|---|---|---|---|---|---|
| baseline | split, no frp (`ece777a`) | -0.015 | 6 | 1,041 | 5 / 6 | 281.8 K | 439.7 K | 554 | `top_link_split_nofrp_ece777a` |
| w1 | wiring only (24 bundles) | | | | | | | | `tp_w1` (link running) |
| pw9 | wiring + 9 bundles | | | | | | | | `tp_pw9l` (link running) |

## In flight (build server, `/pub/scratch/msears/`)
- `tp_w1/link.done`, `tp_pw9l/link.done` (started ~18:30 2026-11-11; the baseline top took ~4-7 h).
- `tp_pw9/cosim.done` + `cosim_summary.txt`: RTL co-sim of pw9 (`ff1fdf0` + `51ac9d6`).
- `tp_rg/csynth.done`: shared ring.

## Tools
Scripts (untracked) in the worktree's `.claude/2_ARTIFACTS/scratch_tp/`: `verify.sh <tag>` (the 4 checks),
`remote.sh <tag> csynth|cosim|link|status` (rsync to `build:/pub/scratch/msears/tp_<tag>`, nohup + `.done`).
Path classifier: `build:~/timing_tools/classify_paths.tcl` (see `scratch_45/compare_top_links_20261110.sh`).
