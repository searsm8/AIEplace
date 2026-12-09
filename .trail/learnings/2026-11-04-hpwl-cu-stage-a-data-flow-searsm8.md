---
title: "hpwl_CU (stage A) data flow, for explaining/diagramming"
author: Searsm8
date: 2026-11-04
branch: pl_algo
touches:
  - pl/src/modules/hpwl_gradient/hpwl_CU.hpp
  - pl/src/modules/hpwl_gradient_CU.hpp
---

## Decided
- hpwl_CU (pl/src/modules/hpwl_gradient/hpwl_CU.hpp) is stage A of the 3-stage DATAFLOW beat loop in hpwl_gradient_CU.hpp (A hpwl_CU -> B wa_sums -> C wa_gradient). One 16-lane record beat per cycle: resolve_group (22 compares on group_end_REG) -> decode -> bank-major gather from 32 pos_URAM banks (slot%32 bank, slot/32 row) + per-lane offset_BRAM -> Dhar max/min trees (all degrees 2..16 at once, degree_idx selects) -> PinBeat to B; large nets (17..96 pins) via an 8-deep newest-first window reduced on the last beat -> net_bboxes; HPWL summed as int64 fixed point (24 frac bits) so II=1 needs no partial sums.
- Helpers to read with it: record_gather.hpp (gather, resolve_group, balanced_tree), dhar_tree.hpp, format/pin_record.hpp (LANES=16, BANKS=32, MAX_SPAN=8).
## Tried and ruled out
- Reading a claude.ai/artifact link from this session: the browser pane lands on a sign-in page, and the docs read tool did not return it. Ask for a description or export instead.
## Watch out
- There are two files with similar names: pl/src/modules/hpwl_gradient_CU.hpp (the top-level wrapper) and pl/src/modules/hpwl_gradient/hpwl_CU.hpp (stage A). Older copies under .claude/2_ARTIFACTS/scratch_47 are stale.
