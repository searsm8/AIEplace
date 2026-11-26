# EXPLAINER #45: how the field solve moves data through DDR, and where density_force_CU fits (2026-11-24)

A slide-deck brief: one section per slide. Each slide has a **message** (the one thing to take away), a **visual**
(what to draw), and **notes** (what to say). Numbers are from the code at 844f9b0 and the card runs of 2026-11-24. Claims I
have not built or measured are marked *(estimate)* or *(from reading the code)*.

Sources: [[REPORT_45_field_compare_20261121.md]] (measurements), `pl/src/modules/efield_CU.hpp`,
`pl/src/modules/density_force_CU.hpp`, `pl/src/modules/bin_density_CU.hpp`.

---

## Slide 1: The answer first
**Message:** The field solve takes 14.4 ms on the card. ~11 ms of that is spent writing results to DDR one small
piece at a time. The AIE FFTs are not the bottleneck.

**Visual:** A single bar, 14.4 ms. A 3.3 ms segment is labeled "the logic's own pace". The remaining ~11 ms is
labeled "waiting on scattered DDR writes".

**Notes:** Everything that follows explains that bar: where the writes come from, why they are slow, and the fix. The
fix also involves density_force_CU, the module that reads our output.

---

## Slide 2: The units: matrix, beat, burst
**Message:** The PL moves data to and from DDR in 64-byte pieces called **beats**. Many consecutive beats fetched
with one request is a **burst**. Bursts are fast; lone beats are slow.

**Visual:** A strip of DDR as a row of boxes, each box one beat of 16 floats. Show one arrow fetching 2,048
consecutive boxes (a burst) against many separate arrows each fetching one box.

**Notes:**
- The field is a 1024 x 1024 grid of floats: 4 MB, or 65,536 beats.
- Our DDR port moves one beat per clock at 300 MHz. That is 19.2 GB/s, *if* the beats come in bursts.
- Every request has a fixed cost: the address goes out through the NoC to the DDR controller, which opens the right
  DDR page. A burst pays that cost once for hundreds of beats; a lone beat pays it every time.
- The card has one DDR4 memory for kernels: `MC_NOC0`, 12 GB, reached through the NoC (xclbin memory table). Every
  matrix below lives there.

---

## Slide 3: How the grid sits in DDR
**Message:** The grid is stored one column after another. A column of 1024 values is 64 consecutive beats, 4 KB.

**Visual:** The grid with column 0 highlighted. An arrow shows it unrolling into 64 consecutive beats in DDR, then
column 1's 64 beats, and so on.

**Notes:**
- bin_density_CU writes rho this way (`bin = col * 1024 + row`, 16 rows per beat). density_force_CU expects Ex and Ey
  the same way.
- efield_CU calls each of these runs a "row" of the matrix it transforms. Same data, same order; only the name differs.
  Below, "row" means one 4 KB run of 64 beats.
- `field_DDR` is one 16 MB buffer holding four such matrices: RHO (in), SCRATCH, EX and EY (out).

---

## Slide 4: What the field solve computes
**Message:** A 2D transform is done as a 1D transform of every row, then of every column. Each of efield_CU's 6 passes
transforms every row and writes the result **transposed**, so the next pass's rows are this pass's columns.

**Visual:** A grid with rows transformed (horizontal arrows), then flipped across the diagonal, then rows transformed
again. Next to it, the 6-pass table:

| pass | reads | transform | writes |
|---|---|---|---|
| 1 | RHO | DCT | SCRATCH |
| 2 | SCRATCH | DCT | A (parked in EY) |
| 3 | A, scaled for x | IDCT | SCRATCH |
| 4 | SCRATCH | IDXST | **EX** |
| 5 | A, scaled for y | IDXST | SCRATCH |
| 6 | SCRATCH | IDCT | **EY** |

**Notes:**
- Passes 1-2 take rho to its 2D spectrum A.
- Passes 3-4 turn A into Ex; passes 5-6 turn it into Ey.
- Transposing on every write means every pass can **read** whole rows, which are contiguous in DDR. The price is paid on
  the **write** side. That is the whole story of the next three slides.

---

## Slide 5: One pass, as hardware
**Message:** A pass works through the matrix in 32 bands of 32 rows. Two halves run at the same time:
**send_pass** reads a band and feeds the AIE; **recv_pass** takes the AIE's results and writes them out.

**Visual:** Two lanes of boxes.
- Top: `read_band_from_DDR` (DDR) → `unpack_band` (on-chip RAM, `rows_BRAM`) → `send_band_to_AIE` → 8 AIE FFT lanes.
- Bottom: 8 AIE FFT lanes → `recv_band_from_AIE` → on-chip RAM (`band_BRAM`) → `write_band_to_DDR` (DDR).

**Notes:**
- A band is 32 rows x 1024 = 128 KB, held on chip. Each AIE lane gets 4 of the band's rows as 4 FFT frames.
- The two halves are linked only through the AIE. That is the fix for the card hang (a7b573f): when they were one
  block, each waited on the other.
- Every step is built to take one beat per clock, 2,048 cycles per band. So the whole 6-pass solve should take
  6 x 32 x 2,048 cycles ≈ 3.3 ms, and co-simulation agrees: 3.26 ms.

---

## Slide 6: The read side is fast
**Message:** A band is 32 whole rows, i.e. 2,048 consecutive beats, so each band is read as one burst.

**Visual:** The DDR strip with one band's 2,048 beats highlighted as a single block and one arrow.

**Notes:**
- The HLS log confirms it: "burst reads of length 2048" were inferred on the read port.
- Reading 4 MB this way takes ~0.22 ms per pass.

---

## Slide 7: The write side: the corner turn
**Message:** A band's output is transposed. Its column `c` (32 values, 2 beats) becomes a slice of output row `c`,
and output rows are 4 KB apart. So each band writes **1,024 pairs of beats, each pair 4 KB from the next**.

**Visual:**
- Left: the 32 x 1024 band in `band_BRAM`, with one column highlighted (32 values tall).
- Right: the output matrix in DDR. That column lands as two beats inside output row `c`. The next column's two beats
  land 4 KB further on.
- Many short arrows fanning out.

**Notes:**
- Per pass that is 65,536 beats, every one a separate request: HLS found no burst in `write_band_to_DDR` (no 214-115 message
  for the write port).
- Over 6 passes, 393,216 lone writes.

---

## Slide 8: Why lone writes cost 11 ms
**Message:** Each lone write takes ~36 ns (11 clocks) instead of 3.3 ns (1 clock). Over 393,216 writes that is the
missing ~11 ms.

**Visual:** Two timing strips.
- Burst: beats back to back, one per clock.
- Lone writes: one beat, then a gap of ~10 clocks, and repeat.

Show the effective rates: 19.2 GB/s against ~1.8 GB/s.

**Notes:**
- 14.4 ms / 6 passes = 2.4 ms per pass, 65,536 writes per pass, so ~36 ns per write. The reads (~0.22 ms) overlap
  with the writes, so the writes set the pace.
- Co-simulation models DDR as an ideal memory with no per-request cost. That is why it said 3.26 ms and hid this.

---

## Slide 9: The experiment that proved it
**Message:** We took the AIE out and the time did not change.

**Visual:** The table:

| build | time per solve |
|---|---|
| co-simulation, ideal memory | 3.26 ms |
| card, AIE replaced by a PL pass-through (`LOOPBACK=1`) | **14.36 ms** |
| card, real AIE (8 lanes, 24 tiles) | 14.40 ms |

**Notes:**
- The pass-through returns each beat the cycle after it arrives, so it is far faster than any FFT. The card still took
  14.36 ms, so the time is in the PL-to-DDR path.
- Consequence: **we still have no measurement of the AIE lanes' own speed.** The "18.8 µs per frame" in the earlier
  report was the DDR limit spread across the lanes, not the lanes themselves.

---

## Slide 10: What density_force_CU does
**Message:** density_force_CU turns the field into a force on each cell. Each cell sums the field over the bins it
covers, weighted by how much of each bin it overlaps, and multiplies by λ.

**Visual:** One cell drawn over a 4 x 4 patch of bins, the overlap areas shaded, and an arrow to "force on this
cell". Next to it, the deposit from bin_density_CU with the arrows reversed.

**Notes:**
- It is the mirror image of bin_density_CU. The deposit *spreads* each cell's area into the bins it covers; the gather
  *collects* the field from those same bins.
- It runs once per axis: Ex gives the x force, Ey the y force. The forces stream on to COMBINE in
  iteration_update_CU.
- It is built and verified but not yet wired into `top.cpp`; there, the density force is still a host input today.

---

## Slide 11: How density_force_CU uses DDR
**Message:** density_force_CU reads the field from DDR **once, straight through**, into on-chip URAM. All the
cell-by-cell reads then go to URAM, never to DDR.

**Visual:** The iteration's field path, left to right:

`bin_density_CU` (deposit into URAM) → rho to DDR (one sequential sweep) → `efield_CU` (6 passes, DDR to DDR) →
Ex, Ey in DDR → `density_force_CU`: `load_field` sweeps Ex into URAM → gather x forces → sweeps Ey in → gather y forces
→ COMBINE.

Mark the URAM as **the same 64-bank URAM bin_density_CU uses for rho**, reused between deposits.

**Notes:**
- Cells sit anywhere on the grid, so their field reads jump around. Doing those from DDR would be lone reads, the same
  problem as slide 8 but worse. So the whole 4 MB field is copied in first: 65,536 beats, one per clock, ~0.22 ms.
- `load_field` places each beat by computing where it belongs: a beat is 16 consecutive rows of one column; it goes to
  bank column `col % 8`, two banks' worth per clock.
- So density_force_CU never cares about DDR *order* for its own speed. It only needs to know, for each beat, which
  column and which 16 rows it holds.

---

## Slide 12: The fix: store the in-between matrices as tiles
**Message:** Cut the grid into 32 x 32 tiles and store each tile as one contiguous 4 KB block. Then a band's
transposed output is 32 whole tiles, each written as **one 64-beat burst**, and the next pass's band is still one
2,048-beat read.

**Visual:**
- The grid divided into a 32 x 32 array of tiles; one band (a row of tiles) highlighted.
- Below: DDR with tiles stored one after another.
- The write: the band's transpose lands as one column of tiles, 32 blocks, each one arrow.

**Notes:**
- It works because a band is exactly 32 rows and a tile is 32 x 32: transposing a band turns it into whole tiles.
- The change is to addresses only: `write_band_to_DDR` (nested loops so HLS sees a 64-beat burst) and `unpack_band` (where each
  beat of a tile goes). No extra on-chip RAM.
- *(estimate)* Applied to SCRATCH and A only, passes 1, 2, 3 and 5 become fast. Passes 4 and 6 still write EX and EY
  scattered, because density_force_CU expects column order: ~2 x 2.4 + 4 x ~0.6 ≈ **7 ms**.

---

## Slide 13: Can density_force_CU read tiles? (the decision you asked about)
**Message:** *(from reading the code)* Yes, cheaply. In a tiled layout every beat is still 16 consecutive rows of one
column, which is exactly what `load_field` places. Only its computation of "which column, which 16 rows" changes.

**Visual:** One beat shown inside a tile: a vertical sliver, 16 rows tall, inside a single column. Beside it, the
same sliver in today's layout. Same shape, different address.

**Notes:**
- The beat still goes to the same URAM banks with the same two writes per clock, and the URAM layout the gather reads
  is unchanged. The gather itself does not change at all.
- With EX and EY tiled too, all 6 passes write in bursts. *(estimate)* The solve drops to the logic's own pace,
  **~3.3 ms**. That is also when the AIE speed finally becomes visible.
- What would make this wrong: another reader of Ex/Ey that expects column order. A grep of `pl/` and `host/sw_flat`
  finds only density_force_CU and the checks: `pl/test/efield_CU_test.cpp`, `host/sw_flat/test/efield_check.cpp` and
  `efield_card.cpp`. Each check would need an un-tiling step before comparing.
- Not built or tested: one `load_field` change plus its harness update.

---

## Slide 14: More AIE tiles within the PL budget
**Message:** Budget: the field solve may use 33% of the PL, up to 50% if it proves to be the constraint. LUTs are not
the issue; **BRAM and DDR bandwidth are**.

**Visual:** Three gauges at 33% budget, routed today (full design, a7b573f):
- LUT: 56.9 K of 900 K = 6.3%
- BRAM: 266.5 of 967 = 27.6% (kernel alone 234 = 24%)
- DSP: 96 of 1968 = 4.9%

Then an arrow: "16 lanes?"

**Notes:**
- **BRAM is already near the 33% line.** By my count (not from a per-module report), most of it is the two band
  buffers, each kept twice so one band loads while the previous one is sent (ping-pong).
- Their *size* is set by the band (32 rows), not by the lane count. But each lane gets its own banks, and a bank
  costs at least one BRAM18 however shallow it is. So more lanes means more, shallower banks and more BRAM.
- Sizing 16 lanes needs a synthesis run; some banks may belong in LUTRAM.
- **DDR:** at 3.3 ms the solve already moves one beat per clock in each direction, 2 x 19.2 GB/s. Going faster than
  that needs both more lanes **and** a second read/write port pair, *and* `MC_NOC0` must sustain the total.
  How many DDR controllers `MC_NOC0` interleaves, and so its real peak, is unchecked.
- **AIE tiles are not the limit:** we use 24 of 400; Geert's design places 384.

---

## Slide 15: Plan and open questions
**Message:** Fix the writes first, then measure the AIE, then decide on lanes.

**Visual:** A three-step ladder, each step with its expected time:
1. Tiled SCRATCH/A (~7 ms).
2. Tiled EX/EY plus the `load_field` change (~3.3 ms).
3. Measure the real AIE against the loopback. Only then: 16 lanes plus a second port pair.

**Notes, open items:**
- Tiled EX/EY means a change in density_force_CU's `load_field` (slide 13). It is cheap by my reading, but it touches a
  verified module, so it needs its harness re-run.
- What `MC_NOC0`'s sustained read+write bandwidth is. A DDR microbenchmark on the card answers it.
- Whether Geert's 4.69 ms is also write-bound: his writes are also transposed.
