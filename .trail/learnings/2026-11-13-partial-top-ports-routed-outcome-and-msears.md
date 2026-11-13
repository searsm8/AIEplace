---
title: "partial top ports: routed outcome and build-server tickets"
author: Msears
date: 2026-11-13
---

## Decided
- Partial top stays at 24 m_axi bundles. The wiring changes (merge_read_stage, STEP writer processes, STEP shared borrower ring) routed at 250 MHz with 0 failing, WNS 0.000, congestion 5/6, BRAM tiles 554 -> 490 (tp_w2, REPORT_45_top_ports_timing_20261110.md).

## Tried and ruled out
- Cutting bundles to 9 or 11: both placed as highly congested with router congestion 6/7. The 11-bundle run changed only pragmas, so the cut itself is the cause, not the module changes.

## Watch out
- Build-server Kerberos tickets last one hour; a long Vivado job dies at its next scratch write after expiry. Launch with nohup krenew -K 30 -- bash job.sh. build01 stopped accepting logins on 2026-11-13; build02 has the same home and scratch.
- Near-critical group at 24 bundles after the die table fix: STEP's momentum scalar fanning out to DSP registers (206 of 1,105 endpoints within 0.1 ns).
