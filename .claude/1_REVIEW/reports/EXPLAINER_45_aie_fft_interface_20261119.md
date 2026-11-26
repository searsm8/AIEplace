# EXPLAINER #45: the PL ↔ AIE FFT interface for the field solve (2026-11-19)

For Mark to hand to Geert. It states what the PL field module (`pl/src/modules/efield_CU.hpp`) sends to
the AI Engine FFT and what it expects back. Every item was checked against code, not a README:
`vck5000/bring_up/dct_fft_aie/src/pl/modules/dct_transpose.hpp` (the verified legacy PL side),
`src/aie/DensityFFTGraph.h` (identical to `vck5000/aie/src/pl_algo/src/density_fft/DensityFFTGraph.h`),
`src/host/host.cpp`, and the new `efield_CU.hpp`. Anything that depends on Geert's graph is marked
**Q-n** and collected at the end.

## 1. What the AIE computes
Only a **forward complex FFT of 1024 points, unnormalized**, single precision:

  X[k] = Σ_{n=0}^{1023} x[n] · e^{−2πi·nk/1024},  k = 0 … 1023

The legacy graph is 8 instances of DSPLib `fft_ifft_dit_1ch_graph<cfloat, cfloat, 1024, FFT_NIFFT=1
(forward), TP_SHIFT=0, TP_CASC_LEN=1, TP_DYN_PT_SIZE=0, TP_WINDOW_VSIZE=1024, TP_API=0 (window)>`, one per
lane, each with one 128-bit input PLIO and one 128-bit output PLIO. All DCT / IDCT / IDXST pre- and
post-processing (reordering, twiddles, real part, sign flips, the spectral scaling) is on the PL.
Cascade length does not change the contract; it changes only the rate (§7).

## 2. One frame = one matrix row
A frame is one row of a 1024 × 1024 float matrix, 1024 complex points. What the PL puts in it depends on
the pass (n = point index, x = the row as stored, θ_n = π·n / 2048):

| transform | point n of the frame | imaginary part |
|---|---|---|
| DCT (forward) | x[s(n)], with s(n) = 2n for n < 512, 2047 − 2n otherwise (Makhoul's even/odd shuffle) | **0** |
| IDCT | c_n · x[n] · (cos θ_n − i sin θ_n), c_0 = ½, c_n = 1 otherwise | nonzero |
| IDXST | as IDCT, on the reversed row r[0] = x[0], r[n] = x[1024 − n] | nonzero |

The inverse transforms use the forward FFT on the conjugated input: the PL keeps only the real part of
the output, and Re(FFT(conj z)) = Re(IFFT_unnormalized(z)). So the AIE never runs an inverse FFT.

## 3. Beat packing
- 128-bit AXI4-Stream (`qdma_axis<128,0,0,0>` on the PL side, `plio_128_bits` on the AIE side), **two
  complex points per beat, 512 beats per frame**.
- Beat b carries points 2b and 2b + 1, IEEE-754 binary32, little-endian in the word:

  | bits | 31:0 | 63:32 | 95:64 | 127:96 |
  |---|---|---|---|---|
  | value | re[2b] | im[2b] | re[2b+1] | im[2b+1] |

  This is the in-memory order of `cfloat[1024]`, so the frame is the FFT's input buffer verbatim.
- TKEEP is all ones on every beat.
- **TLAST: the PL drives 0 on every beat**, exactly as the legacy kernel did (it never set it). Frame
  boundaries are by count only: 512 beats in, 512 beats out. The PL ignores TLAST on the return stream. **Q1.**

## 4. Lanes
- **8 lanes**, lane i = PL stream `fft_to_aie_i` → graph `fft_in_i` → FFT instance i → `fft_out_i` →
  `fft_from_aie_i`. Lanes are independent; no lane ever carries another lane's data.
- The PL works on **bands of 32 consecutive rows**. Row r of a band (r = 0 … 31) goes to lane r mod 8, and
  each lane gets its 4 rows of the band in increasing r. So over a pass of 1024 rows, lane i carries rows
  i, i + 8, i + 16, … (128 frames), in that order.
- The PL interleaves the lanes beat by beat: in one cycle it offers one beat on each of the 8 input streams.
  It does not need the lanes to stay in step; each lane is back-pressured on its own.

## 5. What comes back
- Per input frame, one output frame on the same lane, **in the same frame order**: X[0 … 1023] of §1,
  **natural order** (not bit-reversed), **unnormalized** (no 1/N, TP_SHIFT = 0), packed exactly as §3.
- The PL reads frame f of lane i as the transform of the f-th frame it sent on lane i. A dropped,
  duplicated or reordered frame or beat corrupts the field silently except through the tolerance check.

## 6. How many frames, and the run model
- One field solve = **6 passes × 1024 rows = 6,144 frames = 768 frames per lane**, every placement
  iteration. Pass order: DCT, DCT, IDCT, IDXST, IDXST, IDCT (forward 2D DCT, then Ex's and Ey's inverses).
  All six use the same forward FFT; the AIE cannot tell the passes apart.
- **Concurrency:** within a pass the PL sends and receives concurrently, as two independent processes.
  Its sender may run up to one band (4 frames per lane) plus the stream FIFOs ahead of its receiver, and it
  never waits for a frame's output before sending the next frame. It relies on AIE back-pressure (TREADY) to
  pace itself. This changed from the legacy kernel, which sent 8 frames and only then read them back. **Q2.**
- Between passes the PL drains completely (the next pass reads the previous pass's output from DDR), so
  the AIE sees a gap of a few thousand cycles every 128 frames per lane. Between iterations the gap is the rest
  of the placement iteration (milliseconds).
- **Graph control.** The legacy host called `graph.run(128)` (one frame per lane per graph iteration,
  128 per pass) before each kernel start. On the card under XRT 2.18, `xrt::graph` is refused
  (`open_graph_handle: Operation not supported`), so the 2026-11-02 runs let the graph start itself at load
  (`FFT_FREE_RUN=1`). For the placer the graph must therefore **run forever from load, one frame per lane per
  graph iteration, with no host call per pass or per iteration**, and keep its state frame to frame. **Q3.**

## 7. Rate
- The PL offers one beat per cycle per lane at 250 MHz: 512 cycles = **2.05 µs per frame**, 4 GB/s per lane.
- aiesimulator on 2026-11-02 measured the FFT tile itself at **4.68 µs per frame (cascade 1)** and
  **3.03 µs (cascade 3, Geert's)**, AIE clock not confirmed. Either way the AIE, not the stream, sets the
  pass time: 128 frames per lane × 4.68 µs = 0.60 ms per pass, **3.6 ms per iteration (cascade 1)**, 2.3 ms
  (cascade 3). The PL side alone is 0.26 ms per pass (§ the report). **Q4.**

## 8. Precision
The AIE FFT is cfloat (binary32), so the field cannot be bit-exact with the double-precision golden
(sw_flat `Placer::field_solve` uses sw_only's double FFT). The PL module is checked against the golden by
tolerance (rel_rms), with a software FFT standing in for the AIE: a double FFT stand-in measures the PL's own
error, a float FFT stand-in estimates what a single-precision AIE adds. Numbers are in the report.
DSPLib's float FFT error will not equal our float stand-in's (different radix and twiddle table), so the card
run is the final number. Denormals flush to zero on the AIE (2026-11-02 float test); the field's values are far
from the denormal range.

## 9. Open fact: only the first frame after a load is right (2026-11-02)
On both VCK5000s, with the legacy `dct_fft_aie` xclbin, the first 8 rows (one frame per lane) after an xclbin
load match the double golden; every later frame is wrong (rel_rms ≈ 1.4), for DCT and IDCT, repeatable after
every reload, and a second run without a reload has its first frame wrong too. The error follows frames since
load. Solving for the twiddle the output implies gives the exact value for frame 0, then an angle that drifts
by a fixed step per frame (k = 1023: 1023, 1015, 1007, 999, 991), with k = 0 and k = 512 unchanged. That
points at state inside the FFT changing frame to frame. aiesimulator is clean (~1e-7) on 8 frames, 1 lane and
lane 0 of 8. The obvious difference is that the card ran without `graph.init/run` (free-running). Cause not
found. This blocks any card run of the field solve. **Q5.**

## 10. Option, not built: two real rows in one complex FFT (all six passes)

> **Corrected 2026-11-19 (later the same day).** The text below says the inverse passes cannot pack. That holds only
> for the IDCT form efield_CU uses today (the real part of an FFT of a complex input). In Makhoul's other IDCT form
> the FFT input is Hermitian, V_k = e^{+iπk/2N}(X_k − i·X_{N−k}) with X_N = 0, so its inverse FFT is **real**; two
> rows then pack as V_a + i·V_b: row a comes out in the real part, row b in the imaginary part, then the usual
> unshuffle. IDXST is the same with its input reversal and odd-output sign flip. The inverse FFT comes from the
> forward one, ifft(V) = conj(fft(conj V))/N, so the AIE still runs only a forward FFT. Checked in double against
> the golden's definitions: `pl/src/modules/efield/check_real_fft_packing.py` (DCT, IDCT, IDXST packed two rows per
> FFT, and the DCT as one row in an N/2-point FFT; all ~1e-13). So **all six passes pack: 3,072 frames per
> iteration instead of 6,144 (−50 %)**, not 4,096. The inverse passes' pre-step needs X_k and X_{N−k} together,
> which the PL row buffer already holds. Meow.
The forward DCT frames have imaginary part 0, so half of every frame on passes 1 and 2 is wasted. Packing
row a in the real part and row b in the imaginary part, z[n] = x_a[s(n)] + i·x_b[s(n)], gives both
transforms from one FFT Z:

  X_a[k] = (Z[k] + conj Z[N−k]) / 2,  X_b[k] = (Z[k] − conj Z[N−k]) / (2i)   (Z[N] ≡ Z[0])

then DCT_a[k] = Re(e^{−iθ_k}·X_a[k]) as now.
- **Gain:** passes 1 and 2 need 512 frames each instead of 1024, so **4,096 frames per iteration instead of
  6,144 (−33 %)**; at cascade 1 that is ~1.2 ms of the ~3.6 ms.
- **What changes in the format:** the forward-pass frames carry real data in the imaginary half (no longer 0),
  and a frame carries two rows (rows 2j and 2j + 1 of the lane's sequence). The AIE side is unchanged (still
  a forward cfloat FFT). The PL post-processing needs Z[k] and Z[N−k] together, which arrive at opposite ends
  of a natural-order frame, so the PL must hold a whole output frame per lane before it can post-process
  (1024 cfloat = 8 KB per lane, double-buffered: ~16 BRAM36 for 8 lanes), and the DCT post-step grows from
  2 multiplies + 1 add per point to ~4 adds + 4 multiplies per pair of points. The inverse passes cannot use it
  (their input is complex), so they stay at 1024 frames each.
- Not built; for Mark and Geert to decide together (**Q6**).

## Questions for Geert
- **Q1 (TLAST).** The PL sends TLAST = 0 always and frames by count. Does your graph need TLAST at the end of
  each frame, or accept a continuous stream? Does it emit TLAST, and does it matter?
- **Q2 (buffering / back-pressure).** Is the FFT input (and output) double-buffered, so the PL can send frame
  f + 1 while frame f is computed and frame f − 1 is drained? The PL tolerates single buffering (it never waits
  for an output before sending), but the rate in §7 assumes double buffering.
- **Q3 (run model).** Can your graph run forever from load (no `graph.run` from the host), one frame per lane per
  iteration, 768 frames per lane per placement iteration, with gaps of milliseconds between bursts? If it needs
  `graph.run(n)`, how do we get graph control under XRT 2.18?
- **Q4 (rate).** What is your graph's measured time per 1024-point cfloat frame on the card, at which cascade
  length, and at which AIE clock? How many tiles do 8 lanes take?
- **Q5 (the first-frame failure).** Does your graph show the same "only the first frame after load is right"
  behaviour on the card? Does it reset any state (twiddle pointer, stage counter) per frame?
- **Q6 (two rows per FFT).** Is the § 10 option worth doing on your side? It needs nothing from the AIE but
  confirms the AIE FFT is the bottleneck.
- **Lane count.** The PL is built for 8 lanes; fewer lanes are a compile-time change on the PL side. If your
  graph has a different number of lanes, tell us.
