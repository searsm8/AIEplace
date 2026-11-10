# EXPLAINER #45 — why `iteration_update_CU` congests the partial top, and what might fix it

2026-11-09. Source: `pl/src/modules/iteration_update_CU.hpp` at **`4440bf9`** (what both routed builds used).
Evidence: the routed top's failing-path dump `build:~/timing_tools/top4440.csv` (35,403 endpoints), the two
routed runs' `runme.log` / `kernel_util_routed.rpt`, and the analysis script
`.claude/2_ARTIFACTS/scratch_45/explain_cong_20261109.py`. Parent task: [[tasks.md]] #45, record in
[[HANDOFF_45_partial_top_20261105.md]].

## In one screen

- **Both CUs close 250 MHz alone. Together they fail** (WNS −0.561 ns). The tools say the cause is
  **wiring, not logic**: 98 % of failing paths have 0–4 logic levels, and the median path is 92 % wire.
- **Three of the five points in the brief were wrong in a way that changes the fix.** I checked each one
  against the path dump:
  - **The `dout_vld` stall:** it is not the 6–9-FIFO beat loops. 7,032 of its endpoints come from
    **one** AXI read, `fused_ops`, inside COMBINE's **`merge_beats`**. COMBINE's 7-FIFO `combine_beats`
    has only 53 failing endpoints.
  - **STEP:** its stall comes from the **output** side (`new_probes` FIFO full, `next_node_y` write
    buffer full), not from empty inputs.
  - **The die table:** it is 4,142 endpoints, not 2.5 K, and "burst then replicate" would not fix it.
    The table is a *single-port* LUTRAM, so the loop that loads it and the loop that reads it share one
    address input.
  - **Directive names:** `Congestion_SpreadLogic_high` is a *strategy* name on Versal, not a place
    directive. Passed as a place directive, the link would have failed about 3 h in.
- **The shared ring (point 4) checks out as briefed.** 60 % of its failing paths start at top-level
  state, i.e. the "which pass is running" select.
- **Running now** (Mark's call, 2026-11-09 16:00): the update CU alone, with **only** the congestion
  directives changed. It reuses the baseline's `.xo`, so this run measures the directives alone. Results
  in ~3.5 h.

---

## 1. Routing congestion

**The plain idea.** The chip is a grid of logic tiles with a fixed number of wire tracks running between
them, like streets between city blocks. Placing logic is cheap. Connecting it uses up street capacity. If
many signals must pass through one neighbourhood, the router runs out of short, direct tracks. It then
sends some signals the long way round, and those long detours are what miss the 4 ns clock period.

**The Vivado name.** *Routing congestion*. The router reports it as a **level**. Level *N* means the
worst over-subscribed area is 2^N × 2^N tiles. Vivado warns at level 5 and up.

| build | LUT | global level | timing level | WNS |
|---|---|---|---|---|
| update CU alone | 163.6 K (18.6 %) | 5 (32×32) | 6 (64×64) | +0.021 ns |
| partial top | 35 % | 6 (64×64) | 7 (128×128) | −0.561 ns |

Both builds print *"Congestion is preventing the router from routing all nets"*, the update CU alone
included.

**Why can 19 % LUT be congested?** Utilization counts *cells*. Congestion counts *wires through a
region*. Four features of this design create wiring hot spots no matter how empty the chip is overall:

- **Very wide data.** One beat is 16 floats = 512 bits. Each beat of STEP reads 7 beats plus a 16-bit mask
  and writes 5 (3 to DDR, 2 to `send_stage`); COMBINE reads 7 plus the mask and writes 2. Every one of those buses has to physically reach the pipeline that uses it.
- **23 m_axi adapters.** Each adapter sits near the chip's interface fabric. Every adapter's data and
  handshake wires run from there to the loop that uses it.
- **256 ring BRAMs in BRAM columns.** BRAMs exist only in fixed columns. 256 of them, each fed from two
  places (§4), concentrate wiring in those columns.
- **High-fanout control signals (§2).** One "stall" bit that must reach tens of thousands of registers
  becomes a large tree of wires.

**Why the failing paths are almost all wire.** If a path fails because it does too much *work*, it shows
many logic levels. Ours do not:

- **Logic levels:** 34,803 of 35,403 failing endpoints (98.3 %) have 0–4.
- **Wire share of each path's delay:** 0.87 at the 5th percentile, 0.92 median, 0.98 at the 95th.

A path with 2 LUTs and 92 % wire is failing on **distance and detours**. That is the signature of
congestion plus fanout, not of slow logic. The practical consequence is that HLS-level tweaks that shave
logic depth will not help much. What helps is **fewer long wires, or wires that fan out less**.

---

## 2. The pipeline stall that reaches every register

**The plain idea.** A pipelined loop is an assembly line. Every cycle, each station passes its part to the
next. If one input has not arrived, or one output has nowhere to go, the line must **stop**. In a normal
HLS pipeline, *every* station stops together, on the same cycle. So the single bit "something is not
ready" has to reach **every register and every DSP in the loop within one clock**. In a 105-stage loop that
is 16 lanes × 2 axes wide, that bit fans out to tens of thousands of pins.

**The HLS names.** HLS calls the stop `ap_block`, and the "keep going" signal is the pipeline enable
`ap_enable_reg_ppN_iterK`. It reaches registers as clock-enables, and DSP58s as their `CE` pins. The
"not ready" inputs are:

- a FIFO's `empty_n` (input) or `full_n` (output);
- an m_axi adapter's read-data valid, `dout_vld`;
- an m_axi adapter's write-buffer `full_n`.

### What the dump actually shows (correcting the brief)

The brief said: *`dout_vld` → 8,015 endpoints; STEP and COMBINE's beat loops read 6–9 FIFOs per beat.*
The counts are right but the location is not:

| where the stall comes from | the loop it stops | failing endpoints |
|---|---|---|
| `gmem1` read-data valid (**`fused_ops`**, one AXI read per op) | COMBINE **`merge_beats`**, II=1, ~105 stages | **7,032** |
| `new_probes` FIFO `full_n` (STEP's output to `send_stage`) | STEP `step_beats` | 1,234 |
| `gmem12` write-buffer `full_n` (**`next_node_y`**) | STEP `step_beats` | 792 |
| `gmem5` read-data valid (`macro_beats`) | hpwl `refresh_macros` | 568 |
| COMBINE's 7 FIFO reads per beat | COMBINE `combine_beats` | **53 in total** |

Three things follow:

1. **Reading many FIFOs per beat is not the problem.** `combine_beats` does it and is nearly clean. A FIFO
   sits next to the loop that reads it, so its `empty_n` wire is short.
2. **An AXI read or write *inside* the loop is the problem.**
   - `merge_beats` reads `fused_ops_DDR[g.op_offset + i]` every cycle (line ~181 at `4440bf9`).
   - `step_beats` writes `next_node_x/y` and `inv_precond` to DDR every beat.

   The ready/valid bit of each one is born in its m_axi adapter, far from the loop, and must then reach
   the whole loop. A deep pipeline makes this worse. `merge_beats` has an `ap_enable_reg_pp0_iter105`, so
   there are about 105 stages of registers to enable.
3. **STEP stalls on its outputs.** `new_probes` is depth 4. `send_stage` takes one beat per *boundary*
   op, and between boundaries it walks group ops, so STEP regularly finds that FIFO full.

**hpwl shows the same pattern.** Its failing endpoints start at pipeline enables:

- **`wa_sums`:** 2,325 endpoints, sourced from `ap_enable_reg_pp0_iter4/30/61`.
- **`wa_gradient`:** 5,589 endpoints. One condition register (`icmp_ln38`) accounts for 3,502, and a float
  unit's `ce` for another 880.

### The proposed fix, and its limits

**The plain idea.** Stop asking every station to freeze together. Let the line **keep moving** and mark
each part "real" or "bubble" with a valid bit that travels with it. When an input is missing, a bubble
enters, and nothing has to stop. The only part that ever has to wait is a small buffer at the exit.

**The HLS name.** `#pragma HLS PIPELINE style=frp`, a *free-running pipeline*. It replaces the global enable
with per-stage valid bits plus an output FIFO. It costs some registers and that FIFO.

**What I could not verify offline.** Whether Vitis HLS 2022.2 accepts `frp` for a loop that does m_axi
reads or writes *inside* it (both `merge_beats` and `step_beats` do), or quietly falls back to the
default style. The synthesis log says which style it used, and C-synth takes minutes. **That check comes
first**, before any 3.5 h link.

**Checked (C-synth, 2026-11-09).** Three projects from `4440bf9`, run in
`build:/pub/scratch/msears/frp_csynth_4440bf9`; script `.claude/2_ARTIFACTS/scratch_45/frp_csynth_20261109.sh`.

- **`step_beats`: frp takes.** The report shows `yes(frp)`.
  - **The stall is gone.** In the generated RTL, the stall `ap_block_pp0_stage1_11001` is the constant `1'b0`.
    In the default pipeline, HLS estimated that net's fanout at **96,780**.
  - **What replaces it.** A valid-bit shift register (`frp_pipeline_valid`), plus one output FIFO for each of
    the loop's four outputs: `pf_gmem11/12/17` and `pf_new_probes`. These four are exactly the `full_n`
    sources in the routed dump. Each FIFO's depth is `NUM_STAGES * writes + 1`.
  - **Cost.** HLS's estimate moves by −175 FF / −40 LUT across the whole CU, which is noise. The real cost
    of the output FIFOs will only show in Vivado.
- **`merge_beats`: frp is refused.** HLS says *"Disabling free running pipeline (frp) … because it has
  MAXI read/write access"*. That pipeline's stall fans out to 112,177 (HLS estimate) and stays.
  - Making it eligible means moving its DDR reads (`fused_ops`, and the `next_grad` beats) into a reader
    process that streams them in.
  - The reader would have to walk the same op list to compute the addresses.
  - After that, `merge_beats` reads only FIFOs and frp can apply.

**An alternative that keeps the loop as it is.** Move the AXI access out into its own small dataflow
process. `read_beat_range` already does this for every other input. For `merge_beats`, a reader would
stream `fused_ops` into a FIFO, so the loop's stall comes from a nearby `empty_n` instead of a distant
adapter. This shortens the wire but does not remove the fanout. `combine_beats` (53 endpoints) is the
evidence that it helps a lot.

---

## 3. STEP's die table

**The plain idea.** Each of the 16 lanes needs its own copy of a small lookup table, 128 rows × 5 floats
(die bounds and area), so all 16 can look up a row in the same cycle. The table is loaded once from DDR,
then read every beat.

**What the code does** (`step_stage`, `4440bf9`):
- `table_BRAM[LANES][SLOT_TABLE_ROWS]` holds 16 copies. `ARRAY_PARTITION dim=1` splits them, and the
  struct is split into 5 fields.
- The `load_table` loop (II=1) reads `slot_table_DDR[row]` and writes all 16 copies.
- The `step_beats` loop reads `table_BRAM[j][row_j]`, where `row_j` is lane j's own row.

**What it became in hardware.** The routed cell names (`table_BRAM_die_hi_y_12_U/ram_reg_0_63_17_17/SP/RAMS64_INST`)
show **single-port distributed RAM**: one bit wide, 64 deep, with one address input shared by reads and
writes. So:
- Each 128-row copy is two 64-deep halves.
- Every bit of every field of every lane is a separate primitive.
- **Every one of them has an address mux** choosing between `load_table`'s write row and `step_beats`'
  read row.

**What the dump shows.** 4,142 failing endpoints, all at these LUTRAMs:

| source | endpoints |
|---|---|
| `full_n` of `new_probes` + `next_node_y`'s write buffer (STEP's **output** stall, §2) | 2,024 |
| `load_table`'s pipeline registers (`row` at stage 39, a compare at stage 35) | ~1,700 |

The table therefore has two problems on top of each other:
1. The **shared address port** carries both loops' addresses through a mux.
2. That mux and the read address are clocked by `step_beats`' pipeline enable, so **STEP's output stall
   reaches all ~5 K LUTRAM primitives**.

**Why "burst then replicate" would not help much.** That fix assumes the AXI handshake drives the write
enables. In fact none of the table's failing sources is `slot_table`'s AXI port (`gmem19`). A separate
replicate loop would still share the one address port with the reads, and the read side would still hang
off STEP's stall.

**What would target it** (ranked; neither one is measured yet):
- **(a) Give the table separate read and write ports.**
  `#pragma HLS BIND_STORAGE variable=table_BRAM type=ram_s2p impl=lutram`. Simple dual-port LUTRAM has its
  own write address, so the address mux disappears and `load_table` no longer touches the read path. It
  is a one-line change, with a small LUTRAM cost.
- **(b) Fix STEP's output stall (§2).** This removes the 2,024 endpoints whatever the table is built as.

---

## 4. The shared slot ring

**The plain idea.** The ring is 256 small memories that carry each borrowed slot's value between the beat
loop and the borrower's block. COMBINE uses it to *gather* gradients in. STEP uses it to *scatter*
positions out. The two passes never run at the same time, so the code declares the ring once and hands it
to both. Saves BRAM, fair enough. In hardware, though, "used by two places" means **every one of the 256
memories gets a mux in front of each port**. The mux is steered by "which pass is running", and wired to
both `merge_stage` and `send_stage`, which the placer cannot put in the same spot.

**What the code does.**
- `ring_BRAM[MAX_BORROWERS=4][2][BANKS=32][RING_ROWS=256]`, with dims 1–3 completely partitioned, makes
  **256 BRAMs**, `ram_2p`.
- It is declared in `iteration_update_CU` and passed into both `combine_pass` (`merge_stage`) and
  `step_pass` (`send_stage`). **Confirmed.**

**What the dump shows.** 4,162 failing endpoints at `ring_BRAM_*`, at the full WNS −0.561 ns. Mostly 2
logic levels, i.e. a mux. By source:

| source | endpoints |
|---|---|
| top-level state: `step_reg` (the mode), `ap_CS_fsm`, `owned_g_filler` | 2,530 (61 %) |
| `combine_pass` | 821 |
| `step_pass` | 725 |

So the mux select, "is this COMBINE or STEP", is the biggest contributor. Each control bit fans out to the
address, data and write-enable pins of 256 BRAMs.

**The proposed fixes.**
- **(i) One `exchange_stage` that owns the ring.** It takes a mode input and contains both the merge and
  the send logic. The ring then has one owner, placed next to it, and the mode becomes a local register
  rather than a top-level one. Cost: a refactor of `merge_stage` + `send_stage`. Because it touches the
  ring, it needs both RTL co-sims.
- **(ii) One ring per pass.** Rejected: +256 BRAM, and the top is already at 52 % BRAM.

Unlike §2 and §3, this one is about the *top*. The update CU closes alone with the same ring. Leave it
until §2/§3 have been measured.

---

## 5. Congestion directives (the free first try)

**The plain idea.** Without touching the design, tell the tools to trade wire length for elbow room:
- **The placer** spreads logic out instead of packing it tightly, so no neighbourhood runs out of tracks.
- **Physical optimization** works harder at copying high-fanout drivers (fewer pins per copy) and at
  moving registers along long paths.
- **The router** uses alternative paths through the logic tiles.

**The Vivado names, as they really are on Versal in 2022.2.** I checked these against Vivado 2022.2 on
`build`, using a Versal part.
- `Congestion_SpreadLogic_high` is an **implementation strategy**, not a `place_design` directive. On
  Versal it expands to:
  - place `AltSpreadLogic_high`
  - phys_opt `AggressiveExplore`
  - route `AlternateCLBRouting`
  - opt `Default`
- The baseline update-CU link used the default directives for all four steps.

**Running now.** Directory `build:/pub/scratch/msears/update_link_4440bf9_cong`. Script:
`.claude/2_ARTIFACTS/scratch_45/link_update_cu_cong_20261109.sh`.
- **Same `.xo` as the baseline** (copied), same `no_bufg` hook, same 250 MHz.
- **Only those three directives differ.** They are set one by one, not by strategy name, so the hook is
  untouched.
- **What it costs.** If the directives help, they cost nothing in the design. Spreading lengthens the
  wires that were not congested, so WNS alone can go either way.

**Result (routed 2026-11-09 19:45): no help.**

| metric | default directives | congestion directives |
|---|---|---|
| post-route WNS | +0.021 ns | +0.034 ns (the same, within ~0.35 ns build noise) |
| router global congestion | level 5 | **level 6** |
| router timing congestion | level 6 | level 6 |
| SOUTH hot spot, global | 32×32, 4.67 % of tiles | 64×64, 5.50 % |
| "Congestion is preventing the router…" warning | yes | yes |

Spreading made the hot spot larger, not smaller. Congestion rose in 11 of the 12 direction ×
global/long/short cells of the router's table. The wiring demand comes from the design's structure (§2–§4),
and place-and-route settings cannot spread it away. **Don't carry these directives into the top's link.**
A near-critical-path dump of this run is queued: `build:~/timing_tools/cong4440_near.csv`.

**How the result will be judged** (build noise is ~0.35 ns, so not WNS alone):
- the router's global/timing congestion level, now 5 / 6;
- endpoints within 0.1 ns of failing. A baseline dump of these is running now
  (`build:~/timing_tools/upd4440_near.csv`).

---

## What I would do next (Mark's choice)

The brief's default Phase 2 was fixes 2 + 3 + directives together. In light of the corrections, I would
first test each fix by itself, to keep the per-change record you asked for:

1. **Directives alone.** Running now.
2. **Cheap HLS checks, minutes each, no link.**
   - Does `style=frp` take on `merge_beats` and `step_beats`?
   - Does `ram_s2p impl=lutram` on `table_BRAM` remove the address mux?

   Both stay bit-exact by construction, so they need tier 1 + `check-iteration-update` + `check-top`.
3. **One update-CU link** with whichever of those take, plus the better directives.
4. **The ring refactor (§4)** only if the relinked top still fails.

Not done: no code was changed, and I have not classified the top's paths by *source physical location*.
A device-view congestion map of the top would show whether the hot spot is the BRAM columns (ring) or
the adapter column (m_axi).

## The STEP / COMBINE split (`ece777a`)

Mark asked for two smaller CUs. The only hardware the two modes shared was the ring and its muxes; every other
stage was already a separate instance. So the split gives each CU its own ring:

| file | what it holds |
|---|---|
| `pl/src/modules/update_combine_CU.hpp` | `merge_stage`, `combine_stage`, the combined writer; one axis per call |
| `pl/src/modules/update_step_CU.hpp` | `step_stage`, `send_stage`, the device BB step length |
| `pl/src/modules/iteration_update/update_streams.hpp` | scalars, norms layout, segment walk, DDR readers and writer |
| `pl/src/modules/iteration_update_CU.hpp` | a mode dispatcher, kept for the harnesses and standalone synth |

Bit-exact everywhere (tier-1, `check-iteration-update`, `check-top`, both RTL co-sims). Top C-synth, the
commit before (`3fabc66`) against the split (`ece777a`):

| top C-synth estimate | before | split |
|---|---|---|
| Multiplexer LUT | 14,466 | 1,666 |
| FF | 732 K | 725 K |
| DSP | 1,118 | 1,118 |
| Memory BRAM_18K | 256 | 512 (+128 tiles) |

The 12.8 K mux LUTs are the ring's mode select; the cost is the second ring.
## frp on `step_beats`, routed (update CU alone)

| run (update CU alone, 250 MHz) | global / timing congestion | within 0.1 ns | worst slack | ring_BRAM ends | table_BRAM ends |
|---|---|---|---|---|---|
| baseline `4440bf9` | 5 / 6 | 22 | +0.021 | 12 | 0 |
| congestion directives | 6 / 6 | 118 | +0.034 | 28 | 0 |
| frp on `step_beats` | 6 / 6 | 1,116 | +0.000 | 103 | 224 |

frp did not help. The largest source is still gmem1's `dout_vld` (372), which belongs to `merge_beats` and is
untouched by frp. A run that lands right at 0 slack crowds endpoints just above it, so the count overstates
the difference; the congestion level going from 5 to 6 is the cleaner signal.

The split top is routed twice so the two changes separate: with frp in
`build:/pub/scratch/msears/top_link_split_ece777a`, without it in
`build:/pub/scratch/msears/top_link_split_nofrp_ece777a`.

## The split top, routed (11-10)

| top, 250 MHz | global / timing congestion | routed WNS | failing endpoints | within 0.1 ns | ring_BRAM ends |
|---|---|---|---|---|---|
| before the split, `4440bf9` | 6 / 7 | -0.561 | 35,403 | 35,403 | 4,162 |
| split + frp on `step_beats` | 6 / 7 | -0.340 | 29,601 | 45,735 | 4,011 |
| split, no frp | 5 / 6 | **-0.015** | **6** | 1,041 | 120 |

The split, without frp, is what moved the design: one level less congestion on both estimates and six failing
endpoints left, all within 15 ps. frp made the same top worse (-0.340), matching its result on the update CU
routed alone, so the pragma is removed from `update_step_CU.hpp`. The remaining near-critical endpoints are spread
across `hpwl_gradient_CU` (383), `step_pass` (279) and NoC/DSP sources; no single source dominates any more.
