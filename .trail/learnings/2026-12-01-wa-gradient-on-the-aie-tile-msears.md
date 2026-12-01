---
title: "WA gradient on the AIE: tile, pump, and the AIE1 fp throughput floor"
author: Msears
date: 2026-12-01
touches:
  - pl/src/modules/hpwl_gradient_aie_CU.hpp
  - aie/wa_group/test/loop_bundles.py
---

## Decided
- WA gradient on AIE (#45, aie/wa_group + pl/src/modules/hpwl_gradient_aie_CU.hpp): the PL keeps hpwl_gradient_CU's record stream, gather and scatter; tiles take record-order packets (small-net blocks of <=8 beats, one large net per packet, counts beat AFTER the body) and regroup by a per-degree table. Answers return via per-PLIO reorder buffers so the scatter keeps record order (packer B4/B5 hold, sums deterministic).
- Exp on the tile: packed (value, slope) table, floor by the 2^23 magic (no float->int), one fpselect16; equals the PL floor rule bit for bit. AIE1 fpmac rounds twice (confirmed bit-exact in aiesim).
- Graph sized for throughput: 4 PLIO x 28 tiles, columns 12-49 (field math holds 0-11).
## Tried and ruled out
- Making the fp loops pipeline: __restrict, min trip count, unroll x4, operand order. AIE1 VFPMUL/VFPMAC read x only from ya/yd, so chained fp ops run ~1 per 3-4 cycles; floor ~130 cycles per pin-vector at ~43 fp ops. Further speed needs fewer fp ops (formulation change, Mark's call).
## Watch out
- chess writes "software pipelining has not succeeded" with source lines to Work/aie/<tile>/<tile>.log; loop bodies are measurable from <tile>.lst (aie/wa_group/test/loop_bundles.py).
- x86sim runs all tiles in one process: file-scope kernel buffers are shared and crash it; use kernel classes. upd_v's lane must be an immediate on hw (x86sim accepts a variable).
- Per-tile sources include src/<kernel>.h relative to --workdir: keep Work under the dir holding src/.
- The compiler folds base - const into a 20-bit address immediate (link error): subtract magic bits in the vector unit.
- pktsplit output ids are a compiler-chosen permutation of 0..K-1.
- Two remote runs in one scratch dir delete each other's sources: one dir per run.
