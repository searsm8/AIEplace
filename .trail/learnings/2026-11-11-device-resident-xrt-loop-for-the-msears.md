---
title: Device-resident XRT loop for the partial top; sw_emu drops struct args
author: Msears
date: 2026-11-11
touches:
  - host/sw_flat/test/device_loop_card.sh
---

## Decided
- host/sw_flat/device_loop.{hpp,cpp} is the device-resident loop for the partial top: one launch per iteration, 56 B of scalars back, sw_flat's schedule on the host, current/next swap as a kernel-argument swap. initialization() is three launches (I1 gradient+COMBINE, I2 trial STEP, L1 step 1). make check-device-loop (BACKEND=model|xrt, TARGET=sw_emu|hw) is bit-exact vs sw_flat field off on mgc_fft_a and bigblue3, with 3 host mutants caught.
- top's argument list lives in ONE table, top_arguments() in device_loop.cpp; both backends and buffer allocation read it.
- Card run: host/sw_flat/test/device_loop_card.sh stage|run (not yet run).

## Tried and ruled out
- Passing top's UpdateScalars struct by value in sw_emu (Vitis 2022.2): it arrives as all zeros (an 8-byte struct repro crashes the emulated CU). Not an offset shift: probing nonzero momentum/lambda still read 0. The card passes it fine.

## Watch out
- sw_emu of top builds from a sed copy of top.cpp with the step scalars flattened (pl/Makefile KERNEL=top TARGET=sw_emu); the XRT binder detects the 3 extra ports from the xclbin's argument count. If top's scalar parameter line changes, that sed fails loudly: update it.
- Until bin_density_CU is in the kernel the overflow is host-side: the host deposit (85 ms/iter on bigblue3) costs more than the position transfer, and will dominate a card iteration on large designs.
- Worktrees made by the app copy the untracked .claude/2_ARTIFACTS (6-8 GB each); delete the copy when disk is tight.
