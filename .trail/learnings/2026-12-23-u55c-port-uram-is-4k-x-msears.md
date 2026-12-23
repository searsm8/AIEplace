---
title: "U55C port: URAM is 4K x 72 only, pack 32-bit words"
author: Msears
date: 2026-12-23
---

## Decided
- UltraScale+ URAM (U55C) is only 4K x 72, so our 36-bit words waste half of every row: the PL gradient goes from 256 to 512 URAM and density from 132 to 264 (Vitis HLS 2022.2, part xcu55c-fsvh2892-2L-e). One U55C die has 320.
- Fix that keeps a read and a write every cycle: 32-bit words plus `ARRAY_RESHAPE cyclic factor=2` on the bank. HLS then uses the URAM's byte enables: 4 URAM per 32K-word bank in Vivado, II=1. On the real gradient kernel: 256 URAM, 169 K LUT in Vivado, main loops II=1 at the same delay; `zero_grad_slots_fixed` turns into a read-modify-write (II=2, 4.75 ns) and must clear whole rows instead.

## Tried and ruled out
- Packing two 36-bit words per row (manual ap_uint<72> halves, or ARRAY_RESHAPE with ram_2p or ram_s2p): II=2 every time. HLS writes part of a row only in 8-bit steps, so it turns the write into a read-modify-write.
- Expecting all of HBM's bandwidth: one buffer sits on one 14.4 GB/s channel, so two ports on one buffer (the gradient's records, efield's field) share it. Put a second copy, or each matrix, on its own channel.

## Watch out
- `impl=primitivedsp` (float WA gradient) is Versal-only; the fixed-point R24n36 gradient, update_CU and density_CU compile for the U55C unchanged.
- The local Vivado 2022.2 synthesizes xcu55c but reports "non-timing device" for timing. Area only.
- One Vivado synthesis of update_CU plus one HLS run fills this 31 GB machine. Three at once made WSL swap and stop answering.
- `check-placer-pl` defaults to the xrt backend; use `BACKEND=model`. On 2026-12-23 it failed on "rho, every solve" (rho is tiled since 9a536ae, the check probably is not).
