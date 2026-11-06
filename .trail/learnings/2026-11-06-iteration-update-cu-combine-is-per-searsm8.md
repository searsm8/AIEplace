---
title: "iteration_update_CU COMBINE is per axis (#48); separable force golden"
author: Searsm8
date: 2026-11-06
branch: pl_algo
---

## Decided
- Mark 2026-11-06: COMBINE runs one axis per call so each axis's force gather can stream into it. iteration_update_CU(mode, axis, ...); sw_flat golden switch [sw_flat] combine = "per_axis": COMBINE's three norms (grad, gwl, gden) are sum(x) + sum(y). The norms buffer is x [0,3), y [3,6), STEP [6,10), NUM_NORMS = 10. combine_norm(norms, k) is the one place x + y is added (STEP's BB step and the host). STEP still runs both axes in one call; its pos norm is unchanged.
- top.cpp: PHASE_COMBINE_X = 3, PHASE_COMBINE_Y = 4, NUM_PHASES = 5.
- Separable force golden: [sw_flat] force_sum = "separable" (density.cpp separable_force); wide footprints (densrec::fits_window false) are summed per bank-aligned 4x4 tile, tile column then tile row.

## Tried and ruled out
- Selecting an m_axi pointer by axis (axis ? y : x): not used. The axis is picked by two plain loops in one process (read_axis_owned_beats / write_axis_owned_beats), the same pattern as hpwl_gradient_CU.
- Passing the y buffers in the x arguments: impossible in top.cpp, where HPWL_X and COMBINE share one launch.

## Watch out
- The combine_stage write moved to a separate writer process (write_axis_owned_beats); COMBINE_READERS = 6.
- The merge ring still moves both axis slots: slot 1 carries zeros in COMBINE (BRAM could be trimmed later).
- Both RTL co-sims (iteration_update_CU/cosim, top/cosim) were NOT re-run after the split, and their .bin vectors need regenerating with make_vectors.
- sum_order_drift.py: put the designs BEFORE --variants (nargs='+' swallows them).
