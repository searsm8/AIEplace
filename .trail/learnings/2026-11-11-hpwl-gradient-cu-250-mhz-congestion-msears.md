---
title: "hpwl_gradient_CU 250 MHz congestion: baseline, load split, free-running stages"
author: Msears
date: 2026-11-11
---

## Decided
- hpwl_gradient_CU standalone 250 MHz baseline (66a4d16, production, no counters): WNS -0.013, 4 failing, 370 endpoints < 0.1 ns, timing congestion 6; LUT 144.6 K (wa_gradient 53.7 K, hpwl_CU 35.9 K, wa_sums 32.6 K), 826 DSP, 202 RAMB36, 256 URAM. Run dir build:/pub/scratch/msears/hcu_base.
- Load split into DATAFLOW (DDR reader -> FIFO -> read_nb pos writer, separate grad zeroer, slot_passes.hpp) halves near-critical endpoints (370 -> 187) at +0.9 K LUT; WNS unchanged within noise.
- wa_sums / wa_gradient free-running: per-net streams read with read_nb + a hold register for a first beat whose bbox/sums are late; state, outputs and scatter gated by valid. Co-sim PASS.
- GRAD_LUT_MAX 1024 -> 256 (exp table is 242 everywhere): -32 RAMB36.

## Tried and ruled out
- Nothing ruled out yet; routed A/Bs of the stage-B/C change in flight (hcu_v2, hcu_v3).

## Watch out
- slot_arrays.hpp is included by plain g++ host code (sw_flat placer/record_stream.cpp): no hls_stream or Vitis headers there; stream-using passes go in slot_passes.hpp.
- Making wa_sums free-running let HLS compress the pipeline (73 -> 56 stages) and chain window shift + select + fadd into one 4.0 ns est. stage; a pipe_reg (hls::reg's pragmas) on the windows fixed it. Check csynth estimates per module after any control change, not only II.
- A new loop's ap_loop_init + counter driving 128 URAM addresses became the worst path (6 levels); register the address (pipe_reg) before URAM ports.
- `wsl ... ssh '... && setsid nohup cmd &'` backgrounds the whole && chain and the ssh never returns; wrap as `{ setsid nohup cmd > log 2>&1 < /dev/null & }`.
