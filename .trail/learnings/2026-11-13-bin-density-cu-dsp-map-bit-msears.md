---
title: "bin_density_CU DSP map, bit-exact producer diet, macro tiles, standalone route flow (#48)"
author: Msears
date: 2026-11-13
---

## Decided
- bin_density_CU producer DSP map (81 each, 8 producers = 648 of 687): 32 fmul for the amounts (ow*oh)*weight, 16 for bin edges col*bin_w (+bin_w), 8 fsub overlaps, 4 fmul bin index, 6 window corners, 16 in to_fixed (its +0.5f fadd).
- Bit-exact cuts landed on claude/bin-density-cu-4fbfc0: per-producer bin-edge tables (reader computes edges once; -16 DSP/producer) and to_fixed_by_shift (one 32-bit shift instead of HLS's two 79-bit barrel shifters, ~580 LUT each, 16 per producer). Exhaustive test: bin_density_CU_test [9].
- Macro tiles: the deposit's integer adds make tiling bit-exact by construction; deposit_slow replaced by reader-side tiles (find_wide II=2, expand_wide II=1, one vertical tile pair per cycle), producers clip and end on an in-stream `end`.
- Standalone routed flow: pl/synth/bin_density_CU/route/{send,build}.sh + analyze.tcl; no Makefile change (command-line KERNEL_SRC/HW_DIR overrides).

## Tried and ruled out
- Reordering the amount product to ow*(oh*weight) (-96 DSP) changes the golden's rounding: Mark's call, not taken.

## Watch out
- A fresh worktree has no benchmark data: check-bin-density aborts on all 44 ("did not run"). Symlink host/benchmarks/{ispd2005,ispd2015,mms,ispd2019} to the main checkout (host/benchmarks itself is a tracked dir, so don't link the whole dir).
- Worktree git: Windows-path gitdir breaks WSL git; use GIT_DIR=/home/msears/phd/AIEplace/.git/worktrees/<name> GIT_WORK_TREE=.
- bank_fifo_model passed bin_w where footprint_window wants inv_bin_w since the multiply index (10-27): its cell masks were wrong until 2026-11-12.
- Background jobs started with `( cmd & )` inside `wsl -e bash -c` die when the shell exits: use the tool's run_in_background and `wait`.
