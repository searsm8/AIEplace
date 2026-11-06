---
title: "#45 partial top: STEP-first launch order, shared ports, field off"
author: Searsm8
date: 2026-11-06
branch: pl_algo
touches:
  - pl/src/top.cpp
---

## Decided
pl/src/top.cpp runs one iteration per launch as STEP, HPWL x, HPWL y, COMBINE. sw_flat's [current, next] swap sits between COMBINE and STEP, so with STEP first it falls between launches, where the host swaps kernel arguments; STEP forms its own step from the norms buffer (#44). The first launch is COMBINE alone (first_phase). One call site per CU inside a phase loop keeps each CU one hardware instance. hpwl rides iteration_update's bundles (24 ports in all), reading next_probe_x/_y and writing next_grad_x/_y through a new axis overload of hpwl_gradient_CU; per-axis records/macros/offset table are x-then-y, located by chunks[num_chunks + k].
sw_flat [sw_flat] field = "off" skips the field solve (deposit and overflow stay) and sets lambda_0 = 0.

## Tried and ruled out
field off with the normal lambda_0: the L1 ratio over a zero force is ~1e14, the preconditioner buries every step and the initial BB estimate is 0, so sw_flat stops.
Passing one pair buffer [x|y] to two arguments (or hpwl's own pos argument on the same buffer as next_probe): works on hardware, but RTL co-sim copies each argument apart, so data handed between phases through two arguments is lost there.

## Watch out
top_check seeds norms[NORM_POS] after the placer's lipschitz_estimate, not before: the device's first STEP needs |v_k - v_k-1|^2, which that call computes.
