# REPORT #45: cut the fat (2026-12-22, routed 2026-12-23)

**Goal (Mark, 2026-12-22):** get the full design (`pl/synth/full_card/`) completely routed on the VCK5000, at any clock it
can hold, with an xclbin. Speed comes later; every cut lists what it costs.

**Result:** `full_card_12` (cuts 1-4) is fully routed at 200 MHz and has an xclbin. Not run on a card: no host program
drives it yet.

| signoff check, full_card_12 | result |
|---|---|
| nets routed (route status of the final checkpoint) | 834,438 of 834,438, 0 with errors |
| setup / hold, every clock | +0.005 ns / 0.000 ns, 0 failing endpoints of 1.51 M |
| clock | 200 MHz, one clock for all four kernels |
| design rules (DRC) | 0 errors, 0 critical warnings, 9,753 warnings |
| xclbin | build02 `/pub/scratch/msears/full_card_12/build/full_card.xclbin`, sha256 `186791292d2ae397...` |

The margin is thin: +0.005 ns. A rebuild after any change may need a second try. `build.sh` now defaults to these settings.
Follows REPORT_45_density_squeeze_20261209.md section 8 (full_card_1..10; on the density squeeze branch).

## 1. Where the area is

Measured on full_card_10's placed checkpoint (device slices in use: about 106 K). A slice shared by several blocks is
split between them by cell count. LUT cells are primitives before two of them share a LUT, so they exceed the
utilization report's LUT column. SRL/RAM are LUTs used as memory.

| block | slices | FF | LUT cells | SRL/RAM cells | DSP |
|---|---:|---:|---:|---:|---:|
| update_CU | 31.8 K | 242.9 K | 185.2 K | 76.0 K | 281 |
| density_CU_top | 31.1 K | 187.8 K | 237.8 K | 32.6 K | ~429 |
| **15 SmartConnects v++ added** | **18.3 K** | 135.5 K | 61.7 K | 45.1 K | 0 |
| WA mover (hpwl_gradient_aie) | 15.6 K | 83.3 K | 98.3 K | 15.2 K | 133 |
| field mover (efield_aie) | 4.0 K | 24.6 K | 21.3 K | 11.2 K | 0 |
| platform + clocks + other | 4.8 K | 32.8 K | 25.1 K | 4.4 K | 0 |

Every region from X1Y2 to X9Y4 is 90-100 % used except X9Y1 (57 %) and the bottom row's left end.

Inside the kernels (slices):

| process | slices | FF | LUT cells | note |
|---|---:|---:|---:|---|
| update: STEP datapath (`step_stage`) | 11.2 K | 86.9 K | 67.8 K | one enable net drives 15.3 K pins |
| update: 23 m_axi adapters | 7.0 K | 52.8 K | 38.3 K | plus 31 K SRL/RAM cells |
| density: 8 bank columns | 7.0 K | 50.7 K | 41.8 K | forwarding valid bits: 1.8 K pins each |
| WA: scatter loop | 4.4 K | 20.6 K | 21.3 K | one 4.8 K-pin net |
| update: COMBINE merge (`merge_stage`) | 3.9 K | 26.2 K | 20.3 K | |
| density: 4 deposit/gather lanes | 3.9 K | 23.9 K | 39.5 K | one 3.2 K-pin stall net each |
| density: 32 deposit units | ~3.9 K | ~16 K | ~35 K | 4 per lane-pair chain; half go with 2 lanes |
| WA: gather beats | 2.8 K | 10.2 K | 18.4 K | |
| update: STEP send | 2.4 K | 10.8 K | 17.9 K | |
| density: cell FIFOs to the units | 2.3 K | 18.9 K | 11.6 K | the wide lane-to-unit buses |
| update: COMBINE datapath | 2.0 K | 20.0 K | 9.1 K | |

High-fanout nets (over 300 pins), count and total pins: update 704 / 450 K, density 269 / 159 K, WA 160 / 102 K, field
88 / 48 K. Each SmartConnect adds another 14-18 K.

**What no earlier report counted: the SmartConnects.** The kernels have 38 m_axi ports and the platform's NoC has 23
slots for them. v++ filled the gap with 15 two-input SmartConnects, each 512 bits wide with a clock crossing. Together
they are the third-largest block, and each one ties an update_CU port to a port of some other kernel, which pulls the
two together across the die. Four of them (S05, S07, S11, S12) are named in the placer's level-6 windows.

## 2. Ranked cuts

Saving is slices on full_card_10's measure. Cost is ms per placement iteration on bigblue4 (344 K slot beats).
"est" = arithmetic from cycle counts, not a card measurement.

| # | cut | saves | wiring it removes | costs | status |
|---|---|---:|---|---|---|
| 1 | update_CU: 23 m_axi bundles -> 8 | ~23 K est (18.3 K SmartConnect + ~4.6 K adapters) | 15 x 512-bit cross-kernel links | +0.8 % cycles in RTL co-sim (ideal memory); on DDR up to ~20 % on STEP, est | in full_card_12; RTL co-sim PASS |
| 2 | density: 4 lanes -> 2 | -43.3 K LUT, -37.4 K FF, -108 DSP (Vivado OOC) | half the lane-to-unit buses | deposit +5.5 ms at 250 MHz, est; gather unchanged | in full_card_12; RTL co-sim PASS |
| 3 | kernel clock 250 -> 200 MHz | 0 | 0 (timing: WNS -0.66 -> about +0.34, est) | 25 % more time on density and both movers | in full_card_12 |
| 4 | update_CU scheduled for 250 MHz, not 400 | -24.9 K FF, -4.9 K LUT (Vivado OOC, at a beat every 4 cycles) | shorter pipelines, smaller enable nets | 0 (it runs at 200) | in full_card_12, with a beat every 2 |
| 5 | update_CU: a slot beat every 4 cycles, not 2 | -16.8 K FF, -9.0 K LUT, -108 DSP (Vivado OOC) | little | COMBINE +3.4 ms per axis; STEP less, DDR-limited at ~3.8 cycles a beat, est | ready, held back |
| 7 | density scheduled for 200 MHz, not 300 | -23.5 K FF, -2.1 K LUT (Vivado OOC, 2 lanes) | shorter pipelines | 0 cycles a beat; no schedule margin at 200 MHz, 250 is the safer step | not in full_card_12 |
| 6 | density bank columns: stall on a conflict in place of forwarding | up to ~4 K est | the 1.8 K-pin forwarding nets | depends on conflicts; not measured | not built |

Not proposed: field lanes (the whole mover is 4.0 K slices), and moving the WA gradient to the PL (Mark, 2026-12-10).

**Outcome:** 1, 2, 3 and 4 together were enough. 5, 6 and 7 were not needed; they are the area to spend when buying speed back.

### Vivado out-of-context synthesis

| kernel, variant | LUT | FF | SRL | RAMB36 / 18 | URAM | DSP |
|---|---:|---:|---:|---|---:|---:|
| update, 23 bundles, HLS 2.5 ns, beat every 2 (full_card_10) | 164.8 K | 243.7 K | 29.2 K | 72 / 128 | 0 | 281 |
| update, 23 bundles, HLS 2.5 ns, beat every 4 | 153.1 K | 217.6 K | 25.5 K | 72 / 128 | 0 | 181 |
| update, 23 bundles, HLS 4 ns, beat every 2 | 157.2 K | 209.6 K | 23.9 K | 72 / 128 | 0 | 281 |
| update, 23 bundles, HLS 4 ns, beat every 4 | 148.1 K | 192.7 K | 22.2 K | 72 / 128 | 0 | 173 |
| update, 8 bundles, HLS 2.5 ns, beat every 2 | 155.3 K | 229.0 K | 23.4 K | 72 / 128 | 0 | 281 |
| update, 8 bundles, HLS 4 ns, beat every 4 | 137.5 K | 176.4 K | 16.5 K | 72 / 128 | 0 | 173 |
| density, 4 lanes, HLS 3.33 ns (full_card_10) | 168.6 K | 188.0 K | 25.2 K | 51 / 74 | 136 | 344 |
| density, 2 lanes, HLS 3.33 ns | 125.3 K | 150.7 K | 17.7 K | 51 / 42 | 132 | 236 |
| density, 2 lanes, HLS 5 ns | 123.2 K | 127.2 K | 14.8 K | 51 / 42 | 132 | 227 |

Inside update_CU, 8 bundles save 10.6 K LUT and 16.4 K FF (4 ns, a beat every 4).

**The SmartConnects are gone:** full_card_11's linked block design (`dr.bd.tcl`) has none of full_card_10's 15
`axi_ic_axi_noc_kernel0_*` instances.

## 3. Now vs proposed

**Cut 1: memory ports**

```
NOW                                                 PROPOSED
update_CU   23 ports --+                            update_CU    8 ports --+
density      4 ports --+--> 15 SmartConnects        density      4 ports --+
field mover  4 ports --+    (18.3 K slices)         field mover  4 ports --+--> 23 NoC slots
WA mover     7 ports --+         |                  WA mover     7 ports --+    one port each
            38 ports        23 NoC slots                        23 ports
```

Inside update_CU, several arrays now share one 512-bit port, each on its own AXI channel:

```
gmem1  node x (read), force x, next node x        gmem5  gradient x, gradient y, preconditioner
gmem2  the same for y                             gmem6  slot words, chunks, tables, norms
gmem3  probe x, next gradient x, combined x       gmem7  movable (16 bit)
gmem4  the same for y                             gmem8  fused ops (64 bit)
```

**Cut 2: density lanes**

```
NOW: 4 lanes, 4 slots of each beat                  PROPOSED: 2 lanes, 8 slots of each beat
beat -> lane0 lane1 lane2 lane3                     beat -> lane0       lane1
          |     |     |     |  a cell each/cycle              |           |    a cell each/cycle
        units of 64 banks, 4 inputs                         units of 64 banks, 2 inputs
deposit: 4 cycles a beat                            deposit: 8 cycles a beat
gather:  8 cycles a beat (URAM has 2 ports)         gather:  8 cycles a beat (same)
```

## 4. Checks

| check | cut 1 | cut 2 |
|---|---|---|
| `make -C pl test` | 9 of 9 PASS | 9 of 9 PASS |
| check-iteration-update | 5 of 5 | n/a |
| check-top-full-float (runs both cuts) | 5 of 5, 3 mutants caught | same run |
| check-density-force, check-bin-density | n/a | 44 of 44 each |
| check-density-chain | n/a | 3 of 3 |
| check-efield-aie (field code unchanged) | 3 of 3 | same run |
| RTL co-sim | PASS at 4 ns, beat every 2 and every 4 cycles | PASS, deposit and gather |

Same vectors, 4 ns, a beat every 2 cycles: 14,105 cycles with 23 bundles, 14,216 with 8 (+0.8 %). Co-sim memory is
ideal, so DDR may cost more. The vectors are too short to price cut 5: II 2 and II 4 both take 14,216 cycles.

The 2-lane density needed two bench edits. The deposit bench wrote to a fourth producer that no longer exists (a crash),
and the gather bench demanded bank conflicts that two lanes cannot cause; it now checks that no step needs more than
the URAM's two ports. Goldens are unchanged.

## 5. Runs

| run | change | placer | WNS | routed |
|---|---|---|---|---|
| full_card_10 (reference) | S8 | 3 level-6 windows | -0.66 (router estimate) | 1 net partly routed |
| full_card_11 | cuts 1-4, 200 MHz, placed; then routed from the reopened checkpoint | no level-6 window; worst is level 5 (6 windows) | 0.000 setup, 0.000 hold, no failing endpoint | 834,437 of 834,438 nets, no overlaps; awaddr[1] unrouted |
| **full_card_12** | same kernels and settings, full build | same congestion report as full_card_11 | **+0.005 setup, 0.000 hold (signoff)** | **834,438 of 834,438 nets; xclbin written** |

full_card_11 placed: 83,858 slices (74.6 %), 485 K registers, 364 K LUTs, 531 BRAM, 404 URAM (87 %), 650 DSP. Setup has no
failing endpoint; hold is -0.180 ns on 883 endpoints, which the router normally repairs and is only a verdict after routing.

**The last net.** Both full_card_10 (awaddr[2]) and full_card_11 (awaddr[1]) left one net unrouted, on the same platform bus
(`s_axi_ctrl_user` awaddr, from a locked platform register into our region). Both nets had been given the crossing tile
INT_X6Y264. Moving the crossing is not a proven fix: full_card_10 with awaddr[2] moved to INT_X7Y258 (density_squeeze
session, `route_fc10c.tcl`) then reported awaddr[18], and full_card_11 with everything else routed failed through three other tiles.
full_card_12, routed inside the v++ flow instead of from a reopened checkpoint, routed every net.
The cause is not known.

## 6. Getting the speed back, in order

The slowest paths of full_card_12 are wires, not logic: 0.1-1.0 ns of logic and 3.2-4.8 ns of wire out of 5 ns. In update,
density and the WA mover, each of the 5,000 slowest paths would miss 250 MHz as placed; in the field mover 788 would. Vivado
stops improving a path once it meets 200 MHz, so this shows where the work is, not that 250 MHz is impossible.

| step | wins | costs | first thing to do |
|---|---|---|---|
| 1. Run it on the card | real ms per phase; every number below is an estimate | a host program | compare STEP with the 23-bundle build: sharing ports may cost up to ~20 % on DDR |
| 2. Density and both movers 200 -> 225 -> 250 MHz (update stays at 200, as before) | up to 20 % of their time | 0 area; one full build per try (10.5 h for full_card_12, on an overloaded build02) | shorten the paths listed below |
| 3. Cut 7: density scheduled at 250 MHz, not 300 | area for step 4, helps step 2 | 0 cycles; up to -23.5 K FF (measured at 200 MHz) | synthesis, then a place-only run |
| 4. Density back to 4 lanes | deposit -5.5 ms at 250 MHz (-6.9 at 200), est | +43.3 K LUT, +37.4 K FF, +108 DSP | only after 2 and 3; this is the largest block to put back |
| 5. Cut 5 (update beat every 4 cycles), only to pay for step 4 | -9.0 K LUT, -16.8 K FF | +3.4 ms per COMBINE axis, two axes | avoid: it costs about what step 4 wins |

Keep cuts 1 and 4: undoing them wins almost nothing. All 23 NoC slots are used, so another port for update means taking one
from another kernel, or the SmartConnects return.

Paths to shorten for step 2, worst slack at 200 MHz:

| kernel | path | slack |
|---|---|---:|
| WA mover | `load_pos_zero_grad` start -> `grad_URAM` enables, through 6 levels of logic | 0.005 |
| WA mover | `fold_macro_pins` adder output -> `grad_URAM` / `pos_URAM` data | 0.033 |
| WA mover | inside `aie_beat_loop` (2,036 of its 5,000 slowest) | 0.108 |
| density | `route_FIFO_3` full flag -> reset of the 353-bit `route_FIFO_2` | 0.087 |
| density | `overflow_excess_sum` | 0.309 |
| field mover | `gmem1` write buffer full flag -> `gmem3` write buffer | 0.227 |

One path also crosses kernels: update_CU's reset register drives density flip-flops (0.049 ns). Vivado shared it because both
kernels run on one clock; different clocks separate them.

Tools: `pl/synth/full_card/ooc/` (area of one kernel at a given clock), `/pub/scratch/msears/cut_measure/` on build02
(full_card_10 and 12
measurements). Meow.
