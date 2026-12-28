---
title: "Combined AIE graph: field math + WA gradient in one aiecompiler run"
author: Msears
date: 2026-12-03
touches:
  - aie/aie_combined/combined_graph.cpp
---

## Decided
- One AIE graph per xclbin: aie/aie_combined/combined_graph.cpp holds field math (cols 0-11, FIELD_LAST_COLUMN) and the WA gradient (cols 12-49). wa_group sources are git-archived at a pinned rev by build_combined.sh, not copied.
- Build with EXTRA_DEFS=-DWA_BANDS: each of the 4 WA fanouts gets its own column band (12-20/21-29/30-38/39-49). Places in ~30 min, 184 tiles, 24 PLIOs.
## Tried and ruled out
- WA fanouts free over 12-49: the global placer timed out, then passed only by relaxing the per-column PLIO cap (col 6 carried 6 out-channels).
## Watch out
- aiecompiler --target=hw still builds a PS sim wrapper that calls main(): the graph file needs main() under __AIESIM__/__X86SIM__ or the build fails at its very last step (ps_main not declared).
- Per shim column the hardware has 8 in / 6 out 64-bit channels; the mapper soft-caps ~6 in / 4 out and relaxes only when placement fails.
