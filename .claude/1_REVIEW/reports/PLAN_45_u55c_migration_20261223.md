# PLAN #45: moving the full design from the VCK5000 to the Alveo U55C

2026-12-23. Investigation and plan only: nothing was ported, no xclbin was built, no card was used.

**Status 2026-12-26. Mark: start steps 1 to 3; 32-bit gradient words are fine for now; the U55C is the PL-only comparison point against
the AI Engine design; the V80 is a possible later step.** Card comparison: [[EXPLAINER_45_u55c_vs_vck5000_20261224.md]].

| step | state |
|---|---|
| 1 platform | **On build02** (`xilinx_u55c_gen3x16_xdma_3_202210_1`, Vitis 2022.2; LUT, DSP and die figures as in section 1). It lists no hardware emulation, so step 8 has software emulation only. The cards' current shell is not checked: they need a reservation. |
| 2 place and route | `pl/synth/u55c_card`, run `build02:/pub/scratch/msears/u55c_card_1` at 200 and 250 MHz, started 12-24. No xclbin. **Result not read:** the connection to build02 dropped (12-26). It has a stand-in for the FFT, so SLR1 is lighter than the real design by about 98 K LUT and 832 DSP. |
| 3 32-bit words | **Done offline** (`c1f1905`): `-DPL_SLOT_BITS=32`. The zeroing pass is rewritten and runs a row every cycle. All 28 ISPD designs need at most 29 bits over whole placements (November suite, `DSE_20261112_112602`). Synthetic movable macros overflow 32 bits, as expected for MMS. The full design is bit-exact vs sw_flat on 5 ISPD designs, 30 launches each, at 32 bits, at 36 bits and in float; the planted mistakes are caught; `check-wa-fixed` passes. HLS for the U55C: 256 URAM, every loop II=1, 3.60 ns estimated against the 3.33 ns target (4 ns at 250 MHz). |

The VCK5000 design with the WA gradient on the AIE stays the top priority (Mark, 2026-12-10). This plan is a second,
PL-only target and does not reopen that decision.

**How numbers are marked.** [M] measured by us (tool or card, source given). [D] AMD or ETH document. [E] estimate, basis given.

## 0. Answer

1. **It fits, on paper.** All our PL kernels compile for the U55C without a source edit, and their loops keep their rate [M].
   The whole design needs about 63 % of the LUTs, 56 % of the URAM and 44 % of the DSPs [M per kernel, Vivado; FFT from HLS].
2. **The binding limit is URAM shape, then the crossings between the chip's three dies.** The U55C has twice the VCK5000's
   URAM blocks, but our words fill only half of each block there. The gradient grows from 256 to 512 blocks [M], and one die
   has 320 [D]. A small change brings it back to 256 (section 3) [M, Vivado].
3. **Moving alone does not make it faster.** At the same 200 MHz the port is about equal to the routed VCK5000 design:
   ~47 ms against ~48-53 ms per iteration on bigblue4 [E]. The gain needs 250 MHz (~38 ms) and more density lanes (~33 ms).
4. **It is easier than the VCK5000 in one way and harder in another.** Easier: no AIE, no NoC slots, an ordinary XRT flow.
   Harder: every memory port sits on the bottom die, and each buffer has to be placed on a memory channel by hand.
5. **Recommendation:** do steps 1 and 2 only (platform check, then a place-and-route of the kernels we already have). They need
   no card, and little new code. Decide on the rest from the clock that build reaches.

Not established, because the ssh portal was closed: whether the U55C platform is installed on the build servers, and which
shell the U55C cards run now. That is step 1.

## 1. The two cards

| | VCK5000 (VC1902) | Alveo U55C (XCU55C) | what it means for us |
|---|---|---|---|
| LUT | 899,840 [D] | 1,303,680; **1,146,240** after the shell [D] | 1.3x |
| FF | 1,799,680 [D] | 2,607,360; 2,292,480 after the shell [D] | 1.3x |
| DSP | 1,968 DSP58, each can do a float add or multiply [D] | 9,024 DSP48E2; 8,376 after the shell [D] | 4x the count, but a float operation takes several plus LUTs |
| BRAM (36 Kb) | 967 [D] | 2,016; 1,776 after the shell [D] | 1.8x |
| URAM (288 Kb) | 463; can be 4K x 72, 8K x 36, 16K x 18, 32K x 9 [D, M] | 960; **only 4K x 72** [D] | 2x the blocks, but a 36-bit word wastes half of one |
| AI engines | 400 tiles [D] | none | the FFT and the gradient move to PL |
| dies (SLRs) | 1 | 3, stacked | paths between dies are slow and must be registered |
| wires across each die boundary | n/a | ~23,040 (3,840 LAGUNA sites x 6) [M site count, local Vivado; wires derived] | section 5 |
| memory | 16 GB DDR4 behind a hardware network (NoC) [D] | 16 GB HBM2 [D] | capacity is no issue on either |
| channels | one memory as we see it | 32 pseudo-channels of 512 MB [D] | each buffer lives on one channel |
| bandwidth, all ports | 47-55 GB/s sustained [M, card] | 460 GB/s peak [D]; 425 GB/s measured on the sister card U280 [D, Shuhai paper] | ~8x |
| bandwidth, one port | 12.5-13.6 GB/s read [M, card] | 14.4 GB/s peak per channel [D] | the same: more bandwidth only comes from more ports |
| memory latency | not compared | HBM 107 ns against DDR4 73 ns on the U280 [D, Shuhai] | small effect: our accesses are long bursts |
| memory ports available | 23 NoC slots, all used [M] | 32 HBM ports, all on the bottom die (SLR0) [D] | our PL-only design needs 22 |
| clock | 200 MHz routed, margin 0.005 ns [M] | shell default 300 MHz [D]; ours unknown | step 2 measures it |
| power | 225 W limit [D]; 27-41 W measured under our load [M, card] | 115 W design power, 150 W limit [D] | ours on the U55C is unknown until a card run |
| host link | PCIe Gen4 x8 platform (gen4x8 qdma) | PCIe Gen3 x16 platform (gen3x16 xdma) [D] | the host moves little data per iteration |
| platform | `xilinx_vck5000_gen4x8_qdma_2_202220_1` | `xilinx_u55c_gen3x16_xdma_3_202210_1` [D] | |
| tools | Vitis 2022.2, XRT 2.18 | made with 2022.1; AMD's table appears to list 2022.2 as supported [D, read from flattened text; confirm in step 1] | probably the same tool version |
| emulation | sw_emu only, because of the AIE | sw_emu only: the platform lists no hardware emulation [M, 12-24] | no gain |
| cards at ETH | 2 on `hacc-gpu-u55c-01` (`ssh vck`) [M, seen 2026-09-10] | 2 on the same host [M], plus 1 each on `hacc-u55c-01..12` [D, HACC docs] | far easier to book |
| booking | HACC booking site | same site: at most 5 h per slot, up to 2 weeks ahead, comment required; no JTAG group needed for XRT cards [D, HACC docs] | |

Per die on the U55C, after the shell (UG1120) [D]:

| die | LUT | FF | BRAM | URAM | DSP | also |
|---|---:|---:|---:|---:|---:|---|
| SLR2 (top) | 395,040 | 790,080 | 600 | 320 | 2,928 | host memory port |
| SLR1 | 364,320 | 728,640 | 576 | 320 | 2,784 | |
| SLR0 (bottom) | 386,880 | 773,760 | 600 | 320 | 2,664 | all 32 HBM ports |

## 2. What the design uses

### 2.1 On the VCK5000 today

`full_card_12`, placed and routed, whole device [M, [[REPORT_45_cut_the_fat_20261222.md]]]: 364 K LUT, 485 K FF, 531 BRAM,
404 URAM (87 %), 650 DSP, 74.6 % of the slices, 23 of 23 memory slots.

By kernel, plus the two PL kernels that stand in for the AIE work on a PL-only card:

| kernel | LUT | FF | BRAM36 eq. | URAM | DSP | source |
|---|---:|---:|---:|---:|---:|---|
| update_CU, 8 ports | 155.3 K | 229.0 K | 136 | 0 | 281 | [M] Vivado, kernel alone |
| density_CU, 2 lanes | 125.3 K | 150.7 K | 72 | 132 | 236 | [M] Vivado, kernel alone |
| WA mover (feeds 112 AIE tiles) | 76.4 K | 83.5 K | 196 | 256 | 133 | [M] routed |
| field mover (feeds 72 AIE tiles) | 11.7 K | 12.1 K | 95 | 16 | 0 | [M] routed alone |
| *PL gradient R24n36, replaces the WA mover* | 140.7 K | | 162 | 256 | 288 | [M] routed alone, 250 MHz, margin 0.028 ns |
| *efield_CU, PL before and after the FFT* | 24.3 K | 50.4 K | 95 | 16 | 280 | [M] routed |

### 2.2 The same kernels compiled for the U55C

Vitis HLS 2022.2, part `xcu55c-fsvh2892-2L-e`, sources unchanged except in the packed row. All [M].

| kernel | HLS clock target | HLS delay | main loops | URAM | DSP | LUT, HLS | FF, HLS | BRAM36 eq. |
|---|---|---|---|---:|---:|---:|---:|---:|
| update_CU | 4.0 ns | 2.92 ns | every cycle asked for is met | 0 | 682 | 290 K | 422 K | 221 |
| density_CU, 2 lanes | 3.33 ns | 2.82 ns | met | **264** | 896 | 330 K | 332 K | 27 |
| PL gradient R24n36 | 3.33 ns | **3.60 ns, misses** | met | **512** | 481 | 361 K | 283 K | 200 |
| PL gradient, 32-bit words, packed (section 3) | 3.33 ns | 3.60 ns in the main loops; 4.75 in the zeroing pass | met, except the zeroing pass | **256** | 481 | 436 K | 306 K | 200 |
| fft_CU, 1,024 points, one core (branch `u55c`) | | 2.43 ns | met | 0 | 104 | 12.3 K | 18.8 K | 10 |
| efield_CU | 3.33 ns | 2.43 ns | met | 16 | 808 | 104 K | 155 K | 64 |

HLS over-counts LUTs and FFs. **Vivado's synthesis of the same kernels, each alone, for the U55C** [M; the FFT row is HLS x 8]:

| kernel | LUT | against VCK5000 | FF | BRAM36 eq. | URAM | DSP |
|---|---:|---:|---:|---:|---:|---:|
| update_CU | 203.1 K | 1.3x | 254.8 K | 136 | 0 | 682 |
| density_CU, 2 lanes | 191.5 K | 1.5x | 228.0 K | 67 | 264 | 900 |
| PL gradient, 32-bit words, packed | 168.6 K | 1.2x | 151.8 K | 153.5 | 256 | 432 |
| efield_CU | 60.8 K | 2.5x | 87.2 K | 95 | 16 | 808 |
| 8 fft_CU cores | 98.2 K | none there | 150.6 K | 80 | 0 | 832 |
| **total** | **722 K** | | **872 K** | **532** | **536** | **3,654** |

Most likely the LUTs grow because a DSP48E2 has no float unit, so part of every float operation moves into LUTs (not broken down here). The update row is scheduled for 4 ns and
its VCK5000 figure for 2.5 ns; the others are 3.33 ns.

**DSP.** The count grows 1.5x to 3.8x per kernel, for that reason and because the multiplier is 27 x 18 bits. The total is under half
the card, so DSP is not a limit.

### 2.3 Does it fit?

Yes. Share of what the shell leaves free:

| | 8 FFT cores | 16 FFT cores |
|---|---:|---:|
| LUT | 63 % | 72 % |
| FF | 38 % | 45 % |
| BRAM | 30 % | 34 % |
| URAM | 56 % (83 % without the packing) | same |
| DSP | 44 % | 54 % |
| memory ports | 22 of 32 | same |

Not counted: the memory switch logic v++ adds and the registers between dies.

**By die**, with the layout of section 4 and 8 FFT cores:

| die | holds | LUT | URAM | DSP |
|---|---|---:|---:|---:|
| SLR2 | density_CU | 48 % | 264 of 320 | 31 % |
| SLR1 | gradient, FFT cores | 73 % | 256 of 320 | 45 % |
| SLR0 | update_CU, efield_CU | 68 % | 16 of 320 | 56 % |

For comparison, full_card_12 filled 74.6 % of the VCK5000's slices and needed several rounds of floorplanning. The U55C starts at a similar density in its
fullest die. **It fits, but it is not a roomy fit.** Update, efield and the FFT together would fill 94 % of SLR0's LUTs, so they must be split.

**Memory capacity.** The largest design needs 608 MB in 38 buffers, and its largest buffer is 92.5 MB [M: the real host's upload code,
run with the sizes printed]. Every buffer fits inside one 512 MB channel, so none has to be split for size.

| design | total | largest buffer (records) | one slot array | chunks |
|---|---:|---:|---:|---:|
| mms/newblue7 | 608.3 MB | 92.5 MB | 24.6 MB | 3 |
| mms/bigblue4 | 579.1 MB | 80.6 MB | 23.7 MB | not noted |
| ispd2005/bigblue4 | 544.0 MB | 80.6 MB | 22.0 MB | 3 |
| ispd2015/superblue12 | 217.3 MB | 37.8 MB | 7.9 MB | not noted |

## 3. The URAM problem and its fix

A URAM block holds 288 Kbit. On Versal it can be 36 bits wide and 8K deep. On the U55C it is always 72 bits wide and 4K deep.
Our slot arrays store one 36-bit word per address, so on the U55C half of every row is empty and the count doubles.

The fix is to put two neighbouring words in one row, and to write only the half that changes.

```
NOW, one word per row              PROPOSED, two words per row
row 0 | slot 0 |  empty  |         row 0 | slot 0 | slot 1 |
row 1 | slot 1 |  empty  |         row 1 | slot 2 | slot 3 |
gradient: 512 blocks, two dies     gradient: 256 blocks, one die
```

What was tried here, all for the U55C part:

| form | URAM for one 32K-word bank | a read and a write every cycle? |
|---|---:|---|
| 36-bit words, one per row (today) | 8 [E, from 512 blocks over 64 banks] | yes [M] |
| 36-bit words, two per row, three ways of writing it | 4 [M, Vivado] | **no, every second cycle** [M] |
| 32-bit words, two per row, one HLS pragma | 4 [M, Vivado] | **yes** [M] |

HLS can write part of a row only in 8-bit steps, and 36 is not a multiple of 8. So the word has to be 32 bits.

**On the real gradient kernel** (scratch copy, not committed): 32-bit words and two pragmas give **256 URAM**, and the main loops still
take a beat every cycle with the same delay as before (3.60 ns) [M, HLS; URAM also Vivado]. Two costs:

- More LUTs, from choosing the half of each row: HLS counts 75 K more (361 K to 436 K). Vivado gives 168.6 K for the packed kernel; the unpacked one was not run in Vivado.
- The small pass that zeroes the gradient now reads each row before writing it: 2 cycles a row and 4.75 ns. The rate costs nothing [E], since it
  clears two beats a row beside a load of one. The delay is too long for 250 MHz, so that pass must be rewritten to clear whole rows. Not tried yet.

**Is 32 bits enough?** Over whole placements of four ISPD designs (fft_a, pci_bridge32_b, adaptec1, bigblue4) the largest sum needed 29 bits;
mms/bigblue4 needed 35 [M, [[REPORT_45_cu_r24_20261112.md]]]. The November suite recorded the same for all 28 ISPD designs: 29 bits at most [M].
So 32 bits cover ISPD2005 and ISPD2015 with 3 bits to spare. It does not cover MMS, which is parked. The word saturates and counts it, so an overflow is
caught, not silent. If MMS is wanted later, keep the top 4 bits in BRAM: about 228 blocks [E: 2M words x 4 bits], and there is room.

Density also doubles (132 to 264), but 264 fits on one die, so it can stay as it is.

Ruled out for now: halving the on-chip slot capacity. With 512K slots superblue12 needed 3 chunks instead of 2, and the packer had not
finished newblue7 or bigblue4 after 300 s [M, on a machine that was swapping, so not conclusive].

## 4. Now and proposed

```
NOW: VCK5000, full_card_12 (routed, 200 MHz)

  host -- PCIe --> DDR4, 16 GB, one memory
                     |
        hardware network (NoC), 23 slots, all used
        |8             |4              |4               |7
  +-----------+  +------------+  +-------------+  +------------+
  | update_CU |  | density_CU |  | field mover |  | WA mover   |     PL, one die
  +-----------+  +------------+  +------+------+  +-----+------+
                                    16 streams       8 streams
                                 +------+------+  +-----+------+
                                 | field math  |  | WA gradient|     AI engines
                                 | 72 tiles    |  | 112 tiles  |
                                 +-------------+  +------------+

PROPOSED: Alveo U55C, PL only

  SLR2  +----------------------------+
        | density_CU       264 URAM  |  4 ports, room for more lanes
        +-------------+--------------+
  ====== die boundary: registers on every crossing signal =====
  SLR1  +-------------+--------------+ +---------------------+
        | WA gradient      256 URAM  | | 8 fft_CU cores      |
        | 6 ports, two words per row | | (replace the AIE)   |
        +-------------+--------------+ +----------+----------+
  ====== die boundary ====================== 16 streams =======
  SLR0  +-------------+--------------+ +----------+----------+
        | update_CU        8 ports   | | efield_CU  4 ports  |
        +-------------+--------------+ +----------+----------+
                      |        22 of 32 ports     |
        +-------------+---------------------------+----------+
        | HBM2, 16 GB: 32 channels x 512 MB                  |  <-- PCIe -- host
        +----------------------------------------------------+
```

The proposed kernel set is not new. `pl/synth/placer_pl/` already links `update_CU`, `hpwl_gradient_pl`, `density_CU_top` and `efield_CU_top`,
with a host loop (`host/sw_flat/placer_pl_loop.cpp`). Only its FFT is on the AIE.

**Which kernel goes on which die is a proposal [E].** Update has the most ports, so it goes next to the memory. The FFT
cores talk only to `efield_CU` and touch no memory, so they are the easiest piece to move up a die.

**Wires across the lower boundary.** Density (4 ports) and the gradient (6 ports) reach HBM through it. Counting ~650 wires per direction used
on a 512-bit port gives ~7,600, plus ~1,000 for the FFT streams: ~8,600 of ~23,000 [E]. That is under 40 %, before pipeline and control wires. It fits, but every one needs registers.

## 5. Buffers onto HBM channels

Rule: a channel gives 14.4 GB/s at most, for reads and writes together. A 512-bit port moving a beat every cycle asks for 12.8 GB/s at
200 MHz and 16 at 250 MHz. So two arrays that stream at the same time go on different channels.

Two places need care, because two or more ports read **one** buffer:

- **Records.** The gradient reads alternate 4 KB blocks through two ports. One channel would take ~3.1 ms per axis for bigblue4's 40 MB, against
  2.5 ms of computing at 250 MHz [E: 629,465 beats, 13 GB/s]. Fix: upload the records twice, to two channels. It costs 92.5 MB at most and is a host-only edit.
- **Field.** `efield_CU` keeps four 4 MB matrices in one 16.8 MB buffer and reads and writes it with four ports. On one channel the solve takes at least ~3.9 ms
  [E: 6 passes x 8 MB at 13 GB/s], against 2.69 ms measured on the VCK5000. Each pass reads one matrix and writes a different one, so giving each
  matrix its own channel halves that to ~2 ms. This needs a kernel edit: a start address per matrix, instead of a fixed step.

| channel | buffer | ports that reach it |
|---|---|---|
| 0-3 | node x and y, both state sets | update gmem1, gmem2 |
| 4-7 | probe x and y, both state sets | update gmem3, gmem4; density gmem0, gmem1; gradient gmem3 |
| 8-11 | gradient x and y, both state sets | update gmem3-5; gradient gmem4 |
| 12, 13 | force x, force y (and the zero force) | update gmem1, gmem2; density gmem3 |
| 14 | inverse preconditioner | update gmem5 |
| 15 | slot words, slot table, owners, norms | update gmem6 |
| 16, 17 | records, and the second copy | gradient gmem1; gradient gmem2 |
| 18 | movable flags | update gmem7 |
| 19 | fused operations | update gmem8 |
| 20 | footprint indices, slow slots, footprints, fixed base, overflow excess | density gmem0-2 |
| 21-24 | the four field matrices (rho, scratch, Ex, Ey) | field, 4 ports; density gmem0 |
| 25 | chunk table, group ends, offset tables, exp table, macro beats, HPWL totals | gradient gmem0, gmem1, gmem3, gmem5; update gmem6; density gmem2 |
| 26, 27 | scratch gradient x and y (first iteration only) | update gmem3, gmem4 |
| 28-31 | free | |

Current and next state swap roles every iteration, so each port must reach both sets. In the link file a port gets a range (`sp=<kernel>.<port>:HBM[a:b]`).
A wide range can cost bandwidth, because a request may cross the memory switch sideways. How much is unmeasured: step 3 measures it.

## 6. Speed

bigblue4, one iteration, milliseconds. All totals are [E], built from stages measured on the VCK5000 card at 250 MHz and scaled by clock.

| stage | VCK5000 today, 200 MHz | U55C, 200 MHz | U55C, 250 MHz | U55C, 250 MHz, 4 deposit lanes |
|---|---:|---:|---:|---:|
| deposit | 15.6 | 15.6 | 12.5 | 7.0 |
| gather, both axes | 15.9 | 15.9 | 12.7 | 12.7 |
| field | 2.7 | 3.9 | 3.1 | 3.1 |
| update (STEP and COMBINE) | ~13-17 | 10.3 | 8.3 | 8.3 |
| host | 1-2 | 1-2 | 1-2 | 1-2 |
| gradient, both axes, beside density | (31-39) | (10.7) | (8.5) | (8.5) |
| **total, gradient overlapped with density** | **~48-53** | **~47** | **~38** | **~33** |

- XPlace on an RTX 3090 takes ~10 ms per iteration. None of these columns beats it.
- The U55C's much faster gradient is hidden, because density takes longer anyway. **Density is the bottleneck on both cards.**
- HBM's 460 GB/s mostly goes unused: only update is limited by memory today.
- What pays on the U55C is the free area beside density in SLR2 (half the die): more density lanes, and one gather pass for both axes (12.7 to ~6.5 ms,
  [[PLAN_45_density_chain_10ms_20261126.md]]). The second helps the VCK5000 as well.
- Field assumes 8 FFT cores, one sample per cycle each: 786 K cycles for six passes. With 16 cores it is half, if the matrices are on separate channels.

## 7. Inventory

| piece | file | verdict | why |
|---|---|---|---|
| `update_CU` | `pl/src/update_CU.cpp` | **unchanged** | compiles, meets the target [M] |
| `density_CU_top`, deposit and gather | `pl/synth/density_CU/density_CU_top.cpp`, `pl/src/modules/bin_density_CU.hpp`, `density_force_CU.hpp` | **unchanged** | compiles, meets the target [M]; 264 URAM fits one die |
| PL gradient, fixed point | `pl/src/hpwl_gradient_pl.cpp`, `pl/src/modules/hpwl_gradient/fixed_passes.hpp`, `modules/hpwl_gradient_CU.hpp` | **edit** | 32-bit packed slot words; the 27 x 24-bit multiplies in stage B miss 300 MHz |
| PL gradient, float | `wa_gradient.hpp`, `wa_sums.hpp`, `slot_arrays.hpp` | **not used** | asks for Versal-only float DSPs (`impl=primitivedsp`) |
| field solve around the FFT | `pl/src/modules/efield_CU.hpp`, `pl/synth/efield_CU/efield_CU_top.cpp` | **edit** | a start address per matrix; stream type at the FFT boundary |
| FFT, AIE graph | `efield_card/efield_graph.cpp` | **replace** with `fft_CU` | no AIE. `fft_CU` exists on branch `u55c`, same input and output convention, error 1.25e-7 [M] |
| adapter: 2 samples per cycle to 1 | new, small | **new** | an AIE lane carries 2 complex samples a cycle, a core takes 1 |
| WA gradient on AIE, its mover and packet streams | `pl/synth/hpwl_gradient_aie*`, `aie/wa_group/` | **dropped** | the PL gradient replaces them |
| field math on AIE and its mover | `pl/src/modules/efield_aie_CU.hpp`, `pl/synth/efield_aie_CU/` | **dropped** | `efield_CU` does that math in PL |
| PLIO streams | 24 `stream_connect` lines in `pl/synth/full_card/link.ini` | **replace** | kernel-to-kernel streams, or `fft_CU` inside `efield_CU_top` |
| memory ports | `link.ini` | **replace** | `sp=` lines from section 5; `slr=` lines |
| NoC settings | `noc_qos.tcl` | **dropped** | no NoC |
| floorplan | `pblocks.tcl`, `no_bufg.tcl` | **replace** | VC1902 regions; the U55C needs die assignment and registers between dies |
| build scripts | `pl/synth/placer_pl/build.sh` | **edit** | platform and part as variables, no `aiecompiler`, no `libadf.a`, no `v++ -p` step |
| area script | `pl/synth/full_card/ooc/` | **done here** | takes `PART` now |
| host loop | `host/sw_flat/placer_pl_loop.cpp` | **edit** | `allocate()` must pick the channel; records twice; field as four buffers |
| slot packer | `host/sw_flat/packer/` | **unchanged** | slot capacity stays 1 M |
| goldens and offline gates | `host/sw_flat`, `make -C pl test`, `check-*` | **unchanged**, plus one width | sw_flat needs a 32-bit `wa_widths` entry |

**Result differences between the cards.** The U55C gradient is checked bit for bit against sw_flat's fixed-point model. The VCK5000's AIE gradient is checked against
its own tile model. So the two cards will give slightly different trajectories; each is checked against its own golden.

## 8. Steps

Effort is calendar days for Mark plus agent sessions, including waiting for tools. Basis is this repo's history: the full_card kit went from first link to
fully routed in 9 days and 12 builds (12-14 to 12-23); the placer_pl host loop and link took 18 days (11-26 to 12-14); `ddr_bandwidth` took 2 days (11-02 to 11-04).

| # | step | deliverable | check that proves it | needs | main risk | effort [E] |
|---|---|---|---|---|---|---|
| 0 | compile for the U55C | sections 2 and 3 | done here | | | done |
| **1** | **is the platform there?** | platform name, tool version, the cards' current shell | `platforminfo` on a build server; `xbutil examine` on `hacc-gpu-u55c-01` | Mark opens the portal | platform missing: ask HACC admins | under 1 day |
| **2** | **the test that can kill it:** place and route the existing four kernels, FFT streams looped back (`fft_loopback.cpp`), no card | a routed checkpoint, clock, use per die | all nets routed; timing met at 200, then 250 MHz | 1 | die crossings; gradient on two dies if step 3's packing is not in yet | 4-7 days, 3-5 builds |
| 3 | pack the slot words | 32-bit words behind a part switch | sw_flat 32-bit run: zero saturations on all ISPD designs; `check-wa-fixed`, `check-top-full-float` bit-exact; URAM 256 in Vivado | | a design that needs more than 32 bits | 2-3 days |
| 4 | HBM probe on a card | GB/s per port: own channel, shared channel, wide range; idle and load power | table from the card; each port above 10 GB/s | 1, a booking | sideways traffic in the memory switch | 2-3 days, one 5 h slot |
| 5 | FFT in the PL | `fft_CU` cores behind `efield_CU` | `check-efield` and `efield_CU_test` against the reference solve, same bound as today; then synthesis | merge branch `u55c` | frame order between two cores | 4-6 days |
| 6 | gradient timing on DSP48E2 | multiplies split or given one more pipeline stage | bit-exact against sw_flat; HLS and Vivado meet the clock chosen in step 2 | 2, 3 | more latency in the accumulate loop; the zeroing pass (section 3) | 2-4 days |
| 7 | the real link | channel map, die assignment, full route, xclbin | all nets routed, timing met | 2-6 | congestion near SLR0 | 5-9 days |
| 8 | host on HBM | buffer placement in `XrtBackend` | `check-placer-pl` with the software model stays bit-exact; sw_emu of 2 iterations | 5 | XRT buffer placement with port ranges | 3-5 days, beside 7 |
| 9 | card bring-up | a full placement on the U55C | every kernel finishes; positions bit-exact against the model for 10 iterations; then HPWL and ms per stage | 7, 8, a booking | hangs seen only on hardware | 3-6 days, 2-3 slots |
| 10 | buy speed | 4 to 8 density lanes, one gather pass for both axes, 16 FFT cores | same gates, new route, card timing | 9 | routing | separate decision |

Steps 1 to 9: **about 5 to 7 weeks** [E: the sum is 26-46 days, and steps 3, 4, 5 and 8 can overlap others].

**When to stop.**
- Step 2 does not route at 200 MHz within 5 builds: stop. The card is then no better than the VCK5000.
- Step 2 routes at 200 but not at 250 MHz: the port works but is no faster. Continue only if a PL-only comparison is wanted for the thesis.
- Step 4 shows under 10 GB/s per port: redo section 5 before going on.

**Keeping one design, not two.**

| shared, edited once | per card |
|---|---|
| every kernel under `pl/src`, with compile-time switches for slot-word packing | link file, floorplan |
| record format, packer, sw_flat goldens, all offline gates | which FFT and which gradient kernel is linked |
| host loop; the channel map is one table that is empty on the VCK5000 | platform and part variables |

Steps 3, 5, 6 and 8 touch shared code, so each one must also pass the VCK5000's gates. full_card uses the AIE gradient and `efield_aie_CU`, so it is not touched by steps 3, 5 and 6 at all. The `efield_CU` edit is also safe for the older placer_pl build: its four addresses are just consecutive.

## 9. Recommendation

Do steps 1 and 2 now, on build-server time only, while the VCK5000 design goes to the card. Do step 3 beside them, because the gradient has to fit on one die for step 2
to be a fair test. Do not start steps 4 to 9 until step 2 has produced a clock.

On Geert's point that the U55C is easier: true for the tools and card access. Not shown for timing closure, which is what has taken most of our time on the VCK5000.

## 10. Decisions for Mark

1. **Start steps 1 to 3?** About 1 to 2 weeks, no card. Recommended: yes.
2. **32-bit gradient words on the U55C?** They should cover ISPD2005 and ISPD2015 (step 3 checks every design), not MMS. Recommended: yes; the 4 extra bits can come back from BRAM later.
3. **What is the U55C for?** A PL-only point of comparison in the thesis, or the faster design? The first is worth it even at 200 MHz. The second needs step 10 as well.
4. **U55C or V80 as the second card?** Same FFT core either way. The U55C keeps XRT and our host. The V80 pilot estimated 5-7 weeks and needs Coyote in place of XRT.
   Recommended: only one of them, and the U55C if step 2 passes.
5. **Platform.** If step 1 finds no U55C platform on the build servers, may we ask the HACC admins to install it?

## 11. Sources and limits

- AMD: DS978 (U55C data sheet), UG1120 (platforms, per-die resources), UG1393 (HBM channel size and bandwidth), AM007 (Versal URAM shapes). HBM measurements: the Shuhai benchmark paper, on a U280.
- ETH: fpgasystems/hacc documentation (hosts, booking rules).
- Ours: [[REPORT_45_cut_the_fat_20261222.md]], [[REPORT_45_cu_r24_20261112.md]], [[PLAN_45_density_chain_10ms_20261126.md]], branch `u55c` (`fft_CU`).
- Repeat the U55C synthesis: `PART=xcu55c-fsvh2892-2L-e PARALLEL=1 pl/synth/full_card/ooc/ooc.sh <variants> pl`. One at a time on a 31 GB machine.
- **No U55C timing from Vivado here.** The local Vivado can synthesize for this part but reports "non-timing device" when asked for timing. The delays in section 2.2 are HLS estimates.
- **One existing gate fails, unrelated to this plan.** `make -C host/sw_flat check-placer-pl BACKEND=model` fails only on "rho, every solve", for mgc_fft_a and adaptec1. Likely cause, from reading the code
  and not proven: `9a536ae` stores rho in 32 x 32 tiles, and `placer_pl_check.cpp:162` still compares it row by row. It must be fixed before step 8 can rely on that gate.
