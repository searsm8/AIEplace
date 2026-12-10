---
title: U55C vs VCK5000 for the placement iteration (two-target verdict)
author: Msears
date: 2026-12-10
---

## Decided
- Analysis only (2026-12-10): U55C is the better home for a PL-only placer; VCK5000 stays the AIE target (Mark 12-10: WA gradient on AIE). Report: REPORT_45_u55c_vs_vck5000_20261210.md.
- VCK PL-only blockers are slices 88.9 % and URAM 83 % and DDR ~50 GB/s, not DSP. U55C: 1.45x LUT, 960 URAM (320 per SLR), 9,024 DSP48E2, HBM2 460 GB/s over 32 PCs, platform xilinx_u55c_gen3x16_xdma_3_202210_1, 300 MHz default (UG1120).
- Estimated bigblue4: U55C-native ~13-17 ms (axes in parallel, 8-lane density, HBM update), straight port ~30-36 ms, VCK ~40-42 ms, 3090 10 ms.

## Tried and ruled out
- HBM does not speed up a single stream: one PC peaks at 14.4 GB/s, about one VCK NoC port (12.5-13.6). It only helps many-array stages (update, field corner turn), not the URAM-bound gradient beat loop, deposit or gather.
- Keeping the full 1024x1024 field in URAM on the U55C does not fit beside a two-axis-parallel gradient (768 of 960 already); stream the field from HBM.

## Watch out
- U55C and 3090 power are unmeasured; every energy number there is an estimate. VCK idle is 27-29 W, most of its energy per iteration.
- U55C float ops cost ~2-3 DSP48E2 each (no DSPFP32). Whether the Vitis DSP HLS SSR FFT does float in 2022.2 is unchecked: synthesize a 1024-pt float FFT for xcu55c before committing to a port.
- V80 (Versal HBM, 819 GB/s): AIE absence and the newer-tool requirement are unverified.
- This worktree was cut from old main; reset onto pl_algo first. WSL git fails in worktrees (Windows gitdir path): run git from Git Bash.
