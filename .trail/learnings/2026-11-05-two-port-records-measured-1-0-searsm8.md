---
title: "two-port records measured: 1.0 cycle per beat on any INI layout"
author: Searsm8
date: 2026-11-05
branch: pl_algo
---

## Decided
- On card c1, two 512-bit burst_maxi ports reading alternate 4 KB blocks of one buffer, merged in order, give 1.0000 cycles per beat (16 GB/s at 250 MHz), 0 starved, at 40 and 256 MB, with the ports on different INIs (v++ default) or pinned to one INI. One port in the same kernel: 1.25-1.27. Report REPORT_45_two_port_records_20261105.md.
- This revises the 2026-11-04 learning's 'any 2-port split must pin both ports to one INI': for a consumer capped at 16 GB/s, different INIs suffice. The ~16.4 GB/s different-INI ceiling was measured on free-running readers.
- A CONFIG.CONNECTIONS overlay CAN move an NMU to another INI; the link routes and the card reads correct data (address map intact).

## Tried and ruled out
- Requesting 8500 MB/s on a port: no gain for one port (1.2695 vs 1.2511 at the default request).

## Watch out
- The moved NMU keeps a 25 MB/s path to its old controller port (routed get_noc_logical_paths), so 'same INI' is not proven strictly one port.
- The margin above 16 GB/s, and behaviour while pos/grad streams run, are not measured: the merge cannot take more than 1 beat per cycle.
- Read routed NoC paths with get_noc_logical_paths on top_wrapper_routed.dcp (SLAVE_PORT = controller port); dr.bd.tcl shows the pre-overlay connections only.
