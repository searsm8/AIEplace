---
title: "2-pin nets: WA gradient is not +/-1; exact closed form instead"
author: Searsm8
date: 2026-11-06
branch: pl_algo
touches:
  - host/sw_flat/placer/wirelength.cpp
---

## Decided
No decision yet (2026-11-06, analysis for Mark). For a 2-pin net the exact WA gradient on the max pin is g = tanh(u) + u*sech^2(u), u = d/(2*gamma) (min pin gets -g; WL = d*tanh(d/2gamma)). Checked against sw_flat partials to ~1e-6. A 2-pin pipeline could use one LUT of g per net per axis, exact, instead of 4 exp/pin + B/C sums + divides.

## Tried and ruled out
Assigning +/-1 to 2-pin nets: 86-99.8% of 2-pin partials deviate by >= 0.1 (d/gamma < 8 for 88-100% of evals on fft_a, pci_bridge32_b); replacing them gives 0.7x-58x of the WL-gradient norm as error. Threshold version (exact if d/gamma < T): ~1e-3 error at T=8 but applies to only 0-12% of evals, and a beat skips only if all 8 nets are far.

## Watch out
g overshoots to 1.1997 at d ~ 2.4 gamma; it is within 1e-3 of 1 only past d ~ 10 gamma. 2-pin beats are 21-54% (typ ~31%) of gradient stream positions over the 44 designs, but skipping their arithmetic saves DSPs, not cycles: the stream is II=1 and the beat still must be read and scatter-added. Cycles drop only with a parallel 2-pin pipeline (own record bandwidth + URAM ports). Data + tools: .claude/2_ARTIFACTS/two_pin_20261106/; TWO_PIN_STATS env tally in host/sw_flat/placer/wirelength.cpp (uncommitted).
