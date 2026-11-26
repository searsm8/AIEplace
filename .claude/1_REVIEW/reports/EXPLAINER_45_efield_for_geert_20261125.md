# EXPLAINER #45: what we changed from Geert's field solve, and why (2026-11-25)

A short narrative for Mark to walk Geert through efield_CU. The numbers are in [[REPORT_45_efield_CU_final_20261125.md]].
All times are on the same VCK5000 at the same 300 MHz kernel clock. Meow.

## Where we started
Geert's `density_accelerator` (a36dce8) was the working reference.
- **Structure:** six PL workers of 16 lanes each, 96 AIE FFT lanes (384 tiles), and 12 DDR ports. Each worker has its
  own pre- and post-processing for every transform.
- **Speed and accuracy:** it solves the field in **4.69 ms** and matches `field_solve_reference`.
- **Size:** it is large, at 387 K LUT, 448 K FF and 768 DSP routed, which is 79% of the slices with the shell.
  efield_CU has to sit next to the HPWL-gradient and bin-density units, so that much space is not available.

We kept:
- his DSPLib FFT lane on the AIE;
- the transform sequence (DCT, DCT, scaled IDCT, IDXST, scaled IDXST, IDCT);
- his accuracy check against `field_solve_reference`.

## What we found in his design
- **Most of the LUTs come from three choices, each copied six times:**
  - 96 float dividers built in LUTs: 148 K LUT.
  - The DCT write's 16x16 transpose held in registers and written at a variable slot: 138 K.
  - The IDCT reorder buffer cut into banks too small for BRAM, so it lands in LUTRAM: 49 K.
- **The lanes don't buy time; DDR does the limiting.** His DDR traffic alone, with no AIE and no arithmetic, takes
  4.31 of his 4.69 ms. His 12 ports share the same memory controllers, so reads and writes barely overlap. Each DCT
  pass reads one 64-byte beat per row at a 4 KB stride.

## What we changed, in order
1. **One shared datapath instead of six workers** (a7b573f: 35.7 K LUT, 8 lanes, 24 tiles).
   - A single read → unpack → AIE → recv → write pipeline runs every pass in turn.
   - The row-to-column corner turn happens in BRAM banks, not registers.
   - The 8 dividers are shared by all lanes.
   - We skip the two potential passes, because the placer only needs the field.
   - Its first card run hung: one DATAFLOW per band held both the send and receive halves, and they deadlocked through
     the AIE. Splitting them into separate processes, as his mm2s / s2mm are, fixed it.
   - That build took 14.40 ms, almost all of it in scattered DDR writes.
2. **The field stored in DDR as 32x32 tiles** (7757f6b: **3.19 ms**).
   - A band's transpose becomes 32 whole 4 KB tiles, so every write is a 64-beat burst and every read one contiguous
     band.
   - The change is only index arithmetic, with no extra BRAM. This is the step that beat his time.
   - The density-force unit reads the tiled layout directly.
3. **A second DDR read and write port** (aaab4a7).
   - One port carries about 12 GB/s, while a beat a cycle needs 19.2 GB/s.
   - On its own this build ran slower (3.64 ms). Our DDR probe later showed that the two-port pattern itself is faster
     (1.96 vs 2.32 ms), so we kept it.
4. **The write as one loop** (a8972d8).
   - The old loop per 64-beat tile paid about 37 cycles each time, 1,024 times a pass, waiting for each write to be
     confirmed.
   - One loop with `hls::burst_maxi` now issues the requests and collects each confirmation 8 tiles later.
5. **Spectral scaling on DSPs** (6ba4bc0).
   - The divide in E = a·fs·w / (w_u² + w_v²) becomes a reciprocal: an integer-trick seed (0x7EF311C3 − bits(d))
     followed by three Newton steps, all on DSPs, 16 lanes a cycle.
   - It saves 7.4 K LUT for 184 DSPs and is within 2–3 ulp of a true divide. The field error is unchanged.
   - This is the same fix that would remove most of his 148 K LUT of dividers.
6. **Frequency tables in LUT ROM** (5a0f79a: **2.68 ms**, 32.6 K LUT, 280 DSP, 243 BRAM36).
   - Split 16 ways, each table bank had 64 entries but still used a whole BRAM18.
   - As 16 cyclic LUT-ROM banks they use no BRAM, saving 56 BRAM18 for 1.9 K LUT.
7. **BRAM cuts** (2b1750c..8820653: **2.69 ms**, 24.3 K LUT, 280 DSP, 95 BRAM36 + 16 URAM).
   - HLS builds a ping-pong buffer between two processes as one memory per half, and each small half took a whole
     BRAM18. Doing the ping-pong by hand inside one process halves that and removes ~12 K LUT of muxing.
   - The band buffer moved to URAM, the twiddle tables to LUT ROM, and the DDR ports keep fewer bursts in flight.
   - Speed is unchanged; the design now uses 10% of the user BRAM, down from 26%.

## Where both designs stand
| | Geert | efield_CU |
|---|---|---|
| time per solve | 4.69 ms (0.59 ms a pass, 8 passes) | **2.69 ms** (0.45 ms a pass, 6 passes) |
| DDR traffic alone | 4.31 ms | 1.96 ms |
| LUT / DSP / BRAM36 | 387 K / 768 / 237 | 24.3 K / 280 / 95 (+16 URAM) |
| AIE tiles | 384 | 24 |

- **What remains for us:** about 0.7 ms of our time is DDR and the datapath not running at the same time. It isn't
  the AIE or the port count.

## If Geert wants to shrink his design
(Not tried on his code.)
- **Dividers:** a shared pool, or the DSP reciprocal above. This removes ~120–148 K LUT.
- **DCT transpose:** BRAM banks per lane indexed by slot, instead of the register tile.
- **`reordered`:** 16 banks of 1,024 words, so it maps to BRAM. This removes ~49 K LUTRAM.
- **Memory access:** bursts or a tiled layout. These help his time more than lanes would, since his solve is DDR-bound.
