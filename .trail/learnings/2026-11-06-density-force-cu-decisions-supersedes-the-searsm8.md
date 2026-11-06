---
title: density_force_CU decisions (supersedes the 11-05 outline note)
author: Searsm8
date: 2026-11-06
branch: pl_algo
---

## Decided
- Mark 2026-11-06: lambda inside the gather; stream into COMBINE; sequential chain; sw_flat golden may change to the device order; reuse bin_density_CU's 128 URAM. Plan: .claude/1_REVIEW/reports/PLAN_48_density_force_20261106.md.
- Gather lives inside the bin_density_CU kernel, one axis per pass (one axis of E fills the 128 URAM): x force to DDR, y force streamed into COMBINE's force_y_in in COMBINE's segment order.
- Keep the name 'gather' (each cell reads many bins, writes once; the deposit is the scatter). CU name density_force_CU.

## Tried and ruled out
- Reusing the deposit's coeff via DDR: the deposit's product uses the fixed_scale-scaled weight and is rounded to fixed point, so only ow[4]/oh[4] are shared, and storing them (32 B/slot) costs more DDR than recomputing from x, y, idx.

## Watch out
- A chain doesn't save DSP over a tree when unrolled (16 vs 15 adders); the saving is the proposed separable form (sum oh*E over rows, then ow*s over cols, then *lambda*w), not yet OK'd by Mark.
- The 11-02 '~500 DSP' gather estimate assumed reusing the deposit's products; that isn't possible.
