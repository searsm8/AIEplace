---
title: Cleaning pl/synth to free WSL disk
author: Searsm8
date: 2026-11-09
branch: pl_algo
touches:
  - host/sw_flat/placer/placer.hpp
  - host/sw_flat/placer/wirelength.cpp
  - vck5000/bring_up/dct_fft_aie/src/host/host.cpp
  - host/sw_flat/schedule_trace.csv
---

## Decided
- pl/synth bulk is Vitis HLS project dirs (each holds hls.app, e.g. *_prj*, cosim_prj_d*, update_ports/<variant>_b16_d*). They are untracked and regenerable from the tracked synth_check/cosim/impl tcl. Delete any such dir with no git-tracked files: 25 GB -> 312 MB (2026-11-09).
- Kept the gitignored run logs (~15-22 MB each), since reports may quote them.

## Tried and ruled out
- git clean -dX / -d on pl/synth: lists per-file and would also catch untracked loose files; use the hls.app + no-tracked-files rule instead.

## Watch out
- The WSL root disk (1007G) sits near 100%; a full disk breaks builds. du over /home/msears takes over 2 min, so run it in the background.
- top/cosim/cosim_top.cpp and the iteration_update_CU cosim_top.cpp copies are gitignored generated files; they are tiny, so leave them.
