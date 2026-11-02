# PLAN #45: `iteration_update_CU` DDR ports (2026-11-02)

**State.** One finding changes the job, and one prototype settles the main risk. Nothing here is in the CU yet.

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

## Work left, in order
1. **Write side prototype:** `write_pair` with `write_request` and `write_response` on one bundle. Not tested;
   writes also carry the response path.
2. **Sequential reads:** every array read in owned-beat order (segments, then fillers) moves into reader
   processes. COMBINE's `combine_stage` and STEP's constants, node, probe and gradient reads.
3. **The two out-of-order paths, the hard part:** `merge_stage` reads `next_grad` at op-chosen addresses (owned
   beats and borrowed blocks), and STEP writes `next_probe` the same way. On K=1 designs these are sequential. With
   chunks, a reader must walk the op list to issue requests. bigblue4: 16,714 of 315,960 beats are shared.
4. **Check:** tier 1, `check-iteration-update`, C-synth, then co-sim for deadlock: the STEP loop's op timing and FIFO
   depths can deadlock in RTL and not in C (noteToSelf).

## What would falsify this
`ddr_bandwidth` on the card showing a shared port well below a dedicated one, or `channel=` costing routed timing
at 250 MHz. Run: `BLOCK=16 BLOCKS=32 LIBRARY_PATH=/usr/lib/x86_64-linux-gnu vitis_hls -f cosim.tcl` in `pl/synth/port_pair/`.

Links: [[REPORT_45_update_traffic_20261102.md]], [[REPORT_45_hpwl_gradient_cycles_20261102.md]]
