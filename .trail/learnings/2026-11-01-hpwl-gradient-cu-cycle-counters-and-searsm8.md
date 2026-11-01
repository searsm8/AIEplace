---
title: hpwl_gradient_CU cycle counters and where build I time goes
author: Searsm8
date: 2026-11-01
branch: pl_algo
touches:
  - host/sw_flat/test/hpwl_gradient_xrt.cpp
  - host/sw_flat/test/hpwl_gradient_xrt.sh
  - host/sw_flat/test/iteration_update_check.cpp
  - pl/Makefile
  - pl/src/modules/bin_density_CU.hpp
  - pl/src/modules/hpwl_gradient/hpwl_CU.hpp
  - pl/src/modules/hpwl_gradient/record_gather.hpp
  - pl/src/modules/hpwl_gradient/slot_arrays.hpp
  - pl/src/modules/hpwl_gradient/wa_sums.hpp
  - pl/src/modules/hpwl_gradient_CU.hpp
---

## Decided
- Cycle counters for `hpwl_gradient_CU` sit behind `-DPL_HPWL_COUNTERS` (`make -C pl xclbin COUNTERS=1`, into `build/<target>_counters/`): one free-running `cycle_recorder` in a top-level DATAFLOW beside the CU stamps a mark from each stage loop's last iteration; `stream_probe` relays on the beat loop's three streams count starved / blocked / forwarded. A stalled pipeline freezes whole, so it cannot count its own stalls.
- Marks are written inside the loop's last iteration, not after the call: HLS may schedule a stream write in parallel with a sub-function call it has no data dependence on (not tested here, assumed from how sequential calls schedule).
- The XRT host detects counters at run time from the xclbin's kernel argument count.

## Tried and ruled out
- "No build I timings exist": they do. `card_I250.out` kept only PASS lines, but the per-design logs survive in `~/AIEplace/host/sw_flat/build/hpwl_gradient_xrt_runs/hw/`: bigblue4 4.9 / 4.8 ms per axis, not 7.6 ms. Against 945 K beats (3.78 ms) that leaves about 1 ms, and that figure is host wall clock, including XRT overhead.

## Watch out
- `~` on the servers is over quota (24 GB, 2026-11-01): even `touch` fails with "Disk quota exceeded" while `df` shows 7.4 TB free, so anything writing to `~` fails. `/pub/scratch/msears` is writable from both `build` and `vck`; `/local/home/msears` on build only. Export HOME to scratch for Vitis.
- v++ asks the NoC for only 459 MB/s read on `records` (`read_avg_burst 4`, `.local/dr.bd.tcl`), and `records` and `grad` share `M02_INI`. PG313 says never under-constrain; whether this costs anything is unmeasured.
- PG313, -2MP NoC at 1000 MHz: raw link 16.0 GB/s read, write 15.06 GB/s at 256 B and 12.8 GB/s at 64 B. So 64 B per cycle at 250 MHz exactly equals the read limit and exceeds the write limit.
- Anything in `slot_arrays.hpp` is included by non-HLS builds (`record_stream.cpp`): `hls_stream.h` there must stay guarded.
