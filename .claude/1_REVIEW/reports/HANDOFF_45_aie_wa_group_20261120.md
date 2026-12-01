# HANDOFF #45 — WA gradient math on an AIE tile (`aie/wa_group`), 2026-11-20

*Draft report; the work is open. Goal (Mark, 11-20): relieve PL routing congestion in `hpwl_gradient_CU` by moving the WA math to the AIE, in float, with net-per-lane groups. Background: [[PLAN_45_aie_offload_20261102.md]], [[REPORT_45_hpwl_cu_congestion_20261110.md]]. Meow.*

## Where it stands
**Built and verified in simulation without the cycle-accurate simulator:** the tile kernel computes bbox, HPWL, LUT exp, the four sums and the combiner for 8 nets at a time, and **the x86 simulator output is bit-identical to a scalar float model** on a sample of adaptec1 (96 groups, 16 distinct degrees up to 77, 4,488 floats, worst 0 ULP). The model matches a double-precision golden at rel_rms 4e-7 (synthetic) and 7.6e-7 (adaptec1), HPWL exact.

**Cycle-accurate (11-20, later): bit-exact too, and slow.** `aiesimulator` output equals the model: 4,488 floats, worst 0 ULP (same 96-group adaptec1 sample). It runs on **build02** (`./remote_aiesim.sh`; the WSL box's node lock still fails, `ip link` still shows `…65:b9:e6` after `wsl --shutdown`). Two traps found on the way: (a) **the tile's stack is 1024 B and the frames sum to ~1056 B** (map file: kernel 896 + `lut_exp8` 96 + main 64), x86sim does not model it, and the overrun made every group wrong from group 0 (group 0 alone, with an early `return`, was right) -> `--stacksize=4096` in the Makefile, **the hw/v++ build needs the same flag**; (b) aiesimulator cannot load the ELF's map from the NFS home ("Invalid Map file, 2"), build under `/pub/scratch`.
**Cost, from the tile profile: 219,318 cycles for 96 groups = 465 pin-vectors = 471 cycles per pin-vector (8 pins).** `lut_exp8` is 148 cycles per call, 930 calls, **63 %**; the other 168 cycles per pin-vector are loops 1 to 3 plus the reciprocals. At 1.25 GHz (800 ps per cycle) one tile does ~21 M pins/s; the CU's 16 pins/beat at 250 MHz is 4,000 M pins/s -> **~190 tiles, about half of the VCK5000's 400. Not viable as written.** My earlier hand estimate (25 to 33) was off by 6x.
**Not done:** optimizing the tile (below), the PL side (gather / delay FIFO / scatter), the packer grouping, any card run, the build-server congestion stand-in (build02 is reachable, not yet tried), a hw (xclbin) build of the tile.

### Where the cycles go and what to try (not done)
- `lut_exp8` 148 cycles: 8 lanes x (index load + 2 table loads + 2 scratch stores) in a scalar loop, plus `aie::to_fixed` which calls a **software** float-to-int (`f32_to_i32_r_minMag`, 17 to 27 cycles x 98). Options: a packed (value, slope) table so one load per lane; or a vector polynomial exp (no table, no scalar loop; differs from the PL's LUT by the LUT's interpolation error, so that is Mark's call).
- 168 cycles per pin-vector outside exp for ~15 vector ops says the loops are not pipelining: check the loop schedule in the profile's per-loop counts.
- To reach ~25 tiles the tile must get to ~60 cycles per pin-vector, i.e. 8x. Unproven.

## Congestion attribution (step 1), from the 11-10 report
LUT by stage in the routed float CU (140.8 K): `wa_gradient` 53.7 K, `hpwl_CU` 35.9 K, `wa_sums` 32.6 K, 8 m_axi 8.7 K. So the AIE move takes out most of ~86 K LUT (B + C math, incl. the combiner) plus all 826 DSP. **But the report also says timing congestion 6 never moved under any fix because the URAM columns are full (256 URAM, 32 banks read or written per cycle): "structural, not a single bad path".** The gather and scatter, and so that wiring, stay in PL under this design. And the full top fails (WNS -0.551, 89 % of slices, each CU smeared along the hard-block columns, [[HANDOFF_45_full_top_20261117.md]]), so fabric area matters as much as the wiring.
**Not measured: congestion per stage.** The decisive cheap experiment needs no AIE: route the CU alone at 250 MHz with stages B and C replaced by pass-through stand-ins (as `update_ports` did), and read the congestion level and WNS. If it stays at 5 to 6, this project does not reach its goal. Needs the build server.

## What was built (`aie/wa_group/`)
- `src/wa_group_format.hpp` — the stream contract: config vector, LUT vectors, then per group a degree vector and d pin vectors (pin j of 8 nets, one net per lane); answer = d gradient vectors + 1 HPWL vector; degree 0 ends the call. Params travel in the stream (the early kernel hard-coded `inv_gamma` because VCK5000 has no RTP).
- `src/wa_group_model.hpp` — scalar float model, op for op in the kernel's order.
- `src/wa_group_kernel.cpp` — the tile: pass 1 buffers the group and takes elementwise max/min (so the early kernel's host presort of max/min is not needed; positions change every iteration), pass 2 LUT exps and sums, pass 3 combiner. Tile memory use: 3 arrays of 96 x 32 B = 9.2 KB + 1 KB LUT.
- `test/wa_group_model_test.cpp` (`make test`, asserts: model vs `golden::wa_gradient`, HPWL exact, reciprocal ULP, coverage of the table interior and the cutoff branch), `test/compare_streams.py` (ULP compare), `test/diff_groups.py` (debug).
- `make streams NETLIST=<file> GROUPS_N=96`, `make x86sim`; `make aiesim` waits on the license.

## Findings along the way
- **The early kernel's exp is not usable.** (1 + x/2^16)^(2^16) by 16 squarings: each squaring doubles fp32 rounding error (~0.4 % by my estimate, not measured). Replaced by the PL's LUT interpolation (`lut_exp_pair`), two scalar loads per lane.
- **`aie::to_fixed` rounds to nearest in the x86 simulator**, not truncating: a plain cast gave up to 110 K ULP errors in lanes whose fraction was above 0.5. Fixed with an explicit step-back (works under any rounding mode).
- **`aie::inv` cannot be matched off the array** (hardware seed): replaced by an integer seed (`0x7EF311C7 - bits`) plus 4 Newton steps from fp32 mul/sub only; **1 ULP of a true divide over B^2 in [1, 9216]**, and the model uses the same ops. The tile therefore does not equal the PL's `1.0f / x`; it is within 1 ULP of it, and the sums order differs anyway, so there is no bit-equality with the PL either way, only with the model.
- **Lane utilisation on adaptec1 is 99.9 %**: 240 padded lanes in 27,504 groups. Net-per-lane grouping by degree wastes almost nothing.
- Not yet covered: a degree-96 group (adaptec1's largest net is 77; the synthetic netlist stops at 40). Add one before trusting the 3 KB buffers.

## The card's AIE problem: what the symptom says, and a cheap test
From [[PLAN_45_aie_offload_20261102.md]]: the first 8-row batch after load is exact, every later batch wrong, "applied twiddle" index for k=1023 steps 1023, 1015, 1007, ... with k=0 and k=512 unchanged. **That signature is exactly a circular shift of the input frame by 8 f samples (f = frames since load):** a shift by m multiplies bin k by exp(-2 pi i k m / 1024), which leaves k=0 alone, leaves k=512 alone for even m, and moves k=1023 by one index per sample of shift (8 per frame here). 8 samples = 4 beats of 128 bit = 64 B per frame. I have not tested this; it is an inference from the reported numbers. It would mean a read or write pointer in the AIE's input buffer advancing by 64 B per frame (a DMA buffer descriptor and frame length disagreeing, or the PL's frame being 4 beats longer or shorter than the window), which a simulator fed from a file never shows. The earlier "no beat shift matches" check was a constant shift; this one is cumulative.
**Test on the card, ~minutes once a card is booked:** feed the existing `dct_fft_aie` design a real-valued ramp (sample n = n) as every row, run 3 batches, and read the output of frame f at bin 1: the shift per frame can be read straight off the phase. Then run the same PL with a pass-through AIE kernel to see whether the drift belongs to the FFT's window (iobuffer) interface or to the PL/AIE stream.
**Why `wa_group` helps here:** it is a pure stream kernel (no windows, no DMA buffer descriptors, no ping-pong), so if the drift is in the buffer path it would not appear. That makes it a good second AIE design to run on the card.

## Next, in order
1. ~~license / tunnel~~ done: use `ssh build02` (license works there; `./remote_aiesim.sh`).
2. ~~aiesim bit-exact + cycles~~ done above: 471 cycles per pin-vector, ~190 tiles. Next: cut `lut_exp8` and the loop overhead, re-measure.
3. Stand-in experiment for congestion (above) on the build server.
4. If both look good: PL pump (DDR -> gather -> stream, delay FIFO, scatter) with sw_emu bit-exactness vs the model; packer group assignment (bank conflicts, hazard distance); sw_flat sums switch.
5. Card: ramp test above, then `wa_group` through a PL pump.

## Update 2026-12-01 (session aie-hpwl-grad, branch claude/aie-hpwl-grad-38318e)
**Done and verified:**
- Tile takes the PL's own record order (small blocks of <=8 beats, one large net per packet, counts beat after the body; contract `pl/src/format/wa_group_format.hpp`), regroups by a per-degree table. Exp: packed (value, slope) table, floor by the 2^23 magic (no software float->int), one fpselect16, fpmac. Model == floor rule on 1M indices.
- Bit-exact vs model in x86sim AND aiesimulator (300 adaptec1 packets, 2 tiles, packet switching). AIE1 fpmac is two-rounding (confirmed).
- PL pump `pl/src/modules/hpwl_gradient_aie_CU.hpp` (gather/scatter as the CU, 4 PLIOs, reorder buffers so scatter keeps record order). Tier 1 `pl/test/hpwl_gradient_aie_CU_test` (threads + model answering out of order): synthetic, fft_a, adaptec1, bigblue4 (3 chunks) PASS, rel_rms <= 1.1e-6 vs double golden, HPWL bit-exact, bit-identical under another answer order.
**Cycles (aiesim, before the __restrict/udiv fix):** ~348 cycles per small-block pin-vector (pass B 154 bundles, C 48, per-group 190, software udiv 60/pv). Root cause found with a micro probe (`test/micro_pipe.cpp`, `test/micro_pipe.sh`): AIE1 VFPMUL/VFPMAC take x only from ya/yd, so chained fp ops serialise at ~1 op per 3-4 cycles; unrolling/pipelining hints do not help. Floor for ~45 fp ops/pv is ~150 cycles. A re-measure of the __restrict + table version was launched (remote_aiesim.sh) but not read.
**Not done:** pump csynth (II=1 fix for the round-robin state applied, run launched, not read); graph with 4 PLIOs x K tiles + AIE region claim (C8 holds cols 0-7 rows 0-5); sw_flat float comparison + 30-iteration trajectory (plan: model on test/record_stream_check.cpp; device_loop.hpp is still a skeleton, so the trajectory needs a gradient hook in Placer); routing at 250 MHz; card run; final REPORT.
**Tools:** `remote_compile.sh` (4 min, loop body sizes from the listing + chess "pipelining has not succeeded" warnings in Work/aie/<tile>/<tile>.log), `remote_aiesim.sh` (per-run scratch dir), `test/hot_pcs.py`, `test/loop_bundles.py`. Meow.
