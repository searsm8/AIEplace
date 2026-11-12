---
title: "Project completion plan: what is left for AIEplace"
author: Searsm8
date: 2026-11-10
branch: pl_algo
touches:
  - host/sw_flat/Makefile
  - host/sw_flat/placer/placer.hpp
  - host/sw_flat/placer/wirelength.cpp
  - host/sw_flat/test/top_check.cpp
  - host/sw_flat/test/top_check.sh
  - vck5000/bring_up/dct_fft_aie/src/host/host.cpp
  - host/sw_flat/schedule_trace.csv
---

## Decided
- The whole-project remaining-work list lives in .claude/1_REVIEW/reports/PLAN_project_completion_20261110.md (7 steps: partial top on card, density map + gather, field solve, fit, compose, measure, retire vck5000). tasks.md and summary.md point at it.
- The plan assumes complete = phase-1 GP on the VCK5000, verified vs sw_flat, timed vs XPlace GPU, scored legal-vs-legal. Mark has not confirmed this definition.

## Tried and ruled out
- Nothing was built or run; the plan is a synthesis of summary.md, tasks.md, the open #44/#45/#48 plans and git log to 91efad1.

## Watch out
- Effort figures (11-17 weeks) are estimates, not measurements.
- The ~1,800 DSP three-CU total is a hand addition of per-CU figures (826 + 687 + 281), not a synthesized number; summary.md still quotes 1,915 from before the per-axis COMBINE.
- The two schedule risks: the AIE FFT is wrong on the card after frame 1 (cause open), and routing congestion at only 35 % LUT.
- tasks.md is 1,400+ lines; read #44/#45/#48 by offset, not whole.
