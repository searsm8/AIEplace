# Slide-deck brief — AIEplace at the top level (#45)

**What this is:** a design brief to paste into Claude Design to produce a slide deck. It shows the
whole application from above: what runs on the host, the PL and the AIE, how they connect, and how
far each piece has got. It uses the code's names as of 2026-11-04. Sources: [[summary.md]],
`host/sw_flat/README.md`, `host/sw_flat/device_loop.hpp` (each call's CU, DDR arrays and host
scalars), [[PLAN_45_integration_20261006.md]], [[PLAN_45_aie_offload_20261102.md]].

⚠️ Slides 9-12 quote measurements that change week to week. Re-check each one against summary.md
and the linked report before presenting. Slide 10's quality ratios come from the GOLDEN result
folders, so read their READMEs first for the basis (phase, masked or exact).

---

## Instructions for Claude Design

- **Audience:** hardware/EDA researchers. They know FPGAs and gradient descent. Don't assume they
  know placement or the Versal AIE. Keep it technical and dense, with no marketing tone.
- **Style:** clean white background, one idea per slide, diagrams over bullets, at most ~4 short
  bullets per slide. Sans-serif body text, and **monospace for every code identifier**
  (`hpwl_gradient_CU`, `node_slot`, ...).
- **Use the same colours on every slide.** Give each colour a second cue too (outline style or a
  small tag), so it still reads in greyscale:
  - **Purple:** host software (CPU)
  - **Teal:** PL compute units. A solid outline means built in `pl/`; a dashed outline means not
    yet built there.
  - **Coral:** AIE tiles running the FFT
  - **Grey:** DDR and other memory
- Typeset equations properly (LaTeX style), not as code.
- 16:9. Every slide title states the takeaway, not the topic. For example, write "The host sends
  scalars, not arrays", not "Host interface".

---

## Slide 1 — Title
**Placing a chip on a chip: the whole ePlace iteration on a Versal VCK5000**
Subtitle: AIEplace · AMD Versal VCK5000 (VC1902) · PL + AI Engines.

## Slide 2 — What one placement iteration computes
Message: analytical placement minimises wirelength plus a density penalty. Each iteration needs two
gradients over millions of cells.
$$\min_{x,y}\; W(x,y) + \lambda\, N(x,y)$$
- $W$ is the weighted-average (WA) wirelength, a smooth stand-in for HPWL with temperature γ.
- $N$ is an electrostatic potential (ePlace). Cells are charges, the density map is a charge
  distribution, and solving Poisson's equation gives a field $E$ that pushes cells apart. The
  solve is a 2-D DCT, done as FFTs.
- The step uses Nesterov's method with a Barzilai-Borwein step length. γ and λ follow a schedule.
- Diagram: one loop of four boxes, "wirelength gradient", "density → field", "force per cell",
  "Nesterov step", with a return arrow. Off to one side, a small "schedule: γ, λ" box feeds the
  loop.

## Slide 3 — Why the whole iteration, not just the gradient
Message: accelerating one kernel leaves the rest of the iteration on the CPU, and Amdahl's law caps
the gain.
- Precedent: Dhar et al., FPL 2019. Their gradient kernel ran 3.03× faster, but global placement
  only 2.00× faster. The pin-to-cell gather they left on the CPU then took 26.8 % of the runtime,
  more than the kernel's 21.2 %.
- $S = 1/((1-p) + p/s)$, with $p = 0.726$ and $s = 3.03$, gives 1.95×.
- Our answer: keep positions, gradients and density maps on the device between steps. Only a few
  scalars cross PCIe per iteration.
- Diagram: two horizontal bars. Top bar, "offload one kernel": PCIe transfers every iteration.
  Bottom bar, "whole iteration on device": one upload, then scalars only.

## Slide 4 — The system at a glance  (the key slide)
Message: the host parses and schedules, the PL does the per-cell work, and the AIE does only the
FFT.
- Diagram, drawn as three nested regions:
  - **Host CPU (`host/sw_flat`), purple, across the top:** `Parser` (LEF/DEF/Bookshelf →
    `FlatDatabase`) → `Packer + partition` (slot order, pin records, FM chunking) →
    `Schedule + stop test` (γ, λ, BB step length).
  - **VCK5000 below.** First a full-width grey **Device DDR** band: positions, gradients, ρ, E
    field, CU arguments and the report.
  - **PL region (left), teal**, five CUs: `hpwl_gradient_CU` (solid), `bin_density_CU` (solid),
    `Field pre/post` (dashed, "legacy"), `Force gather` (dashed, "not built"),
    `iteration_update_CU` (solid).
  - **AIE array (right):** an 8×8 grid of grey tiles with one row of 8 coral tiles labelled
    "8 lanes · 1024-pt FFT". Two coral arrows join it to `Field pre/post`: rows go in, spectra
    come back.
- Arrows: Packer → DDR, labelled "arrays, once". A dashed two-way arrow, Schedule ↔ device,
  labelled "scalars / iteration". A two-way arrow, PL ↔ DDR.
- Inside the PL: `hpwl_gradient_CU` → `iteration_update_CU`, and `bin_density_CU` → field
  pre/post → force gather → `iteration_update_CU`.
- Footnote: the AIE never touches DDR. It only sees row streams from the PL.

## Slide 5 — One iteration, call by call
Message: three device calls per iteration, each with a CPU golden of the same name.
- Diagram: a swim-lane timeline with lanes for **Host**, **PL** and **AIE**, one iteration wide:
  1. `compute_hpwl_partials`: PL `hpwl_gradient_CU`, once per axis. It reads `probe_pos` and
     writes `probe_grad` and `hpwl_fixed`.
  2. `compute_electric_fields`: PL `bin_density_CU` writes `rho` and `overflow_excess`. Then the
     field solve: PL pre-processing, AIE FFT, PL post-processing, over 6 passes of 1024 rows,
     which writes `field`.
  3. `iteration_update`: PL `iteration_update_CU(UPDATE_COMBINE)` merges the gradients, subtracts
     the density force and reduces three norms. Next comes a **host** step: BB step length,
     metrics, γ/λ schedule and stop test. Last, `iteration_update_CU(UPDATE_STEP)` applies the
     preconditioner, takes the Nesterov step and clamps to the die.
- Side box, "what crosses PCIe": host → device sends `inv_gamma`, `density_weight`,
  `precond_coef`, `step_length`, `momentum_coeff`. Device → host sends `hpwl_fixed[2]`,
  `overflow_excess`, `pos_norm_sq`, `grad_norm_sq`, `gwl_L1`, `gden_L1`, `precond_a1/a2`.
- Caption: why two launches for the update? The step length needs a sum over every slot first.

## Slide 6 — The host: one parse, one layout, all the control
Message: the host turns a design into device-ready arrays once, then only steers.
- Pipeline diagram, left to right: LEF/DEF/Bookshelf → native parser (no Limbo) → `FlatDatabase`
  (flat arrays) → partitioner (FM, one pass) → `slot_layout` (chunks back to back, then the filler
  tail) → `beat_packer` (512-bit pin records) → upload.
- Facts:
  - One parse feeds both the CPU placer `sw_flat_place` and the device.
  - Nothing is cached: every run treats the design as unseen.
  - The γ/λ schedule and the stop test stay on the CPU. They are the most-tuned part, and they
    cost a few scalars per iteration.
- Small print: `host/sw_flat` includes the contract in `pl/src/format/`. Nothing under `pl/src/`
  includes `host/`.

## Slide 7 — Slot order: the one layout everything shares
Message: every per-node array on the device is indexed by slot. Chunks let a design larger than
on-chip memory stream through.
- Diagram: one long horizontal strip of slots, 16 per 512-bit beat. Split it into
  `chunk 0 | chunk 1 | chunk 2 | filler tail`. Inside one chunk, show the sub-blocks
  `owned | borrowed | macro pins | fixed pins`. The tail holds netless movable nodes, then the
  fillers.
- Borrowed rows: a net that crosses chunks keeps copies of its outside cells. After each step,
  `iteration_update_CU` sends each shared slot's new position to its borrowers (the fused
  exchange, #47).
- Example: bigblue4 has 5.05 M nodes in 3 chunks.

## Slide 8 — The PL compute units
Message: three CUs are built and verified bit-exact. Two pieces of the density path remain.
Table:

| CU | computes | state (2026-11-04) |
|---|---|---|
| `hpwl_gradient_CU` | WA wirelength gradient + exact HPWL | **on the card at 250 MHz, bit-exact 4/4** |
| `bin_density_CU` | cell deposit → bin density ρ, overflow | 8 producers × 64 banks, 44/44 bit-equal; Vivado timing **not met** (4.06 ns) |
| field pre/post | DCT / IDCT / IDXST around the FFT | legacy `vck5000/` only |
| force gather | field E → force per cell | not built (~500 DSP, hand count) |
| `iteration_update_CU` | combine + BB norms + precond + Nesterov step | bit-exact on 5 designs, RTL co-sim passes |

- Naming rule, small print: `<primary output>_CU`. The file stem names what is computed, not how.

## Slide 9 — The AIE does the FFT
Message: the density field is a 2-D DCT on a 1024 × 1024 grid. The AIE runs its FFT core, and
the PL does the transposes and twiddles.
- Diagram: a 1024×1024 grid. An arrow labelled "row pass" leads into 8 coral FFT tiles, then
  "transpose" (PL), then "column pass", then the field $E_x, E_y$. Label the steps that run on
  the PL: input reorder, twiddle multiply, IDXST's reversal and sign flip.
- Facts: 8 lanes, cascade length 1, 4.68 µs per 1024-point frame in simulation, so 6 passes take
  ~3.6 ms. That is the FFT only, without DDR or the transpose.
- Tolerance: the field path is held to `rel_rms < 1e-3` against a double-precision golden, not
  bit-exact.
- Callout (amber): on the card, only the first frame after a load is correct, and later frames
  drift. Simulation is clean, and the cause is open. One pass measures 2.76 ms wall-clock on the
  card.

## Slide 10 — Verified in a chain, link by link
Message: every hardware result traces back to XPlace through bit-exact steps.
- Diagram: a horizontal chain of four boxes with the check written on each arrow:
  `XPlace (GPU reference)` → *ratio within ~1 %* → `sw_only` (CPU golden, frozen) →
  *bit-identical trajectories* → `sw_flat` (slot-ordered CPU placer) → *bit-exact per CU* →
  `PL CUs` (g++, then sw_emu, hw_emu, card).
- Numbers, under the boxes:
  - sw_only vs XPlace: ISPD median 1.0095 (28 designs), MMS median 1.0136 (16). ⚠️ Check the basis
    in the GOLDEN READMEs.
  - sw_flat vs sw_only: identical `schedule_trace.csv` under the D6 config.
- Footer: tier 1 (g++ harness, seconds) → tier 2 (synthesis) → tier 3 (emulation / card). A module
  that hasn't passed tier 1 doesn't go near the card.

## Slide 11 — Budget: DSP is nearly spent, DDR sets the floor
Message: the three built CUs already use almost every DSP. That is why moving work to the AIE
matters.
- Diagram: one horizontal bar of 1,968 DSP, filled by `hpwl_gradient_CU` + `bin_density_CU` +
  `iteration_update_CU` = 1,915, leaving 53 free. Beyond the bar's end, an overhang marked
  "still needed: force gather ~500, field pre/post ~85-115".
- DDR: 47-55 GB/s sustained. `iteration_update` moves 425 MB per iteration on bigblue4, a floor of
  ~8.6 ms.
- Measured on the card: `hpwl_gradient_CU` takes 4.67 ms per axis on bigblue4 (81 % of cycles
  move a beat, 19 % wait on DDR).
- Plan: move the DCT pre/post onto the AIE first. Close the remaining gap with a 4-lane gather
  plus a slower update II before reworking the WA math.

## Slide 12 — Status and what's next (VERIFY BEFORE PRESENTING)
- **Done:** one parse; the slot layout; `sw_flat` bit-identical to sw_only; `hpwl_gradient_CU`
  bit-exact on the VCK5000 at 250 MHz; `bin_density_CU` and `iteration_update_CU` bit-exact
  offline.
- **Open:**
  - `bin_density_CU` timing closure.
  - AIE FFT drift on the card.
  - Force gather not built.
  - Field pre/post not yet moved into `pl/`.
  - `pl/src/top.cpp` (the unified kernel) not written.
- **Next:** fix the FFT drift → C-synth the gather → move the DCT math to the AIE → wire
  `device_loop` into `--backend device` → first full on-card placement against the `sw_flat`
  trajectory.
