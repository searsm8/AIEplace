# #45: sustained DDR bandwidth on the VCK5000, and what it does to the iteration budget (2026-11-02)

**Result: the card sustains 47-55 GB/s across 9-18 ports, 62-72% of the 76.8 GB/s peak of 3 channels. At the
rates for today's port mixes, `iteration_update_CU` is limited by DDR to about 8.6 ms per iteration on bigblue4,
against 5.7 ms by cycles, and is about 35% of an iteration without the field solve.** That is a floor: the CU
itself has not run, and as built it does not burst ([[PLAN_45_update_ports_20261102.md]]).

## Method
`pl/synth/ddr_bandwidth/ddr_bandwidth_top.cpp`: 13 read and 5 write 512-bit m_axi ports at the default burst
length, 250 MHz, routed WNS +0.135 ns. `host/sw_flat/test/ddr_bandwidth_xrt.cpp`: equal-length sequential streams
in separate buffers, rate = total bytes / wall time, median of 9 runs. So a rate is what the ports hold together
until the slowest ends. Exits non-zero on a wrong read checksum or written beat; both cards PASS.
Logs: `.claude/2_ARTIFACTS/ddr_bandwidth_20261102/` (`_v2` has the 7R mixes). Build: `/pub/scratch/msears/ddr_bw`.

## Measured, GB/s, all ports together (median)
| ports | card c1, 256 MB per port | card e1, 256 MB | card c1, 20 MB (bigblue4's array) | card e1, 20 MB |
|---|---|---|---|---|
| 1R | 13.6 | 12.6 | 13.2 | see log |
| 2R | 16.8 | 16.8 | 16.4 | see log |
| 4R | 33.7 | 33.6 | 33.2 | see log |
| 8R | 39.1 | 39.0 | 38.5 | see log |
| 13R | 51.4 | 53.9 | 50.2 | see log |
| 1W | 11.4 | 11.5 | 11.2 | see log |
| 2W | 14.0 | 14.0 | 13.8 | see log |
| 5W | 24.0 | 24.0 | 23.8 | see log |
| 1R + 1W | 21.4 | 21.0 | 21.1 | see log |
| 4R + 2W | 39.8 | 39.8 | 39.1 | see log |
| **COMBINE today, 7R + 2W** | **49.0** | **50.0** | **47.5** | **49.2** |
| **STEP today, 7R + 5W** | **50.3** | **50.9** | **49.6** | **50.1** |
| COMBINE before the reductions, 11R + 2W | 53.3 | 54.9 | 52.0 | 53.6 |
| STEP before the reductions, 13R + 5W | 55.0 | 55.2 | 53.8 | 54.0 |

- The platform's own `xrt-smi validate -r mem-bw` gave 21.3 GB/s on one port; 1R + 1W here gives 21.4, so that
  figure is read + write together.
- 1R matches the 13.1-13.6 GB/s the gradient's counters saw.
- Scaling is not linear: 1 -> 2 reads gains only 3 GB/s, 2 -> 4 doubles. Which NoC paths the ports share is
  not examined here.

## What the streams ask for
Before the reductions: COMBINE 13 arrays x 64 B x 125 MHz (II=2) = 104 GB/s, STEP 18 arrays = 144 GB/s. Earlier
reports quoted only the first. Today ([[REPORT_45_update_traffic_20261102.md]]): 9 arrays = 72 GB/s, 12 arrays =
96 GB/s, against 48 and 50 delivered.

Cycles per beat DDR allows today, at bigblue4's array size and 250 MHz:
- COMBINE: 9 x 64 B / 48 GB/s = 12.0 ns = **3.0 cycles**
- STEP: 12 x 64 B / 50 GB/s = 15.4 ns = **3.8 cycles**

Both are past II=2, so II=2 costs the update nothing once it bursts.

## DDR traffic per iteration, bigblue4, today
| phase | reads, MB | writes, MB | total, MB |
|---|---|---|---|
| gradient, 2 axes: records 80.6, positions 20.9, macros and tables ~3 | ~104 | 20.9 | ~125 |
| density deposit: positions 40.4, footprint indices 20.2, fixed base 4.2, tables <1 | ~65 | 4.2 | ~69 |
| COMBINE: `next_grad` 20.9, `force`, `cur_grad`, `inv_precond` 101 | ~122 | 40.4 | ~163 |
| STEP: 7 arrays, 5 written | ~160 | ~101 | ~262 |
| **built pieces** | | | **~620** |
| field solve, force gather | not built | | |

Update total 424.7 MB is from the traffic report; the COMBINE / STEP split above is by array count. Slot words
replace the constant arrays, and no descriptor stream is above ~2 MB.

## Iteration budget, bigblue4, 250 MHz
| piece | ms | basis |
|---|---|---|
| gradient, 2 axes | 9.7 | measured, build I |
| density deposit | ~3.1 | calculated; the CU misses timing today |
| force gather | ~3 | assumed, not built |
| field solve | ? | not built |
| update: COMBINE 163 MB at 48, STEP 262 MB at 50 | **~8.6** | calculated from measured rates; a floor |
| **total without field solve** | **~24.4** | update **~35%** |

This replaces the 27-34% and the 47% what-if in [[REPORT_45_iteration_update_CU_20261029.md]]. The update's share
falls once the field solve exists.

## Not known
- **The CU as built runs below this.** Its slot-array accesses are single-beat transactions until
  [[PLAN_45_update_ports_20261102.md]] lands.
- Free-running ports may beat a CU whose loop stalls whole when one stream is late.
- These bursts are HLS's default 16 beats. The port plan's alternating 16-beat blocks on shared ports were not measured.
- The rates assume the update has DDR to itself, so they hold only if the CUs run one at a time.
- This build has 19 ports. The platform's `axi_noc_kernel0` lists 26, `iteration_update_CU` declares 23 bundles.

Meow.
