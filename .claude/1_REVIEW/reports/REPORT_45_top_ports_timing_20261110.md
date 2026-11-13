# REPORT #45: top m_axi ports and 250 MHz margin (2026-11-10 .. 11-13)

Branch `claude/top-ports-timing-8ff0a6` (worktree `.claude/worktrees/top-ports-timing-8ff0a6`), cut from `pl_algo`
`66a4d16`, not pushed. Baseline: `top_link_split_nofrp_ece777a` (24 bundles, WNS -0.015, 6 failing, congestion
5 / 6). Parents: [[HANDOFF_45_partial_top_20261105.md]], [[EXPLAINER_45_update_cu_congestion_20261109.md]],
[[PLAN_45_update_ports_20261102.md]].

**Kernel interface: unchanged.** Every change is a pragma or inside the CUs; `top()`'s argument list is the same,
so `device_loop.hpp` and `top_xrt` need nothing. The branch head is back at the baseline's 24 bundles.

## Summary
- **Port cut: ruled out on routing, not on function.** 9 bundles (pw9) and 11 bundles (pn11) both co-sim PASS and
  keep every burst and II, but both make the placer report "highly congested" and raise router congestion from
  5 / 6 to **6 / 7**. pn11 changes nothing but the bundles, so the cut itself causes it: fewer, shared 512-bit
  adapters bring the streams of three CUs together at a few points. The floor without changing argument types is
  9 (6 wide + one per narrow width), and on this die it routes worse than 24.
- **What landed (w2 = branch head, 24 bundles):** COMBINE's op and gradient reads moved out of `merge_beats` into
  `merge_read_stage`, STEP's three DDR writes moved into their own writer processes, and STEP's four borrower rings
  now share one BRAM per (axis, bank). **Routed at 250 MHz: 0 failing endpoints, WNS 0.000 (router +0.001),
  congestion 5 / 6, 64 fewer BRAM tiles (554 -> 490), LUT unchanged.** Bit-exact 4/4.
- **Not met:** "clearly positive margin". +0.001 ns is closed, not margin: build noise is ~0.35 ns, and 1,105
  endpoints sit within 0.1 ns (baseline 1,041). Congestion is back to the baseline's 5 / 6, not lower. What
  changed is which paths are near-critical: the die table dropped out, and STEP's momentum scalar fanout (206)
  now leads.

## Commits
| commit | change | verified |
|---|---|---|
| `ff1fdf0` | wiring: `merge_read_stage`, STEP writers, die table `ram_s2p` (later reverted), COMBINE ring one axis | 4/4 bit-exact |
| `51ac9d6` | ports 24 -> 9 (later reverted) | 4/4, pw9 co-sim PASS |
| `3b6417b`, `26e626f` | shared borrower ring; kept for STEP only (COMBINE's `merge_beats` never scheduled with it) | 4/4, rs co-sim PASS |
| `0c9c604` | revert die-table `ram_s2p` (routed worse) | 4/4 |
| `ceec898` | top back to 24 bundles | 4/4 (`verify_top24`) |
| others | handoff updates, trail learning | |

## Ports: the 24 bundles (bigblue4 MB per iteration, approximate)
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

## Ports: the cuts tried
**9 bundles (pw9, `51ac9d6`, reverted).** 6 x 512-bit with 2-3 channels, 3 narrow; structs and scalars on spare
channels. By phase:

```
bundle.ch   STEP                  HPWL axis a              COMBINE axis a
gmem1.0     R cur_node_x          R records                R force_x
gmem1.1     W next_node_x
gmem2.*     the same, y (records_b)
gmem3.0     R cur_probe_x         W next_grad_x (drain)    R next_grad_x (merge)
gmem3.1     W next_probe_x        R next_probe_x (load)    W combined_x
gmem4.*     the same, y
gmem5.0     R cur_grad_x          R macro_beats            R cur_grad_x (x)
gmem5.1     R cur_grad_y                                   R cur_grad_y (y)
gmem5.2     W inv_precond                                  R inv_precond
gmem6.0     R slot_words          R macro_offsets
gmem6.1     R chunks, owners      R chunks, W hpwl_totals  R chunks, owners
gmem6.2     R slot_table, W norms                          W norms
gmem7       R movable (16 bits)                            R movable
gmem8       R fused_ops (64 bits)                          R fused_ops
gmem0       (32 bits)             R group_ends, offset_table, exp_lut
```

**11 bundles (pn11, scratch only):** the same without channels on the wide bundles (each carries at most one
read and one write stream per phase), cur_grad_y on its own bundle, structs on a control bundle. C-synth: every
burst, IIs unchanged, LUT est 555.6 K; RTL co-sim PASS.

**Why the floor is 9, not 7.** HLS 2022.2 bursts an array only if it is as wide as its bundle's bus. The 7-bundle
try (`tp_p7`) lost the bursts of movable, fused_ops and the 32-bit tables (single-beat reads; `send_beats` depth
77 -> 153). Confirmed in isolation (`scratch_tp/narrow/`: 64-bit bundle, 16/32/64-bit arrays on 3 channels; only
the 64-bit one bursts). Going lower needs the narrow arrays passed as 512-bit words, which changes the argument
types and the host buffers.

**Cycles per beat.** STEP is the binding phase (7 reads + 5 writes, DDR-limited at ~3.8 cycles/beat on bigblue4).
In pw9, gmem5 carries 2 reads in STEP, ~0.53 beats/cycle at that pace, inside one port's ~0.85 (13.6 GB/s). Not
measured on the card (vck booked). The DDR report's mixes put 12 ports at ~50 GB/s and 4R + 2W on 6 ports at
39.8, so with only 6 wide ports STEP could run up to ~20 % slower if they cannot reach 50 GB/s.

## C-synth (2.5 ns, Vitis HLS 2022.2)
| variant | bundles | BRAM18 | DSP | FF est | LUT est | clock est | IIs | notes |
|---|---:|---:|---:|---:|---:|---:|---|---|
| baseline `ece777a` | 24 | 760 | 1,118 | 724.8 K | 595.3 K | 2.876 | | |
| p7 | 7 | 760 | 1,118 | 869.0 K | 604.0 K | 2.876 | same | narrow bursts lost: rejected |
| w1 (wiring) | 24 | 632 | 1,118 | 735.8 K | 600.4 K | 2.876 | same | merge_beats depth 108 -> 34 |
| pw9 | 9 | 632 | 1,118 | 717.4 K | 572.1 K | 2.876 | same | every burst kept |
| rg (shared ring, both CUs) | 9 | | | | | | merge_beats never scheduled | killed at 3 h 20 min |
| rs (shared ring, STEP only) | 9 | 504 | | | 568.0 K | | send 1, merge 1 | |
| n11 | 11 | 504 | | 726.3 K | 555.6 K | | same | |

## Routed builds (250 MHz, same flow as the baseline)
WNS from the routed timing summary; congestion is the router's initial estimate (global/short / timing).

| run | change | WNS | TNS | failing | within 0.1 ns | congestion | LUT | REG | BRAM tiles | run dir (`build:/pub/scratch/msears/`) |
|---|---|---:|---:|---:|---:|---|---:|---:|---:|---|
| baseline | 24 bundles, split, no frp | -0.015 | | 6 | 1,041 | 5 / 6 | 281.8 K | 439.7 K | 554 | `top_link_split_nofrp_ece777a` |
| w1 | wiring incl. s2p, 24 bundles | -0.367 | -5,224 | 32,114 | | 6 / 6 | 287.8 K | | 554 | `tp_w1` |
| pw9 | wiring incl. s2p + 9 bundles | -0.392 | -3,517 | 23,396 | | 6 / 7 | 282.5 K | | 525 | `tp_pw9l` |
| pn11 | baseline modules + 11 bundles | died in route (ticket) | | | | 6 / 7 | 275.6 K | 429.4 K | 487 | `tp_pn11` |
| **w2** | **branch head: wiring (no s2p) + STEP shared ring, 24 bundles** | **0.000** (+0.001 router) | 0 | **0** | 1,105 | **5 / 6** | 281.8 K | 443.2 K | **490** | `tp_w2` |

By stage:

| run | post-place WNS | post-phys_opt WNS | placer |
|---|---:|---:|---|
| baseline | -0.397 | 0.000 | |
| w1 | -0.538 | | |
| pw9 | -0.593 | -0.301 | highly congested; East global region 64x64 |
| pn11 | -0.534 | -0.175 | highly congested |
| w2 | **-0.314** | -0.116 | |

Utilization for pn11 and w2 is from `kernel_util_placed` / `_routed`. w2's first link died with the build server's
Kerberos ticket at post-place phys_opt. Its relaunch from the same sources (rsync dry-run: no difference) routed
by 22:18 on 11-12 and stopped in bitstream generation when build01 went away. The numbers above come from its routed
timing report and `top_wrapper_routed.dcp`.

### Where the failures were
- **pw9** (23,396 failing, `build:~/timing_tools/tp_pw9_fail.csv`, grouped by `scratch_tp/group.py`). By end CU:
  hpwl 8,059, step_pass 6,518, combine_pass 4,644. By end cell: RAMB 3,108, LUTRAM (die table) 3,064, URAM 1,453.
  By start: `sb_flags_first_reg` 2,440, `full_n` 1,816, load_table's `row` 2,120. Under 2 % start or end in an
  m_axi adapter: the cut congested the whole design rather than failing at the adapters.
- **w1** (32,114 failing): 18,518 end in the die table's LUTRAM (RAMD64), driven from load_table's `row` (14.8 K)
  and the slot_table adapter's read-valid (~6 K). Before the split, 4,142 ended there. With `ram_s2p`, load_table's
  write side drives all 16 copies directly, hence the revert.
- **w2** near-critical endpoints (within 0.1 ns, `build02:~/timing_tools/tp_w2_near.csv`): 1,105, worst +0.000
  (baseline 1,041). By end CU: hpwl 428, step_pass 405, combine_pass 62, outside the CUs 210. By start:
  `scalars_momentum_coeff_reg` 206 (STEP's momentum scalar fanning out to DSP pipeline registers), `dout_vld` 107,
  `empty_n` 103, `full_n` 98. By end: DSP pipeline registers 206, FIFO BRAM 117, URAM 114. 88 start in an m_axi
  adapter (gmem1, records / force_x). The die table is no longer in the list (baseline: 144 RAMS64 ends). The
  next group to fix is the momentum scalar, a register copy per DSP column.

## Ruled out
- **7 bundles:** narrow arrays on a 512-bit bundle lose their bursts (above).
- **9 and 11 bundles:** congestion 6 / 7 and "highly congested" in both; pw9 routed -0.392 with 23 K failing. Only
  29 BRAM tiles saved in pw9.
- **`ram_s2p impl=lutram` on STEP's die table:** routed failures there 4,142 -> 18,518.
- **Shared borrower ring in COMBINE's `merge_beats`:** C-synth never finished scheduling (3 h 20 min). STEP is fine
  with it.
- **One-axis COMBINE ring** (kept in code because it is simpler): no Vivado BRAM saving, Vivado had already pruned
  the unused axis; C-synth's estimate claimed 128 BRAM18.

## Verification of the branch head
- `make -C pl test`, `check-iteration-update`, `check-top`, `check-update-traffic`: all PASS bit-exact
  (`scratch_tp/verify_top24.log`).
- C-synth IIs, from w2's own HLS run: unchanged from the baseline. `merge_beats` II 1, depth 34 (was 108);
  `send_beats` II 1, depth 77.
- RTL co-sim of the head (`ceec898`, `build02:/pub/scratch/msears/tp_head`): **PASS, 0 differ** on every checked
  array in both launches (next node / probe, inv_precond, combined x and y). Meow.

## Process notes
- The build server's Kerberos ticket lasts one hour. A long job dies at its next write after expiry: pn11 and the
  first w2 died at ~04:25, and the hcu_v5 and hcu_v6 links died at about the same time. Launch long jobs as
  `nohup krenew -K 30 -- bash job.sh` (`scratch_tp/remote02.sh` does this). build01 stopped accepting logins on
  11-13; use `build02` (same home and scratch).
- Scripts (untracked) in `.claude/2_ARTIFACTS/scratch_tp/`: `verify.sh <tag>`, `remote02.sh <tag>
  csynth|cosim|link|status`, `group.py`. Path classifier: `build02:~/timing_tools/classify_paths.tcl`.

Branch: `claude/top-ports-timing-8ff0a6`. Meow.
