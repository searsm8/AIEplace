---
title: Density squeeze closes with whole bank columns; two RTL-only gather deadlocks
author: Searsm8
date: 2026-12-14
branch: claude/density-squeeze-2caff9
touches:
  - archive/python/AIEmath/fft_replace/run_fft.cpp
  - pl/src/modules/bin_density_CU.hpp
  - pl/src/modules/density_force_CU.hpp
  - pl/synth/bin_density_banked/cosim/run_depths.sh
  - pl/synth/density_CU/density_CU_top.cpp
  - pl/synth/density_CU/route/build.sh
  - pl/synth/density_CU/route/group_near.py
  - pl/synth/density_CU/route/send.sh
  - pl/synth/density_CU/route/window_map.sh
  - pl/synth/efield_ddr_probe2/run_card.sh
---

## Decided
- density_CU_top closes 250 MHz in its full-design footprint only when each bank column (8 banks = 16 URAM) sits whole in one clock region: X1Y3 {0 1 2}, X1Y2 {3 4}, X1Y1 {5}, X3Y1 {6}, X3Y2 {7} (pl/synth/density_CU/squeeze/try_whole_cols.tcl). S6 WNS 0.000 after post-route phys_opt, congestion 5; the same code with column 5 split (S5) was -0.151.
- Gather keeps option 1 (gather_join broadcasts a quad copy to every column). The chained quad (option 2) is reverted.

## Tried and ruled out
- Chained quad (a column hands the quad to the next column): deadlocks in RTL co-sim. A column forwards early but writes its sum late, and gather_finish reads sums in column order. C simulation passes.
- Reading S1's 93 % slice use as a packing or control-set flaw: it is placer spreading (5.15 of 8 LUT sites per slice, control sets 1.4 %).

## Watch out
- In gather mode density_lane must write cells_end() BEFORE its slot loop; ending after the walk deadlocks RTL once the quad FIFOs fill. Only RTL co-sim shows it.
- Counting PIPs per tile with get_nets -hier counts a net once per hierarchy level; reduce to unique PARENT nets first.
- In WSL, git in this worktree needs GIT_DIR=<main>/.git/worktrees/<name> GIT_WORK_TREE=$PWD (the .git file holds a Windows UNC path).
- check_hook.tcl on a routed checkpoint must delete the old pblock_density_squeeze too, or the hook errors "already exists" (fixed).
- The ssh control master to build02 dies silently; a banner-exchange timeout means the tunnel is gone, so ask for it instead of retrying.
