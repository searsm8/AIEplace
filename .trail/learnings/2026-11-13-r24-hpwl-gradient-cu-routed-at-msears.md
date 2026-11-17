---
title: "R24 hpwl_gradient_CU routed at 250 MHz: closes, but URAM spill from 48-bit words"
author: Msears
date: 2026-11-13
---

## Decided
- R24 hpwl_gradient_CU routed alone at 250 MHz (f2285d7, build02 r24_B_250): WNS +0.001, 0 failing, 286 near, timing congestion 5, 288 DSP (float V5 826). REPORT_45_cu_r24_20261112.md.
- Stage B integer adds: bind each Dhar-tree add op=add impl=fabric latency=1 (AddRegQ); est. 4.24 -> 3.00 ns at a 2.5 ns target.
## Tried and ruled out
- pipe_reg around the integer sum trees (outputs, window inputs): HLS still packed up to five tree levels into one stage (est. 4.5 ns).
- 300 MHz: not tried; B closes by 1 ps.
## Watch out
- 48-bit slot words (pos/grad URAM) do not pack two per URAM row: 330 URAM + 592 RAMB36 vs float 256 + 138, with BRAM-spill paths in the near-critical list. Measured gradients need <= 34 bits (MMS macro fold), so 36-bit words should restore 256 URAM; the margin is thin on MMS.
- Stage C scatter-add into grad_URAM (11 levels) is the top near-critical group; it sits inside HAZARD_DISTANCE, so a register is not a free fix.
- build01 (ssh build) refuses logins since 11-12 22:51; use ssh build02.
