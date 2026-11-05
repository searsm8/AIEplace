# #45: `hpwl_gradient_CU` reads records over two ports, one beat per cycle (2026-11-05)

**Result.** Build L, which is build K with records read over two 512-bit ports, is bit-exact on card c1 for
4/4 designs (synthetic, mgc_fft_a, mms/adaptec1 and bigblue4, both axes).

On bigblue4 axis 0 (median of 5, COUNTERS=1 build, like-for-like with K):

| | build K | build L | change |
|---|---:|---:|---:|
| total cycles | 1,140,380 | **1,044,136** | **−8.4 %** |
| kernel ms (250 MHz) | 4.562 | 4.177 | −8.4 % |
| host ms | 4.654 | **4.260** | −8.5 % |
| beat_loop cycles (c/beat) | 741,354 (1.178) | 630,610 (**1.002**) | −110,744 |
| probe DDR->A starved | 111,567 | **819** | −99.3 % |
| load cycles (c/beat) | 192,318 (1.176) | 208,688 (1.276) | **+16,370** |
| drain cycles (c/beat) | 205,834 (1.348) | 204,129 (1.337) | −1,705 |
| routed WNS | −0.001 ns | −0.015 ns | |
| kernel LUT / REG / BRAM / URAM | 147,876 / 224,247 / 187 / 256 | 150,243 / 227,511 / 210 / 256 | +2,367 / +3,264 / +23 / 0 |
| xclbin md5 | 35d991c3 | d74dab3f | |

The prediction held for the beat loop: 1.18 → 1.0 cycles per beat, and starved ~112 K → ~0. The falsifier was
"starved does not drop", and it dropped by 99 %.

The total is −8.4 %, not the expected ~−10 %. The **load** stage got 16 K cycles slower (1.176 → 1.276
cycles per beat) and gave back about 15 % of the beat-loop gain. This is not explained yet; see "Open".

Load cost the same in all 5 runs and on both axes (208.4-208.9 K), so this is not noise. The beat-loop count
is identical in all 10 runs (630,610).

## What changed
Code is in `ace2232`, and the overlay fix in `870c933`.
- `pl/src/modules/hpwl_gradient/record_fetch.hpp` (new):
  - `read_record_blocks` runs once per port. Port A reads the chunk's even 4 KB blocks (64 beats each) and
    port B the odd ones, each with up to `RECORD_BLOCKS_AHEAD=3` requests in flight, into a 128-beat BRAM FIFO.
  - `merge_record_blocks` takes beats back in buffer order: block parity relative to the chunk's first block
    picks the port.
  - Ranges that start or end mid-block and odd block counts are handled by `block_span`.
  - The beat stream `hpwl_CU` sees is unchanged.
- `hpwl_gradient_CU.hpp`:
  - The kernel takes `records_a_DDR, records_b_DDR`, and both `gradient_beat_loop` variants (normal and
    counters) use read A + read B + merge.
  - `hpwl_CU` now always takes the stream (the `#ifdef` is gone).
  - `fetch_records` was removed from `cycle_counters.hpp` (orphaned).
- Synth top: `records_b` is a new arg 4 on bundle `gmem6`.
- Host: both args get the same records buffer (`hpwl_gradient_xrt.cpp`, `record_stream_check.cpp`). The
  XRT arg indices from 5 onward shift by one, and `COUNTERS_ARG = 17`.
- `pl/synth/hpwl_gradient_CU/noc_qos.tcl`:
  - It is now keyed by **m_axi bundle**, not by NoC slave number. v++ numbers the NoC slaves in kernel-argument
    order, so `records_b` (and the counters port) renumber them.
  - The Tcl follows the net from the kernel pin to its NMU and keeps the INI that v++ chose.
  - **One file therefore serves both the normal and the COUNTERS=1 link**, so neither a separate counters Tcl nor
    a Makefile switch is needed.
  - Requests:

    | bundle | stream | MB/s |
    |---|---|---|
    | gmem1 | records A | 8000 read |
    | gmem6 | records B | 8000 read |
    | gmem2 | slots | 15000 read |
    | gmem8 | grad | 14000 write |

  - The link mapped records A to S02/M02_INI and records B to S03/M01_INI, which are different INIs. The test
    kernel showed this reaches one beat per cycle ([[REPORT_45_two_port_records_20261105.md]]), and the card
    confirms it.
- `pl/Makefile`: an opt-in `SAVE_TEMPS=1`.

## Verification
- **Tier 1:** `make -C pl test` passes all 5 harnesses, in both the normal and the counters build.
  - The new check [6] in `hpwl_gradient_CU_test.cpp` drives the fetch through 136 (first, num_beats) ranges.
    The first beat takes the values 0, 1, 63, 64, 65, 100, 128 and 191. The count takes 17 values from 0 to
    1000, which includes odd block counts and ranges that start or end unaligned. The check asserts the port
    split and the order: 0 wrong.
  - Check [6] also asserts that capacity 2560 produces chunks that are unaligned at both ends and have an odd
    block count (12 of 30 do).
  - `make -C host/sw_flat check-record-stream` passes 6/6.
- **C-synth at 400 MHz, both builds:** every loop reaches II=1 (read_blocks at depth 74/75, merge at depth 2).
  - Estimated Fmax is 347.7 MHz, the same as the one-port synth (slack −1.06 ns in both), so the new loops are
    not the critical path (read_record_blocks has −0.01 ns).
- **Card c1:** 4/4 PASS, with images, HPWL and the sw_flat golden all exact, 0 differing slots. Logs are in
  `.claude/2_ARTIFACTS/hpwl_cycles_tpr_cu_20261105/` (card.out, the 4 logs, routed timing and kernel
  utilization).
- **Not run: RTL co-sim.** Vitis's `burst_maxi` C model keys its request queue by pointer, so the same buffer on
  two ports breaks C-sim, co-sim and sw_emu. The co-sim TB therefore passes a copy for port B; the card has no
  such issue.

## How it was built
The build was `make -C pl xclbin TARGET=hw COUNTERS=1 SAVE_TEMPS=1` in `/pub/scratch/msears/tpr_cu/counters`.
To match build K's link, `LINK_OPTS_hw` was overridden to `no_bufg` + `noc_qos.tcl` +
`compiler.skipTimingCheckAndFrequencyScaling=1`, and `PLATFORM_REPO_PATHS=/opt/xilinx/platforms` was set.

K was linked with the skip flag, but `pl/Makefile` does not set it. A plain `make` link can therefore scale the
clock where K and L did not.

The first link failed with BD 41-2275 ("AXI NoC block interfaces are not connected") on exactly the 4 NMUs that
the overlay touched. The cause: `[list ...]` wrote bare values (`read_bw 8000`), and the NoC IP needs every
value braced (`read_bw {8000}`). The fix is in `870c933`.

Per Mark, only the COUNTERS=1 build was made. **A production (no-counters) build of the two-port CU is still to
do**; the same overlay applies to it unchanged.

## Open
- **Load regressed by 16 K cycles.** Load reads slot beats, not records, so the second port should not touch it
  directly. Two candidates, neither checked:
  1. NoC placement. The slot port's NMU and INI moved when the slaves renumbered (now S04/M00_INI), and it may
     share a path it did not share in K.
  2. Records B's NMU contends with the load stream on the same DDR.

  A check: read K's `CONFIG.CONNECTIONS` for the slot port from K's saved link, or relink L with the slot port
  pinned to K's INI.
- Drain (1.34 c/beat, 51 K overhead) and load are now 40 % of the total, with the beat loop at its floor. The
  next lever is drain/load overlap (item (2) in [[REPORT_45_hpwl_ddr_speed_20261104.md]]).
- Routed WNS is −0.015 ns (4 failing endpoints, TNS −0.038), slightly worse than K's −0.001. The card ran
  bit-exact at 250 MHz.

Meow.
