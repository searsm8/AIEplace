---
title: "R24 (gamma-frame) fixed WA gradient in hardware: DSP-per-op layout, harness modes, Vivado traps"
author: Msears
date: 2026-11-12
touches:
  - pl/synth/hpwl_fixed/wa_gamma_hw.hpp
  - pl/synth/hpwl_fixed/wa_fixed_check.cpp
  - host/sw_flat/placer/wa_fixed.cpp
---

## Decided
- R24/R22 device = pl/synth/hpwl_fixed/wa_gamma_hw.hpp; golden is the merged wa_fixed.cpp itself (wa_widths R24/R22), captured via model_capture.cpp (capture exponent = -mul_frac, set by the harness).
- Each multiply laid out as one DSP58 + small fabric partial product: a = 2^W only at the extreme pin (mux), Newton reciprocal stores cell*y0 so only b_frac*y0 and y0*eps are multiplied (2 DSP), u's 0.05 is a hardware constant (harness asserts it equals scaled(0.05, 24)). Result 288 DSP (R24), 256 (R22), vs fx24 400.
- fx variants are checked against wa_fixed_ref.hpp (frozen 11-06 model): the merged model's die-frame default normalizes its reciprocal, so it is no longer fx24's golden.

## Tried and ruled out
- Width-asserting every net position of a beat: positions past the beat's nets carry don't-care sums; assert only live nets (large ? n == 0 : n < LANES/degree).

## Watch out
- Vivado on an HLS export: post_syn/route must open project.runs/bd_0_hls_inst_0_synth_1, NOT synth_1 (the block design, where the IP is a black box -> opt_design DRC INBB-3).
- Background `( ... ) &` inside `wsl -e bash -c` dies with the tool call; use run_in_background instead.
- Writing markdown with backticks through `wsl -e bash -c "... <<'EOF'"`: the outer double quotes still run the backticks. Use the Edit/Write tools for report text.
- dsp_by_op: single-slice cores (mul_mul_/mac_muladd_) sit in the report's DSP table, not Instance; count both and skip submodule rows.
