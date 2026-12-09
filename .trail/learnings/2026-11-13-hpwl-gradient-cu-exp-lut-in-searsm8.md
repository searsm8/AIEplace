---
title: "hpwl_gradient_CU exp LUT in BRAM: contents, width, fit"
author: Searsm8
date: 2026-11-13
branch: pl_algo
touches:
  - host/sw_flat/placer/placer.hpp
  - host/sw_flat/placer/wirelength.cpp
  - vck5000/bring_up/dct_fft_aie/src/host/host.cpp
  - host/sw_flat/schedule_trace.csv
  - pl/src/modules/hpwl_gradient/wa_sums.hpp
---

## Decided
The exp LUT (pl/src/modules/hpwl_gradient/wa_sums.hpp) stores LutPair{lo,hi} = (exp(-i*0.05), exp(-(i+1)*0.05)) per word, so each read is 64 bits and an interpolated lookup is one read. It holds the next value, not the delta. It has 242 entries (GAMMA_MULT 12 / PLACE_STEP_NORM 0.05 + 2), padded to GRAD_LUT_MAX 256. There are 32 copies (EXP_LOOKUPS = 2*LANES), one per concurrent lookup. Each copy fits one RAMB36 at 256 x 64 bit.

## Tried and ruled out
No synthesis report was checked. The 32 RAMB36 figure comes from the code comments only. Alternatives noted but not built: LUTRAM (about 250 LUT per copy), dual-port sharing (16 copies), and the fixed-point R24 table plus Newton step (wa_fixed).

## Watch out
GRAD_LUT_MAX 1024 cost 64 RAMB36 and 256 costs 32, so keep it at 256. Each copy uses only 242 of its 512 words at 64-bit width, so the cost is replication for bandwidth, not capacity.
