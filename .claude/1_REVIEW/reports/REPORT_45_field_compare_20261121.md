# HANDOFF #45: efield_CU vs Geert's field solve, approaches and resources (2026-11-21)

**State (2026-11-25, 8820653): ours passes on the card at 2.69 ms per field solve (7757f6b: 3.19 ms), faster than Geert's 4.69 ms, at
the same accuracy, now at 95 BRAM36 + 16 URAM and 24.3 K LUT routed (5a0f79a: 243 BRAM36, 32.6 K LUT; see "BRAM cuts").** The field now lives in DDR as 32x32 tiles, so every pass writes whole-tile bursts. That cut
14.40 ms to 3.19 ms (4.5x). With the AIE swapped for a PL pass-through the card takes 3.15 ms, so the AIE is ~1%.
**Our DDR traffic alone takes 2.39 ms (75% of the solve); Geert's takes 4.31 ms (92% of his)** (2026-11-25, "DDR
traffic alone"): both designs are DDR-bound, his more so. At 5a0f79a (two port pairs) our DDR traffic alone takes
1.96 ms and the datapath 1.45, so 0.72 ms of the 2.68 is the two not overlapping ("one vs two port pairs"). Ours first hung on the card; that was a deadlock in efield_CU's
pass structure, fixed in a7b573f (see "The card hang" below). Meow.

## BRAM cuts (2026-11-25; 2b1750c, 30065d1, 3886b4c, 8820653; vck, card 0000:c1:00.1, 300 MHz)
Mark: all four, to make routing easier. Each commit passed pl tier-1 8/8 and the mutation script (8/8 with the new
"send reads the half being loaded" mutant).

| commit | cut | routed kernel LUT / FF / BRAM36 / URAM | WNS | card ms (6 + 6 launches) |
|---|---|---|---|---|
| 5a0f79a | (before) | 32.6 K / 50.5 K / 243 / 0 | +0.069 | 2.68 |
| 2b1750c | rows_BRAM ping-pong by hand: `unpack_band` + `send_band_to_AIE` -> one `load_and_send` owning 512-deep banks, band parity the top address bit | csynth only: 260 -> 132 BRAM18, -11.5 K LUT | | |
| 30065d1 | twiddle ROMs to LUT ROM, even / odd banks | csynth only: -8 BRAM18, +2.7 K LUT | | |
| 3886b4c | band_BRAM -> URAM (`band_URAM`) | 24.5 K / 50.5 K / 109 / 16 | +0.077 | 2.69-2.71 |
| 8820653 | m_axi 8 read / 16 write outstanding (was 16 / 32) | **24.3 K / 50.4 K / 95 / 16** | +0.029 | **2.68-2.72** |

- **Why rows_BRAM was 256 BRAM18:** HLS builds a PIPO channel as one memory per buffer half, and each 256 x 32 half sat
  alone in a BRAM18. The PIPO's muxing was also ~12 K LUT, which is most of the LUT drop.
- **No speed change from any cut.** The pass stays 72,330 cycles in csynth.
- **Fewer bursts in flight did not speed up the kernel**, though it sped up the probe's two-pair DDR traffic (1.69 vs
  1.96 ms). So at 2.68 ms the kernel is not set by its DDR traffic alone; where the time goes is still unmeasured (Open).
- **Slack:** WNS fell to +0.029 ns. csynth flags the merged `band_steps` loop's stall signal at fanout 17,401.
- Logs `.claude/2_ARTIFACTS/efield_card/{v6_bram,v7_bram}/`; OOC `ooc_20261125/{3886b4c,8820653}.rpt`; routed reports
  on build02 `~/efield_card_v{6,7}/build/efield_card/hw/reports/link/imp/`. Meow.

## Tiled field on the card (2026-11-24, 7757f6b, vck, card 0000:c1:00.1, 300 MHz)
| build | time per solve, warm | accuracy |
|---|---|---|
| csynth estimate (max latency 803,642 cycles) | 3.22 ms | |
| card, `LOOPBACK=1` (PL pass-through, no AIE) | **3.15 ms** (3.15-3.20) | FAILs, as it must with no FFT |
| card, real AIE (8 lanes, 24 tiles) | **3.19 ms** (3.19-3.22, 6 launches) | **PASS**: Ex/Ey vs field_solve_reference 1.64e-6 / 3.3e-7 (noise), 2.0e-7 / 2.4e-7 (placement-like); unchanged |
| before tiling (a7b573f), real AIE | 14.40 ms | |
| Geert (a36dce8) | 4.69 ms | |

**What it settles:**
- DDR writes were the 11 ms, as the loopback run predicted. Bursted, the card now matches the cycle count of the RTL.
- **The AIE is not the bound.** Real AIE minus loopback is 0.04 ms (~1%). Eight lanes keep up with a PL that moves
  one 512-bit beat a cycle.
- **More AIE lanes alone buy nothing.** The next speedup needs a wider PL path, i.e. two beats a cycle each way, with
  a second DDR port pair, and then more lanes to match. That costs BRAM against Mark's 33% budget.
- **Per pass the two are close:** ours 3.19 / 6 = 0.53 ms, his 4.69 / 8 = 0.59 ms. Most of our lead is the 2
  potential passes we skip. Ours gets there with 8 AIE lanes (24 tiles) and one PL datapath; his uses 96 lanes
  (384 tiles) and 6 workers.
- Geert's 4.69 ms is now the slower one. It may be bound by his own transposed writes; not checked.

Logs: `.claude/2_ARTIFACTS/efield_card/v3_tiles/card_efield_card.log`, `card_efield_card_loopback.log`. Routed
utilization of this build not yet extracted; the change adds no BRAM (index arithmetic only), so expect ~a7b573f's.

## DDR traffic alone (2026-11-25, ce8540a, vck, card 0000:c1:00.1, 300 MHz)
`pl/synth/geert_ddr_probe/`: each design's exact DDR access pattern (same ports, pragmas, loops, addresses), with no
AIE and no arithmetic, both kernels in one PL-only xclbin. 5 launches per mode; median shown (spread under 1%). The
reads-only runs XOR everything read and match the host's XOR on every pass of every launch, so the kernels really
read what they were timed reading. Log: `.claude/2_ARTIFACTS/efield_card/ddr_probe/probe_20261125_010942.log`.

| | reads + writes | reads only | writes only | full solve on the card | DDR share |
|---|---|---|---|---|---|
| Geert (8 passes, 12 ports, lone beats) | **4.31 ms** | 2.56 ms | 2.41 ms | 4.69 ms | **92%** |
| efield_CU (6 passes, 2 ports, bursts) | **2.39 ms** | 2.04 ms | 1.93 ms | 3.19 ms | **75%** |

**What it settles:**
- **Geert's solve is DDR-bound.** His DDR traffic alone takes 4.31 of his 4.69 ms; the AIE and his datapath add 0.38
  ms. His reads and writes barely overlap (2.56 + 2.41 = 4.97 alone vs 4.31 together): his 12 ports compete for
  the same controllers. Adding AIE lanes or workers to his design cannot help.
- **Ours: DDR is 75% of the solve, the AIE ~1%** (real AIE minus loopback, above). Each of our ports runs at the
  one-port rate: 24 MB read in 2.04 ms = 12.3 GB/s, 24 MB written in 1.93 ms = 12.5 GB/s. Together, 48 MB in 2.39
  ms = 20 GB/s, the known 1R+1W rate (21.4 GB/s): read and write overlap well on separate ports.
- **The stall-free datapath needs 2.34 ms; the other ~0.85 ms is DDR stalls** (corrected 2026-11-25, csynth
  per-process reports of aaab4a7, same cycle counts as 7757f6b). Csynth's 803,642 is the max, which assumes all 6
  passes scale. The real mix is 4 x 108,618 (unscaled, `recv_pass`-bound) + 2 x 133,938 (scaling, `send_pass`-bound)
  = 702,348 cycles = 2.34 ms at the 300 MHz v++ ran (see "The two designs": we asked 250, it picked 300).
- **Where the non-beat cycles are:** `write_band_to_DDR` takes 3,329 cycles for a band's 2,048 beats. Each 64-beat
  tile is its own inner loop, and each pays ~37 cycles of loop entry and write-response wait, 1,024 times a pass. On
  the scaling passes `unpack_band`'s 8 shared dividers set 4,096 cycles a band.
- **Consequence for the second port pair:** it targets the ~0.85 ms of stalls, so the solve gains at most that
  (3.19 -> ~2.4 ms). Removing the per-tile write cost (one II=1 loop over the band's 2,048 beats, write requests issued
  ahead and responses collected late, e.g. `hls::burst_maxi`) would cut the unscaled passes to ~68 K cycles and the
  floor to ~541 K cycles = 1.80 ms. At that rate those passes need 19.2 GB/s each way, which only the port pair can
  supply: the two changes are needed together.

<details><summary>Superseded 2026-11-25 (same day): the non-beat cycles were attributed before reading the per-process reports</summary>

- **The other 0.8 ms is our PL datapath not overlapping DDR**, not the AIE. Csynth's stall-free count is 803,642
  cycles (2.68 ms at 300 MHz) against 393,216 beats a solve (6 passes x 65,536): about half the cycles move no
  beat. Where they go (the 2 scaling passes at II=2 account for 131 K; pass and band fill/drain is the suspect for
  the rest) is not yet measured.
- **Consequence for the second port pair:** it can at most halve the DDR-only time (2.39 -> ~1.2-1.4 ms), but the
  datapath's own 2.68 ms then binds, so the solve gains at most ~0.5 ms (3.19 -> ~2.7). Shrinking the datapath's
  idle cycles costs no BRAM and is the larger lever once the port pair is in.
</details>

## DDR traffic alone, one vs two port pairs (2026-11-25, d4aa6e1, vck, card 0000:c1:00.1, 300 MHz)
`pl/synth/efield_ddr_probe2/`: 5a0f79a's DDR traffic with no AIE and no arithmetic (per-band DATAFLOW reads of two
1,024-beat halves into depth-4 FIFOs; one-loop `burst_maxi` writes, responses 8 tiles late), same ports and pragmas.
"Lockstep" consumes the two halves alternately, a beat a cycle, as `unpack_band`; "free" gives each half its own
consumer at II=2, the same total rate, uncoupled. Medians of 5 launches (spread under 1%). Reads checked by XOR every
pass; the writes-only buffer is identical on 1 and 2 pairs. Log: `.claude/2_ARTIFACTS/efield_card/ddr_probe2/`.
NoC placement (link log): 1 pair rd M00, wr M01; 2 pairs rd0 + wr1 M00, rd1 M01, wr0 M02, as the 5a0f79a card build.

| | reads + writes | reads only | writes only |
|---|---|---|---|
| 1 pair, lockstep | 2.32 ms | 1.98 ms | 1.83 ms |
| 2 pairs, lockstep (as 5a0f79a) | **1.96 ms** | 1.76 ms | 1.82 ms |
| 2 pairs, free | 1.97 ms | 1.76 ms | |

**What it settles:**
- **The port pair's DDR traffic is faster, not slower:** 1.96 ms against 2.32 on one pair. Neither the read
  alternation (lockstep = free) nor the NoC placement (rd0 and wr1 sharing M00) costs anything measurable. Both
  candidates (b) and (c) below are ruled out.
- **A second write port adds nothing** (1.82 vs 1.83 ms, 13.8 GB/s); a second read port adds 13% (1.76 vs 1.98 ms,
  14.3 GB/s). The pair's gain is reads overlapping writes better.
- **The "stalls" framing below was wrong.** Card minus csynth stall-free time treats DDR as a cost on top of the
  datapath; they run concurrently, so the floor is max(1.96 DDR, 1.45 datapath) = 1.96 ms. 5a0f79a's 2.68 ms is
  **0.72 ms over its own DDR traffic**; 7757f6b was 0.80 ms over its (3.19 vs 2.39). That gap is DDR and datapath not
  overlapping inside the real kernel (per-band DATAFLOW restarts, the send / recv coupling through the AIE), not the
  ports. Why aaab4a7 alone was slower (3.64 ms) is still unexplained; its tile-loop writes are not in this probe.

## Port pair, one-loop write, DSP scaling (2026-11-25; aaab4a7, a8972d8, 6ba4bc0)
Mark: add a second DDR port pair, no second pipeline; then the two changes below, as separate commits. All three pass
pl tier-1 (8/8, mutants 7/7).

**Card, 5a0f79a (port pair + one-loop write + DSP scaling + LUT-ROM tables), 2026-11-25: 2.68 ms per solve**
(2.681-2.697 over 11 warm launches, both maps; first noise launch 2.71 ms), against 3.19 ms (7757f6b) and 3.64 ms
(aaab4a7), same 300 MHz kernel clock (v++ log). -16% vs 7757f6b, -26% vs aaab4a7. Accuracy PASS: Ex/Ey vs
field_solve_reference 2.03e-7 / 2.57e-7 (placement-like; was 1.98e-7 / 2.42e-7, the DSP reciprocal's ulps). Still
1.23 ms over the 1.45 ms stall-free floor, so stalls are ~46% of the solve. Card minus floor, per build: 7757f6b
0.85 ms, aaab4a7 1.30, 5a0f79a 1.23. The gain from aaab4a7 (0.96 ms) is almost all the 0.89 ms of csynth cycles
removed; stall time barely moved, so the one-loop write did not undo the port pair's extra ~0.4 ms of stalls, and
candidate (a) is not confirmed. (b) and (c) stay open; a 2-port DDR probe would isolate them. Log: `.claude/2_ARTIFACTS/efield_card/v5_dsp/`.

**Card, aaab4a7 (port pair alone), 2026-11-25: SLOWER, 3.64 ms per solve** (3.631-3.674 over 11 warm launches, both
maps; first noise launch 12.9 ms, cold) against 7757f6b's 3.19 ms, same 300 MHz kernel clock (v++ log of both builds).
Accuracy unchanged and PASS: Ex/Ey vs field_solve_reference 1.98e-7 / 2.42e-7 (placement-like). Cause not measured.
Candidates: (a) the per-tile write loops, which each wait for their response, now alternate between two ports whose
NoC paths may differ; (b) unpack_band takes the two read streams in strict turn, so either port's pause stalls both;
(c) v++'s default NMU / INI placement of four ports. Log: `.claude/2_ARTIFACTS/efield_card/v4_2port/`. 5a0f79a
on the card: above.

| commit | change | csynth stall-free solve (real pass mix, 300 MHz) |
|---|---|---|
| 7757f6b | tiled, one port pair (on the card: 3.19 ms) | 702,348 cycles = 2.34 ms |
| aaab4a7 | + second read and write port: band halves on 2 read ports, alternate tiles on 2 write ports | 702,348 (cycles unchanged; targets the ~0.85 ms of DDR stalls) |
| a8972d8 | + `write_band_to_DDR` as one II=1 loop, `hls::burst_maxi` writes, responses collected 8 tiles late | 557,196 = 1.86 ms |
| 6ba4bc0 | + scaling on DSPs, 16 lanes a cycle (`reciprocal_dsp`: seed + 3 Newton steps) | 433,994 = **1.45 ms** (every pass 72,330) |

**Accuracy of 6ba4bc0** (tier-1 check [5], exhaustive over all 1,048,575 denominators): worst 2 ulp for 1/d (0.9% of
them over 1 ulp), 3 ulp for the scaled quotient (3.1%), against the float divide. Mark accepted ~1 ulp; a 4th Newton
step and a correction-form last step do not lower it, because the residual 1 - d*y rounds to the float grid next to
1. Reaching <= 1 ulp needs that residual exact (a fused multiply-add, or a 24 x 24 integer multiply on one DSP58).
Field rel_rms vs the double reference is unchanged (1.2e-7 / 1.4e-7).

**Resources, Vivado OOC synthesis at a 4 ns target** (`impl_check.tcl` on build02; BRAM18 halves):

| | a8972d8 (LUT dividers) | 6ba4bc0 (DSP scaling) |
|---|---|---|
| kernel LUT / FF | 40,742 / 36,445 | **33,339** / 48,793 |
| DSP | 96 | 280 |
| BRAM18 | 514 | 542 |
| `unpack_band` LUT / FF / DSP / BRAM18 | 17,843 / 7,913 / 24 / 16 | 6,750 / 20,234 / 208 / 56 |
| post-synth period | 3.485 ns | 3.318 ns |
| m_axi ports, BRAM18 | read 29 + 29, write 16 + 16 | same |

The DSP scaling saves 7.4 K LUT for +184 DSP and +12.3 K FF. Its +40 BRAM18 in `unpack_band` is the omega / omega_sq
ROMs, partitioned 16 ways for 16 lanes: each bank is 64 entries, yet takes a whole BRAM18. The second port pair costs
~3.5 K LUT, 3.3 K FF and 45 BRAM18.

**5a0f79a: those ROMs as 16 cyclic LUT-ROM banks** (2 read ports each; Mark): Vivado OOC kernel **35,240 LUT, 51,369 FF,
280 DSP, 486 BRAM18**, post-synth 3.318 ns; `unpack_band` 8,865 LUT, 22,819 FF, 0 BRAM. Against 6ba4bc0: -56 BRAM18
(all of unpack_band's, not just the +40) for +1.9 K LUT, +2.6 K FF. Against a8972d8 (LUT dividers, BRAM ROMs): -5.5 K
LUT, -28 BRAM18, +14.9 K FF, +184 DSP. Binding the ROMs to LUT ROM without the cyclic split kept each 1,024-entry
table whole with 17 read ports, ~12 K LUT in csynth: the split is what makes it cheap.

## Card result before tiling (2026-11-24, vck, card 0000:c1:00.1, xclbin a7b573f, 300 MHz)
| | efield_CU (ours) | Geert |
|---|---|---|
| time per field solve, warm | **14.40 ms** (14.40-14.44 over 5 launches; first launch 24.6 ms) | **4.69 ms** (first 14.3 ms) |
| Ex / Ey vs field_solve_reference, noise rho | 1.64e-6 / 3.3e-7 rel_rms | within 1.6e-6 |
| Ex / Ey, placement-like rho | 2.0e-7 / 2.4e-7 | |
| kernel LUT, routed | 35.7 K (33.7 K was its FF count, misquoted until 2026-11-24) | 387 K |
| AIE tiles | 24 | 384 |

Log: `.claude/2_ARTIFACTS/efield_card/card_20261124_150723.log`; routed reports of this build in
`.claude/2_ARTIFACTS/efield_card/v2_split/` (kernel 35,735 LUT, 33,714 FF, 234 BRAM; LUT and FF were swapped here until 2026-11-25; WNS +0.030 ns at 300 MHz).

**Ours is 3.1x slower with 11.5x fewer LUTs and 16x fewer AIE tiles.**

## Where the 14.4 ms goes: write_band_to_DDR's scattered DDR writes, not the AIE (2026-11-24)
| build (a7b573f, card, 300 MHz) | time per solve |
|---|---|
| RTL co-simulation, instant loopback, idealized memory (`cosim_loop_nodd.tcl`) | 3.26 ms |
| card, `LOOPBACK=1` (`fft_loopback`, a free-running II=1 PL pass-through; no AIE) | **14.36 ms** (14.35-14.42, 6 launches) |
| card, real AIE (8 lanes, 24 tiles) | 14.40 ms |

Log: `.claude/2_ARTIFACTS/efield_card/card_loop_20261124.log` (its accuracy checks FAIL, as they must with no FFT; the
times are what it measures). **Taking the AIE out changes nothing, so the AIE lanes are not the bound.** The
extra ~11 ms over co-simulation is DDR, which co-simulation models as ideal memory.

The cause is visible in the HLS log. `read_band_from_DDR` gets a 2,048-beat burst per band (214-115, `gmem0`). `write_band_to_DDR`
gets **no burst at all**. It does the corner turn on the way out, so each output row receives the band's 32 floats
(two 64-byte beats) at a 4 KB stride: 65,536 lone single-beat writes per pass, 393,216 per solve. 14.4 ms over 6
passes is ~2.4 ms a pass, or ~36 ns (11 cycles) a write. Reads overlap them (send_pass and recv_pass run
concurrently), so the writes set the pace.

**So the AIE's own rate is still unmeasured.** The "18.8 us a frame per lane" above was the DDR bound divided among
the lanes, not the lane. The same caution now applies to Geert's 4.69 ms: his writes are also transposed (a 16x16 tile
or a 16 x 1024 reorder buffer), so his time may also be DDR.

### The lever: make the corner turn's writes contiguous
- **Tiled layout for the intermediates.** Store SCRATCH and A as 32x32 tiles, each 4 KB contiguous, tiles in
  row-major order. A band's transpose is then 32 whole tiles (64-beat bursts), and the next pass's band (a row of
  tiles) is one contiguous 2,048-beat read, as now. It costs an index change in `write_band_to_DDR` (nested loops so HLS
  infers the burst) and in `unpack_band`; no extra BRAM. It speeds **4 of 6 passes** (1, 2, 3, 5). Passes 4 and 6 write
  EX and EY in density_force_CU's layout and stay scattered, unless density_force_CU reads tiles. Estimate, not
  measured: ~2 x 2.4 + 4 x ~0.6 ≈ 7 ms, or ≈ 3.3 ms if EX/EY are tiled too.
- **Taller bands** (64 rows: 256-byte runs) double `rows_BRAM`/`band_BRAM` (~234 → ~470 BRAM) for a partial gain.
  The tiled layout is cheaper.

### What this means for more AIE tiles
More lanes buy nothing until the writes stream. After that, the PL path is one 512-bit beat a cycle each way
(3.26 ms for 6 passes), which already matches 8 lanes. Going past it needs **both** more lanes **and** a second
read/write port pair, and the DDR must sustain it: 2 x 19.2 GB/s per port pair at 300 MHz. Which DDR controllers the
platform gives field_DDR, and their real bandwidth, is the next thing to check. PL is not the constraint for 16
lanes: efield_CU is 35.7 K LUT / 234 BRAM. The lane-proportional part (dividers ~12 K LUT per 8 lanes, send/recv
logic, BRAM banks) would grow it to an estimated 50-70 K LUT. Against it: hpwl_gradient_CU ~103 K LUT (R24),
bin_density_CU ~101 K, out of the VC1902's ~900 K less the shell. AIE tiles are not the constraint either: Geert
places 96 lanes (384 tiles).

**Order of work:** (1) tiled intermediates, then re-time with LOOPBACK=1 and the real AIE. The gap between those two
times is the first real measurement of the AIE lanes. (2) Only if the AIE is then the bound: 16 lanes plus a second
port pair.

**PL budget (Mark, 2026-11-24):** the field solve may take **33% of the PL**, up to 50% if it later proves to be
the constraint. Today: 6.3% of LUTs, but **27.6% of BRAM** (full design; kernel 24%). So BRAM, not LUT, bounds a
wider efield_CU.

**Ex/Ey as tiles:** density_force_CU reads the field once, sequentially (`load_field`), into URAM. A tiled beat is
still 16 consecutive rows of one column, so only `load_field`'s address arithmetic changes *(from reading the code,
not built)*. The checks that read Ex/Ey (`efield_CU_test`, `efield_check`, `efield_card`) need un-tiling. Teaching
deck: [[EXPLAINER_45_field_ddr_20261124.md]].

**Open:** `MC_NOC0`'s sustained read+write bandwidth. *(Geert's bound: DDR, measured 2026-11-25; see "DDR traffic
alone".)*

<details><summary>Superseded 2026-11-24: the question as posed before the loopback card run</summary>

Per lane, ours moves 768 frames in 14.4 ms (18.8 us a frame); his moves ~85 frames a lane in 4.69 ms (55 us a frame,
over 8 passes x 1024 / 96 lanes).

**The open question is where our 14.4 ms goes.** The RTL alone, against an instant loopback in co-simulation, does
the whole 6-pass solve in 3.26 ms (`cosim_loop_nodd.tcl`, 3,257,163 ns simulated). That leaves ~11 ms to the AIE and
DDR, and we cannot yet say which. The earlier estimate of an AIE floor of 2.3 ms (8 lanes x cascade 3) is contradicted by 18.8 us a frame.
Next measurement: the `LOOPBACK=1` card build with a7b573f (PL + real DDR, no AIE). If it runs near 3.3 ms, the AIE
lanes are the limit and more lanes (16 = 48 tiles) is the lever; if near 14 ms, it is DDR (the per-column 64-byte writes
of write_band_to_DDR) and the lever is the write pattern.
</details>

## The card hang (2026-11-21..23), fixed in a7b573f
Every launch timed out with nothing written, with the AIE and with `fft_loopback` in its place alike. Each pass
was one DATAFLOW per band holding read, load, send, recv and write. In RTL co-simulation with a loopback on short FIFOs
(`pl/synth/efield_CU/cosim_loop.tcl`, b7922e0) the old structure never finished: 33 ms simulated and no progress, with the
detector off. Splitting the pass into `send_pass` (read/load/send per band) and `recv_pass` (recv/write per band),
coupled only through the AIE as Geert's mm2s/s2mm are, finishes in 3.26 ms simulated and on the card. The
co-simulation testbench that pre-fills from-AIE (`cosim.tcl`, f63cea4) passed the broken design, because it never makes
send and recv wait on each other. Notes for whoever repeats this:
- HLS's deadlock detector reports a false deadlock on `cosim_loop.tcl` at 3.621 us for both structures. It sees
  efield_CU only from outside, where recv waits while band 0 is still loading; use `cosim_loop_nodd.tcl` (detector off,
  reuses the synthesis) for the verdict.
- `qdma_axis` may only be a top-level port, so the loopback co-simulation builds with `-DEFIELD_PLAIN_BEAT`.

## Bottom line of the resource comparison
- His kernel is **~387 K LUT routed (431 K out-of-context synth), against efield_CU's 35.7 K routed**, ~11x.
- **~85 % of his LUTs come from three things, all cheap to fix:**

  | cause | LUT (OOC) | share |
  |---|---|---|
  | 96 float dividers, in LUTs (`fdiv ... no_dsp`) | 148 K | 34 % |
  | the DCT write's 16x16 transpose tile in registers, written at a variable 32-bit slot | 138 K | 32 % |
  | the IDCT write's reorder buffer in LUTRAM | 49 K | 11 % |

  Every one of them is replicated 6x, once per worker.
- The 12 m_axi ports are not the cause: ~1.1 K LUT each, 14 K in all.
- **The 96 lanes do not buy time.** His card launch is 4.69 ms. His PL compute floor is 0.56 ms (HLS latency, 8
  passes at 300 MHz), and his AIE floor ~0.3 ms. The remaining ~4 ms is most likely DDR: his DCT passes read and write
  one 64-byte beat at a 4 KB stride. ~88 MB moved per launch is 18.8 GB/s effective. Inferred, not measured.

## The two designs
| | efield_CU (ours) | Geert's `density_accelerator` (origin/geert a36dce8) |
|---|---|---|
| AIE | 8 lanes, Geert's DSPLib FFT lane (cascade 3), **128-bit PLIO** (2 cfloat a beat) | 96 lanes, same lane, 64-bit PLIO; 384 tiles |
| PL structure | **one** pass datapath, time-shared by all passes: read_band_from_DDR → unpack_band → send_band_to_AIE → recv_band_from_AIE → write_band_to_DDR, a DATAFLOW per 32-row band | **6 workers** in parallel, each 16 lanes, each with its own pre- (mm2s) and post-processing (s2mm) for every transform mode |
| passes | 6 (DCT, DCT, scaled IDCT, IDXST, scaled IDXST, IDCT) | 8: the same plus 2 for the potential (IDCT, IDCT), which the placer does not need |
| DDR | one 16 MB buffer, 4 regions, **2 m_axi ports** (read, write) | one 24 MB buffer, 6 regions, **12 m_axi ports** (6 read, 6 write) |
| row → column | reads a band of 32 rows as one 2,048-beat burst; corner-turns in **BRAM** (~235 tiles); writes one 512-bit beat a cycle | no corner turn on the read: each DDR word holds 16 columns' element n, so a worker streams 16 columns at once by reading **one beat per row at a 4 KB stride**. The transpose is on the write side: a 16x16 register tile (DCT) or a 16 x 1024 reorder buffer (IDCT) |
| spectral scaling (the divide) | **8 shared fdiv**, passes 3 and 5 take 2 cycles a beat | **16 fdiv per worker = 96**, II = 2 in every IDCT-type pass |
| clock | **300 MHz achieved, WNS +0.092 ns** on the kernel clock (we asked 250; v++ picked the platform's 300) | 300 MHz achieved (his link.cfg asks 225; v++ picked 300) |
| resources, kernel routed | **35.8 K LUT, 33.7 K FF, 96 DSP, 234 BRAM, 0 URAM** (card build with the real 8-lane AIE) | **387 K LUT, 448 K FF, 768 DSP, 237 BRAM, 0 URAM** |
| resources, full design routed | **56.8 K LUT, 65.5 K FF, 96 DSP, 266.5 BRAM, 24 AIE tiles; 13.0 % of slices** | 415 K LUT, 492 K FF, 768 DSP, 269 BRAM, 384 AIE tiles; 78.7 % of slices |
| build time on build02 | link + package ~1.5 h | AIE ~1 h, xo ~20 min, link ~6.5 h |
| card time per field solve | **14.40 ms** (first launch 24.6 ms) | **4.69 ms** (first launch 14.3 ms) |
| card accuracy vs field_solve_reference | Ex 1.64e-6, Ey 3.3e-7 rel_rms (noise rho) | Ex/Ey within 1.6e-6 (x0.25) |

## Where his LUTs go (Vivado OOC synth at 300 MHz, per-module)
Source: `pl/synth/geert_field/impl_check.tcl` + `impl_hier.tcl`, run on build02 `/pub/scratch/msears/geert_impl`.
Reports: `.claude/2_ARTIFACTS/geert_card/geert_util_hier.rpt`, `export_syn.rpt`. Totals: 430,922 LUT, 451,299 FF,
768 DSP, 474 BRAM, 0 URAM; routed in the card build: 386,979 LUT. One worker of six:

| block | LUT | FF | DSP | what it is |
|---|---|---|---|---|
| **mm2s IDCT pre-processing** | **29.1 K** | 35.0 K | 80 | |
| ↳ 16 x `fdiv_32ns_32ns_32_15_no_dsp` | **24.7 K** | 11.2 K | 0 | the field prep `coef * omega / (omega_u^2 + omega_v^2)`, one divider per lane, shared by the n and N-n values at II = 2. **1.54 K LUT each** |
| ↳ pipeline registers, control | 2.8 K | 23.8 K | 0 | |
| ↳ 32 fmul, 16 fmsub, 16 fmadd | 1.3 K | | 64 | the twiddle rotation and the numerator, on DSPs |
| **s2mm DCT post-processing** | **25.7 K** | 22.1 K | 32 | |
| ↳ write loop's own logic | **17.6 K** | 21.3 K | 0 | `ping/pong[lane].range(32*slot ...)`: 2 x 16 x 512-bit registers, each written at a run-time 32-bit slot, so every bit gets a write-enable mux |
| ↳ 2 x 16:1 mux, 512-bit | **5.1 K** | | | `mem[...] = pong[write_lane]`: reading a whole 512-bit word at a run-time lane |
| ↳ 16 fmul + 16 fmadd | 0.3 K | | 32 | the real part of the twiddle product |
| **s2mm IDCT post-processing** | **11.9 K** | 9.9 K | 16 | |
| ↳ `reordered[16][1024]` | **8.2 K LUTRAM** | 8.2 K | | partitioned complete x cyclic 16 = 256 banks of 64 words: each bank is too small for BRAM, so it goes to LUTRAM |
| ↳ pack/write loop | 2.9 K | | | |
| m_axi (2 per worker) | 2.3 K | | | |

Times 6: mm2s 179 K, s2mm 226 K (of which 49 K LUTRAM), m_axi 14 K, control ~1 K.

**For comparison, efield_CU** (routed alone, ef_v3r): 35.7 K LUT in all. Its 8 shared dividers are ~12 K of it
(16 → 8 dividers saved 11.0 K, REPORT_45_field_pl_20261119.md), and its corner turn lives in 384 RAMB18 instead of
registers.

## Why: three choices, each multiplied by six
1. **One divider per lane.** The spectral scaling needs a divide per element in 2 of 8 passes. He gives every lane
   of every worker its own `fdiv`, built in LUTs. That is 96 dividers, idle 6 passes out of 8. Ours shares 8 across
   8 lanes and takes 2 cycles a beat on the 2 scaling passes.
2. **Transposing in registers at a run-time position.** `ping[lane].range(32*slot+31, 32*slot) = ...` with `slot`
   known only at run time makes HLS build a decoder and mux for every bit of 16 x 2 x 512 bits. Reading
   `pong[write_lane]` adds a 512-bit 16:1 mux. In a BRAM bank per lane, as efield_CU's `band_BRAM` does, the same
   transpose costs almost no LUTs.
3. **Tiny partitions.** `reordered[16][1024]` cut into 256 banks of 64 words falls below the BRAM threshold, so it
   becomes 8 K LUTRAM per worker. 16 banks of 1024 (cyclic 16 on one dimension only, or a [16][64] x 16-float word
   layout) would map to BRAM.

The six-worker layout multiplies all three. It also needs 12 ports, and it reads DDR one 64-byte beat at a time,
which is likely what sets his 4.69 ms rather than his compute.

## What would shrink his kernel (for Geert; not tried here)
- Dividers: a shared pool (as ours), or `1/(omega_u^2 + omega_v^2)` as a reciprocal on DSPs. Removes ~120-148 K LUT.
- DCT write tile: per-lane BRAM banks indexed by slot, or a register tile written at a constant slot each cycle
  (rotate the data instead of the address). Removes most of ~138 K.
- `reordered`: 16 BRAM banks. Removes ~49 K LUTRAM for ~16-32 BRAM.
- Fewer workers: if his time is DDR-bound, 2 workers (32 lanes) may run as fast at a third of the logic. Needs a
  measurement first.

## Open
- **Second DDR port pair: decided 2026-11-24 by Mark, add it; no second pipeline** (keep the module small until the
  other modules are integrated). Built in aaab4a7. Keep it: the DDR probe (d4aa6e1) shows its traffic is faster
  than one pair's (1.96 vs 2.32 ms), with no cost from read alternation or NoC placement. aaab4a7's own slowdown on
  the card (3.64 vs 3.19 ms) is unexplained but superseded by 5a0f79a (2.68 ms).
- **0.72 ms of 5a0f79a's 2.68 ms is DDR and datapath not overlapping** (DDR alone 1.96, datapath alone 1.45).
  Not measured where; cycle counters in efield_CU (per-band DATAFLOW starts, AIE back-pressure) would show it.
  8820653's faster DDR settings (probe 1.69 ms) left the card at 2.69, so the gap is now ~1.0 ms over the DDR floor.
- Done 2026-11-25: one-loop write (a8972d8), DSP scaling (6ba4bc0), LUT-ROM tables (5a0f79a); card 2.68 ms.
- Done 2026-11-25: BRAM cuts, 243 -> 95 BRAM36 + 16 URAM, card 2.69 ms (see "BRAM cuts").

<details><summary>Superseded 2026-11-25</summary>

- **Whether to widen the PL path** (two beats a cycle, second DDR port pair, 16 lanes) toward ~1.6 ms: a BRAM cost
  against the 33% budget, and `MC_NOC0`'s sustained read+write bandwidth is unchecked. Mark's call.
- What bounds Geert's 4.69 ms (his own transposed writes, or his AIE lanes): not checked. Resolved: DDR, 4.31 of
  4.69 ms.
</details>

<details><summary>Superseded 2026-11-24 (resolved by the tiled card run)</summary>

- **Where our 14.4 ms goes** (RTL alone 3.26 ms): AIE lanes or DDR. Resolved: DDR writes; tiled, the card runs 3.19 ms.
- **His DDR-bound inference is weaker now:** his per-lane rate (55 us a frame) and ours (18.8 us) are both far
  slower than the PL alone sustains, so the AIE lane may bound both. Ours was not AIE-bound (see the tiled section).
</details>

<details><summary>Superseded 2026-11-24</summary>

- Our card run HANGS (2026-11-21): every launch timed out with nothing written; suspect efield_CU's band DATAFLOW.
  Resolved: see the section on the card hang.
- Our card run (TBD): time and accuracy. Resolved: see Card result.
- His DDR-bound inference: confirm with a profile, or by timing 1 vs 6 workers.
</details>

- The 2 potential passes: the placer does not use the potential. Dropping them saves 2 of his 8 passes.
