---
title: Fixed-point WA gradient model in sw_flat (wa_arith)
author: Searsm8
date: 2026-11-06
branch: pl_algo
---

## Decided
- sw_flat [sw_flat] wa_arith = fixed | compare (placer/wa_fixed.cpp) models a fixed-point hpwl_gradient_CU; requires wa_sums=tree, grad_merge=stream, wa_exp=lut. Mark said model first (2026-11-06); not yet a registered divergence.
- Position fraction bits are per design: P = 26 - ceil(log2(2*die)), so x fits 27 signed bits (one DSP58 input).
- Measure with test/sum_order_drift.py variants ...+axis+wafix and ...+axis+wacmp (compare writes wa_fixed_compare.csv: float and fixed rel_rms vs a double reference).
## Tried and ruled out
- 24 value fraction bits: 2-3x float's gradient error. 26 bits is below float's; 28 slightly better again. Index bits 16 vs 20: no change.
- Fixed-point cancellation advantage did not show at 24 bits; the value width dominates.
## Watch out
- ISPD-2015 designs run in DBU in our frame (fft_a gamma starts at 125,000; superblue11_a spans 3.5 M), ISPD-2005 in sites. Never size a fixed format from site counts alone.
- Running a python heredoc inside wsl -e bash -c "..." evaluates backticks in the text: write markdown with the Edit tool instead.
