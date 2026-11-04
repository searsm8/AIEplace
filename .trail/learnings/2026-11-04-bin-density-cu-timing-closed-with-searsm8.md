---
title: bin_density_CU timing closed with read_nb in drain_banks
author: Searsm8
date: 2026-11-04
branch: pl_algo
touches:
  - pl/src/modules/bin_density_CU.hpp
  - pl/synth/bin_density_CU/cosim/run_depths.sh
---

## Decided
- `drain_banks` (pl/src/modules/bin_density_CU.hpp) reads its 512 bank FIFOs with `read_nb`, not `empty()` + `read()`. That closed the folded CU's Vivado synth timing at 3.33 ns: 4.062 ns (WNS -0.732) -> 2.883 ns (WNS +0.447), bit-equal 44/44, co-sim forwarding distance still 4 (depth 6 kept).
- Cause, measured on both checkpoints: a blocking read guarded by `!empty()` still makes HLS emit a stall term `(take & empty_n == 0)` that can never fire. It fed the URAM enables. Vivado happened to optimise it away in `banked_top` (13 startpoints, +0.65 ns) but left 168 FIFO `empty_n` on the enable in the CU. Remove it in the C, do not rely on Vivado.

## Tried and ruled out
- `style=frp` on the drain loop: HLS 200-1964 refuses it on loops with non-blocking FIFO checks; RTL unchanged.
- "The CU's shared URAM port mux makes it fail" (an earlier claim, retracted): the mux is ~0.36 ns of a 1.385 ns gap, and with read_nb the mux path fits with +0.447 ns.

## Watch out
- On a failed `read_nb` the RTL variable holds whatever the FIFO's dout shows; only use the value when the call returned true.
- `read_nb` made the drain loop one stage deeper (depth 6 -> 7). Re-run the co-sim depth sweep (pl/synth/bin_density_CU/cosim/run_depths.sh) after any drain_banks change.
- Build-server jobs in ~ can die of `Disk quota exceeded` with nothing in their own logs. Run big HLS/Vivado jobs under /pub/scratch/msears via `systemd-run --user`; `journalctl --user -u <unit>` keeps the reason.
- Synthesis only: place-and-route timing of the CU is not measured yet.
