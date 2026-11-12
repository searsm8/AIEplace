---
title: "MMS phase-1 stops in sw_flat are the overflow-plateau exit, not divergence"
author: Msears
date: 2026-11-12
---

## Decided
- A sw_flat (phase 1 only) `divergence_guard` stop on an MMS design that never reached overflow 0.07 is the overflow-plateau rule (last 50 overflows span < 5 % of their mean), because the fine-divergence branch needs a converged best. In sw_only that kill is the deliberate phase-1 exit to phase 2 (Schedule.cpp:396-411); XPlace skips it while macros move (param_scheduler.py:470). Tracked as #49, deferred by Mark until pl_algo matures.
- mms/adaptec5 under any fixed-point WA (R24 or near-exact 32-bit) stops at 535 while float converges: float's 50-iteration overflow span bottoms at 5.77 %, fixed at 4.71 %. A knife-edge, not arithmetic error.

## Tried and ruled out
- Backtracking and the 2048 grid: sw_only phase 1 with and without backtracking at XPlace grids fails the same way on newblue2/newblue3 (2026-11-12).

## Watch out
- Before blaming an arithmetic change for an MMS `divergence_guard` stop, diff schedule traces (`output.dump_schedule_trace=true`) and evaluate the plateau span around the stop iteration.
