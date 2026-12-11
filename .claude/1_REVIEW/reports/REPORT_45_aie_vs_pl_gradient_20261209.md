# REPORT #45: why the AIE WA gradient is 3.7x slower than the PL one, and what an AIE design would need (2026-12-09)

Branch `claude/aie-vs-pl-grad-1567b6` (pl_algo `58ba7d8` + `claude/aie-hpwl-grad-38318e`, merged here only). This feeds
one decision for the integrated placer xclbin (`placer_pl`): **PL gradient (`hpwl_gradient_CU`, R24n36) or AIE
gradient (`hpwl_gradient_aie_CU` + `wa_group`)**. Meow.

**Update, later 2026-12-09 (Mark: "chase the AIE 2.7x, use more PLIO"):** aiesim reproduces most of the gap once a
PLIO has 28 tiles behind it, which the 2-tile calibration never did. One PLIO pair saturates at about 3.3 packets per
1000 AIE cycles, however many tiles it feeds; at 7 tiles per PLIO the tiles become the limit again. Scaled to
bigblue4, aiesim now explains about 53 % of the card's beat loop, against the model's 37 %. The two clock
hypotheses are ruled out from the xclbin. Pump and graph now take their PLIO count as a parameter, and 16x7 and 8x14
builds are routing. See "Follow-up: PLIO scaling" below; lines 2-4 of the answer stand as written for the 4x28 build.

**Update, 2026-12-10 (vck c1, measured): wider PLIO closes the gap to within 10 % of the PL.** On bigblue4, axis 0,
one launch takes **4.70 ms on 16x7 and 4.98 ms on 8x14**, against 15.7 ms for the card's 4x28 build and 4.26 ms for
the PL. Both pass bit-exact. Both land at the low end of the prediction (4.8 and 5.7 ms), so the card's extra 1.9x
was per-PLIO saturation plus the receiver's `rows` depth; it is not a card factor. 16x7 uses **154 mJ a launch
(27.2 mJ above idle)**, against 507 mJ for 4x28, inside the PL's 115-175 mJ estimate. Answer line 5 changes as a
result: time and energy are now near parity, so the choice is area against area. 16x7 costs 120.0 K LUT and 145 DSP
and barely closes timing; R24n36 costs 102.8 K LUT and 288 DSP. Details in "Card results, wider PLIO" below. Meow.

## Answer in five lines
1. **The AIE path is limited by I/O, not by AIE compute.** In a cycle-stepped model of the pump and tiles on the real
   bigblue4 record stream, 112 tiles are busy 46 % of the time. Doubling every tile's compute moves the beat loop by
   +0.6 %. Halving the tile count to 56 moves it by +1 %. The limit is the answer path: each tile writes its answer
   itself, one stream word at a time, and one pktmerge per PLIO takes one tile's answer at a time.
2. **At aiesim's I/O rate the model explains 45 % of the card's 15.7 ms** (6.99 ms; beat loop 2.09 vs the card's
   5.55 cycles per beat). **One parameter accounts for the rest:** set the tile's stream rate to 5.4 AIE cycles a word
   instead of aiesim's 2.0 and the model gives 15.85 ms on bigblue4 (+1 %), 1.75 ms on adaptec1 (-15 %) and 0.27 ms on
   fft_a (-34 %; the residue fits a fixed cost per launch, see "per launch" below). **What makes the card's I/O path
   2.7x slower than aiesim is not known.** That is the open finding, and the card queue below is built to find it.
3. **Even with ideal I/O, 4 PLIO pairs cap the AIE path at 1.30 cycles per beat**, i.e. 5.0 ms on bigblue4. Each beat
   carries 16 pin words, but each direction also carries head beats and the HPWL words: 17.2 words in and 20.6 out
   per record beat, over 4 x 4 words a cycle.
4. **Upper bound: parity with the PL, not better.** With 8 PLIO pairs, tile I/O at the PLIO's rate, a receiver that
   does not block and two records ports, the model gives 1.02 cycles per beat = **4.31 ms vs the PL's 4.26**. Both
   paths gather and scatter through the same 16-lane URAM stage, which takes 1.0 cycles per beat. The AIE can
   take the math off the PL. It cannot make the gather or scatter faster.
5. **So the case for the AIE gradient is area, not time or energy.** It frees 693 DSP and 64 K LUT against the float
   CU, or 155 DSP and 26 K LUT against R24n36. At today's 15.7 ms it adds 22.9 ms to every bigblue4 iteration
   (2 axes), and at the card's 27-41 W that is about 3.7x the energy per gradient call (estimated; neither side's
   power has been measured on this kernel). The gradient is the wrong shape for the AIE on this chip: each pin moves
   8 B across the PL-AIE boundary for ~40 AIE cycles of math, and the boundary, not the math, sets the time.

## Basis
- **Design and stream:** sw_flat's packer on the D6 config (`host/sw_flat/test/d6_config.py`), axis 0, positions
  irrelevant to the cut. bigblue4 (3 chunks): **629,465 record beats, 122,339 packets, 8.77 M pin lanes (87.0 % of
  lanes), 163,552 slot beats**. adaptec1 (ISPD2005, 1 chunk): 68,575 beats, 13,460 packets. mgc_fft_a: 6,668 beats,
  959 packets. The 629,465 matches build L's counter (629,454 beats; the 11-beat difference is the packer change
  since 11-05).
- **Card, AIE:** 12-08, vck c1:00.1, XRT 2.18, `combined_card.xclbin` (af43960 kernel + graph, 250 MHz PL, route 11).
  ms per launch, one axis, host timer, mean of 62 launches ([[REPORT_45_aie_hpwl_gradient_20261204.md]] on
  `claude/aie-hpwl-grad-38318e`, now merged here).
- **Card, PL:** build L, 250 MHz, COUNTERS=1 (milestones speed ledger;
  `.claude/2_ARTIFACTS/hpwl_cycles_tpr_cu_20261105/`).
- **Tile cost:** aiesim 2026-12-02 (`/pub/scratch/msears/wa_group_run_20261202_153534`, the merged kernel), 2 tiles,
  300 adaptec1 packets, per-call cycles from `--profile`. Extracted by `aie/wa_group/test/call_cycles.py`, which
  asserts that every call of one shape agrees within 2 % (max spread 1.0 %, so the calls did not wait on their
  streams). The fit in the model: small block = 196 + 3.41/word + 194/pin-vector + 149/group AIE cycles, large net =
  399 + 410/span. Worst error against any aiesim row is 2.5 % (asserted at 8 %).
- **AIE clock 1.25 GHz is assumed**, not confirmed for the card (also open in the field reports). At 1.0 GHz every
  AIE-side time grows 1.25x. That is too small to close a 2.7x gap.
- **Model:** `host/sw_flat/test/aie_pump_sim.cpp` (`make -C host/sw_flat aie-pump-sim`), described in its header.
  It asserts [1] the fit, [2] that the packet cut accounts for every beat, [3] that the simulated loop is no faster
  than any static bound, [4] that doubling compute moves the loop < 5 % (on designs with >= 50 packets a tile), and
  [5] that the model is a lower bound of the card. Logs: `.claude/2_ARTIFACTS/aie_vs_pl_grad_20261209/`.

## The PL budget (bigblue4, axis 0, build L; measured by the card counters, fully explained)
| stage | cycles | per | basis |
|---|---:|---|---|
| beat loop | 630,610 | 1.002 c/beat, 16 lanes, II=1, DDR starved 819 | counters |
| load (pos -> URAM) | 208,688 | 1.276 c/slot beat | counters |
| drain (grad -> DDR) | 204,129 | 1.337 c/slot beat | counters |
| other | 842 | offset table, LUT, group ends, finish | counters |
| **kernel** | **1,044,136 = 4.177 ms** | | |
| launch | 0.083 ms | host 4.260 - kernel 4.177 | |
| **total** | **4.260 ms** | | |

The beat loop is at its floor: one record beat (16 pins) per cycle, set by the 32-bank URAM gather and scatter. The
WA math is a 16-lane pipeline that never stalls the loop.

## The AIE budget (bigblue4, axis 0)
Static lower bounds on the beat loop in PL cycles per record beat (250 MHz), from the stream above, at aiesim's tile
I/O rate (2 AIE cycles a word) and 1.25 GHz:

| bound | c/beat | how |
|---|---:|---|
| tile work, 112 tiles | 0.95 | sum of fitted per-packet cycles / 112 / 5 |
| PLIO in (tile reads) | 1.72 | 17.2 words a beat x 2 AIE cycles / 5 / 4 PLIOs |
| **PLIO out (tile writes, one at a time per merge)** | **2.06** | 20.6 words a beat (16 gradient + head + 8 HPWL a group) |
| upstream (one records port) | 1.18 | build K, the AIE CU still reads records on one port |
| the PLIO itself (128 bit at 250 MHz) | 1.07 in / 1.29 out | words a beat / 16 words a cycle |

Model of the whole launch, against the card:

| design | beat loop model | load + drain | launch | **model** | **card** | model / card | card c/beat |
|---|---:|---:|---:|---:|---:|---:|---:|
| mgc_fft_a | 0.063 ms (2.38 c/beat) | 0.025 | 0.083 | **0.172** | **0.41** | 42 % | 11.32 |
| adaptec1 | 0.566 ms (2.06) | 0.148 | 0.083 | **0.797** | **2.06** | 39 % | 6.67 |
| bigblue4 | 5.251 ms (2.09) | 1.655 | 0.083 | **6.989** | **15.7** | 45 % | 5.55 |
| bigblue4, tile I/O 5.4 cycles a word | 14.115 ms (5.61) | 1.655 | 0.083 | **15.85** | 15.7 | 101 % | |
| adaptec1, same | 1.518 ms | 0.148 | 0.083 | **1.75** | 2.06 | 85 % | |
| fft_a, same | 0.162 ms | 0.025 | 0.083 | **0.27** | 0.41 | 66 % | |

Load and drain are build L's per-slot-beat cost, scaled. The AIE CU runs the same functions (the pre-11-11 single
loop). "Card c/beat" is what is left of the card's time after load, drain and launch, divided by the beats.

What the model says the time is made of (bigblue4, as built, aiesim I/O rate): tiles 46 % busy and 54 % waiting for
their PLIO's merge to take their answer. The issue loop stalls on a full send FIFO 615 K cycles, because a
serializer cannot hand its next packet to a tile that is still waiting to write. The ring (1,024 beats) never fills.

**Unexplained: a factor of 2.7 on the I/O path.** At aiesim's rate the out-path bound alone is 2.06 c/beat. The card
behaves like 5.5. Each of these would close part or all of it, and none is measured:
- the AIE clock is 1.0 GHz, not 1.25 (closes 1.25x of the 2.7x);
- the PL-AIE interface carries 128-bit PLIO beats slower than 1 a cycle at 250 MHz (for example a 64-bit or 32-bit
  channel at the kernel clock; 32 bits a cycle at 250 MHz is 4 ns a word, close to the card's ~4.3);
- the 28-way pktsplit / pktmerge, spread over several stream switches, adds per-packet or per-word arbitration
  cost that the 2-tile aiesim never exercised;
- the tile's stream loops stall on hardware where aiesim's did not (the per-call spread in aiesim was <= 1 %).

**Per launch.** fft_a's residue (~0.14 ms after the 5.4 fit) fits a fixed cost per launch. The likely cause is
`configure_tiles`, which sends the 242-entry exp LUT to all 112 tiles on every call. On each PLIO the 28 config
packets queue behind one another, each read by its tile's `configure()` (6,577 cycles in aiesim). That gives an
estimated 11-147 µs per launch, by whether the PLIO waits for `configure()`'s read loop only or for all of it. **The
LUT never changes:** sw_flat builds it once in `setup.cpp:187`, in units normalized by gamma. Only `inv_gamma` and
`inv_lut_step` change per call.

## Bottlenecks of the AIE path, ranked (bigblue4; model ms per launch, PL 4.26)
| # | bottleneck | evidence | fix | model after | cost (estimate unless marked) |
|---|---|---|---|---:|---|
| 1 | **the card's I/O path is 2.7x slower than aiesim's** | card 5.55 c/beat vs model 2.09; the one-knob fit | find it first: card queue 1-3 | 6.99 (if restored to aiesim's rate) | 0 area if it is a link or clock setting; unknown otherwise |
| 2 | **answers leave one tile at a time per PLIO, at the core's write rate** (core-driven `writeincr`, serial with compute) | tiles 54 % waiting for the merge; out bound 2.06 c/beat | (a) 8 PLIO pairs of 14 tiles; (b) buffer (DMA) ports, ping-pong, so I/O runs at 1 word a cycle and overlaps compute | (a) 4.49 with #4, #5 (112 tiles) · (b) 5.75 at 4 PLIOs | (a) +4 serializers and receivers: ~+100 BRAM, ~+10 K LUT (route 10 had 196 BRAM for 4 receivers); 8 more shim streams, same 112 tiles · (b) a kernel rewrite; 4 x ~0.7 KB ping-pong per tile, fits in 32 KB |
| 3 | **4 PLIO pairs cap the path at 1.30 c/beat** even with ideal tiles | 20.6 out words a beat / 16 | more PLIO pairs (as 2a) and/or drop the HPWL words from the answer (8 a group, 29 % of the out stream) | 5.00 -> ~4.3 | HPWL in the tile must stay bit-exact with sw_flat's int64 sum: a re-verification, not free |
| 4 | **the receiver blocks receiving while a release waits** (`rows` depth 4; scatter takes rows in record order) | with fast I/O at 8 PLIOs: 1.54 c/beat (rows 4) vs 1.02 (rows 64) | deepen `rows` to 64, or split release from receive | 5.61 -> 4.31 | ~16 BRAM or LUTRAM |
| 5 | one records port upstream | 1.18 c/beat bound | build L's two-port fetch (`record_fetch.hpp`) | part of the 4.31 | ~2-3 K LUT, one m_axi |
| 6 | fixed per launch (LUT config through the rotation) | fft_a residue ~0.14 ms | send the LUT once at load; per call only `inv_gamma`, `inv_lut_step` | -0.1 to -0.15 ms a launch | small pump + kernel change |
| - | tile count (112 of 400) | tiles=14 a PLIO: 2.11 c/beat vs 2.09 | none needed; 56 tiles do as well | 6.99 | frees 56 tiles |
| - | AIE1 vs AIE-ML vector width, exp, reciprocal | compute x2 -> +0.6 % | not a lever on this path | | |
| - | per-net vs per-pin work split | inside the tile's compute, which is not on the path | not a lever | | |

**Combined best case (2a + 3 + 4 + 5, I/O at the PLIO's rate): 1.02 c/beat = 4.31 ms, parity with the PL's 4.26 ms.**
With the card's present I/O rate and every structural fix (8 pairs, rows 64, ring 4,096) the model gives 8.80 ms.
Fixing #1 is the precondition for everything else.

What-if runs (all bigblue4, `./build/aie_pump_sim <toml> 0 key=value ...`):

| change | c/beat | ms |
|---|---:|---:|
| as built (aiesim I/O 2.0) | 2.09 | 6.99 |
| card-equivalent I/O 5.4 | 5.61 | 15.85 |
| compute x0.5 / x2 | 2.08 / 2.10 | |
| 14 tiles a PLIO (56 tiles) | 2.11 | |
| I/O at the PLIO rate (1.25) | 1.59 | 5.75 |
| + ring 4,096, rows 64, two ports (4 PLIOs) | 1.30 | 5.00 |
| 8 PLIOs x 14, I/O 1.25, two ports, ring 1,024, rows 4 | 1.54 | 5.61 |
| same + rows 64 | **1.02** | **4.31** |
| 8 PLIOs x 14, I/O 2.0, two ports, rows 64 | 1.09 | 4.49 |
| 8 PLIOs x 28 (224 tiles), I/O 2.0, two ports, ring 4,096, rows 64 | 1.08 | 4.46 |
| 8 PLIOs x 14, I/O 5.4, ring 4,096, rows 64 | 2.81 | 8.80 |

## Verdict for the integrated xclbin
- **Upper bound on AIE gradient throughput on the VC1902** with realistic PLIOs (128 bit at 250 MHz, 4 GB/s each):
  the shared 16-lane URAM gather and scatter, 1.0 cycle per beat, so **parity (~4.3 ms on bigblue4), never better**.
  Getting there needs 8 PLIO pairs plus fixes 3-6, and first an explanation of #1. Going past it means widening the
  gather and scatter to 32 lanes. That needs twice the URAM ports, and the URAM columns are already full (256 URAM,
  the congestion source in [[REPORT_45_hpwl_cu_congestion_20261110.md]]). A 32-lane gather would also speed up the
  PL CU, which would then need twice its WA math. That is the one regime where carrying the math on the AIE pays: it
  scales the math without DSP.
- **The trade today, per bigblue4 iteration (2 axes):**

  | | PL float | PL R24n36 | AIE (as on the card) |
  |---|---:|---:|---:|
  | gradient time | 8.5 ms (measured) | same beat loop | **31.4 ms** (measured) |
  | DSP | 826 | 288 | **133** |
  | LUT | 140.8 K | 102.8 K | **76.4 K** |
  | BRAM / URAM | - / 256 | - / 256 | 196 / 256 |
  | AIE tiles | 0 | 0 | 112 (56 would do) |
  | energy per call, 27-41 W card | ~115-175 mJ | same | ~425-645 mJ (**estimate**: card power not measured on either kernel) |

  The density chain is 22.4 ms per call on bigblue4 and is the larger cost per iteration. The area the AIE route
  frees only counts if it buys density lanes. 8-lane deposit, on hold for area since 11-19, is the obvious
  candidate. That is a fit question for `placer_pl`, not a gradient question.
- **Recommendation for `placer_pl`: the PL gradient (R24n36).** Keep the AIE gradient as the swap if the top does not
  fit, and say so in the thesis as a characterization result: *on the VC1902 the WA gradient is boundary-bound, and
  the AIE can at best match the PL's gather rate*. Only Mark can make that call. It depends on the thesis framing
  (energy vs characterization).
- **AIE-shaped placement work:** stages where data is reused inside the array and the math per boundary byte is
  high. The field solve fits: the FFT is already on the AIE, and the DCT/IDXST pre- and post-twiddles, which run in
  PL today, would fit too. Irregular per-pin gather and scatter does not, because only the PL's URAM can do it at 16
  pins a cycle. The WA math in between is ~40 AIE cycles per pin, which 56 tiles cover. It is not where the time
  goes.

## Follow-up: PLIO scaling (build02, later 2026-12-09)
**Clocks ruled out.** `combined_card.xclbin` (the 15.7 ms build): AIE_METADATA `AIEFrequency` 1250 MHz; both kernels
linked at `--clock.freqHz 250000000`. Hypothesis 1 (AIE at 1.0 GHz) is out, as is a slow PL kernel clock.

**aiesim with many tiles on one PLIO.** bigblue4 axis-0 packets, sampled evenly through the stream, 30 per tile,
round-robin over the tile ids, as the pump's rotation sends them. One 128-bit PLIO pair, `--pl-freq=250`. All three
runs are bit-exact against the model. A tile's time is `main` (func+desc). The static constructor before it (about
127 k cycles, mostly 1649 software divides building the word-index table) runs once at graph load on the card, so it
is left out.

| tiles behind the PLIO | longest tile's `main` (AIE cycles) | share in small_block / large_net | packets / 1000 AIE cycles |
|---|---|---|---|
| 7  | 105,330 | 79 % | 1.99 |
| 14 | 135,591 | 64 % | 3.10 |
| 28 | 256,163 | 37 % | 3.28 |

`aie/wa_group/test/plio_scaling.py` asserts both claims and passes. [1] The 7-tile run is tile-bound (at least 70 %
of its time in the calls). [2] The PLIO saturates: 28 tiles move only 1.06x what 14 do.
Data: `.claude/2_ARTIFACTS/aie_vs_pl_grad_20261209/{sim,aiesim}{7,14,28}/`.

**Mechanism.** The tile reads a whole packet, computes for 2.5-5 k cycles, then writes its answer, all core-driven
(`readincr` / `writeincr`). While a tile computes or waits on the pktmerge, the next packet for it stops the
pktsplit, and every tile behind it waits as well. At 28 tiles, a shape's call time spreads up to 3.1x (S 2x8:
4,927-15,430 cycles), against at most 2 % at 2 tiles (`call_cycles.py --map`). Over the 28-tile run's `main`, the input
link is busy 40 % of the time (101,940 AIE cycles of beats), the output link 44 % (111,500) and the tiles 37 %:
each part waits on another.

**ADF stream FIFOs do not fix it.** `adf::fifo_depth` = 512 words on each tile's in and out nets makes the router
segfault (`aieir_be`). On the in nets alone, the router rejects 27 of 28 nets ("Router violates FIFO requirement").
Fixing it this way would need DMA-fed buffer inputs: fixed-size, padded packets instead of core-read streams.
That is a kernel and pump redesign, not tried here.

**What it predicts for bigblue4** (122,339 packets per axis; PLIO rate from the table times the PLIO count; beat
loop only; load/drain 1.65 ms + launch 0.08 ms on top):

| build | PLIO-bound beat loop | per launch | note |
|---|---|---|---|
| 4x28 (card today) | 7.4 ms | 9.1 ms | card: 15.7 ms. **aiesim explains 53 % of the beat loop; about 1.9x is still unexplained** |
| 8x14 | 3.9 ms | 5.7 ms | |
| 16x7 | 3.1 ms (tile-bound) | 4.8 ms | the upstream gather, 629,465 beats at 1 a PL cycle, is 2.5 ms |

If the remaining 1.9x scales with the beat loop on the card, 16x7 lands at roughly 7.6 ms per launch: about 2x
faster than today, still behind the PL's 4.26. The 16x7 card run is the measurement that settles it.

**Built (build02).** Pump and graph now take the PLIO count as a parameter: `PL_AIE_PLIOS` (4/8/16) and
`PL_AIE_ROWS_DEPTH` in the pump; `WA_PLIOS`, `WA_IN_FIFO` and `WA_OUT_FIFO` in the graph. `build_route.sh <dir>
<tiles> <hz> <plios> <rows>` writes the link file and packages an xclbin. A 16-PLIO, 2-tile, 64-row tier-1 harness
(`hpwl_gradient_aie_CU_p16_test`) passes, with HPWL equal and the gradient within the usual bound. 16x7 and 8x14
(rows 64) both map in aiecompiler (112 tiles, columns 12-49), and every pump loop holds II=1 in HLS.

**Both routed at 250 MHz** (build02, 2026-12-09, Vivado 2022.2, `build_route.sh`; xclbins packaged). The kernel
utilization comes from `report_accelerator_utilization` on the routed design:

| build | WNS / WHS | paths within 0.1 ns | congestion (global / timing) | LUT | FF | BRAM | URAM | DSP |
|---|---:|---:|---|---:|---:|---:|---:|---:|
| 4x28 rows 4 (route 11, on the card) | | | | 76.4 K | | 196 | 256 | 133 |
| 8x14 rows 64 | +0.035 / 0.000 ns | 88 | below 5 / level 5 | 89.9 K | 95.9 K | 256 | 256 | 137 |
| 16x7 rows 64 | +0.001 / 0.000 ns | 791 | level 5 / level 6 | 120.0 K | 127.2 K | 316 | 256 | 145 |

The worst path in both builds runs from a `plio_serializer` beat register into the AXIS register slice in front of
its PLIO. 16x7 closes, but only just: 791 paths are within 0.1 ns. Against the card's build it costs +43.6 K LUT and
+120 BRAM, which is more LUT than R24n36's whole 102.8 K. 8x14 has timing margin and costs +13.5 K LUT and +60 BRAM.
Run dirs: `/pub/scratch/msears/wa_route_p{16x7,8x14}_20261209/` (`wa_aie.xclbin`, `worst.txt`, `worst.txt.util`).

**Card results, wider PLIO (vck c1:00.1, XRT 2.18, 2026-12-10).** Host: this branch at `29e0ca2`, staged in
`/pub/scratch/msears/wa_card_20261209` (its sources diffed clean against HEAD). Command: `XRT_DEVICE_BDF=0000:c1:00.1
CHECK=build/aie_gradient_card AIE_GRADIENT_XCLBIN=<run_dir>/wa_aie.xclbin bash test/aie_gradient_check.sh
ispd2015/mgc_fft_a ispd2005/bigblue4`. D6 config, PL arithmetic on, 62 launches per design; time is start to done,
one axis.

| xclbin | mgc_fft_a | bigblue4 | check (gradient, HPWL, 30-iteration trajectory) | predicted bigblue4 |
|---|---:|---:|---|---:|
| 4x28 rows 4 (`combined_card`, 12-08) | | 15.7 ms | PASS | |
| 8x14 rows 64 | 0.290 ms | **4.976 ms** | PASS both | 5.7 ms |
| 16x7 rows 64 | 0.251 ms | **4.700 ms** | PASS both | 4.8 ms |
| PL float / R24n36 (build L) | | 4.26 ms | | |

**Power, 16x7** (`aie_gradient_power.sh <16x7 xclbin> power_p16x7_bigblue4`, `IDLE_S=8`, `LOOP_S=20`, then
`power_report.py`): 4,253 launches, median 4.694 ms. The card drew 32.8 W in the loop (25 samples) and 27.0 W idle
(9). That is **154.0 mJ a launch, 27.2 mJ of it above idle**. The 4x28 figure was measured on e1, whose idle was
29.3 W, so compare the totals rather than the above-idle parts. Logs: `.claude/2_ARTIFACTS/aie_vs_pl_grad_20261209/
{card_p8x14,card_p16x7,power_p16x7_bigblue4}/`.

So the leftover 1.9x was not a card effect that aiesim misses: wider PLIO plus a deeper `rows` FIFO removes it. The
AIE path is now 1.10x the PL's time on bigblue4 (16x7) and 1.17x (8x14). The 4.3-4.5 ms model floor (answer line 4)
would need the remaining items, the two-port records fetch and the LUT sent once at load.

**More tiles do not help: the model, re-run on the shapes (2026-12-10).** `./build/aie_pump_sim
build/aie_pump_runs/ispd2005_bigblue4.toml 0 plios=P tiles=T rows_depth=R` (aiesim I/O rate, upstream 1.178 PL
cycles a beat). Logs: `.claude/2_ARTIFACTS/aie_vs_pl_grad_20261209/model_shapes_20261210/`.

| shape | rows | model per launch | card | beat loop (c/beat) | tiles busy / waiting for input / waiting for the merge |
|---|---:|---:|---:|---:|---|
| 4x28 | 4 | 6.99 ms | 15.7 ms | 2.09 | 46 / 1 / 54 % |
| 8x14 | 64 | 4.76 ms | 4.98 ms | 1.20 | 79 / 17 / 4 % |
| 16x7 | 64 | 4.71 ms | 4.70 ms | 1.18 | 80 / 20 / 0 % |
| 16x14 | 64 | 4.71 ms | | 1.18 | 40 / 60 / 0 % |
| 16x16 | 64 | 4.71 ms | | 1.18 | 35 / 65 / 0 % |
| 32x7 | 64 | 4.71 ms | | 1.18 | 40 / 60 / 0 % |

At rows 64 the model matches the card within 4.4 % (8x14) and 0.3 % (16x7), so it now explains the card. From 16x7
on, the beat loop is set by the upstream gather: 629,465 record beats at 1.178 PL cycles each is 741,510 cycles
(2.97 ms), the largest static bound for every shape here; load/drain adds 1.655 ms. Extra tiles only wait longer
for input. The next gains are upstream (two-port records: 1.0 c/beat, about 4.3 ms), not in the AIE array. Meow.

**Two-port records fetch, built (2026-12-10, Mark's go).** The pump now reads its records as `hpwl_gradient_CU`
does: `read_record_blocks` x2 + `merge_record_blocks` from `record_fetch.hpp`, ports A and B on alternate 4 KB blocks
of the same buffer, merged back in order. The kernel gains `records_b` (bundle `gmem4`, NoC request 8000 MB/s on
`gmem1` and `gmem4`, as the PL CU's build). Checks:
- Tier 1: `make -C pl test` 10/10; `hpwl_gradient_aie_CU_test` bit-exact at chunk capacities 4096 and 1M (the
  4096 run has several chunks, so chunk starts that are not 4 KB aligned are covered).
- `check-aie-gradient` 3/3 PASS (mutants caught), `check-record-stream` PASS, `test-regress` PASS.
- C-synthesis, 8x14 rows 64, local Vitis HLS 2022.2 at 4.0 ns: rc 0, every loop II 1 (`read_blocks` x2,
  `merge_blocks` included), `m_axi_gmem4` present (`~/scratch/wa_pump_cs_2port_20261210_1009/`). Not routed:
  build02 was unreachable.
- Model at 1.0 c/beat upstream, bigblue4: **8x14 4.49 ms** (tiles busy 87 %), **16x7 4.37 ms** (91 %), against
  4.76 / 4.71 ms with one port and the PL's 4.26. Logs: `model_shapes_20261210/pump2_*.log`.

**The kernel's argument ids moved** (`records_b` is arg 4; pos..hpwl_total_fixed are now 5..16). The host at HEAD
fits only xclbins built from HEAD; the 8x14 / 16x7 xclbins from 12-09 and the vck kit's host
(`/pub/scratch/msears/wa_card_20261209`) are the old pair and must stay together. Meow.

**Two-port routes (build02, Vivado 2022.2, 250 MHz, `build_route.sh <dir> <tiles> 250000000 <plios> 64` from
`dc5bd5f`, finished 2026-12-11; xclbins packaged).** Kernel, routed:

| build | WNS / WHS | paths within 0.1 ns | congestion (global / timing) | LUT | FF | BRAM | URAM |
|---|---|---:|---|---:|---:|---:|---:|
| 8x14 two-port | +0.008 / 0.000 ns | 196 | 5 / 5 | 93.1 K | 99.2 K | 278.5 | 256 |
| 16x7 two-port | +0.003 / 0.000 ns | 495 | 5 / 6 | 123.2 K | 132.8 K | 338.5 | 256 |
| 8x14 one port (12-09) | +0.035 / 0.000 ns | 88 | below 5 / 5 | 89.9 K | 95.9 K | 256 | 256 |
| 16x7 one port (12-09) | +0.001 / 0.000 ns | 791 | 5 / 6 | 120.0 K | 127.2 K | 316 | 256 |

The second port costs about +3.2 K LUT and +22.5 BRAM in both. 8x14's worst path is now in the scatter
(`scatter_now` register -> `grad_URAM_2` address); 16x7's is a `gmem8` write-buffer enable. Run dirs:
`/pub/scratch/msears/wa_route_2port_p{8x14,16x7}_20261210/` (`wa_aie.xclbin`, `worst.txt`, `worst.txt.util`).
Card run not done: vck (`hacc-gpu-u55c-01`) was down on 2026-12-11 (no ping, port 22 closed, probed from build02).
Meow.

**Measured power, AIE side (vck e1, 2026-12-09):** `combined_card.xclbin`, bigblue4 axis 0, 1,272 back-to-back
launches in 20 s. Median launch 15.73 ms; the card drew 32.2 W during the loop and 29.3 W idle with the xclbin
loaded. That is **507 mJ a launch, 46 mJ of it above idle**. The earlier 425-645 mJ estimate brackets it. The PL
side (build L) is not measured yet. Data: `.claude/2_ARTIFACTS/aie_vs_pl_grad_20261209/power_aie_bigblue4/`.

## Card queue (not run; vck is booked by Mark)
0. **DONE 2026-12-10, see "Card results, wider PLIO".** The wider builds: `make -C host/sw_flat card-aie-gradient
   XCLBIN=<run_dir>/wa_aie.xclbin` for 16x7 and 8x14 (copy from build02 first). Read `[info] card: ... ms a launch`.
   Bit-exactness [5] must still pass: the scatter is in record order, so the PLIO count cannot change the sums. If
   16x7 comes in near 4.8 ms, the 1.9x is per-PLIO. If it comes in near 7.6 ms, the 1.9x is a card factor that
   aiesim does not model.
   Item 1 below is half done: the clocks are read (above).
1. **AIE clock and the PLIO path, no new build.** On the build server: `xclbinutil --info -i
   /pub/scratch/msears/aie_card_1/build/combined_card/combined_card.xclbin | grep -iE -A3 'aie|clock|freq'`. Also
   read `Work/reports/*` from the libadf build for the PLIO width and frequency. On vck, with that xclbin loaded:
   `xbutil examine -d 0000:c1:00.1 -r aie`. Settles hypothesis 1 and maybe 2.
2. **The I/O path alone (needs a build): the pump with a no-math tile.** A `wa_group` kernel that reads each packet and
   writes an answer of the right length with zeros, same graph and pump, then `make card-aie-gradient
   XCLBIN=<that xclbin>`. [1]-[4] will FAIL by design, so read only the `[info] card: ... ms a launch` line. If
   bigblue4 is still ~15 ms, the I/O path sets the time on the card, as the model says (claim [4]).
3. **Pump counters (needs a build):** per PLIO, cycles a serializer is blocked by `to_aie` backpressure, answer beats
   received per active cycle, and receiver release stalls, as `-DPL_HPWL_COUNTERS` does for the PL CU. That gives the
   card's words per ns on each direction, which is the parameter the model fits as 5.4.
4. **Power (needs a host bench loop first):** `aie_gradient_check` has no `[bench]` loop. Add `card_bench.hpp`'s
   loop as the field hosts have, then sample `xbutil examine -r electrical` as `pl/card/run.sh` does, for the AIE
   xclbin and build L's `hpwl_gradient_CU_top.xclbin`. That gives measured mJ per call for the energy row above.

**Build server (no card), next:** aiesim of one PLIO with **28 tiles** on a bigblue4 packet slice, PLIO at 250 MHz
(`--pl-freq=250`), to tell array-side causes (3, 4) from card-side ones (1, 2). Today's aiesim had 2 tiles. The
build server was unreachable from this session (jumphost timeout, 12-09), so nothing ran there and the routing
ledger has no rows.

## What changed in the tree
- Merge of `claude/aie-hpwl-grad-38318e` (`6d8f7c1`), two Makefile lists resolved as the union. Semantic fixes
  (`05bfa34`): `load_pos_zero_grad` moved to `slot_passes.hpp` on pl_algo; the AIE tier-1 stub gains `read_nb` and
  `burst_maxi`; the control CU takes the records on two ports. Gates: `make -C pl test` (9/9),
  `check-aie-gradient` (3/3), `check-record-stream` (5/5), `test-regress` (2/2) all pass.
- New: `host/sw_flat/test/aie_pump_sim.{cpp,sh}` + `make aie-pump-sim` (the model, asserting [1]-[5]);
  `aie/wa_group/test/call_cycles.py` (the calibration extractor, asserting call-to-call spread).
