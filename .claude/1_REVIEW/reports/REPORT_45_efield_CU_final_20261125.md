# REPORT #45: efield_CU, the PL + AIE field solve, final state (2026-11-25)

**efield_CU (8820653) solves the field in 2.69 ms per solve on the VCK5000, against Geert's 4.69 ms, at the same
accuracy, with 16x fewer LUTs, 2.7x fewer DSPs, 2.5x fewer BRAM36 and 16x fewer AIE tiles.** (5a0f79a had the same
speed at 243 BRAM36; the four BRAM cuts of 2026-11-25 took it to 95 + 16 URAM.) Branch `claude/field-pl-eefc22` (worktree
`field-pl-eefc22`); not merged into pl_algo and not pushed. The working record, with every measurement and retraction,
is [[REPORT_45_field_compare_20261121.md]]; the narrative for Geert is [[EXPLAINER_45_efield_for_geert_20261125.md]].
Meow.

## Final numbers (vck, card 0000:c1:00.1, 300 MHz kernel clock, both designs)
| | efield_CU 8820653 | Geert a36dce8 |
|---|---|---|
| time per solve, warm | **2.69 ms** (2.681-2.722, 12 launches) | 4.69 ms |
| passes | 6 | 8 (+2 for the potential, unused by the placer) |
| DDR traffic alone (probe, no AIE, no arithmetic) | 1.96 ms | 4.31 ms |
| accuracy, Ex / Ey vs `field_solve_reference` | 1.65e-6 / 3.4e-7 (noise rho); 2.03e-7 / 2.57e-7 (placement-like) | within 1.6e-6 (noise) |
| kernel LUT / FF, routed | **24.3 K / 50.4 K** | 387 K / 448 K |
| DSP | 280 (DSPFP32) | 768 |
| BRAM36, routed | **95** (10% of the user budget; 5a0f79a: 243) | 237 |
| URAM | 16 | 0 |
| AIE | 8 FFT lanes, 24 tiles | 96 lanes, 384 tiles |
| m_axi ports | 4 (2 read, 2 write) | 12 |
| timing | routed WNS +0.029 ns at 300 MHz | met at 300 MHz |

Card log `.claude/2_ARTIFACTS/efield_card/v7_bram/`; routed reports on build02 `~/efield_card_v7/build/efield_card/hw/reports/link/imp/`.
Geert's figures: routed card build (resources), card run (time), DDR probe ce8540a.

## Revisions, in order
| commit | change | card ms | kernel LUT / FF / DSP / BRAM36 (basis) |
|---|---|---|---|
| Geert a36dce8 | reference: 6 workers x 16 lanes, 12 ports | 4.69 | 387 K / 448 K / 768 / 237 (routed) |
| a7b573f | first card-working efield_CU: one shared datapath, BRAM corner turn; send / recv split into separate processes (the old per-band DATAFLOW deadlocked) | 14.40 | 35.7 K / 33.7 K / 96 / 234 (routed) |
| 7757f6b | field stored in DDR as 32x32 tiles, so writes are 64-beat bursts (were 393 K lone beats a solve) | **3.19** | ~a7b573f (index arithmetic only; not extracted) |
| aaab4a7 | second DDR port pair: band halves on 2 read ports, alternate tiles on 2 write ports | 3.64 | +3.5 K / +3.3 K / 0 / +22 (OOC delta) |
| a8972d8 | write as one II=1 loop with `hls::burst_maxi`, responses 8 tiles late (was a loop per tile, ~37 cycles each) | not run alone | 40.7 K / 36.4 K / 96 / 257 (OOC) |
| 6ba4bc0 | spectral scaling on DSPs: `reciprocal_dsp` (seed + 3 Newton steps), 16 lanes a cycle, replacing 8 LUT dividers at half rate | not run alone | 33.3 K / 48.8 K / 280 / 271 (OOC) |
| 5a0f79a | omega / omega_sq ROMs as 16 cyclic LUT-ROM banks (were 64-entry BRAM18 banks) | **2.68** | 32.6 K / 50.5 K / 280 / 243 (routed) |
| 2b1750c | rows_BRAM ping-pong by hand in one process (`load_and_send`), band parity as the top address bit; HLS's PIPO had put each 256-word half alone in a BRAM18 | not run alone | csynth: 260 -> 132 BRAM18, -11.5 K LUT of PIPO muxing |
| 30065d1 | twiddle ROMs (load and recv side) in LUT ROM, even / odd banks | not run alone | csynth: -8 BRAM18, +2.7 K LUT |
| 3886b4c | band_BRAM -> band_URAM (16 URAM, one 4K-deep per ping-pong half) | 2.70 | 24.5 K / 50.5 K / 280 / 109 + 16 URAM (routed) |
| 8820653 | m_axi 8 read / 16 write bursts in flight, was 16 / 32 (read buffers 29 -> 15 BRAM18 a port) | **2.69** | 24.3 K / 50.4 K / 280 / 95 + 16 URAM (routed) |

The numbers in this table come from three different bases: routed, Vivado out-of-context (OOC) synthesis, and the
difference between two OOC runs. OOC BRAM is reported here as BRAM18 / 2. The csynth time with no DDR stalls fell from
2.34 ms (7757f6b) to 1.86 (a8972d8) to 1.45 (6ba4bc0 onward).

## What the measurements settled
- **The AIE is not the bound.** With the AIE replaced by a PL pass-through, the card time changed by 0.04 ms (7757f6b).
- **Both designs are DDR-bound.** Geert's DDR traffic alone takes 4.31 of his 4.69 ms. His 12 ports compete:
  reads and writes alone take 2.56 + 2.41 ms, and together 4.31 ms, so they barely overlap. The field solve's speed is
  set by its DDR access pattern, not by lane count.
- **The second port pair speeds up the DDR traffic:** 1.96 ms on two pairs against 2.32 on one (probe d4aa6e1).
  - A second read port adds 13%; a second write port adds nothing (1.82 vs 1.83 ms writes alone).
  - Taking the two read streams in turn (as `unpack_band` does) costs nothing compared with reading them independently.
  - v++ put rd0 and wr1 on the same NoC input; that also costs nothing.
- **The remaining 0.72 ms is DDR and the datapath not running at the same time.** DDR traffic alone takes 1.96 ms and
  the datapath alone 1.45 ms, so a perfect overlap would give 1.96 ms; the card gives 2.68. The one-pair build was 0.80
  ms over its own DDR time, so the port pair did not widen the gap.
- **The BRAM cuts cost no speed, and fewer bursts in flight bought none.** 3886b4c 2.69-2.71 ms, 8820653 2.68-2.72,
  against 2.68. The probe's two-pair DDR traffic got faster with 8 / 16 outstanding (1.69 vs 1.96 ms), but the
  kernel did not, so at 2.68 ms the kernel is not limited by its DDR traffic alone.
- **Accuracy of the DSP reciprocal:** worst 2 ulp for 1/d and 3 ulp for the scaled quotient, measured exhaustively over
  all 1,048,575 denominators. Mark accepted about 1 ulp; getting to 1 ulp or less needs a fused residual, which this
  does not do. The field error against the double-precision reference is unchanged.

## Verification
- **pl tier-1:** 8/8 pass, and the mutation script catches 8 of 8 deliberate bugs (the 8th: send reading the row half being loaded) (`pl/test/efield_mutants.sh`).
- **Exhaustive reciprocal check:** `efield_CU_test` [5] covers every denominator.
- **Card:** `efield_card` passes on every launch. It compares against the bit-level model and against `field_solve_reference`.
- **Both DDR probes** check their reads by XOR on every pass. probe2 also checks that the written buffer is identical
  on one and two port pairs, and a deliberately swapped write address makes that check fail.

## Corrections made along the way
- **Clock:** the 3.19 ms run was at 300 MHz, not 250. v++ picks 300 MHz whatever the build asks for.
- **"Stalls" framing retracted:** card time minus csynth time is not "DDR stalls", because DDR and the datapath run
  concurrently. The correct floor is the larger of the two times (see above).
- **Seed error:** the reciprocal seed's error is ±5.05%, not ~12%.
- **LUT / FF mislabel:** one earlier line reported an FF count as LUT.

## Open (none blocking)
- **Where the 0.72 ms of non-overlap goes.** It would need cycle counters in efield_CU, at the per-band DATAFLOW starts
  and on AIE back-pressure. Not measured.
- **Why aaab4a7 alone ran slower than 7757f6b** (3.64 vs 3.19 ms). It is not the DDR pattern of the two port pairs;
  5a0f79a supersedes it.
- **Routed slack is thinner:** WNS +0.029 ns (was +0.069). The merged `load_and_send` loop's stall signal fans out to
  17,401 loads (csynth). Watch it when efield_CU is placed next to the other CUs in top.cpp.
- **Integration:** `density_force_CU` already reads the tiled field layout. Wiring into `pl/src/top.cpp` and merging
  into pl_algo are not done here, by instruction.
