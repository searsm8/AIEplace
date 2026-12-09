---
title: "Why gradient positions stay in pos_URAM, not streamed from DDR"
author: Searsm8
date: 2026-11-06
branch: pl_algo
---

## Decided
- No decision; analysis for Mark (2026-11-05). pos_URAM stays for three reasons. (1) The record's node_slot is needed for the grad_URAM scatter anyway, so the on-chip gather is free; streaming pin positions adds 4 B/pin/axis (8 vs 4) on a loop that is ~81% beat-bound. (2) Positions are produced node-major by the update step; a pin-major DDR image needs scattered per-pin DDR writes, which is the gather moved to the worse side. (3) Pin pos = node pos + offset_BRAM, and macro pins are refreshed on chip.
- For an AIE gradient: the PL gathers from pos_URAM and streams per-pin positions over PLIO; the AIE does the WA math (stages B/C without the scatter); the PL scatter-adds the returned per-pin gradients into grad_URAM. Both URAMs stay.
## Tried and ruled out
- Streaming positions straight from DDR instead of records: rejected by the analysis above. Nothing measured.
## Watch out
- Fixed pins (position-only, no gradient) could be streamed, but they are a small share of slots; not worth a second path.
- Per-axis PLIO bandwidth at 16 pins/cycle each way is unchecked against the AIE PLIO budget.
