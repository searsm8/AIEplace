---
title: "Fixed-point WA gradient prototype: bit-exact harness vs wa_fixed.cpp"
author: Msears
date: 2026-11-11
touches:
  - host/sw_flat/placer/wa_fixed.cpp
---

## Decided
- Fixed-point WA beat-loop prototype lives in pl/synth/hpwl_fixed/ (WaCfg<V, A_MUL, SPLIT>); float baseline #includes the CU stages unchanged.
- Golden = host/sw_flat/placer/wa_fixed.cpp compiled UNCHANGED via model_capture.cpp, which macro-hooks its final ldexp(q,-24) to capture exact int64 per slot; link it instead of sw_flat's wa_fixed.o, built without -fopenmp so capture order is serial.
- Reciprocal r = 2^2V/B as an exact HLS integer divider (0 DSP, bit-exact by construction).

## Tried and ruled out
- Feeding the device the packer's float FIXED_PIN slot image: fl(node+offset) floored differs from the model's floor(node)+floor(offset) on a few slots. Host must build fixed-pin slots in fixed.

## Watch out
- vitis_hls 2022.2 passes its own command line as argv: use env vars (VARIANT/PERIOD/EXPORT) for synth.tcl. open_project names may not contain '/'.
- Worktree needs host/benchmarks/{ispd2005,ispd2015,mms} symlinked to the main checkout.
- u in the model only matters where w != 0 (|u| < 13 there), so V+8 bits is exact.
