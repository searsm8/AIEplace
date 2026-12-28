---
title: "ETH HACC hardware inventory: where VCK5000/V80/U55C live"
author: Searsm8
date: 2026-12-11
branch: pl_algo
touches:
  - ".manuscript/density_math"
  - aie/wa_group/Makefile
  - aie/wa_group/env.sh
  - aie/wa_group/remote_aiesim.sh
  - aie/wa_group/src/graph.cpp
  - aie/wa_group/src/wa_group_format.hpp
  - aie/wa_group/src/wa_group_kernel.cpp
  - aie/wa_group/src/wa_group_kernel.h
  - aie/wa_group/src/wa_group_model.hpp
  - aie/wa_group/test/compare_streams.py
---

## Decided
- Current ETH HACC inventory source is github.com/fpgasystems/hacc docs/topology.md (and devices.md for specs); amd-haccs.io/ethz.html is older (lists U50 servers, 17 deploy servers, no V80).
- VCK5000: only 2 cards, both in hacc-gpu-u55c-01 (= ssh vck), alongside 2x U55C + 2x MI210.
- V80: hacc-gpu-v80-[01:04], 1 V80 + 4 MI210 per node (table cells are split, reading is best-effort), 200G NIC.
- U55C: hacc-u55c-[01:12] plus the 2 in the VCK box. U250/U280: hacc-legacy-[01:02]. Build: hacc-build-[01:03], no cards.
## Tried and ruled out
- docs/infrastructure.md (linked from the AMD page) is 404; use topology.md/devices.md/storage.md.
- Neither source gives CPU model, RAM, or Vitis/XRT versions; check lscpu/lspci on a node.
## Watch out
- /tmp on experiment servers is wiped every morning; /local/home is fast SSD with no quota; home is ~20 GB quota.
