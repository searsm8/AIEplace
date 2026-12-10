---
title: "fft_CU: configurable streaming float FFT for the U55C"
author: Searsm8
date: 2026-12-10
branch: u55c
touches:
  - pl/test/Makefile
  - pl/src/modules/fft/fft_twiddles.hpp
  - pl/src/modules/fft/gen_fft_twiddles.py
  - pl/src/modules/fft_CU.hpp
  - pl/synth/fft_CU/fft_CU_top.cpp
  - pl/synth/fft_CU/log_10.txt
  - pl/synth/fft_CU/log_12.txt
  - pl/synth/fft_CU/log_8.txt
  - pl/synth/fft_CU/prj_10/hls.app
  - pl/synth/fft_CU/prj_10/kernel.xml
---

## Decided
- fft_CU<LOG2N> (pl/src/modules/fft_CU.hpp, branch u55c): radix-2^2 single-path DIF, 1 sample/cycle, LOG2N 8..12 compile time, then a ONE-buffer bit-reverse reorder (even frames natural addressing, odd frames bit-reversed). Convention = the AIE lane's: forward, unnormalized, natural order in/out.
- Delay lines store raw a and b and compute a-b on the way out (2D words a stage, not SDF's D). Storing a-b puts a 7-cycle fadd on a loop-carried path and breaks II=1 at D=1,2,4.
- Variable stage count in one DATAFLOW region: a class-template recursion (StageChain<LOG2N, STAGES_LEFT>) with #pragma HLS inline; HLS flattens it to a list of processes. Count down: a partial specialization on <LOG2N, LOG2N-1> is ill-formed.
- U55C 300 MHz (Vivado synth): 80/104/128 DSP for N=256/1024/4096, exactly 4 per stage (2 full_dsp fadd) + 16 per twiddle multiplier. 16 cores (VCK parity, 16 samples/cycle) ~1,664 DSP.
## Tried and ruled out
- Runtime N up to a max: nearly free only for N_max/4^k (radix-2^2 pairing shifts otherwise). Not built.
## Watch out
- The local Vivado 2022.2 has xcu55c without timing data: export_design -flow impl dies at report_timing_summary ('non-timing device'). Utilization is fine; P&R and Fmax need ssh build.
- WSL git in a Windows-created worktree: set GIT_DIR=/home/msears/phd/AIEplace/.git/worktrees/<name> GIT_WORK_TREE=. (the .git file holds a //wsl.localhost path). Core.fileMode=false hides 22 mode-only diffs.
- pgrep -f '<pattern>' inside wsl -e bash -c matches its own shell; wait on pgrep -x vivado instead.
