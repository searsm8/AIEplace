---
title: "density_force_CU gather: read-conflict model and bit-exact padded chain"
author: Searsm8
date: 2026-11-06
branch: pl_algo
touches:
  - pl/test/tier1_stub.hpp
---

## Decided
- density_force_CU (pl/src/modules) starts at 2 lanes: each lane reads all 64 banks once per cycle at its own address, so HLS sees exactly 2 reads per ram_t2p bank. No scheduler. Field is stored as float bits in rho_word so it can share bin_density_CU's rho_URAM.
- gather_read_model (host/sw_flat/model, make gather-read-model): at iteration 30, 4 lanes in order give 3.4-3.7 cells/cycle and out-of-order adds <= 0.3. 8 lanes need out-of-order (5.4-7.2 with a 64-cell window). Iteration 1 is worst (4 lanes in order: 2.6-3.0).
- Padding windows to 4x4 with ow=oh=0 and E selected to 0 is bit-exact: a chain that starts at +0 never holds -0, so a +-0 product changes no bits.
## Tried and ruled out
- A one-bin, one-ulp E mutant: it misses on mms/adaptec1 because an edge bin's term is lost in rounding. Use every bin one ulp up instead (more than half the forces change).
## Watch out
- Don't include pl/test/tier1_stub.hpp together with bin_density_CU.hpp: both define hls::stream.
- Padded positions must SELECT 0, not multiply 0 by the URAM value: unwritten URAM can hold NaN bits.
- Vitis HLS fusing mul+add into fmadd would break bit-exactness. Co-sim must confirm it doesn't.
