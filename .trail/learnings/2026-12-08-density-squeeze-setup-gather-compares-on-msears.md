---
title: "Density squeeze setup: gather compares on try 10, field pblock overlaps density banks"
author: Msears
date: 2026-12-08
touches:
  - pl/synth/density_CU/squeeze/footprint.tcl
---

## Decided
- Density squeeze (#45) works on branch claude/density-squeeze-2caff9, based on placer_pl try 10 (f0e192e), with the gather integer-compare commits from claude/aie-gather-math-e0fbf2 cherry-picked (65d0383, 466837d, f69c269).
- The e6f8a29 conflict in density_force_CU.hpp gather_finish: keep try 10's per-column sums[col].s[l] / sums[0].served layout (gather_column split) and apply float_positive on top of it.
- Footprint probe: pl/synth/density_CU/squeeze/footprint.tcl <dcp> <out> counts sites per clock region and type, and how many each ulp kernel uses.

## Tried and ruled out
- Nothing ruled out yet; no route has run in this session (the build tunnel was closed).

## Watch out
- Run 8's pblock_efield (pl/synth/combined_card/no_bufg.tcl on claude/aie-field-math-38c272) is X0Y3:X3Y4. It includes the X1 URAM column at Y3, where density bank columns 0-1 sit (X1Y3). Assign URAM columns per kernel before you finalise the squeeze pblock.
- In WSL, git cherry-pick --continue with GIT_EDITOR=true can drop the subject line. Use git commit-tree with git log -1 --format=%B <orig> to rebuild the commit.
- There is no VCK5000 platform in the local WSL Vivado, so footprint and capacity queries need build01/build02.
