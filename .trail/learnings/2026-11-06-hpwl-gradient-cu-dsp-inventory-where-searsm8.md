---
title: "hpwl_gradient_CU DSP inventory: where the 826 DSP go"
author: Searsm8
date: 2026-11-06
branch: pl_algo
touches:
  - pl/synth/hpwl_gradient_CU/synth_400H_prj/sol1/syn/report/csynth.rpt
---

## Decided
- The per-op DSP binding of hpwl_gradient_CU is in the csynth.rpt Bind Op table (local: pl/synth/hpwl_gradient_CU/synth_400H_prj/sol1/syn/report/csynth.rpt, build H flow). 825 of 826 DSP are float add/sub/mul (1 DSP per op, primitivedsp): wa_sums 448 (fadd 224, fmul 128, fsub 96), wa_gradient 321 (fmul 160, fadd 113, fsub 48), hpwl_CU 25 (16 gather fadd + 9 HPWL fsub), refresh_macro_pins 16, fold_macro_pins 15.
- Already DSP-free: int64 HPWL total, bbox max/min trees (fabric compares), 1/B^2 (fdiv in fabric), exp (BRAM LUT; the interpolation around it is float).
- Largest die in the 44-design suite is ~35k site units (superblue11_a; bigblue4 ~32.4k), so a fixed-point position needs 16 integer bits.
## Tried and ruled out
- Per-instance LUT from csynth for primitive_dsp/fdiv instances: reported as 0, useless. Measure with a small export_design -flow syn probe instead (pl/synth/hpwl_fixed_point/).
## Watch out
- bin_density_CU already went fixed point (REPORT_48_bin_density_fixed_point): the sw_flat golden was changed to the same format and stayed bit-exact. That is the precedent for a fixed-point WA gradient.
- WSL disk has ~2 GB free; delete synth probe projects after reading their reports.
