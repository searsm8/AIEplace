# PLAN #45: `iteration_update_CU` DDR ports (2026-11-02)

**State.** One finding changes the job, and the 7-port prototype passes RTL at HLS timing. Nothing here is in the CU yet; Vivado has not run.

## Finding: the CU has no full-width bursts today
`pl/synth/iteration_update_CU/run_ii2.log` reports only two inferred bursts, both 64-bit `fused_ops`
(`merge_beats`, `step_beats`). **Every slot-array access is a single-beat transaction.** Addresses reach
`combine_beats` through a stream and `step_beats` advances `t` only on boundary ops, so HLS cannot prove them
sequential. `hpwl_gradient_CU` bursts its 512-bit streams because its load, drain and record loops are plain.

So the update's earlier "DDR floor" (8.2+ ms, now lower with 425 MB) assumed a rate the CU cannot reach as
built. How slow it is has not been measured. The plan is no longer only sharing ports: reads and writes must
become bursting processes, which the port sharing then builds on.

## Prototype: two arrays on one port (`pl/synth/port_pair/`)
`read_pair` streams x and y from one bundle in alternating `hls::burst_maxi` blocks, each array on its own
`channel=`, with requests issued two blocks ahead of the data in one II=1 loop. A lockstep consumer runs at II=2.

| block beats | array beats | cycles (RTL co-sim) | BRAM18 / LUT est. |
|---:|---:|---:|---|
| 64 | 1,024 | 2,508 | 30 / 17 K |
| 64 | 2,048 | 4,558 | same |
| 16 | 256 | 738 | 0 / 18 K |
| 16 | 512 | 1,248 | same |

C and RTL checksums match in all four. **Slope: 1.00 cycle per transfer at both sizes, so a shared port delivers
one x and one y every 2 cycles, exactly II=2.** Startup is 225-460 cycles. The co-sim memory has an ideal fixed
latency, so this shows the port logic keeps up, not what DDR sustains.

Decision: 16-beat blocks unless `ddr_bandwidth` says otherwise. No BRAM, same rate here.

## Port layout (unchanged from the proposal)
| port | COMBINE | STEP |
|---|---|---|
| P0 | chunks, owners, op lists | + slot table |
| P1 | `movable`, norms | same |
| P2 | R `next_grad_x` | R `cur_probe_x` |
| P3 | R `next_grad_y` | R `cur_probe_y` |
| P4 | R force x/y, W combined x/y | R `cur_node` x/y, W `next_node` x/y |
| P5 | R `cur_grad` x/y | R `cur_grad` x/y, W `next_probe` x/y |
| P6 | R `inv_precond` | R `slot_words`, W `inv_precond` |

## Prototype: all 7 ports (`pl/synth/update_ports/`, 2026-11-02)
The layout above with a stand-in for the math (XOR, no floats): one small reader or writer per array, on 7 bundles,
both calls, reads and writes at once, 3 segments that are not contiguous and not multiples of a block. **C and RTL
co-sim PASS in both calls: every written beat, nothing written outside the segments, and COMBINE leaves STEP's
outputs untouched. HLS clock estimate 1.825 ns, target 2.5.** Owned-beat order only; no op lists.

**The working form is the plain one:** a sequential loop per segment over a plain pointer, each array on its own
`channel=`. HLS infers all 13 bursts (`read_segment_loop`, `write_segment_loop`), as in `hpwl_gradient_CU`.

| | manual `burst_maxi` (best, `af2feaf`) | inferred bursts (`1da6807`) |
|---|---:|---:|
| RTL cycles, 654 beats, COMBINE / STEP | 1,950 / 2,069 | 2,258 / 2,377 |
| RTL cycles, 326 beats, COMBINE / STEP | 1,224 / 1,343 | 1,532 / 1,651 |
| slope, cycles per beat | 2.21 | **2.21** (target 2) |
| startup per call | ~500 | ~810 (3 segments) |
| clock est. | 4.661 ns | **1.825 ns** |
| LUT / FF est. | 125.5 K / 135 K | 117.7 K / 61.5 K |
| BRAM18 / DSP | 0 / 0 | 0 / 0 |

On bigblue4 (316 K beats) 300 more startup cycles do not matter.

**Vivado not run:** this box has no synthesis license for the VC1902 and the build server portal was closed. 1.825 ns
is an HLS estimate, and csynth estimates have missed before (`bin_density_CU`: met in csynth, 4.06 ns in Vivado).

What failed, so it is not retried:
- **Manual `burst_maxi`, request and data in one loop:** 4.66 ns at best. A running in-flight count made it 6.39 ns
  and hung in RTL at transaction 0 of 2 (900 s).
- **x and y in one buffer on one channel:** passed C, hung in RTL the same way (900 s). Cause not found.
- **One `burst_maxi` in two dataflow processes:** HLS rejects it (XFORM 203-711), so requests cannot be split off.
- **`movable` in a nested loop over a plain pointer:** no burst inferred, 4.3 cycles per beat for the whole
  pipeline. The per-segment function is what fixes it.

## Work left, in order
1. **Vivado on `pl/synth/update_ports/`:** copy `bin_density_CU/impl_check.tcl`, run on the build server from
   `/pub/scratch/msears/`. Real timing and LUTs decide whether this form goes into the CU.
2. **Sequential reads:** every array read in owned-beat order (segments, then fillers) moves into reader
   processes. COMBINE's `combine_stage` and STEP's constants, node, probe and gradient reads.
3. **The two out-of-order paths, the hard part:** `merge_stage` reads `next_grad` at op-chosen addresses (owned
   beats and borrowed blocks), and STEP writes `next_probe` the same way. On K=1 designs these are sequential. With
   chunks, addresses jump, so inferred bursts break there and these beats may stay single-beat. bigblue4: 16,714 of
   315,960 beats are shared. How much that costs is the open question.
4. **Check:** tier 1, `check-iteration-update`, C-synth, then co-sim for deadlock: the STEP loop's op timing and FIFO
   depths can deadlock in RTL and not in C (noteToSelf).

## What would falsify this
`ddr_bandwidth` on the card showing a shared port well below a dedicated one, or `channel=` costing routed timing
at 250 MHz. Run: `BLOCK=16 BLOCKS=32 LIBRARY_PATH=/usr/lib/x86_64-linux-gnu vitis_hls -f cosim.tcl` in `pl/synth/port_pair/`.

Links: [[REPORT_45_update_traffic_20261102.md]], [[REPORT_45_hpwl_gradient_cycles_20261102.md]]
