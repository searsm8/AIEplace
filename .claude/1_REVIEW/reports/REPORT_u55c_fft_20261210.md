# REPORT — fft_CU: a configurable streaming float FFT for the Alveo U55C (2026-12-10)

Branch `u55c` (from `pl_algo` 54b0f15). Thread: U55C second-target exploration, after
[[REPORT_45_u55c_vs_vck5000_20261210.md]] (on branch `claude/youthful-wilson-bec6cd`). No card runs; everything is
offline or synthesis.

## Headline
- `fft_CU<LOG2N>` (`pl/src/modules/fft_CU.hpp`) is a streaming complex float FFT, LOG2N = 8..12 at compile time.
  It takes one sample a cycle at II = 1 and uses radix-2² single-path DIF with a one-buffer bit-reverse reorder.
- **Correct for every N from 2^8 to 2^12** against a naive double DFT. The worst rel_rms is 1.25e-7 (N = 4096, random
  input), with a bound of 1e-6. Three code mutants each fail the harness [M].
- **U55C cost at 300 MHz** (`xcu55c-fsvh2892-2L-e`, Vitis HLS 2022.2 + Vivado synthesis): **80 / 104 / 128 DSP48E2**
  for N = 256 / 1024 / 4096, **0.9-1.4 % of 9,024**. Every loop is at II = 1, and the HLS clock estimate is 2.433 ns
  (~411 MHz) [M: csynth]. Place and route was **not run** (see Timing).
- The earlier per-lane estimate for N = 1024 was 70-130 DSP; the measurement is 104. Matching the VCK field solve's
  16 samples a cycle takes 16 cores: **1,664 DSP (18.4 %)** for the FFT alone [E: 16 × measured]. Add efield_CU's own
  pre/post (~0.6-0.8 K [E, earlier report]) and the total is **~25-27 %**. That is above the earlier 13-20 %, which
  counted 8 lanes, while the VCK's 8 lanes carry 2 samples a beat each.

## 1. Math and interface
**Convention: the same as the VCK's AIE FFT lane.** The reference is the stand-in `pl/test/efield_aie_standin.hpp`
and EXPLAINER_45_aie_fft_interface_20261119:
`X[k] = Σ_n x[n] e^{-j2πnk/N}`. It is a forward transform, **unnormalized** (efield_CU folds the 1/N into its
spectral scaling, as `forward_scale`), with **natural order** both in and out, on complex binary32. So efield_CU's
pre/post (the DCT/IDCT/IDXST twiddle and reorder around a forward complex FFT) can feed it unchanged. Only the
packing differs:

| | VCK AIE lane | fft_CU |
|---|---|---|
| sample | cfloat (re, im binary32) | `plalgo::fft::cfloat {float re, im}` |
| rate | 128-bit beat = **2 samples / cycle** | **1 sample / cycle** |
| framing | 512 beats a 1024-point frame, frames back to back | `num_frames × N` samples, frames back to back |

To drop fft_CU behind efield_CU, each lane needs either **two fft_CU taking alternate frames** (a lane has 4 frames per
band, so frames 0 and 2 go to one core, 1 and 3 to the other, with no sample shuffling) or a 2-parallel core.

**Algorithm (pseudocode, one stage s = 0..LOG2N-1, span D = N/2^(s+1)):**
```
for i in 0 .. F*N + D - 1:                 # F frames; D extra iterations drain
    x  = (i < F*N) ? in.read() : 0
    k  = i mod D;  b_phase = bit D of i
    if b_phase:  y = A[k] + x;  B[k] = x    # sum of the current block
    else:        y = A[k] - B[k]; A[k] = x  # diff of the previous block (read before write)
    if i >= D:   o = i - D
        even s with a partner:  if bits D and D/2 of o are set:  y *= -j       # free: (im, -re)
        odd s, D > 1:  q = (o >> log2 D) & 3,  e = {0,2,1,3}[q],  y *= W_{4D}^(e * (o mod D))
        out.write(y)
```
Radix-2 DIF needs `W_M^k` after each stage. The radix-2² split is `W_M^k = (−j)^{k div M/4} · W_M^{k mod M/4}`, moved
through the next butterfly. Only odd stages then need a real multiplier: 5 at N = 4096, 4 at 1024, 3 at 256. An odd
LOG2N leaves the last stage (D = 1) alone, with no rotation. The stages emit X in bit-reversed order.
`bitrev_reorder` reads and writes one N-word buffer each cycle at the same address: natural addressing on even frames
and bit-reversed on odd ones, so each frame reads in the order the previous one was written. That takes **N words**,
against 2N for ping-pong.

**One deliberate deviation from textbook SDF.** A textbook stage stores a−b in its delay line, so the write sits behind a
7-cycle float adder. At D = 1, 2 or 4 that is a loop-carried dependence shorter than the adder, and the loop cannot
hold II = 1. fft_CU stores the raw a and b instead and computes a−b on the way out. Every buffer write is a stream
input, so II = 1 holds at every D. It costs 2D words a stage instead of D: 2(N−1) complex words for the chain. The
same trick gives one complex adder a stage (2 fadd) instead of a butterfly's two (4 fadd).

**Twiddles.** `pl/src/modules/fft/gen_fft_twiddles.py` writes `fft_twiddles.hpp`: one ROM per M = 2^3..2^12 of
`W_M^i`, i < 3M/4, each part rounded once from double. The harness asserts every entry bit for bit.

**Runtime N (not built).** A runtime N' ≤ N_max means bypassing the first log2(N_max/N') stages and narrowing the
bit-reverse. The bypass muxes are cheap: ~64 LUT a stage, plus a mux tree on the reorder address [E]. But the radix-2²
pairing is counted from the first live stage, so an odd number of bypassed stages moves every twiddle multiplier one
stage over. So it is **nearly free only for N' = N_max/4^k** (for example 4096 → 1024 → 256). Arbitrary powers of two
need a multiplier after every stage, about 2× the DSP. Not built, as the brief asked, because it is not nearly free
in general.

## 2. Harness (tier 1): `pl/test/fft_CU_test.cpp`, in `HARNESSES`
For each N = 2^8..2^12: one call of five frames back to back (random uniform [−1,1]², impulse at 0, impulse at
n0 = 37, complex tone at k0 = 5N/16+3, real cosine at k1 = N/3), then a second call with one random frame. The second
call checks the state the static delay lines and reorder buffer carry across calls. The reference is a naive double
DFT of the float-rounded input, with exact angles (index product mod N).

Asserted, each one a non-zero exit: every twiddle ROM entry; rel_rms ≤ **1e-6** per frame; exactly F·N samples out
and the input drained. The bound sits 8× above the observed worst. A real indexing or twiddle bug is order 1: the
three mutants below give 26 failing frames of 30 each (all but the impulse-at-0 frames).

Observed [M, 2026-12-10, `make -C pl/test run-fft_CU_test`]:

| N | random | impulse0 | impulse_n0 | tone | cosine | random_2 |
|---|---|---|---|---|---|---|
| 256 | 1.02e-7 | 0 | 6.41e-8 | 5.77e-8 | 9.23e-8 | 1.03e-7 |
| 512 | 1.01e-7 | 0 | 6.06e-8 | 6.57e-8 | 8.52e-8 | 1.05e-7 |
| 1024 | 1.13e-7 | 0 | 7.43e-8 | 5.41e-8 | 1.01e-7 | 1.12e-7 |
| 2048 | 1.19e-7 | 0 | 7.66e-8 | 6.63e-8 | 9.36e-8 | 1.18e-7 |
| 4096 | 1.25e-7 | 0 | 7.37e-8 | 5.80e-8 | 1.02e-7 | 1.24e-7 |

The error grows roughly as √log2 N, as a float FFT should. For scale, the field solve's golden check bound is 2e-5.
Mutants, run by hand (not in the suite): swapping the e = {0,2,1,3} map to {0,1,2,3}, the wrong sign on −j, and
dropping the odd-frame bit-reverse in the reorder each give exit 1 [M]. The full `make -C pl/test test` passes: 9 of 9.

## 3. Synthesis for the U55C
`pl/synth/fft_CU/synth_check.tcl` (`LOG2N=<n> vitis_hls -f synth_check.tcl`, top `fft_CU_top.cpp`: AXI streams +
s_axilite `num_frames`). Part `xcu55c-fsvh2892-2L-e`, clock 3.333 ns (300 MHz), Vitis HLS 2022.2 on the local WSL
box. Reports are copied to `.claude/2_ARTIFACTS/u55c_fft_20261210/`.

| N | DSP48E2 | LUT (Vivado synth) | FF (Vivado synth) | BRAM36 tiles | URAM | II | HLS est. clock | latency, 1 frame [E] |
|---|---|---|---|---|---|---|---|---|
| 256 | **80** (0.89 %) | 9,758 (0.75 %) | 15,237 | 3 | 0 | 1, all 9 loops | 2.433 ns | 2N + ~120 cycles |
| 1024 | **104** (1.15 %) | 12,271 (0.94 %) | 18,825 | 10 | 0 | 1, all 11 loops | 2.433 ns | 2N + ~150 |
| 4096 | **128** (1.42 %) | 14,597 (1.12 %) | 22,488 | 28 | 2 | 1, all 13 loops | 2.433 ns | 2N + ~180 |

Basis: DSP, LUT, FF, BRAM and URAM come from Vivado synthesis (`export_design -flow impl`, the synthesis step).
csynth's own estimates have the same DSP and URAM, but more LUT (12.8 / 15.7 / 18.8 K) and FF (20.3 / 25.7 / 31.3 K),
and 38 BRAM18 at 4096. The II and pipeline depth come from csynth per loop. **Throughput: one sample a cycle across
frames.** A call of F frames takes (F+1)·N + ~pipeline-depth cycles, so N cycles of drain a call. Latency per frame:
about N−1 cycles for the stages' delay plus N for the reorder, plus the sum of the loops' pipeline depths (10 a
plain stage, 22 a twiddle stage).

**DSP matches the hand count exactly:** every stage is one complex add/sub, 2 fadd of 2 DSP each (HLS `full_dsp`,
7 cycles) = 4 DSP. Every twiddle stage adds 4 fmul (3 DSP) + 2 fadd = 16. 4·LOG2N + 16·(multipliers):
4·8+16·3 = 80, 4·10+16·4 = 104, 4·12+16·5 = 128.

**Timing: not closed.** The HLS estimate (2.433 ns, 0.9 ns uncertainty, all three N) is only an estimate. Vivado on
this box synthesizes for xcu55c but stops at `report_timing_summary` with "Cannot run timing on a non-timing device":
the local install has the part without timing data. So place and route and a real Fmax need `ssh build`, and
`ssh build` timed out on 2026-12-10 (the portal needs Mark's password). The design is narrow (no wide muxes, no
cross-SLR paths at one core), so 300 MHz is plausible [E], but that is unverified.

## 4. What a lanes-in-parallel version costs [E: N × the measured N = 1024 core, linear]
The VCK field solve moves **16 samples a cycle** (8 AIE lanes × 2 samples a 128-bit beat). Its datapath alone is
1.45 ms a solve at that rate [M, earlier report].

| cores of N = 1024 | samples/cycle | DSP | LUT | FF | BRAM36 | field-solve datapath |
|---|---|---|---|---|---|---|
| 1 | 1 | 104 (1.2 %) | 12.3 K | 18.8 K | 10 | — |
| 8 | 8 | 832 (9.2 %) | 98 K (7.5 %) | 151 K (5.8 %) | 80 (4.0 %) | ~2.9 ms (half the VCK rate) |
| **16** | **16** | **1,664 (18.4 %)** | **196 K (15 %)** | **301 K (11.5 %)** | **160 (7.9 %)** | **~1.45 ms (VCK parity)** |

Add efield_CU's pre/post and spectral math. That is 280 DSPFP32 on Versal, so ~0.6-0.8 K DSP48E2 [E, earlier report]
and **~2.3-2.5 K DSP (25-27 %) for the whole field solve at VCK parity**. The cost is affordable, but higher than the
earlier 13-20 %, which counted 8 lanes at one sample each. One SLR of the U55C holds 3,008 DSP, so 16 cores fit in
one SLR by DSP [E: 9,024 / 3].

Levers not taken, if DSP gets tight:
- fadd in fabric (`fadd` impl `fabric`): 0 DSP and ~400 LUT each [E]. That takes the butterflies to 0 DSP, and the
  N = 1024 core to 64 DSP.
- 3-multiply complex product (3 fmul + 3 fadd, twiddle sums precomputed in the ROM): 15 instead of 16 DSP a
  multiplier. Marginal.
- A 2-parallel (MDC) radix-2² core per lane in place of two cores: about the same arithmetic, half the delay memory.

## 5. Not done / next
- **Place and route at 300 MHz** on `ssh build` for N = 256, 1024, 4096: `cd pl/synth/fft_CU && LOG2N=10 vitis_hls -f
  synth_check.tcl`. It needs the portal open.
- RTL co-simulation (tier 3) of `fft_CU_top`: not run.
- The 2-cores-per-lane adapter behind efield_CU, and a field-solve gate against `field_solve_reference` with fft_CU as
  the FFT: not started. That is the next step toward a U55C field solve.

Files: [[fft_CU.hpp]], [[gen_fft_twiddles.py]], `fft_twiddles.hpp` (generated), [[fft_CU_test.cpp]],
`pl/synth/fft_CU/{fft_CU_top.cpp, synth_check.tcl}`. Meow.
