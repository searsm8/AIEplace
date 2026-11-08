# HANDOFF #45 — partial top: hpwl_gradient_CU + iteration_update_CU in one kernel (2026-11-05)

**State:** `pl/src/top.cpp` is written, **bit-exact against sw_flat in g++** on 5 designs over 4 launches, and passes
**C-synthesis**: 24 m_axi bundles, one instance of each CU, 1,238 DSP, and **passes RTL co-sim bit for bit** over two
launches. **Vivado OOC synth 2026-11-06: 3.203 ns post-synth, 344 K LUT, 1,236 DSP, 256 URAM. Routed at 250 MHz 2026-11-07: WNS −0.561 ns, 35 K endpoints, congestion-limited; the update CU alone closes (+0.021 ns). Not on the card.** Mark's call (2026-11-05): build the top now with only these two CUs, since the field solve waits on Geert;
the placements are not meant to be correct, and sw_flat with the field solve turned off is the golden.

## The design
One launch is one iteration's device work, as a loop over phases, `[first_phase, end_phase)`:

| phase | CU | reads | writes |
|---|---|---|---|
| `PHASE_STEP` | iteration_update_CU STEP | cur node / probe / combined grad, norms | next node / probe (+ borrowed copies), 1 / precond, STEP norms |
| `PHASE_HPWL_X`, `_Y` | hpwl_gradient_CU, one axis | next probe | next grad (WL only), HPWL per axis |
| `PHASE_COMBINE` | iteration_update_CU COMBINE | cur + next, next grad, force, 1 / precond | combined grad (into next grad), COMBINE norms |

- **STEP first, COMBINE last** is what makes one launch per iteration possible with the schedule on the host. In sw_flat
  the [current, next] swap sits between COMBINE and STEP; with STEP first it falls between launches, where the host does it
  by swapping kernel arguments. STEP forms its own step length from the norms buffer (#44), so nothing STEP needs comes
  from the schedule except scalars the host already has. COMBINE takes the old lambda, as sw_flat does (`force_lambda`).
- **The first launch is COMBINE alone** (`first_phase = PHASE_COMBINE`), closing the iteration the host's initialization
  left open.
- **One call site per CU**, inside the phase loop, so each is one hardware instance (csynth confirms: `hpwl_gradient_CU`,
  `combine_pass`, `step_pass` once each).
- **Ports: 24.** The two CUs never run at once, so hpwl's 9 streams ride iteration_update's 23 bundles, plus one new 32-bit
  bundle (`gmem25`) for hpwl's small tables (group_ends, offset table, exp table; wider, HLS loses their bursts).
- **No aliased arguments within a launch.** hpwl reads `next_probe_x/_y` and writes `next_grad_x/_y`, the update CU's own
  ports: `hpwl_gradient_CU` gained an overload that takes both axes' pointers and an `axis` (the old one-axis signature is
  kept as an inline wrapper, so the standalone top and checks are unchanged). RTL co-sim copies each argument apart, so data
  passed between phases through two arguments on one buffer would break there. Records, macro beats, macro offsets and the
  offset table hold both axes, x then y; `chunks[num_chunks + k]` is chunk k's descriptor with y's record and macro offsets.
- **The density force is a host input** (`force_x/_y`), zeros for field off. The field solve and force gather slot in
  between `PHASE_HPWL_Y` and `PHASE_COMBINE` once they exist.

## sw_flat `[sw_flat] field = "off"` (new)
The deposit still runs, so overflow and the schedule stay real on the host; `field_solve` is skipped and the field stays 0,
so there is no density force. **It also sets lambda_0 = 0** (`initialize_density_weight`): the L1 ratio over a zero force is
~1e14, which buries every step in the preconditioner, and the initial BB estimate came out 0 (sw_flat stops). With no force
there is nothing for lambda to weigh, so the run is wirelength only. Off by default: `check-placer` stays bit-identical.

## Evidence
- **`make check-top`** (`host/sw_flat/test/top_check.cpp`): the top in g++, from the placer's state at iteration 5, COMBINE
  alone, then 4 full launches on the device's own buffers; the placer runs beside it and hands over only the scalars. Every
  launch checks every movable node and probe position, borrowed copy, 1 / precond, all 8 norms, both axes' HPWL and every
  combined gradient, bit for bit. **PASS 5/5:** mgc_fft_a, mgc_pci_bridge32_b, mms/adaptec1, bigblue3 (2 chunks, 50 K
  borrowed), bigblue4 (3 chunks, 267 K borrowed), 65 s.
- Unchanged: `pl` tier-1 5/5, `check-iteration-update` 5/5, `check-placer` 2/2, the record-stream check.
- **csynth** (`pl/synth/top/synth_check.tcl`, local, 2.5 ns): est. Fmax 347.7 MHz; every loop at the standalone CUs' II
  (all hpwl loops 1; merge/send 1; combine/step 2; setup loops `segment_source` 3 and `load_table` 2, as standalone).

| | hpwl_gradient_CU | combine_pass | step_pass | top |
|---|---:|---:|---:|---:|
| DSP | 825 | 240 | 160 | **1,238** (63 % of 1,968) |
| LUT est. | 218 K | 154 K | 104 K | 661 K |
| FF est. | 345 K | 214 K | 145 K | 804 K |
| BRAM18 | 248 | 0 | 0 | 504 (256 = the ring) |
| URAM | 64 | 0 | 0 | 64 |

- **RTL co-sim** (`pl/synth/top/cosim/`, 2026-11-05, 30 min, 1.4 GB project, deleted after): iteration_update_CU_test's
  chunked fixture (4 chunks, 801 slot beats, 3,576 borrowed slots, both axes' records 2,712 beats); launch A = COMBINE
  alone, the host's swap, launch B = STEP, HPWL x, y, COMBINE. Each launch checked right after it: **PASS, 0 differ** on
  combined (A and B), next node and probe (with every borrowed copy), 1 / precond, all 8 norms and both axes' int64 HPWL.
  `make_vectors.cpp` builds hpwl's inputs from the update fixture's chunked netlist (fixed and macro pins from random node
  positions; gamma 600, so the 0..20000 positions reach the exp table). Its next-node image must hold real positions:
  after the swap it is STEP's u_k, where the update fixture's convention leaves NaN.

- **Vivado OOC synthesis** (2026-11-06, build server, `/pub/scratch/msears/top_ooc_ccf97e0`, commit `ccf97e0`, 2 h):
  0 errors, 0 critical warnings. **Post-synth CP 3.203 ns (312 MHz)** against HLS's 2.5 ns target; the card kernel clock
  is 250 MHz (4.0 ns), so ~0.8 ns of margin before routing. Worst path is inside `hpwl_gradient_CU` (`wa_gradient` loop
  compare → a `grad_URAM` enable, 5 LUT levels, 84 % route, unplaced), not the update CU or the shared ports; 2,933 of
  1.4 M endpoints miss 2.5 ns. For reference the standalone update CU reached 2.774 ns (2026-11-04).

| | hpwl_gradient_CU | step_pass | combine_pass | top | % of VC1902 |
|---|---:|---:|---:|---:|---:|
| LUT | 154 K | 81 K | 62 K | **344 K** | 38 % |
| FF | 210 K | 114 K | 110 K | **490 K** | 27 % |
| DSP | 825 | 160 | 240 | **1,236** | 63 % |
| RAMB36 / RAMB18 | 160 / 3 | 4 / 0 | 4 / 0 | **352 / 276** | |
| URAM | 256 | 0 | 0 | **256** | 55 % |

  Vivado's LUT is about half csynth's 661 K estimate. URAM is 256, not csynth's 64: the gradient slot array maps
  to 4× the URAM HLS counted. Most of the RAMB18 sits in the 24 m_axi adapters.

- **Routed link, 250 MHz: does NOT close** (2026-11-07, `4440bf9` = `ccf97e0`'s sources + `pl/synth/top/no_bufg.tcl`;
  `/pub/scratch/msears/top_link_4440bf9`, script `.claude/2_ARTIFACTS/scratch_45/link_top_20261106.sh`, 7 h 13 m).
  **WNS −0.561 ns, TNS −7,700 ns, 35,403 of 1.42 M kernel endpoints fail**; hold clean. HLS at 400 MHz, no NoC QoS
  overlay (its bundles are hpwl's). Kernel routed: 307 K LUT (35 %), 488 K FF (28 %), 490 BRAM (52 %), 256 URAM (55 %).
  **The limit is routing congestion, not area:** placer "highly congested", router global congestion level 6 and timing
  congestion 7, "congestion is preventing the router from routing all nets ... prioritize ... over timing". Failing paths
  are 85–97 % wire with 0–4 logic levels.
  Classifier (`build:~/timing_tools`, `top4440.csv`) by destination: hpwl_gradient_CU 12,465 (35 %), combine_pass 9,153,
  step_pass 7,185, **`ring_BRAM` 4,162** (top level, the slot ring both update passes share), m_axi FIFOs ~570. Largest
  groups:

| endpoints | WNS | source → destination | reading |
|---:|---:|---|---|
| 1,230 + 1,197 + 619 + 331 | −0.56 | top FSM / `step` / combine `owned_g_filler` / step `send_beats` → `ring_BRAM` | the ring sits outside both passes, so its ports mux STEP and COMBINE, routed across both |
| ~2,500 | −0.56 | m_axi `full_n` → step `table_BRAM_die_{lo,hi}_{x,y}` | a write buffer's backpressure fans out to every LUTRAM write enable of STEP's die tables |
| 689 | −0.56 | hpwl `wa_gradient` FP-op CE replica → FP pipe | a pipeline enable's fanout (0 logic levels) |
| 8,015 (by source) | | `dout_vld` | FIFO valid fanout |

  For reference: the standalone hpwl CU failed at −0.38 to −0.73 ns / ~11 K endpoints before builds H/I closed it, and
  **`iteration_update_CU` has never been routed alone** (Vivado OOC only, 2.774 ns), so the update CU's share above
  cannot yet be split into "the CU" vs "packing it next to hpwl". *(Answered 2026-11-08, next bullet.)*
- **`iteration_update_CU` routed alone, 250 MHz: CLOSES** (2026-11-08, same CU source `4440bf9`, same flow;
  `/pub/scratch/msears/update_link_4440bf9`, script `.claude/2_ARTIFACTS/scratch_45/link_update_cu_20261108.sh`,
  3 h 29 m). **WNS +0.021 ns, 0 failing endpoints, hold +0.010 ns.** Kernel: 164 K LUT (19 %), 267 K FF, 297 BRAM, 0 URAM.
  But it is already congested on its own at 19 % LUT: router global congestion level 5, timing congestion 6, and the same
  "congestion is preventing the router ... over timing" warning as the top. **So both CUs close alone and the top fails
  from packing them together**: the update CU brings the congestion, and hpwl next to it tips it over. Fixes worth trying
  target the update CU's wiring (the shared top-level `ring_BRAM`, `full_n` fanout into the die tables, FIFO valid
  fanout), not hpwl.

## Work left, in order
1. ~~Vivado OOC synthesis~~ done 2026-11-06. ~~Routed link~~ fails at 250 MHz, above. Close timing: (a) ~~route `iteration_update_CU`
   alone~~ done 2026-11-08: closes (+0.021 ns) but congested. Next is Mark's pick of (b) relink the top at
   230 MHz (hpwl's fallback), (c) code fixes for the three groups above (ring inside the update CU's one pass instance /
   registered ring ports; register `full_n` before the die tables; replicate enables). Build noise is ~0.35 ns, so
   one build per variant cannot rank small changes.
2. An XRT host loop (`device_loop.hpp`'s skeleton) and a card run against `check-top`'s trajectory.
3. **Disk:** WSL has ~2.3 GB free. Many stale `*_prj` folders under `pl/synth/` (untracked, earlier sweeps) hold the room;
   they are not this task's to delete.

Links: [[PLAN_45_update_ports_20261102.md]], [[PLAN_44_device_step_length_20261105.md]], [[PLAN_45_integration_20261006.md]]
