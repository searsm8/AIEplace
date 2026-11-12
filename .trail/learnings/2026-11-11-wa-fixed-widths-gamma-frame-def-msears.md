---
title: "wa_fixed widths: gamma frame, DEF writer, XPlace DP noise"
author: Msears
date: 2026-11-11
---

## Decided
- sw_flat writes one DEF (def_writer.cpp) for all tiers; lgdp.py converts to .pl itself. check-placer hashes COMPONENTS vs sw_only's DEF.
- wa_fixed.cpp widths are a spec string ([sw_flat] wa_widths); frame=gamma computes C, mean and u in LUT steps from each side's extreme pin: no position or 1/gamma in any product.
## Tried and ruled out
- Cutting a to the 24-bit port only inside a*x (die frame): B and C see different a, 3-4x worse error.
## Watch out
- XPlace DP on mms/adaptec1 is nondeterministic on identical input (+-0.03% post-DP).
- Early-iteration fixed error is limited by idx_frac (16); late by position quantization 2^-P.
- Worktrees cut from main lack pl_algo's #45 work; reset to pl_algo.
