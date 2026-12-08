# REPORT #45 — HPWL (WA) gradient with the math on AIE tiles, the PL only moving data (2026-12-04)

Branch `claude/aie-hpwl-grad-38318e` (not pushed, not merged). Was `HANDOFF_45_aie_wa_group_20261120.md`; the
handoff text is kept below the line. Meow.

## Result
- **Correct:** the AIE path (PL pump + tile model) is bit-exact against the scalar model and matches sw_flat on
  mgc_fft_a, adaptec1 and bigblue4 (3 chunks) — gradient rel_rms <= 4.6e-6, HPWL bit-exact, 30-iteration
  trajectory HPWL |rel| <= 1.3e-6 (`cd host/sw_flat && make check-aie-gradient`; the bounds are asserted, ~8x the
  worst observed). The tile itself is bit-exact against the same model in x86sim and in aiesimulator.
- **Timing at 250 MHz: met in route 11** (WNS +0.006 ns, 0 failing), with post-route phys_opt on. Without it
  (route 10) one HLS m_axi -> URAM path misses by 1 ps. Route 9 (round robin) missed by 20 ps on 46 endpoints.
  **Route 10** (the gathered read enable from a register) misses by **1 ps on 1 endpoint** (WNS -0.001, TNS
  -0.001): `gmem3` m_axi read-valid -> `pos_URAM_5` EN_B, an HLS-generated AXI-to-URAM path, not the pump.
  225 endpoints within 0.1 ns.
  **Route 11 meets 250 MHz:** route 10's kernel and libadf relinked with post-route phys_opt
  (`LINK_EXTRA="--vivado.prop run.impl_1.STEPS.POST_ROUTE_PHYS_OPT_DESIGN.IS_ENABLED=true"`): **WNS +0.006,
  0 failing, WHS 0**, device image written after the phys_opt. Same resources and congestion as route 10. That
  option is one more than the float and R24 CU routes used.
- **Area vs the float CU (route 10):** 76.4 K LUT vs 140.8 K, **133 DSP vs 826**, URAM 256 in both,
  congestion 4-5 vs 6. vs R24n36: fewer LUT (76.4 K vs 102.8 K) and DSP (133 vs 288).
- **AIE:** 112 tiles (4 PLIOs x 28), columns 14-18, 23-27, 33-37, 41-46, rows 0-7. No overlap with field math
  (cols 0-11, rows 0-5) or gather math (cols 0-11, rows 6-7).
- **On the card: PASS on all three designs, bit-identical to the tile model** (section below).
- **Not done:** the throughput estimate from the net-degree histogram (how
  much the fixed rotation's head-of-line blocking costs on real designs).

## On the card (2026-12-08, vck c1:00.1, XRT 2.18)
The field session's combined xclbin (field math + this WA graph and kernel at af43960, run 8,
`/pub/scratch/msears/aie_card_1/build/combined_card/combined_card.xclbin`) loads unpatched once the 8 AIE streams are
separate kernel arguments (af43960: HLS had numbered the array ports 16, 20, ... 44 and XRT refused the xclbin).
`make card-aie-gradient XCLBIN=...` (c706ed7) runs check-aie-gradient with the gradient from the card, plus
[5] card == tile model bit for bit at iteration 30:

| design | [5] card vs model | [2] HPWL vs sw_flat | [1] rel_rms | [4] trajectory HPWL \|rel\| | ms a launch (one axis) |
|---|---|---|---|---|---|
| mgc_fft_a | 0 of 34,592 slots differ, both axes | bit-exact | 1.30e-6 | 3.3e-6 | 0.41 |
| adaptec1 | 0 of 228,800 | bit-exact | 4.62e-6 | 5.4e-7 | 2.06 |
| bigblue4 (3 chunks) | 0 of 2,616,832 | bit-exact | 3.81e-6 | 1.3e-6 | 15.7 |

All PASS, 62 launches each. sw_flat itself is not bit-identical between WSL and vck (fft_a's plain trajectory ends
at 1.256574e9 on WSL, 1.256567e9 on vck); the model-only run on vck gives the card's numbers exactly, so the
trajectory columns differ from the WSL table below for that reason, not the card's. Meow.

## Design
- **Tile** (`aie/wa_group/src/wa_group_kernel.cpp`): takes the PL's own record order (small-net blocks of <= 8
  beats, one large net per packet), regroups by a per-degree table, computes bbox, HPWL, exp, the four WA sums
  and the combiner, and echoes the packet's tag in the answer header. 286 cycles a pin-vector (aiesim).
- **Graph** (`aie/wa_group/src/graph_hw.cpp`): 4 x pktsplit/pktmerge of 28 tiles, 4 PLIOs in + 4 out, 128-bit,
  `--stacksize=4096` (the frames overrun the 1 KB default; x86sim does not model it).
- **PL pump** (`pl/src/modules/hpwl_gradient_aie_CU.hpp`), one DATAFLOW region:
  read_records -> gather_beats -> issue_loop -> 4 x plio_serializer -> AIE -> 4 x answer_receiver -> scatter_loop.
  Gather and scatter-add are `hpwl_gradient_CU`'s. Issue sends packets in a **fixed rotation** (PLIO 0..3, then
  the next tile, reset each chunk) and passes each packet's length to its PLIO's receiver on a small stream; the
  receiver queues answers per tile (TILE_QUEUE_ROWS = 72 at 28 tiles) and releases them in the same rotation,
  so the scatter gets rows in record order. The ring between issue and scatter bounds what is in flight.
- **libadf.a must be compiled for the card's platform** (and with the same `--stacksize`); the route kit
  (`pl/synth/hpwl_gradient_aie_CU/build_route.sh`) builds it with aiecompiler `--target=hw`.

## Timing, in order (build02, Vitis 2022.2, kernel clock 250 MHz = 4.0 ns)
"Kernel-only" = `impl_check.tcl`, the kernel placed and routed alone (2.5 ns HLS clock; read the achieved
post-route period against 4.0). "Route" = the full `v++ -l` link with the graph, same options as the float/R24 CU.

| run | what changed | result | LUT | FF | DSP | BRAM | URAM | cong. |
|---|---|---|---|---|---|---|---|---|
| route 6 | — | HLS scheduled one receiver for 16.7 h, 13 GB (256 partitioned ready bools) | | | | | | |
| route 7 | ready bits packed in words | 5.5-6.0 ns: serializer II=12, issue+scatter in one loop (13-16 levels) | | | | | | |
| route 8 | serializer II=1; issue / scatter split, credit stream | WNS -0.335, 3,002 failing | 73,193 | 80,343 | 133 | 101 | 256 | 5 |
| kernel-only | same as route 8 | 4.135 ns post-route | 74,010 | 80,371 | 133 | 202 | 256 | |
| kernel-only | + `style=frp` | 4.759 ns (worse, dropped) | | | | | | |
| kernel-only | round robin, 28-way counter mux in release | 4.78 ns | 81,954 | 89,889 | 133 | 392 | 256 | |
| kernel-only | release from a nonempty bit word + one-hot tile | **3.712 ns** | 77,783 | 83,516 | 133 | 392 | 256 | |
| route 9 | same (6b9434a) | **WNS -0.020, 46 failing**, TNS -0.309 | 76,568 | 83,402 | 133 | 196 | 256 | 4 |
| route 10 | gathered read enable from a flag register (5839286) | **WNS -0.001, 1 failing** (m_axi -> pos_URAM) | 76,421 | 83,452 | 133 | 196 | 256 | 5* |
| route 11 | route 10 + post-route phys_opt (link option only) | **WNS +0.006, 0 failing: met** | 76,421 | 83,452 | 133 | 196 | 256 | 5* |

\*Congestion is the worst row of Vivado's initial estimated congestion table. In route 10 that is long-direction
north (32x32, 1.58 % of tiles); global and short are 4 or below. In route 9 every direction was 16x16 or below.

- Route 8's failures: issue_loop (2,160 endpoints), answer_receiver_2/3 (~1,150 each), scatter_loop (580),
  load_pos_zero_grad (~380), fold_macro (~85). Route 9's: all start at `issue_pos` and end on the clock enable
  of the 1,050-bit `gathered` FIFO output register (11 levels) — the `issue_pos < num_beats` compare sat on that
  enable. Route 10 reads it from a register (`more_to_read`).
- **The round robin costs** 3.4-3.8 K LUT, ~3.1 K FF and 95 BRAM (routed) over the split (per-tile queues), and removes the
  credit loop, the freed stream, the reorder buffers' ready bitmaps and the cross-chunk cursor.
- Lessons: HLS schedule time explodes on many partitioned flags written under variable indexes (pack them); a
  stall decision that muxes 28 wide counters sets the clock (keep one bit per tile in a register); a wide FIFO's
  read enable must come from a flip-flop.

## Accuracy
| check | result |
|---|---|
| tile vs model, x86sim and aiesimulator | bit-exact (adaptec1 packets, 2 tiles, packet switching) |
| pump + model vs double golden (tier 1, `pl/test/hpwl_gradient_aie_CU_test`) | rel_rms <= 1.1e-6, HPWL bit-exact, bit-identical under another answer order (639 / 1,046 answers out of order) |
| vs sw_flat, iteration 30 (fft_a, adaptec1, bigblue4) | gradient rel_rms <= 4.6e-6, HPWL bit-exact |
| 30-iteration trajectory with the AIE gradient substituted | HPWL \|rel\| <= 1.3e-6 vs the CU-substituted control (bit-identical to sw_flat) |

The tile is not bit-equal to the float CU: its reciprocal is an integer seed + 3 Newton steps (<= 2 ULP of a
divide; AIE1's `aie::inv` cannot be matched off the array) and its sums run in a different order.

## AIE findings (AIE1)
- VFPMUL/VFPMAC take x only from ya/yd: chained fp ops serialise at ~1 op per 3-4 cycles; unrolling, `__restrict`
  and operand order barely help (probes `aie/wa_group/test/micro_pipe.cpp`).
- exp: the packed (value, slope) table with an ext_elem gather is the fastest found, 38 cycles a side; a
  table-free degree-5 polynomial is 63. R24 int32 is not faster than float on AIE1 (exp+sums 236 vs 126 bundles).
- AIE1 fpmac rounds twice; `aie::to_fixed` rounds to nearest in x86sim; upd_v's lane must be an immediate on hw;
  x86sim shares file-scope buffers between tiles (use kernel classes); packet ids behind a split are a
  compiler-chosen permutation (the tile echoes the tag, so the pump does not care).

## Reproduce
```bash
cd pl && make test                              # tier 1, includes hpwl_gradient_aie_CU_test
cd host/sw_flat && make check-aie-gradient      # fft_a, adaptec1, bigblue4 vs sw_flat + trajectories
# build02: route kit, detached (see the header of build_route.sh)
bash pl/synth/hpwl_gradient_aie_CU/build_route.sh <run_dir> 28 250000000
```
Run dirs: route 8 `/pub/scratch/msears/wa_route8_20261204_0100`, route 9 `.../wa_route9_20261204_2111`,
route 10 `.../wa_route10_20261204_2351`, route 11 `.../wa_route11_20261205_1632` (each has worst.txt, near.csv,
reports/; route 11's worst.txt was read from the pre-phys_opt checkpoint, its met numbers are from
`impl_1/*timing_summary_postroute_physopted.rpt`; build_route.sh now analyzes the phys_opt checkpoint when there is one).

---
*Handoff text as of 2026-12-01, kept for the record:*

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
