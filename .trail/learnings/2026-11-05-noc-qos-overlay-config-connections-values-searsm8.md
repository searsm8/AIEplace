---
title: "NoC QoS overlay: CONFIG.CONNECTIONS values must be braced"
author: Searsm8
date: 2026-11-05
branch: pl_algo
touches:
  - pl/synth/hpwl_gradient_CU/noc_qos.tcl
---

## Decided
- pl/synth/hpwl_gradient_CU/noc_qos.tcl writes CONNECTIONS as a braced string: "$ini {read_bw {8000} write_bw {1} read_avg_burst {4} write_avg_burst {4}}". It finds each NMU from the kernel's m_axi_<bundle> pin, so adding a kernel arg (which renumbers the S0x slaves in arg order) needs no Tcl edit, and one file serves the normal and COUNTERS=1 links.
## Tried and ruled out
- Building the value with [list ...] gives bare values (read_bw 8000). Vivado accepts set_property but generate_target fails with BD 41-2275 'AXI NoC block interfaces are not connected', naming exactly the NMUs the overlay touched. That costs a full ~1 h link to discover.
## Watch out
- After the two-port records change (build L), the load stage got +16 K cycles on bigblue4 (1.18 -> 1.28 c/beat) though it reads slots, not records. Suspect NoC placement of the slot port; unchecked. See REPORT_45_two_port_records_cu_20261105.md.
