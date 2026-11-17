---
title: "R24 fixed-point hpwl_gradient_CU: format boundaries, gates, timing"
author: Msears
date: 2026-11-13
touches:
  - pl/src/modules/hpwl_gradient_CU.hpp
  - host/sw_flat/wa_fixed_device.hpp
---

## Decided
- R24 hpwl_gradient_CU lives behind -DPL_WA_FIXED in pl/src/modules/hpwl_gradient_CU.hpp (float code untouched in #ifndef). Golden = sw_flat wa_arith="fixed" + R24; gates: make -C host/sw_flat check-record-stream-fixed check-top-fixed, pl test's hpwl_gradient_CU_fixed_test.
- Format boundary: device converts only positions (float -> floor Q.P) in and gradients (Q.24 -> float, RNE) out. Static tables (offset table, macro offsets, fixed-pin slots, exp lo table) are built by the host in fixed point: host/sw_flat/wa_fixed_device.hpp. Seed ROM is a constexpr table. The model needed no extension.
- Fixed-pin slots carry raw Q.P int32 words in the float DDR array (update CUs never write them); built as floor(node)+floor(offset), never from fl(node+offset).
- pos_URAM is 48-bit in R24 so the fold can reuse it as its accumulator, as the float CU does.
- Prototype's shared code moved to pl/src (fixed_beat.hpp, wa_gamma_hw.hpp); pl/synth/hpwl_fixed includes it. Stages B/C now free-running (read_nb + hold).

## Tried and ruled out
- Nothing ruled out. C-synth at 2.5 ns: integer Dhar sums + degree mux chained into the window register (4.24 ns); pipe_reg on window inputs only got 4.16. Next try: pipe_reg on the bbox mux output and the d_port into the DSP (in flight at handoff).

## Watch out
- Macro-pin slots are NaN in DDR until refresh; any check on the position converter must skip non-finite words.
- record/top checks in fixed mode need cfg.output_dir created (the model writes wa_fixed_headroom.csv) or they segfault.
- Makefile: a `_m%` link pattern also matches the -include'd .d files; use explicit rules.
- Worktree git from WSL needs GIT_DIR=/home/msears/phd/AIEplace/.git/worktrees/<name> (the .git file holds a //wsl.localhost path). Worktrees need host/benchmarks symlinks to the main checkout.
- Local WSL has vitis_hls: C-synth and co-sim run locally; only the routed link needs the build server.
