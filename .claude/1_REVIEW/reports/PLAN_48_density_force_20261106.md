# PLAN #48: `density_force_CU`, the force gather (2026-11-06)

**Summary.** The gather computes the λ-weighted electrostatic force on every owned and filler slot. It
runs inside the `bin_density_CU` kernel, reusing that kernel's 128 URAMs and its DDR ports, one axis at
a time. Each axis can run from its field to its combined gradient before the other starts. Only two
points need both axes: the density map at the start, and the BB step length before STEP. COMBINE is
split per axis too (landed 2026-11-06), so **both** axes stream gather → COMBINE and no force goes to
DDR. The golden is now a **separable** sum (sw_flat `force_sum = "separable"`, landed 2026-11-06)
with an explicit order (rows, then columns, then tiles for wide footprints), so a chain of multiply-adds
reproduces it bit for bit. No device code is built yet. The DSP numbers are hand counts (1 DSP per float
op, the convention of [[PLAN_45_aie_offload_20261102.md]]), not synthesis results.

## Decisions (Mark, 2026-11-06)
1. λ goes inside the gather: the output is `electrostatic_force(slot, λ)`, which is what COMBINE takes now.
2. Stream the result into COMBINE rather than going through DDR. Both axes stream, because COMBINE
   now runs per axis (decision 7).
3. Sum sequentially (a chain), not with an adder tree.
4. sw_flat's golden may change to match the device's order.
5. Reuse `bin_density_CU`'s URAM. E is in DDR anyway: the field solve streams row tiles DDR to DDR.
6. **The separable form is the golden** (Mark, later the same day). Landed as `[sw_flat] force_sum =
   "separable"`, off by default. `make -C host/sw_flat check-separable-force` asserts it equals the
   bin-by-bin sum to within rounding: worst 3.8e-7 (cells) and 4.7e-6 (wide, mms/adaptec2) of
   Σ|λ·overlap·E|, bounds 1e-5 and 1e-4, on fft_a, mms/adaptec1 and mms/adaptec2. Dropping one tile row
   is caught at 0.54. check-placer is still bit-identical. Drift: see step 1.
7. **COMBINE per axis** (Mark, the same day). Landed: see step 1b.

## Naming
- **"Gather" is the right word for the operation.** A *scatter* is one item writing to many places, as
  the deposit does: each cell adds into up to 16 bins, so writes collide, which is why the deposit
  needs FIFOs and forwarding. A *gather* is one item reading from many places and writing once: each
  cell reads up to 16 bins of E and writes one force, so no writes collide. The gather is the adjoint of
  the deposit, as in DREAMPlace's `electric_force` and XPlace's `density_map_cuda_backward`.
  "Force scatter" would describe the deposit.
- **The CU is `density_force_CU`.** By the module rule its name is its primary output, and
  `density_force` is already the array's name in `device_loop.hpp` and COMBINE.

## Can the deposit's coeff be stored in DDR and reused?
**No. The values differ, and storing them costs more DDR bandwidth than recomputing them.**
- The deposit stores `to_fixed((ow·oh)·(weight·fixed_scale))`: the weight is pre-scaled, and the result
  is rounded to an integer (`bin_density_CU.hpp` produce step 3). The gather needs `λ·((ow·oh)·weight)`
  as a float. Both are built from the same `ow[4]`, `oh[4]` (and the same window); nothing after those
  is shared.
- Storing `ow[4]`, `oh[4]` would be 32 B per slot written and read back. Recomputing them needs only
  x, y and the footprint index (12 B per slot), which the gather reads anyway. On bigblue4 (~5 M slots),
  storing is ~320 MB per iteration against 425 MB for the whole update. Recomputing costs ~12 ops per lane.
- Sharing does pay **in the fabric**: in the same kernel, the gather can reuse the deposit's window logic
  and bank address maths, since the two never run at the same time.

## The math
Golden today (`Placer::electrostatic_force`, `host/sw_flat/placer/density.cpp:243`), per axis:
`F = Σ_col Σ_row (λ·((ow_c·oh_r)·w))·E[c][r]`, which is ~5 ops per bin, ~79 per cell per axis.

**Proposed golden (separable), per axis.** `E` is E_x or E_y; the window is padded to 4×4, with `ow`, `oh`
set to 0 outside it:
```
F = 0
for c in 0..3:
    s = 0
    for r in 0..3: s += oh[r] · E[c][r]     // chain: 16 multiply-adds per cell
    F += ow[c] · s                          // chain: 4 multiply-adds
F = F · (λ · w)                             // 2 multiplies, once per cell
```
- **~22 multiply-adds per cell per axis, against ~79.** The padding is exact: adding `0·E` (finite E)
  leaves the sum unchanged, so the padded chain gives the same bits as a loop that skips those bins.
- **The chain doesn't save DSP by itself.** Unrolled, a chain of 16 adds uses as many adders as a tree
  (15). It is chosen for bit-exactness. The saving comes from the separable form, and possibly from
  the chain fitting Versal's DSP58 in fp32 mode, one multiply plus one add per slice. That second
  saving is **unverified**: synthesis has to confirm the mapping, and tier-1 plus co-sim have to show
  it rounds like the C.
- **Wide footprints (macros):** per 4×4 tile, the same separable sum from zero; then `F += tile` in the
  tiler's order (block by block, as in [[HANDOFF_48_macro_tiles_20261022.md]]); `× (λ·w)` at the end.
  This settles that handoff's open point 3.
- The x and y forces never mix, so splitting the axes into two passes changes no bits.

## Inputs and outputs
| | what | port |
|---|---|---|
| in | probe `pos_x`, `pos_y`, `footprint_idx` per slot | bin_density's existing ports |
| in | `footprints_DDR` (weight **unscaled**), `slow_slots_DDR` | existing |
| in | `chunks`, filler offset, `movable` | new: COMBINE's segment walk (below) |
| in | E_x, E_y (bins², col-major) | the same bundle as `fixed_base_DDR` (a different phase) |
| in | λ, bin sizes, inverse bin sizes, `grid_bins` | scalars |
| out | the axis's force per owned and filler slot | AXI stream to that axis's COMBINE (today `read_axis_owned_beats` feeds it from DDR) |

**Ports:** a stand-alone gather CU would need ~8 new m_axi ports. Inside `bin_density_CU` it needs about 0
new ports. COMBINE loses its force reader. The 3 CUs are at 37 of
30 ports, so this helps but does not close that gap. A per-axis COMBINE helps further: its x and y
arrays alternate, so each pair can share one bundle. *To verify:* that a kernel-to-kernel stream
(`--connectivity.sc`) uses no NoC port on this platform.

## Running the axes one after the other
x and y never mix inside a gradient, a force or a step. They meet in only two places:
- **ρ.** The deposit needs both coordinates of every cell. So does the forward 2-D DCT of ρ, whose
  result `a_uv` both fields are built from. E_x and E_y are then separate inverse transforms of `a_uv`
  (IDCT along one axis, IDXST along the other), so the field solve splits too: forward once, `a_uv` to
  DDR (4 MB at 1024), then each axis's inverse when that axis starts.
- **The BB step length.** STEP's length comes from |P⁻¹(g_next − g)|² and |v_next − v|², which add an
  x term and a y term per slot (`step.cpp:66,70`). No axis can take its step until both axes have
  finished COMBINE. The two L1 norms (|g_wl|₁, |g_density|₁) are also x + y sums, but only the host's
  schedule reads them.

So one iteration is:
```
deposit (x, y) → ρ, overflow → forward DCT → a_uv                     needs both axes
for a in x, y:   inverse transform → E_a → URAM → gather_a ⇒ COMBINE_a   (+ WL grad_a, borrowed merge_a)
step length from both axes' norms                                       barrier
STEP (both axes, as today, or per axis)
```
`hpwl_gradient_CU` is already per axis and has its own URAM, so it can run during the deposit and field
solve.

**What the per-axis COMBINE cost** (landed, step 1b). Every per-slot value is unchanged. Each of COMBINE's
three norms becomes Σx + Σy instead of Σ(x + y), a golden change, and `iteration_update_CU` was
reworked. STEP still runs both axes in one call. What it buys:
- both axes stream, with no x force spill (bigblue4: ~20 MB written and read back per iteration);
- half of COMBINE's streams per call;
- the same per-axis shape as `hpwl_gradient_CU`, which makes a later WL-gradient stream into COMBINE
  possible too.

The streamed order must be **COMBINE's segment walk**: each chunk's owned beats, then the filler tail,
16 lanes per beat; borrowed rows and pin rows are skipped. The wide footprints are computed first, into
a small table, and merged in at their slots (the fast stream marks them NO_DEPOSIT). Each E load is one
beat per cycle, ~0.26 ms at 1024.

## Steps
1. **Golden.** sw_flat `[sw_flat] force_sum = "separable"` (off by default, so check-placer and regress
   are unchanged). **Landed 2026-11-06, `check-separable-force` passing.** **Drift in noise on 5/5**
   (variant `pl+Bprime+fixed+mul+sep` vs `pl+Bprime+fixed+mul`; `.claude/2_ARTIFACTS/scratch_48/separable_drift_20261106.md`):
   all converge, ±1 iteration. HPWL is within the ±2.5e-7 `init_gamma` noise spread on fft_a, pci_bridge32_b,
   adaptec1 and mms/adaptec2. fft_a's −0.44% HPWL / +16% overflow is that design's second mode, which 3 of
   the 6 noise runs also land in. mms/adaptec1 moves −0.038% from its parent; that is outside the ±0.02%
   band but toward base (the parent itself sits +0.052% outside). Next: make it the step-6 golden.
1b. **COMBINE per axis — landed 2026-11-06 (Mark).** sw_flat `[sw_flat] combine = "per_axis"` (off by
   default; check-placer bit-identical). `iteration_update_CU(mode, axis, ...)`: COMBINE reads one axis
   through `read_axis_owned_beats` and writes it through `write_axis_owned_beats` (two plain loops, never a
   selected pointer, as `hpwl_gradient_CU` does). The norms buffer is x [0,3), y [3,6), STEP [6,10), and
   `combine_norm` is the one place x + y is added. top.cpp has `PHASE_COMBINE_X/_Y`.
   **Bit-exact:** `check-iteration-update` 5/5 (incl. bigblue3/4 with borrowed merges), `check-top` 5/5,
   `make -C pl test` 5/5. The synth tops and cosim benches compile. **Not re-run:** both RTL co-sims
   (their `.bin` vectors need regenerating) and Vivado timing.
   **C-synth (`pl/synth/iteration_update_CU`, 2.5 ns):** the full CU drops **400 → 281 DSP**, LUT 433 K → 384 K,
   FF 476 K → 383 K, BRAM unchanged at 256 (STEP's send still uses both ring axes). COMBINE alone (`combine_top`):
   416 → 120 DSP, BRAM 256 → 128. `merge_beats` II=1, `combine_beats` and `step_beats` II=2, the axis
   readers and writer II=1. The one new warning is `segment_source_loop` at II=3, once per chunk.
   **Cost:** COMBINE now makes two passes over the owned beats per iteration (and reads `movable` and
   `inv_precond` twice). With the gather streaming in, COMBINE runs at the gather's pace (the 2-lane CU: 2 cells/cycle; 4 lanes ~3.5
   cells/cycle, below COMBINE's 8). If it is ever the limit, II=1 per axis is ~240 DSP (hand count).
   **Drift (`pl+Bprime+fixed+mul+sep+axis` vs `+sep`, `scratch_48/per_axis_drift_20261106.md`):** in noise on
   fft_a, pci_bridge32_b, adaptec1 and mms/adaptec2. mms/adaptec1's single run is at +0.17% vs base,
   outside the base-centred band. But 6 `init_gamma` noise runs around each config span −0.46..+0.07%
   (per axis) and −0.45..+0.08% (parent): both bimodal and overlapping, with means −0.07% and −0.03%. So
   +0.17% is one tail sample, not a shift.
2. **Read-conflict model** (`host/sw_flat/model`, alongside `bank_fifo_model`): cells per cycle for the
   gather's bank reads at real positions, for 2/4/8 lanes and for in-order vs out-of-order issue.
   This decides the lane count and the scheduler. → verify: numbers for bigblue4, adaptec1,
   mms/adaptec2 and newblue2.
3. **`pl/src/modules/density_force_CU.hpp` + tier-1 harness.** → verify: bit-exact vs step 1's
   golden on 44/44 (`check-density-force`), with a mutant caught.
4. **C-synth + co-sim** inside `bin_density_CU`. → verify: II, DSP, URAM unchanged at 128; then Vivado
   synth timing.
5. **Stream into COMBINE.** → verify: `iteration_update_check` still bit-exact with the stream input;
   sw_emu with both kernels linked.

## Biggest challenges
1. **Reading the field fast enough.** Each cell reads up to 16 bins from 64 dual-port banks. Two cells
   per cycle are always conflict-free (any two windows fit in 2 ports per bank); more need a scheduler.
   The chain needs a cell's 16 values together and the stream needs slots in order. The simplest
   design that is safe: issue cells in order and stall a cell until all its banks are free. Whether
   that is fast enough is step 2's question. COMBINE takes 8 slots per cycle (16 lanes at II=2), so
   any slower gather stalls COMBINE during the y pass.
2. **The axes run in series.** One axis fills the 128 URAMs, so the iteration pays for two gather passes
   and two E loads one after the other, and COMBINE now runs twice.
3. **Two kernels have to run together.** The stream ties the `bin_density_CU` and `iteration_update_CU`
   launches together: the host has to start COMBINE before the y pass and manage flow control, and
   neither kernel can be verified in isolation any more. Deadlock and ordering bugs can show up
   only in sw_emu or hw_emu.
4. **DSP still doesn't fit.** The separable form is ~22 ops per lane if the multiply-adds fuse and ~37
   if they don't, plus ~12 for the window, and the axes share one datapath. That is ~270–400 at
   8 lanes, ~135–200 at 4. With 53 free, it needs the AIE plan's B + C or the WA move. (The 11-02
   "~500" assumed the deposit's products could be reused; they can't, see above.)
5. **Timing next to the deposit.** `bin_density_CU` is at 57% of LUTs, and its drain took two weeks to
   close. The gather adds a 64-bank read crossbar (16:1 selects per lane) to the same kernel.
6. **Macros depend on the tiler,** which isn't built yet. Until it is, the gather's slow path walks one
   tile at a time.
