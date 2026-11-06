---
title: "density force gather (density_force_CU): contract and bit-exact traps"
author: Searsm8
date: 2026-11-06
branch: pl_algo
touches:
  - host/sw_flat/placer/density.cpp
---

## Decided
- Nothing yet (outline only, 2026-11-05). Proposed: name it density_force_CU; output density_force[2] SlotBeat arrays, lambda multiplied in, DDR handoff to iteration_update_CU UPDATE_COMBINE (which already does the combine with the WL gradient and |g_density|_1).
- Golden is sw_flat Placer::electrostatic_force (host/sw_flat/placer/density.cpp): coeff = lambda*(ow*oh*weight), F += coeff*E, column-major bin walk.

## Tried and ruled out
- Legacy vck5000 force_gather.hpp applies lambda downstream and is NOT bit-exact with sw_flat's multiplication order; don't port it as-is.

## Watch out
- An adder-tree sum is not bit-exact with the golden's sequential sum; a chain over a zero-padded 4x4 window is (adds of +-0 are exact) and costs the same number of adders. Mask padded bins to 0.
- footprints_DDR stores the weight UNSCALED (bin_density_CU scales by fixed_scale on load); the gather needs the unscaled weight.
- Macro tiles change the bin order of the sum (HANDOFF_48_macro_tiles open point 3): decide the golden order before building.
- URAM: one axis of E at 1024^2 = 128 URAM; hpwl_gradient 256 + bin_density 128 leaves ~79 (hand count), so reusing bin_density's banks one axis at a time is likely. Concurrent reads from 8 producers will conflict on banks.
