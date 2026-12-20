# REPORT #45 — density_CU_top routed in its full-design footprint (2026-12-08 .. 12-14)

**Result: S6 meets 250 MHz in the squeezed footprint.** All user timing constraints met after post-route phys_opt
(WNS 0.000, TNS 0, 0 of 699,335 endpoints failing), congestion level 5. The goal was WNS ≥ 0 **and** congestion ≤ 4:
timing is met, congestion is one level short. The bit-exact gates pass on the routed code (C and RTL co-sim).

Branch `claude/density-squeeze-2caff9`. Run dirs on build02: `/pub/scratch/msears/squeeze_s{1,4,5,6}`. S6 bitstream:
`squeeze_s6/pl/build/hw_bin_density/_x/link/vivado/vpl/prj/prj.runs/impl_1/top_wrapper.pdi` (not run on a card).

## 1. The footprint
Agreed with the AIE field solve session (C8) and placer_pl's try 10. Density gets:

| piece | regions | what is withheld |
|---|---|---|
| main | X0Y1:X3Y2 | — |
| | X1Y3 | — |
| | X2Y3 | block RAM (field mover's) |
| | X3Y3 | URAM (WA mover's) |
| | X4Y1:X4Y2 | — |

Sites: SLICE 40,304, DSP 756, RAMB36 324, URAM 156. Neighbours: field mover on X0..X3 Y4 + X0Y3, placer_pl in
X4Y3..Y4 + X5..X6, WA mover on X7..X9 + X5's URAM. Hook: `pl/synth/density_CU/squeeze/pblocks_squeeze.tcl` (a
pre-place_design Tcl, `PLACE_PRE=` in `route/build.sh`); the box is clipped to `pblock_dynamic_region` (HDPR-23).

## 2. Runs

| run | code | bank layout | WNS (ns) | TNS (ns) | failing | congestion |
|---|---|---|---|---|---|---|
| S1 | before this work | try 10's (column 5 split, 7 alone) | −0.132 | −494 | 7,109 | 6 |
| S4 | option 1 + option 2 (chain) | try 10's | −0.085 | −136 | – | 6 |
| S5 | option 1 + lane deadlock fix | try 10's | −0.151 | −287 | 4,133 | 6 |
| **S6** | **= S5 (source `1aa4c9b`)** | **whole columns** | **0.000** | **0** | **0** | **5** |

All at 250 MHz with post-route phys_opt. S6 came out of routing at −0.020 / −2.5 and phys_opt closed it, so the
margin is nil. S4's bitstream would hang on the card (§4). S6 kernel (routed): REG 223,113, LUT 176,593
(LUTAsMem 19,858), BRAM 94, URAM 136, DSP 429.

## 3. Options 1 and 2 (out-of-context Vivado, 4 ns)
- **Option 1, shared slot front end:** walk_reader feeds 4 `density_lane`s for both deposit and gather, then
  `gather_join` broadcasts each quad (706 bits) to the 8 bank columns.
- **Option 2, chained quad:** each column forwards the quad to the next instead of a broadcast. **Reverted** (§4).

| | LUT | FF | DSP | BRAM |
|---|---|---|---|---|
| S1 code | 205.7 K | 224.3 K | 506 | 126 |
| option 1 | 194.7 K | 210.0 K | 434 | 94 |
| option 1 + 2 | 193.4 K | 213.7 K | 434 | 94 |

## 4. Two RTL deadlocks that C simulation cannot see
C simulation runs the dataflow processes one after another, so neither shows there; RTL co-sim hangs.
- **Lane deadlock (fixed):** in gather mode a lane must write `cells_end()` *before* its slot loop. Each
  `bank_column` drains until every unit's `last` before it starts its gather pass; a lane that ends after the walk
  fills the quad FIFOs and stalls.
- **Chain deadlock (option 2, reverted):** a column forwards the quad early in its pipeline but writes its sum late, so
  a downstream column runs ahead; `gather_finish` reads the sums in column order and the stall-all pipelines lock.

| co-sim | version | result |
|---|---|---|
| cosim | option 1, no fix | hung |
| cosim2 | chain, no fix | hung |
| cosim3 | chain + fix | hung 7.5 h (its deposit co-sim passed) |
| cosim4 | option 1 + fix | **PASS, 0 of 512 forces differ** |

C gates on the S5/S6 source: `make -C pl test` pass; sw_flat check-density-force 44/44, check-density-chain 3/3,
check-bin-density 44/44.

## 5. Where S1's slices and congestion went
- **Slices, not LUTs, ran out.** Density took 37,578 of the box's 40,304 slices (93 %) at 64 % of their LUT sites:
  5.15 of 8 LUT sites and 6.49 of 16 FFs per slice. 132,663 FFs are fed from outside their slice, 104,053 with the
  LUT in front unused; 1,519 slices use no LUT. Control sets are 1.4 %. This is the placer spreading cells for
  routing, not a packing or control-set defect.
- **Congestion covers the whole box** (500–800 PIPs per switch tile, max 879). The hottest band is the Y1/Y2 boundary
  at INT X≈15–35, where the router's worst North/South/East windows sit (88–90 %).
- Tools (scratch, not in the repo): `chip_map.tcl` (slices), `chip_pips.tcl` (PIPs per tile; counts nets by
  `PARENT`, because `get_nets -hier` counts a net once per hierarchy level), `chip_plot.py`. Plots:
  `.claude/2_ARTIFACTS/s1_chip_20261209_{routing,packing}.png`.

## 6. Why S6 closed: whole bank columns
A bank is 2 URAM; a bank column (one `bank_column<c>` process, banks 8c..8c+7) is 16. The box has URAM only in X1
and X3: X1Y3 48, X1Y2 36, X1Y1 24, X3Y2 24, X3Y1 24. S5's layout split column 5 across X3Y2 and X3Y1 (both at
24/24) and left column 7 alone in X1Y1. S5's failing endpoints were led by columns 4 (514), 7 (365), the cell
FIFOs (~870), quad FIFOs 5..7 (~540) and column 5 (151). The only layout that keeps every column whole:

| region | bank columns | URAM used / sites |
|---|---|---|
| X1Y3 | 0 1 2 | 48 / 48 |
| X1Y2 | 3 4 | 32 / 36 |
| X1Y1 | 5 | 16 / 24 |
| X3Y1 | 6 | 16 / 24 |
| X3Y2 | 7 | 16 / 24 |

Hook: `squeeze/try_whole_cols.tcl`, checked before the run on S5's checkpoint with `squeeze/check_hook.tcl` (0 HDPR /
UTLZ violations). Column *order* does not matter with option 1: no wire runs column to column.

## 7. Open
- Congestion 5, not 4, and no timing margin. S5's single worst path was the map drain (`rho_URAM_11` → the drain's
  8:1 mux), which funnels all 64 banks into one stream; whole columns do not change that.
- Not run on a card. Next: a combined link with the AIE card kit (`pl/synth/combined_card/`, field + WA met at
  250 MHz, run 7), density added with `try_whole_cols.tcl`.
- `pl/src/top.cpp` still calls the old density path, not `density_CU`.

## 8. The full design in one link (2026-12-15 .. 12-16)
`pl/synth/full_card/` links update_CU, density_CU_top (S6 box), the field mover and the WA mover with the combined AIE
graph. Every Pblock holds its kernel's URAM, DSP and block RAM. `PLACE_ONLY=1` stops after placement with a checkpoint and
`congestion_placed.rpt` (runs in `/pub/scratch/msears/full_card_<n>/` on build02).

| run | change | post-place WNS | worst placer level | level-6 windows |
|---|---|---|---|---|
| 1 | full route, default placer | −0.503 | — | router gave up: global congestion 6 after 4 h 20 m |
| 2 | place only, default placer | −0.648 | 6 | density gather X0..X2 Y1..Y2; field mover send_bands X1..X4 Y3..Y4; blp + bank_column_2 X0..X2 Y3 |
| 3 | AltSpreadLogic_high | −0.848 | 6 | same three windows, same cells |
| 4 | density also gets X0Y3's slices (default placer; field mover keeps its RAMB/URAM) | −1.089 | 6 | density window grows into X0Y3 (to Y199); field mover window unchanged |

- The cells in the level-6 windows are always `density_region` itself, the `bank_column_*` gather passes and
  `gather_finish`, and on the field side `send_pass/dataflow_in_loop_send_bands` with NoC ports S05..S07. Not WA's URAM
  crossing update_CU, which was the first guess from run 1's router hotspots.
- X0Y3 adds only 1,168 slices (+2.9 %) and no DSP to density; X0Y1 has no slices and X0Y2 sits around the hard IP. No
  spare area is left next to density, and neither spreading nor the extra region lowered the level.
- So the demand is wiring inside the gather (`gather_join`'s 706-bit copy to each bank column, the columns' sums back to
  `gather_finish`) and inside send_bands, not cell density. The remaining levers are design changes: narrow the gather
  (2 lanes needs Mark), or rework send_bands. Meow.

### 8a. Quad relays per region (2026-12-17, ec00dc9)
`gather_join` now sends its 706-bit quad on 5 routes instead of 8: one to a `quad_relay<3>` that copies to columns 0..2,
one to a `quad_relay<2>` for columns 3..4, and columns 5..7 directly. The relay synthesizes to wires; the Pblock hook
(`squeeze/try_relays.tcl`) holds the FIFOs around each relay (`route_FIFO_0`, `x1y3_FIFO_0..2` in X1Y3; `route_FIFO_1`,
`x1y2_FIFO_0..1` in X1Y2). Bit-exact: C gates 44/44 (force, bin density) and 3/3 (chain); RTL co-sim gather 0 of 512
forces differ, deposit PASS, no stall.

| run | WNS | congestion | level-6 windows (density / field mover) |
|---|---|---|---|
| S7 density alone, routed (`squeeze_s7_relays2`) | 0.000, 0 failing, 3,643 under 0.1 ns | router level 5 | as S6 |
| full_card_6, place only | −1.088 (run 4: −1.089) | placer level 6 | 3 / 4 (run 4: 4 / 4) |

- The relays narrow density's hotspot (its north window no longer reaches X0Y3; global North drops to level 5) but add a
  level-6 short window at the bottom around bank column 7 and `gather_finish`.
- The field mover's send_bands now holds half of the level-6 windows by itself, so density alone cannot bring the full
  design to level 5. Meow.

### 8b. Field mover lane links and rho in tiles (2026-12-18, 9a536ae, ce250cd, 61f83ed)
Mark chose the 128-bit link (2026-12-18); 256 bits stays in reserve if the link later limits a pass.

**Before.** `route_beats` copied every 538-bit beat (512 data bits + word address + lane) to all 8 lanes' FIFOs, which
sit along the AIE shim from X0Y4 to X3Y4, and each lane kept 1 beat in 8: 547 output pins and 13,293 leaf loads on
one process. That is the field mover's 4 level-6 windows in full_card_6.

**Now.** `route_beats` writes a beat only to its owner lane's beat buffer (4 deep, placed beside it). One
`split_beats` per lane sends that beat across the lane link as 4 pieces, one a cycle: 4 floats + 9-bit word address
+ 2-bit piece index, about 139 bits. Piece c holds floats 4c..4c+3, written to sub-banks 2c and 2c+1 of both
parities. The lane takes a piece with `read_nb` whenever one is waiting during its 2,052-cycle band step, then a
`load_tail` loop takes any left; each piece carries its own address, so arrival time cannot change rows_BRAM.

**Why it keeps up.** A lane needs 256 beats = 1,024 link cycles a band step, under 2,052. In a tiled source the lanes
take turns 4 beats at a time (beats 4m..4m+3 belong to lane m % 8), so a lane gets 4 beats per 32 cycles and needs
16 link cycles for them. Column-order rho would send 128 beats in a row to one lane (pass 0 about 3.9x slower, about
+48 % per field solve), so `bin_density_CU`'s `drain_map` now writes rho in the same 32 x 32 tiles as the field's
other matrices, and both field kernels lost their column-order read path (`src_tiled`). `fixed_base_DDR` (input)
stays column order.

| check | result |
|---|---|
| pl tier-1 (`make -C pl test`) | 9/9; `efield_aie_CU` bit-identical to `efield_CU`; 2 planted lane-link bugs (piece float order, word address) each fail 8 checks |
| check-bin-density / check-density-force | 44/44 / 44/44 |
| check-density-chain | 3/3, mutants caught (incl. rho transposed) |
| check-efield / check-efield-aie | 3/3 / 3/3 |
| check-top-float (field off) / check-top-full-float (field on, 30 launches) | 5/5 bit-exact / 5/5 bit-exact, 3 mutants caught |
| mover RTL co-sim (`pl/synth/efield_aie_CU/cosim_loop.tcl`, new: loopback, word-for-word vs its C run) | PASS, 0 of 524,288 write beats differ; 446,161 cycles = 6 passes x 33 band steps x ~2,253 (floor 2,052): no pass-0 slowdown |
| density deposit RTL co-sim with the tiled drain (`VIEW=deposit`) | PASS, grid 64 and 32 bit-exact (bench grid 48 -> 32: tiles need multiples of 32) |

The mover bench needed three fixes before it said anything: cosim gives every pointer argument its own memory (the
C reference now does too); every source region holds distinct values (with -1 outside rho, later passes overwrote
pass 0 with -1, the write sentinel); and deadlock detection is off. The detector sees only the two top processes,
and in the load-only first band step both wait on each other while the mover's send side is busy inside: it stopped
the card-proven mover (ce250cd) at the same 4,404 ns. A real hang now shows as the 6 h timeout.

**full_card_7** (place only, Default placer, as full_card_6; field mover compiled from this tree, `FIELD_FROM_SOURCE=1`):

| | full_card_6 | full_card_7 |
|---|---|---|
| post-place WNS | -1.088 ns | -1.209 ns |
| placer level-6 windows | 7: field mover 4, density 3 | 8: field mover 1, density 6 (2 led by `slow_forces`), NoC AXI 1 |

The lane links did what they were for: the field mover leads 1 level-6 window, not 4. The design is still at
placer level 6, now density's: the gather columns (`density_region`, `bank_column_*`) and, new in the top list,
`slow_forces` in X0..X2 Y3 next to the mover. The one field window left (Global East, X16..X49 Y264..Y327) still names
`send_bands` at 29 %, i.e. its lanes and rows_BRAM along the shim. WNS is 0.12 ns worse; not yet looked at which path.

The field-math branch (`claude/aie-field-math-38c272`) was merged into this branch (ce250cd, Mark 2026-12-18) so
the mover and density change together. Meow.

### 8c. slow_forces reads its tiles from DDR (2026-12-19, 260ed20, 45ce39b)
**Why.** A checkpoint walk of full_card_7 (place only) found every one of density's 128 URAMs driving read data to
two processes outside the dataflow region: `drain_map` and `slow_forces`. `slow_forces` (11.5 K FF) sat in X2..X4 Y3,
so 128 URAM read buses crossed the die to reach it, and it led 2 of density's 6 level-6 windows.

**Change.** A slow slot's 4 x 4 field tile is now read from `field_DDR` (efield_CU's 32 x 32 tiles, the same floats
`load_field` copies into the banks), not from the 64 banks. A tile is one beat per column, lanes 4q..4q+3 with
q = tile_row % 4. A variable lane index made HLS keep the beat in a RAM (slow_tiles II 1 -> 12); picking the quarter
among 4 constant lanes keeps it in registers (II 4, four gmem0 reads per tile). HLS estimate 25.1 K LUT / 13.8 K FF /
19 DSP, was 21.5 K / 13.6 K / 37.

**Cost.** Slow tiles are at most 0.34 of the walk's quads (44 designs, worst MMS); estimated +25 % on that design's
gather, small elsewhere. An estimate, not measured on the card.

| check | result |
|---|---|
| pl tier-1 | 9/9 |
| check-density-force / check-density-chain / check-top-full-float | 44/44 / 3/3 / 5/5 bit-exact, mutants caught; a planted lane bug fails 96 checks |
| gather RTL co-sim (`VIEW=gather`, grid 64, 13 slow slots) | PASS, 0 of 512 forces differ, at II 12 and again at II 4 |

**full_card_8** (place only, as full_card_7, built from 260ed20; the II 4 change does not alter the wiring):

| | full_card_7 | full_card_8 |
|---|---|---|
| post-place WNS | -1.209 ns | -0.925 ns |
| placer level-6 windows | 8: density 6 (2 `slow_forces`), field 1, NoC 1 | 8: density 3, field mover 4, NoC/`bank_column_1` 1 |

`slow_forces` is gone from every window and density's level-6 windows halved; all three are now the one lower-left
window (PSS X0Y17 .. X34Y158, URAM 100 %) led by `density_region` (27-29 %) and the bank_column 3/4 gather. The area
slow_forces left (X14..X49 Y236..Y327) filled with the field mover's `send_bands` again (4 windows), so the total is
unchanged at 8. Still to do: the lower-left gather window and the mover along the shim. Meow.

### 8d. The gather in pairs (2026-12-19, f1fde35; Mark-authorized)
**Why.** The bank columns' gather and its relays were ~11 % each of the lower-left window in full_card_8. Mark had held
the cut to protect throughput; on 12-19 he chose a routed design first. The deposit keeps its 4 producers.

**Change.** `gather_join` now sends one pair of cells per cycle, lanes 0-1 and then lanes 2-3, so a 16-slot beat is 8
pairs, not 4 quads. A cell's 4 x 4 window reads each bank of the 8 x 8 at most once, so two cells never need more than
the URAM's 2 ports: lane k uses port k, with no conflict test and no second half-cycle. The copy sent to each bank
column is 354 bits, down from 706, and each column's running sum shrinks from 4 to 2 lanes. `gather_finish` places the
pair's two forces back in their slots and writes the beat after the 8th pair. Relay FIFO names are unchanged, so the
`try_relays.tcl` pblocks still apply.

**Cost.** The gather now takes at most 2x as long, one pair per cycle where it used to take one quad: bigblue4's 6.36 ms
per axis becomes at most 12.7 ms, so the chain goes from 22.4 ms to at most about 35 ms. This is an estimate. Quads that
used to conflict already took 2 cycles, so the real slowdown is less. Not yet measured on the card.

| check | result |
|---|---|
| pl tier-1 | 9/9 |
| check-density-force / check-density-chain / check-top-full-float | 44/44 / 3/3 / 5/5 bit-exact (bigblue3, bigblue4 included), mutants caught |
| planted lane swap in `gather_finish` | check-density-force fails it (200 FAIL lines) |
| RTL co-sim, `VIEW=gather` (grid 64, 13 slow slots) | PASS, 0 of 512 forces differ; 7169 cycles, the same as 4 lanes (45ce39b), because at grid 64 the 32 walked beats hide behind the rest of the kernel. It does not measure the slowdown on large designs |
| RTL co-sim, `VIEW=deposit` (grids 64 and 32) | PASS, 0 bins differ, excess exact |

**full_card_9** (place only, as full_card_8, built from f1fde35):

| | full_card_8 | full_card_9 |
|---|---|---|
| density_CU_top FF / LUT / BRAM | 224.3 K / 178.4 K / 98 | 187.8 K / 155.0 K / 88 |
| post-place WNS | -0.925 ns | -0.942 ns |
| placer level-6 windows | 8: density 3, field mover 4, NoC/`bank_column_1` 1 | 7: density 3, field mover 4 |

The cut freed 36.5 K FF and 23.4 K LUT, more than the ~31 K FF estimated. The NoC/`bank_column_1` window is gone, and
density's level-5 windows shrank (North Global's top edge moved from Y125 to Y111). Density's 3 level-6 windows did not
clear, though. They are still the one lower-left window (PSS X0Y17 .. X34Y158), now led by `density_region` itself
(42-55 %) and `bank_column_3`'s drain, with the gather no longer named. The field mover's 4 windows now sit higher,
along the top edge (Y277 .. Y332). WNS barely moved. Halving the gather's width did not move the lower-left window,
which points to the packing (URAM 100 % against the PS corner) and the drain rather than to the gather. That is an
inference from the placer's report, not a measured cause. Meow.

### 8e. Shift right one step (2026-12-20, 1180c23, 6c94ff1)

**Why.** Mark asked to spread density's bank columns away from the PS corner. Whole columns cannot move: a bank column is
16 URAM, URAM exists only in the X1 and X3 columns of density's box, and no free 16-URAM block lies outside it (density
136/156, field mover 16/34, WA mover 256/273). The free room in full_card_9 was slices, not URAM: every region X0..X7 had
92-100 % of its slice sites used, while X8Y1 had 34 % and X9Y1 0 %. So S8 shifts every kernel right one step instead:
density gains X4Y3..Y4, update_CU gives those up and takes X7's slices, and the WA mover's logic moves to X8..X9. X8..X9
have no DSP sites, so the first attempt failed the floorplan check (WA mover DSP 133 > 0). 6c94ff1 leaves X7's DSPs,
block RAM and URAM with the WA mover; update_CU's 281 DSPs fit in X5..X6 (656 there).

**full_card_10** (place only, Default placer, FIELD_FROM_SOURCE=1, built from 6c94ff1):

| | full_card_9 | full_card_10 |
|---|---|---|
| post-place WNS | -0.942 ns | -1.292 ns |
| placer windows, all levels | 18 | 11 |
| placer level-6 windows | 7: density 3 (lower-left, PSS X0Y17 .. X34Y158), field mover 4 (top edge) | 3: field mover 2 (top edge, X15..X60 Y268..Y332), density 1 (X10Y226 .. X44Y289) |

The lower-left window that 2-lane gather could not move dropped to level 5 (North Global X0Y17 .. X17Y123, West Long
X0Y17 .. X17Y103). Density has one new level-6 window higher up, across X1..X3 Y3 (its bank columns 0..2), led by
`density_region` (33 %), the NoC port S07 (14 %) and `density_lane_2` (7 %). The field mover's `send_bands` still leads
the top-edge windows, which now also take NoC ports S05/S11/S12. update_CU adds two level-5 windows near X7. WNS got 0.35 ns
worse, and its path was not examined. So spreading the logic into the empty right side helps the corner but does not reach
level 5 everywhere. The remaining level-6 windows sit on density's top-left bank columns and the field mover next to
its shim, where the NoC ports also land. Meow.
