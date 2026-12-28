# PLAN #45: what moves to the AIE, and in what order (2026-11-02)

**Move the DCT pre/post math and the spectral scaling to the AIE first, and keep force gather on the
PL. That frees about 85-115 DSP, which is not enough: force gather is the real cost, about 500 DSP
if it shares the deposit's overlap units. A second move is needed, and the best candidate is the WA
math, not the update math. Before any of this, the AIE has to be shown to load and run on the card,
because on the card (2026-11-02) only the first frame after a load comes back correct.**

Nothing in this plan has been built. Numbers marked *hand count* come from reading the code, at
about 1 DSP per float op (`iteration_update_CU`: 14 ops x 16 lanes = 224 DSP). None is a synthesis
result.

## The rule that decides what moves
A float op moved to the AIE costs no DSP, but every float that crosses the PL/AIE boundary costs a
stream. So a block is a good candidate when it does **many ops per float crossing**, or when its
data **already crosses** for another reason.

| block | DSP now | ops per float crossing | verdict |
|---|---|---|---|
| DCT pre/post | 56 (csynth 2026-09-09, `dct_transpose_pass`, 8 lanes; send 40, recv 16) | ~1, but the data already crosses to the FFT | **move first**: no new streams |
| spectral scaling | 0 built, ~30-60 (*hand count*) | ~1, same row stream if fused with the last forward pass | **move with it** |
| WA gradient math | 826 for the whole CU (routed) | high: a few floats in per pin, ~50 DSP of work per lane | **best second move** |
| force gather | 0 built, ~500 (*hand count*) | ~1-2: up to 32 field floats per cell | **stay on PL** |
| update math | 408 (csynth) | ~1-2, 13-18 DDR streams | **stay on PL** |

This reverses part of the order in the 2026-11-02 learning (DCT, gather, update, WA last). That
order ranked by risk to verified work. Ranking by stream cost puts gather and update last, because
their data volume is too high.

Force gather on the AIE fails on volume: bigblue4 has 5.05 M nodes, so at the ~3 ms assumed for a
gather it needs ~1.7 G cells/s x ~40 floats per cell = ~270 GB/s, or ~68 128-bit streams at 250 MHz
(4 GB/s each). That is my arithmetic. The VC1902's stream count has not been checked, but this is
unlikely to fit beside the FFT.

## DSP budget
| | DSP |
|---|---|
| chip | 1,968 |
| `hpwl_gradient_CU` + `bin_density_CU` + `iteration_update_CU` | 1,915 (summary.md; the 1,923 I quoted earlier predates the 11-02 cut) |
| **free** | **53** |
| field pre/post + spectral, if on PL | ~85-115 (56 measured, spectral a hand count) |
| force gather, sharing the 82-DSP overlap units of the 8 producers | ~500 |
| force gather, unshared | ~1,150 |
| **gap after moving the field math to the AIE** | **~450** |

Gather's ~500 is 8 lanes x (16 bins x 2 multiplies + 2 adder trees of 15), the 4x4 worst case at full
rate. Sharing works because scatter and gather never run together and compute the same overlaps.

Ways to close the ~450, to be chosen on measured numbers:
- **A. WA math to the AIE:** frees up to ~600 of 826. Largest gain, but it reworks the one CU that is
  bit-exact on the card, and its ~25-tile estimate is a hand count. Needs 16 streams each way at the
  current rate.
- **B. Gather at 4 lanes:** ~250 DSP, closes ~250 of the gap, about +3 ms per iteration on bigblue4.
- **C. Update math at II=4:** frees perhaps ~140 of the 282 left in the math, and DDR is already the
  likely limit there, so the cost may be small. Not synthesized.

B + C closes ~390 of the ~450 without touching the gradient, so **try B + C before A**. A remains the
fallback, and the better long-term answer if the iteration time matters more than the schedule.

## Open facts that can overturn this
1. **Does an AIE design run on the card? (blocker) Partly, tested 2026-11-02: the first frame is right, the rest are not.**
   `dct_fft_aie` loads on both VCK5000s and the stream path works, but no transform passes.
   - **Graph control is refused:** `xrt::graph` throws `open_graph_handle: Operation not supported`, even
     through `hw_context`, so the September fix in history.md does not hold on XRT 2.18. With
     `FFT_FREE_RUN=1` the host skips the graph, the graph starts by itself at load, and the kernel finishes.
   - **First 8 rows after a load match the double golden (rel_rms prints 0.000); every later batch is wrong**,
     rel_rms ~1.4. dct and idct both; identical on `c1:00.1` and `e1:00.1`, and repeatable after each reload.
     A second run without reloading has its first batch wrong too, so the error follows frames since load.
   - **It is not the PL input or a stream shift:** inverting the DCT recovers no input row, and no beat
     shift matches. Solving for the applied twiddle gives the exact value on batch 0, then an angle that
     moves steadily per frame (k=1023: 1023, 1015, 1007, 999, 991), with k=0 and k=512 unchanged.
     That looks like state inside the AIE FFT changing as it runs.
   - **Simulation does not reproduce it:** aiesimulator is ~1e-7 on all 8 frames, for 1 lane and for lane 0 of 8.
   - **Cause not found.** The obvious difference is that the card runs without `graph.init/run`, but
     that is a suspect only. Next: rebuild with a graph that needs no host control and compare.
   - **Pass time on the card: 2.76 ms** wall clock for one 1024-row pass (kernel at 300 MHz), so ~16.6 ms for
     6 passes, against 3.6 ms FFT-only in simulation. Includes launch overhead and this old
     send-then-receive PL; not yet broken down, but if it holds the field solve is the largest piece of an iteration.
2. **How fast is one FFT tile? Measured 2026-11-02 in aiesimulator** (one lane, 8 frames, PL at 250 MHz, random
   real input). The AIE clock in the simulation was not confirmed, so the card timer is the final number.

   | `FFT_CASC_LEN` | us per frame | tiles for 8 lanes | 6 passes of 1024 rows |
   |---|---|---|---|
   | 1 (current) | 4.68 | 8 | **3.6 ms** |
   | 2 | 4.70 | 16 | 3.6 ms (no gain) |
   | 3 (Geert's) | 3.03 | 24 | 2.3 ms |
   | 4 | 2.61 | 32 | 2.0 ms |

   The 128-bit stream alone needs 2.05 us per frame at 250 MHz (1.6 ms). So the FFT tile alone is not the limit. These are FFT-only figures: DDR, the transpose and the PL's send-then-receive order
   are not included.
3. **Does the AIE round like the PL? Partly answered.** On ~80 random normal triples, AIE vector `mul`, `add`
   and `mac` all matched x86 float bit for bit, and `mac` matched the two-rounding result, not a fused
   one. Denormals flush to zero (inputs and results). The sample was not chosen to separate fused from
   two-rounding as the co-sim set was, so run that set before any bit-exact move such as the WA math.

## Verification
The field path cannot be bit-exact, and that was already true: the AIE FFT is held to `rel_rms < 1e-3`
in `dct_fft_aie`. That bound is far looser than the project's ~1e-6 for float datapaths, and it comes
from a double-precision golden.
- Field math: tolerance against sw_flat `compute_electric_fields`, with the bound taken from the
  observed value, plus a trajectory check on adaptec1 and a chunked design at sw_emu.
- WA math, if it moves: bit-exact against the g++ CU, or a stated new tolerance; if the AIE cannot
  match rounding, that is a reason not to do A.

## Steps
1. **Card run:** done, fails after the first frame (open fact 1). Find the drift before steps 5-6.
2. **FFT rate:** done (open fact 2). Cascade 3 is the likely choice: 16 more tiles for 1.3 ms.
3. **AIE float test:** first pass done (open fact 3); the targeted vector set is still to do.
4. **C-synth the gather on the PL (WSL, ~1 day):** port `force_gather` to slot order, sharing
   overlaps, at 8 and 4 lanes. Replaces the ~500 and ~250 with real numbers.
5. **Move DCT pre/post + spectral:** add `aie/` at top level per the #45 layout, one pre and one post
   kernel per lane, with a tile count in the report. Verify as above.
6. **Close the gap:** B + C, then A only if they fall short. Decide on the numbers from 2-4.

Steps 1-3 decide whether the plan stands, and step 4 can run in parallel.

## Decisions for Mark
- **Rule change:** CLAUDE.md says the AIE does only the FFT. Step 5 reverses that.
- **Bit-exact exception:** the field solve is compared by tolerance, not bit for bit. Already implied
  by the AIE FFT, but never stated.
- **`origin/geert`:** still not merged, and it holds the only other AIE FFT graph (cascade 3).
