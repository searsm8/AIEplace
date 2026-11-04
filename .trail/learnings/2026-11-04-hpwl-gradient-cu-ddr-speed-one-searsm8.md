---
title: "hpwl_gradient_CU DDR speed: one-port cap, NoC QoS, two-port INI rule"
author: Searsm8
date: 2026-11-04
branch: pl_algo
touches:
  - pl/synth/hpwl_gradient_CU/noc_qos.tcl
---

## Decided
- One 512-bit m_axi port on the VCK5000 reads 12.5-13.6 GB/s and writes ~11.2 GB/s at 250 MHz; the CU needs 16 GB/s per stream, so no single port can feed one beat per cycle.
- The NoC compiler caps one NMU512 at 16000 MB/s requested (read + write) and books a 16000 MB/s write as 17004 (VPL 75-886). Largest requests that place: 15000 read, 14000 write.
- QoS overlay pl/synth/hpwl_gradient_CU/noc_qos.tcl via v++ -l --advanced.param compiler.userPostSysLinkOverlayTcl=<abs path>: build K, bigblue4 4.663 -> 4.562 ms per axis (-2.2 %), beat-loop starved 137 K -> 112 K. NMU sites identical to J (read from both routed dcps), so the gain is the request, not placement. Not yet in the normal link (awaits Mark).
- ddr_bandwidth_top enables ports by bit mask (read_mask, write_mask) so pairs can run.

## Tried and ruled out
- Longer bursts (max_read_burst_length=64) and more outstanding reads (32, 64): no gain on one port. 64 beats x 64 B is the 4 KB AXI limit.
- QoS on pos (load) and grad (drain): no change; a stream already at its one-port rate gets nothing from a bigger request.

## Watch out
- Two read ports on the SAME INI hold 19.7-21.2 GB/s; on DIFFERENT INIs only ~16.4. The 2026-11-02 "1R -> 2R gains 3 GB/s" paired M00 with M01. Any 2-port split must pin both ports to one INI.
- Per-port rates move by up to 15 % between links of the same kernel (placement). Compare builds by NMU site, not by name.
- v++ maps ddr_bandwidth bundles gmemK -> M0(K mod 3)_INI; the CU's map is in .local/dr.bd.tcl (needs --save-temps).
- The vck ssh master expires after its 30 min ControlPersist when unused; ssh to vck regularly while waiting on a long build.
