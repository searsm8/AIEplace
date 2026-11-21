# HANDOFF #45: efield_CU vs Geert's field solve, approaches and resources (2026-11-21)

**State: Geert's side measured (card + per-module synthesis). Ours is built and routed (build02 `~/efield_card`,
kit 27a95e7, xclbin 2026-11-21 19:11). The card columns marked TBD fill in once it runs on vck (unreachable since
2026-11-21 afternoon). Run, from the shared home: `ssh vck 'cd ~/efield_card && bash pl/synth/efield_card/run_card.sh'`.**
Meow.

## Bottom line so far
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
| PL structure | **one** pass datapath, time-shared by all passes: read_band → load_band → send_band → recv_band → write_band, a DATAFLOW per 32-row band | **6 workers** in parallel, each 16 lanes, each with its own pre- (mm2s) and post-processing (s2mm) for every transform mode |
| passes | 6 (DCT, DCT, scaled IDCT, IDXST, scaled IDXST, IDCT) | 8: the same plus 2 for the potential (IDCT, IDCT), which the placer does not need |
| DDR | one 16 MB buffer, 4 regions, **2 m_axi ports** (read, write) | one 24 MB buffer, 6 regions, **12 m_axi ports** (6 read, 6 write) |
| row → column | reads a band of 32 rows as one 2,048-beat burst; corner-turns in **BRAM** (~235 tiles); writes one 512-bit beat a cycle | no corner turn on the read: each DDR word holds 16 columns' element n, so a worker streams 16 columns at once by reading **one beat per row at a 4 KB stride**. The transpose is on the write side: a 16x16 register tile (DCT) or a 16 x 1024 reorder buffer (IDCT) |
| spectral scaling (the divide) | **8 shared fdiv**, passes 3 and 5 take 2 cycles a beat | **16 fdiv per worker = 96**, II = 2 in every IDCT-type pass |
| clock | **300 MHz achieved, WNS +0.092 ns** on the kernel clock (we asked 250; v++ picked the platform's 300) | 300 MHz achieved (his link.cfg asks 225; v++ picked 300) |
| resources, kernel routed | **35.8 K LUT, 33.7 K FF, 96 DSP, 234 BRAM, 0 URAM** (card build with the real 8-lane AIE) | **387 K LUT, 448 K FF, 768 DSP, 237 BRAM, 0 URAM** |
| resources, full design routed | **56.8 K LUT, 65.5 K FF, 96 DSP, 266.5 BRAM, 24 AIE tiles; 13.0 % of slices** | 415 K LUT, 492 K FF, 768 DSP, 269 BRAM, 384 AIE tiles; 78.7 % of slices |
| build time on build02 | link + package ~1.5 h | AIE ~1 h, xo ~20 min, link ~6.5 h |
| card time per field solve | TBD | **4.69 ms** (first launch 14.3 ms) |
| card accuracy vs field_solve_reference | TBD | Ex/Ey within 1.6e-6 (x0.25) |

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
- **Our card run HANGS (2026-11-21):** every launch times out, and nothing is written to SCRATCH/EX/EY (pass 1
  stalls before its first band is written). Geert's xclbin passes on the same card before and after it. Ruled out:
  the AIE graph (aiesimulator on the compiled hw graph returns both frames on all 8 lanes at 128-bit PLIO), and the
  memory mapping (both ports on MC_NOC0). Suspect: efield_CU itself, never RTL co-simulated, with HLS 200-1614
  ("Cosimulation may deadlock ... dataflow_in_loop_bands") on its band DATAFLOW. Test in progress: `LOOPBACK=1`
  build (fft_loopback in place of the AIE) on the card; if that also hangs, the PL is at fault.
- **Our card run (TBD):** time per field solve and accuracy. Resources and clock are in (above; reports in
  `.claude/2_ARTIFACTS/efield_card/`). The XRT host build on vck is not yet exercised.
- His DDR-bound inference: confirm with a profile, or by timing 1 vs 6 workers.
- The 2 potential passes: the placer does not use the potential. Dropping them saves 2 of his 8 passes.
