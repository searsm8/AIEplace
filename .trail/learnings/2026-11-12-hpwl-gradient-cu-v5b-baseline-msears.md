---
title: "hpwl_gradient_CU 250 MHz: V5b baseline, what routed and what did not"
author: Msears
date: 2026-11-12
---

## Decided
- New hpwl_gradient_CU baseline 1dd1bac (build hcu_v5b, CU alone at 250 MHz): WNS +0.008, 0 failing, 45 endpoints < 0.1 ns, congestion global 5 / timing 6; 140.8 K LUT, 198.9 K FF, 138 RAMB36 + 73 RAMB18, 256 URAM, 826 DSP. Target (+0.1 ns, congestion <= 4) not met. Report: REPORT_45_hpwl_cu_congestion_20261110.md.
- What paid: read_nb + hold register for loops that stalled on a FIFO/m_axi read (load, wa_sums, wa_gradient); pipe_reg before URAM ports; exp LUT copies 1024 -> 256 (-32 RAMB36-equivalent, measured).

## Tried and ruled out
- Refresh as DATAFLOW (reader -> FIFO -> read_nb writer, c243c6e): routed no better (298 near, global 6) at +1.1 K LUT; its FIFO control became the top near groups. Reverted (e5feed7).
- Fold as DATAFLOW (while + read_nb loop with the acc_URAM RAW DEPENDENCE): the Vitis HLS 2022.2 front end (clang -cc1) spins at 100 % CPU and never finishes (13 h, 5.8 h). Patch kept in .claude/2_ARTIFACTS/scratch_hcu/.
- Judging m_axi adapter sizing by C-synth: C-synth does not size m_axi FIFOs (BRAM unchanged); it needs a routed build.

## Watch out
- Build-to-build noise: a 2-register change moved near-critical 34 -> 136 and global congestion <5 -> 6. Do not rank single builds within ~100 near endpoints or one congestion level.
- Timing congestion is 6 in every build: the 256 URAM columns are full and every pass touches all 32 banks per cycle.
- build server: Kerberos tickets live 1 h and die with the ssh session, so an unwrapped nohup job loses /pub/scratch and stalls silently. Run long jobs as `KRB5CCNAME=FILE:<private copy> setsid nohup krenew -K 30 -- <cmd>`.
