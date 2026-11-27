# PLAN #45 — density chain to 10 ms on bigblue4 (2026-11-26)

**Status: parked until the other parts are integrated (Mark, 11-26).** Nothing here is built or measured beyond the
card timings in [[REPORT_45_density_kernel_20261126.md]]. The numbers in the projection are estimates. Meow.

**Goal:** the density chain (deposit → field → gather x and y) in **≤ 10 ms per call on bigblue4**, grid 1024.
Today it takes 22.36 ms.

**Focus:** the deposit and the gather. The field takes 2.64 ms on every design, because it depends only on the grid,
so on large designs it is the small part.

## Where the time goes today (card, build 2, 250 MHz)

bigblue4: 5,054,762 slots, 74 slow (macro) slots.

| stage | time | slots per cycle | peak (lanes) | share of peak |
|---|---|---|---|---|
| deposit | 7.0 ms | 2.9 | 4 | ~72 % |
| gather, per axis (×2) | 6.36 ms | 3.2 | 4 | ~80 % |
| field | 2.64 ms | – | – | – |

- **Both stages are near their lane limit, not memory-bound.**
  - The deposit reads about 12 B per slot: x, y and the footprint index, about 9 GB/s.
  - DDR sustains 47–55 GB/s ([[REPORT_45_ddr_bandwidth_20261102.md]]).
  - So the cost is the time per slot divided by 4 lanes.
- **Each call has a fixed cost of about 1.8 ms.** On mgc_fft_a (61,568 slots) the deposit still takes 0.93 ms and
  each gather axis 0.46 ms. The work there is:
  - clearing and writing out the 4 MB rho map;
  - loading the 4 MB field into URAM, once per axis;
  - the launches.
- **The gather walks every slot twice**, once for x and once for y. Each pass does the same window and overlap
  setup; only the field it reads (Ex or Ey) differs.

The timing model behind the projection: **time ≈ fixed + slots / (lanes × efficiency × f_clk)**.

## Steps, in order

### 1. Measure before building

- **What:** add cycle counters to `density_CU_top`:
  - beats walked;
  - gather quads that needed a second pass (bank conflicts);
  - cycles the slow path stalls;
  - deposit stall cycles.

  Read them on the card with the 3 designs.
- **Why:** it says whether the missing 20–28 % is bank conflicts, the slow path or pipeline bubbles. That decides how
  much steps 2 and 3 can gain, and whether 8 lanes would lose more to conflicts.
- **Cost:** small. A handful of counters and one more output buffer.
- **Done means:** a table of cycles per cause per design, and their sum checked against the measured stage times.

### 2. Both axes in one gather pass

- **What:** walk each slot once. Set up its window once and multiply it against both Ex and Ey.
- **Gain:** gather 12.7 → ~6.5 ms on bigblue4. It also saves one field load and one launch per call.
- **Cost:** both fields must be in URAM at once.
  - It might be free, if a URAM word (72 bits) can hold an {Ex, Ey} pair in the existing banks. **Not checked:**
    read how HLS packs the 64 banks today.
  - Otherwise it costs about 128 more URAM. The device has 463, this xclbin uses 152, and `hpwl_gradient_CU`
    needs 256, so it does not fit with the full top as it stands.
- **Verification:** the gather is bit-exact per axis today and must stay bit-exact. `check-density-chain`, the gather
  co-sim bench and a card run.

### 3. From 4 to 8 lanes

- **Deposit:** 7.0 → ~4.0 ms. 8 deposit lanes are **on hold** by Mark's decision of 11-19 until the full top's
  bottlenecks are understood.
- **Gather, after step 2:** ~6.5 → ~3.4 ms.
- **Cost:**
  - Two lanes per bank port, so conflicts get worse. Step 1's counters tell how much.
  - LUT and routing, not DSP (DSP is not scarce). `density_CU_top` is already 188.6 K LUT at congestion level 5.
    The full top failed to close at 250 MHz (WNS −0.551 ns, [[HANDOFF_45_full_top_20261117.md]]).
  - Steps 2 and 3 together roughly double `density_CU_top`, toward ~350 K LUT.

### 4. Cut the DDR round trips between the two kernels

- **What:**
  - The deposit streams rho straight to the field kernel, instead of writing it to DDR for the field to read back.
  - The field streams Ex/Ey straight into the gather's banks, instead of the gather loading them from DDR.
- **Gain:** part of the ~1.8 ms fixed cost, about 0.5–1 ms.
- **Cost:** the one shared DDR buffer is what lets the two kernels run on their own clocks (250 and 300 MHz). A
  stream between them needs a clock crossing, or one clock for both: 250 MHz would slow the field by about 20 %.

## Projection, bigblue4 (ms, estimates)

| | deposit | field | gather (x + y) | total |
|---|---|---|---|---|
| today (measured) | 7.0 | 2.64 | 12.7 | 22.4 |
| + one x/y gather pass (2) | 7.0 | 2.64 | ~6.5 | ~16 |
| + 8 deposit lanes (3) | ~4.0 | 2.64 | ~6.5 | ~13 |
| + 8 gather lanes (3) | ~4.0 | 2.64 | ~3.4 | ~10 |
| + streaming between kernels (4) | | | | ~9–9.5 |

**10 ms needs all four steps.** The limit is then the whole design's area and routing budget, not this kernel. So
the decision belongs with the full-top floorplanning, which is why this plan waits for integration.

## Levers left out, unless Mark chooses them

- **Fillers:** if bigblue4 has its usual ~2.2 M cells, over half of the 5.05 M slots are fillers. Fewer, larger
  fillers would be a deliberate departure from XPlace (CLAUDE.md's list of divergences). It would need a quality
  A/B test vs XPlace before any hardware work.
- **A faster clock:** 300 MHz would gain only 1.2×. `density_CU_top` has +0.016 ns of slack at 250 MHz with
  congestion level 5, so it is unlikely to close.
- **Overlapping stages within an iteration:** not possible. The gather needs the field, the field needs rho, and the
  next deposit needs the positions updated from this iteration's forces.

## When we come back to this

1. Re-measure the chain inside the integrated design. The fixed costs and the clocks may differ there.
2. Do step 1 first: it is cheap and decides the rest.
3. Step 2 next, if the URAM packing check says the pair fits or the integrated design has the URAM to spare.
