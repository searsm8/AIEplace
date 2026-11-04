# PLAN #45: `iteration_update_CU` DDR ports (2026-11-02)

**State.** One finding changes the job, and the 7-port prototype passes RTL and fits 250 MHz in Vivado synthesis, not yet routed. The CU now bursts all sequential reads and writes, and **passes RTL co-sim bit for bit in both calls** (2026-11-04).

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

**Vivado synthesis, out of context (`impl_check.tcl`, build server, 16-beat blocks, HLS target 2.5 ns):**

| | HLS estimate | Vivado post-synth |
|---|---:|---:|
| period | 1.825 ns | **3.596 ns** (WNS -1.096 at 2.5) |
| LUT | 117.7 K | **31.4 K** |
| FF | 61.5 K | **36.8 K** |
| BRAM | 0 | **95 tiles** (91 RAMB36 + 8 RAMB18), 9.8% of the part |

**3.596 ns fits the 4 ns link clock (`KERNEL_FREQ_HZ` 250 MHz), with 0.40 ns left before routing.** It misses 2.5 ns,
which is only the HLS over-constraint. No route was run, and routed `hpwl_gradient_CU` closes 250 MHz with 0.000 ns.

The worst paths are all inside HLS's generated `gmem5` AXI adapter (`wreq_burst_conv` to `store_unit_N/beat_nvalid`,
14-16 logic levels), not our loops, so editing the readers will not move them. The 95 tiles were invisible to csynth,
which reported 0. Where they sit per adapter was not broken down; that decides whether smaller buffers can win them
back.

What failed, so it is not retried:
- **Manual `burst_maxi`, request and data in one loop:** 4.66 ns at best. A running in-flight count made it 6.39 ns
  and hung in RTL at transaction 0 of 2 (900 s).
- **x and y in one buffer on one channel:** passed C, hung in RTL the same way (900 s). Cause not found.
- **One `burst_maxi` in two dataflow processes:** HLS rejects it (XFORM 203-711), so requests cannot be split off.
- **`movable` in a nested loop over a plain pointer:** no burst inferred, 4.3 cycles per beat for the whole
  pipeline. The per-segment function is what fixes it.

## In the CU: sequential reads and writes (2026-11-02)
`iteration_update_CU.hpp` is now dataflow in both calls. `segment_source` reads chunks and owners and hands out the
segments; one `read_owned_beats` per array; `merge_stage` -> `combine_stage` (COMBINE); `step_stage` -> `send_stage` (STEP).
Bundles are unchanged (23 ports): the 7-port merge is still to do. All 11 read arrays burst at II=1, `combined`,
`next_node` and `inv_precond` burst, and the loops hold II: merge and send 1, combine and step 2.

| C-synth at 2.5 ns | before | now |
|---|---:|---:|
| DSP | 400 | 400 |
| LUT est. | 420 K | 438.7 K |
| FF est. | not recorded here | 456.1 K |
| BRAM18 est. | not recorded here | 256 |
| clock est. | | 2.354 ns |

Tier 1 5/5, `check-iteration-update` 5/5, `check-placer` 2/2. `next_grad` reads and `next_probe` writes are still
single-beat on chunked designs.

**RTL co-sim is new: `pl/synth/iteration_update_CU/cosim/`, 4 chunks, 801 beats, one COMBINE then one STEP. It had
never been run on this CU, and it found two real problems C cannot see.** No deadlock in any run.

1. **Fixed: `next_probe` wrong in RTL.** The committed CU had 918 x and 871 y lanes wrong. A BEAT op read the ring
   before the group ahead of it had written. Moving the send out of the math loop (120 lanes left) and removing
   `DEPENDENCE ring_BRAM inter false` from `send_beats` gives 0, still II=1.
2. **Fixed (2026-11-04): COMBINE's merged WL gradient wrong in RTL on 166 of 801 beats**, from the same pragma on
   `merge_beats`. Removed: still II=1, 400 DSP, 438.4 K LUT, 2.354 ns est., all 6 norms and 7 arrays bit for bit.
   It showed only as wrong `grad`/`gwl` norms because **the TB hid it**: co-sim copies every buffer back after each
   call, so STEP's call wrote C's `combined` over the RTL's. The TB now checks `combined` right after COMBINE.
   Everything earlier "verified" through `combined` (the term and partial dumps below) was this artifact.
   `SlotReducer` alone passes RTL on the recorded terms, with stalls, 5 segments and a 139-deep pipeline
   (`pl/synth/iteration_update_CU/reduce_cosim/`).

<details><summary>Superseded 2026-11-04: the norm hunt that rested on the TB artifact</summary>

1. (as written 2026-11-02) **Fixed: `next_probe` wrong in RTL.** The committed CU had 918 x and 871 y lanes wrong. A BEAT op read the ring
   before the group ahead of it had written. Moving the send out of the math loop (120 lanes left) and removing
   `DEPENDENCE ring_BRAM inter false` from `send_beats` gives 0, still II=1. All 7 output arrays now match bit for bit.
   `merge_beats` keeps its pragma and passes here, but has the same form, on this one fixture.
2. **Open: COMBINE `grad` and `gwl` norms wrong in RTL.** Device 9,818,382 and 536,968.75, want 9,762,298 and
   573,736.688; `gden` and all three STEP norms are exact. `grad` is the BB step's denominator input, so the step length
   would be wrong on the card. Whether the committed CU has this too was not measured: its TB did not print norms,
   and it did fail.

What is known about #2:
- Debug build with the terms written to `combined`: every `gwl` and `grad` term matches C on every beat and lane.
- Dumped partials: beat counters are 387 in all three reducers, every `gden` partial matches, every `gwl` and `grad`
  partial differs (`gwl` mostly low, `grad` both ways).
- **The device numbers stayed identical to the last digit through 3 structural changes, so none is the cause:** a
  counted loop instead of a break (kept, it gives the write bursts), a non-in-place `lane_tree`, and the sums in their
  own process. Offline search over dropped, doubled or swapped beats and partials finds no match.
- That constancy says the sum is not racing; something fixed differs. Not tested: the float add itself on these
  values (`gwl`, `grad` versus `gden`), running the debug dump on a beat-by-beat running sum, or a one-beat reducer
  test on its own.

</details>

## The CU in Vivado synthesis (2026-11-04)
`pl/synth/iteration_update_CU/impl_check.tcl` on `68587dc` (23 ports, BEAT_II 2, HLS target 2.5 ns), run on the build
server in `/pub/scratch/msears/iteration_update_impl_20261104`, 74 min. **Out-of-context synthesis, not placed or
routed.**

| | csynth estimate | Vivado post-synth |
|---|---:|---:|
| period | 2.354 ns | **2.774 ns** |
| slack at 4 ns (250 MHz) | | **+1.226 ns** (from the period; synthesis was constrained at 2.5) |
| slack at 2.5 ns | | -0.274 ns, 147 failing endpoints, TNS -19.9 ns |
| LUT | 438.4 K | **174.5 K** (19.4%) |
| FF | 455.3 K | **263.4 K** (14.6%) |
| DSP | 400 | **400** (all DSPFP32, 20.3%) |
| BRAM | 256 BRAM18 | **296 tiles** (161 RAMB36 + 270 RAMB18), 30.6% |
| URAM | 0 | 0 |

**It fits the 250 MHz kernel clock with 1.2 ns to spare before routing.** Routed `hpwl_gradient_CU` closed 250 MHz
with 0.000 ns, so routing can eat a lot; 1.2 ns is a better start than the 7-port prototype's 0.40.

Where the cost sits:
- **BRAM:** 256 RAMB18 are the ring (`ring_BRAM_*`, the 256 csynth saw). The **23 m_axi adapters add 153 RAMB36 +
  14 RAMB18 = 160 tiles** csynth did not count, about 7-8 RAMB36 per burst port (`load_unit`/`store_unit` buffers).
  The stages hold 8 more. The 7-port merge should cut the adapter share roughly by 23/7.
- **LUT/FF:** STEP (`step_pass`) 76.1 K LUT / 113 K FF / 160 DSP; COMBINE (`combine_pass`) 62.7 K / 108.5 K / 240.
  The adapters 33.8 K / 38.4 K. Biggest stages: `step_stage` 51.3 K LUT, `merge_stage` 45.1 K.

Worst paths (distinct start/end pairs, at 2.5 ns). **Unlike the prototype, the worst two are our datapath, not an
adapter:**
1. **-0.274 ns, 5 levels, 83% route:** `step_beats` pipeline enable (`ap_enable_reg_pp0_iter32`, already replicated
   by Vivado) to the clock enables of the `fmadd` DSPs. A fanout problem: the II=2 pipeline stall fans out to every
   DSP stage.
2. **-0.170 ns, 9 levels:** `combine_pass/read_owned_beats_SlotBeat_10` counter (`add_ln118`) to the top's
   `ap_sync_reg_grp_step_pass_ap_done/ready` resets. The dataflow handshake between the two calls.
3. **-0.143 / -0.086 / -0.080 ns:** the same `step_beats` enable to other `fmadd` DSP clock enables.
4. **-0.042 ns, 6 levels:** `step_pass/segment_source` FSM to the BRAM enables of `gmem0_m_axi` `load_unit/buff_rdata`.
   Our control into a generated adapter's buffer.

None of these matter at 4 ns. If routing does fail, (1) is the one to fix: a narrower or registered stall enable in
`step_beats`.

## Work left, in order
2. **The two out-of-order paths, the hard part:** `merge_stage` reads `next_grad` at op-chosen addresses (owned
   beats and borrowed blocks), and STEP writes `next_probe` the same way. On K=1 designs these are sequential. With
   chunks, addresses jump, so inferred bursts break there and these beats may stay single-beat. bigblue4: 16,714 of
   315,960 beats are shared. How much that costs is the open question.
3. **Check:** tier 1, `check-iteration-update`, C-synth, then co-sim for deadlock: the STEP loop's op timing and FIFO
   depths can deadlock in RTL and not in C (noteToSelf).

## What would falsify this
`ddr_bandwidth` on the card showing a shared port well below a dedicated one, or `channel=` costing routed timing
at 250 MHz. Run: `BLOCK=16 BLOCKS=32 LIBRARY_PATH=/usr/lib/x86_64-linux-gnu vitis_hls -f cosim.tcl` in `pl/synth/port_pair/`.

Links: [[REPORT_45_update_traffic_20261102.md]], [[REPORT_45_hpwl_gradient_cycles_20261102.md]]
