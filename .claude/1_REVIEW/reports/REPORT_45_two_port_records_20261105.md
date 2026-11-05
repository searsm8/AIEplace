# #45: two read ports, merged in order, feed the records stream at one beat per cycle (2026-11-05)

**Answer: yes.** Two 512-bit ports reading alternate 4 KB blocks of one buffer, merged back into buffer order,
deliver **1.0000 cycles per beat (16.00 GB/s at 250 MHz), 0 starved cycles**, at 40 MB and 256 MB, in all three
links: default (different INIs), both pinned to one INI, and pinned to two INIs. Every checksum correct, exit 0.
One port in the same kernel: 1.25-1.27 cycles per beat. **Recommendation: go** on two-port records for
`hpwl_gradient_CU`, with the default link and no INI rule. What decides it is the port budget, not bandwidth.

## Basis
- Kernel `pl/synth/two_port_records/two_port_records_top.cpp`: port A (gmem0) reads the even blocks, port B (gmem1)
  the odd ones, both `hls::burst_maxi`, each ordering 3 blocks (12 KB) ahead of its data, into a 128-beat BRAM FIFO.
  The merge takes beats in buffer order with `read_nb`, one try per cycle (II=1 in C-synth), and counts cycles from
  its first beat to its last. Checksum: rotate-xor of every 64-bit word and the beat index, so a swapped block or
  beat changes it. `one_port=1` reads every block through port A (same lookahead), the baseline.
- Host `host/sw_flat/test/two_port_records_xrt.cpp`: both kernel args get the same buffer; median of 9; exits
  non-zero on a wrong checksum or beat count. C-sim (g++) passes both modes on an odd block count.
- Built with `pl/synth/two_port_records/build.sh` in `/pub/scratch/msears/two_port_rec` (one `.xo`, three links).
  Card `0000:c1:00.1` on vck, XRT 2.18. Logs, routed NoC paths and utilization:
  `.claude/2_ARTIFACTS/two_port_records_20261105/`.

## Measured (cycles per beat, median of 9; min..max all within 0.015 of the median)
| link | INIs of A / B (routed controller port) | 1-port 40 MB | 2-port 40 MB | 1-port 256 MB | 2-port 256 MB | WNS |
|---|---|---:|---:|---:|---:|---:|
| default (xclbin md5 `0ee6717c`) | M00 / M01 (PORT1 / PORT2), 230 MB/s per controller requested | 1.2511 | **1.0000** | 1.2517 | **1.0000** | +0.173 |
| same (`18c07f6d`, `same_ini.tcl`) | M00 / M00 (PORT1 / PORT1), 8,500 requested each | 1.2695 | **1.0000** | 1.2695 | **1.0000** | +0.143 |
| diff (`2b462e35`, `diff_ini.tcl`) | M00 / M01 (PORT1 / PORT2), 8,500 requested each | 1.2692 | **1.0000** | 1.2695 | **1.0000** | +0.173 |

- 2-port starved cycles: 0 in every run but one (40 MB default: max 1.0002, ~130 cycles). Wall-clock rate
  15.75-15.92 GB/s, which includes the call overhead.
- Before the first beat the merge waits **266 cycles (1.06 µs)** in every case: one DDR round trip plus the
  kernel's start, paid once per call.
- **One port here is slower than the CU's port (1.25-1.27 vs 1.178 in build K).** This kernel's port keeps at most
  3-4 blocks ordered (12-16 KB); 12.7 GB/s × 1.06 µs ≈ 13.5 KB, so the rate is what that amount in flight gives
  over one round trip. That fits [[REPORT_45_hpwl_ddr_speed_20261104.md]] §2b's guess (rate = bytes in flight /
  round trip) but does not prove it. It makes the 2-port result conservative: each port holds no more in flight
  than the baseline does.
- The 8,500 MB/s request did not help one port (1.2695 with it vs 1.2511 without, default link). Same finding as
  build K's load and drain streams.

## The INI overlay: it can move a port, and address assignment still works
- `pin_ini.tcl` finds each port's NMU from the kernel pin (`m_axi_gmemK` → `axi_noc_kernel0/S0x_AXI`) and sets
  `CONFIG.CONNECTIONS`. In `same`, S01 moved from M01_INI to M00_INI; the link placed, routed and packaged, and the
  card read correct data through both ports. So address assignment survived the move. (The Tcl's own address
  print found only `s_axi_control`, so the card's checksum is the evidence, not the print.)
- **The moved NMU keeps its old route.** The routed NoC (`noc_paths_same.log`) has S01 → PORT1 at 2,125 MB/s per
  controller and also S01 → PORT2 at 25 MB/s. Which path carries the reads is not shown. Same-INI therefore may
  not be strictly one controller port for B; it does not matter here, because all three layouts measure the same.
- v++'s default map holds for this kernel: gmem0 → M00_INI, gmem1 → M01_INI, gmem2 → M02_INI.

## Why no INI rule is needed (revises the 2026-11-04 rule)
On 2026-11-04 two free-running ports on different INIs held only ~16.4 GB/s. Here a consumer takes at most 16 GB/s,
and different INIs deliver all of it with 0 starved cycles. The limit found on 11-04 sits just above what the CU
needs, so it does not bind. **Not measured:** the margin. This kernel cannot read faster than one beat per
cycle, so how far above 16 GB/s two ports reach in this shape is unknown, and so is how two-port records behaves
while another stream (pos or grad) is active. In today's CU the beat loop runs alone, so neither applies yet.

## Cost (whole test kernel, routed: 4,645 LUT, 6,349 REG, 38 BRAM36, 0 URAM, 0 DSP)
The kernel has 3 m_axi adapters (2 read, 1 small write), 2 FIFOs and the merge. Estimated split, **not
measured**: each 512-bit read FIFO of 128 beats is 8 BRAM36 (512 bits wide, 72 bits per BRAM36). Each read adapter
holds 256 beats, another ~8. The merge is a 2:1 512-bit mux plus a block counter. So adding port B to the CU costs
about **+1 m_axi port, ~16 BRAM36 (adapter + FIFO), ~1.5 K LUT, 0 DSP**. The `burst_maxi` lookahead replaces the
CU's plain `fetch_records` loop; it does not add to it.

## Recommendation
- **Go**, bandwidth-wise: two ports give the beat loop 1 beat per cycle. On bigblue4 that removes build K's
  112 K starved cycles (~−10 %, 4.56 → ~4.11 ms per axis, the 11-04 estimate, now backed by this measurement).
- **INI:** keep v++'s default map (different INIs). No overlay is needed for this.
- **Port budget decides:** the port plan is over budget (37 of 30 with 3 CUs, [[REPORT_45_hpwl_ddr_speed_20261104.md]]).
  Take it when a port is free, or if the CU's records stream gets a port of its own anyway.
- In the CU: change `fetch_records` to the two-reader + merge shape here. The host does not change (both args get
  the records buffer).

Links: [[REPORT_45_hpwl_ddr_speed_20261104.md]], [[REPORT_45_hpwl_gradient_cycles_20261102.md]]

Meow.
