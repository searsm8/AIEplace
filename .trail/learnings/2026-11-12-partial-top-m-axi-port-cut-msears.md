---
title: Partial top m_axi port cut and wiring fixes at 250 MHz
author: Msears
date: 2026-11-12
touches:
  - pl/src/top.cpp
---

## Decided
- Partial top (pl/src/top.cpp) port floor without changing argument types is 9 m_axi bundles: 6 x 512-bit (channel= per concurrently streamed array) + one bundle per narrow width (movable 16, fused_ops 64, hpwl tables 32). Structs/scalars (chunks, owners, slot_table, norms, hpwl_totals) need no burst and can ride a spare channel.
- Kept: merge_read_stage (fused_ops + next_grad reads out of merge_beats, depth 108 -> 34), STEP's three DDR writes in writer processes, STEP ring shared across borrowers (one 1024x32 BRAM per (axis, bank); csynth BRAM18 632 -> 504). All bit-exact and RTL co-sim PASS.

## Tried and ruled out
- 7 bundles with narrow arrays on 512-bit bundles: HLS 2022.2 bursts only an array as wide as the bundle bus; movable/fused_ops/tables became single-beat reads (confirmed with a standalone test).
- 9 channelled bundles routed at 250 MHz: WNS -0.392, congestion 6/7 vs baseline -0.015, 5/6. Fewer wide adapters concentrate wiring; only 29 BRAM tiles saved.
- ram_s2p impl=lutram on STEP's die table: routed failures there rose 4,142 -> 18,518 (load_table row register + slot_table read fan out to all 16 copies' write ports). Reverted.
- Shared-borrower ring in COMBINE's merge_beats: C-synth never finished scheduling (killed at 3 h 20 min). STEP's send_beats is fine with it.

## Watch out
- Dropping COMBINE's unused ring axis saves nothing in Vivado (it already pruned it); csynth's BRAM count claims 128.
- pkill -f with a pattern in an ssh command line kills the ssh session itself; kill by pid.
- n11 (11 bundles, no channels on wide bundles) and w2 (wiring + STEP ring at 24 bundles) routed results pending: build:/pub/scratch/msears/tp_pn11, tp_w2.
