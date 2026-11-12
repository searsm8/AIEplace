# REPORT #45: fixed-point WA gradient, cost and benefit (2026-11-11)

**Summary.** Fixed point frees about 425 of `hpwl_gradient_CU`'s 826 DSP and does not cost placement
quality. It costs LUT (+33 K measured in the beat loop, about +45 to 60 K with converters) and gives no
clock gain. One gap remains before a decision is fully supported: the hardware study measured the
2026-11-06 model, and the quality study recommends a reordered model (R24) whose hardware has not been
built. My recommendation is to take fixed point in principle and measure R24 in hardware before
registering the divergence.

**Update 2026-11-12: R24 is now built in hardware, and it removes the cost side.** From the hardware
report's section 8 (`refs/heads/claude/wa-fixed-hw-1384cd`, `ea11b91`; read, not re-run):

| beat loop, Vivado OOC | DSP | LUT | FF |
|---|---:|---:|---:|
| float | 794 | 136.0 K | 186.8 K |
| fx24 (11-06 model) | 400 | 169.4 K | 159.7 K |
| **R24** | **288** | **102.8 K** | **63.2 K** |
| R22 | 256 | 99.1 K | 61.0 K |

- R24 frees about 537 of the CU's 826 DSP (estimate over the CU from the measured beat loop) and uses
  33 K **fewer** LUT than float, not more. Carry count equals float's.
- Bit-exact against the R24 model on 6 designs. The hardware branch now contains the quality branch.
- Routed alone at 250 MHz: WNS +0.015 ns, 0 failing, no congestion window above level 5. The float
  beat loop under the same script was still routing, so there is no like-for-like routed comparison yet.
- Still not built: the converters at the CU's edges, refresh and fold in fixed, co-simulation, the CU
  itself. The 44-design suite is still not run.

With this, the "Cost" and "The gap" sections below are superseded for LUT and for R24's hardware; they
are kept as written on 11-11. The recommendation becomes: register R24 and build the CU on it.

Sources, both on session branches and not merged into `pl_algo`:
- hardware: [[REPORT_45_wa_fixed_hardware_20261110.md]], `refs/heads/claude/wa-fixed-hw-1384cd` (`44765b5`)
- quality: [[REPORT_45_wa_fixed_quality_20261110.md]], `refs/heads/claude/wa-fixed-quality-8d5c35` (`e1ce251`)

I read both reports and the commit lists. I did not re-run their checks.

## Benefit

| | float | fixed, 24 bits (fx24) | basis |
|---|---:|---:|---|
| beat-loop DSP | 794 | 400 | Vivado OOC synthesis, measured |
| whole CU DSP | 826 | ~401 | estimated: refresh and fold become integer adds |
| pipeline depth, cycles | 155 | 105 | C-synthesis at 3.33 ns |

- **DSP.** About 425 freed. The three CUs add to about 1,800 of 1,968 today (hand addition), with the
  force gather (118 at 2 lanes, more at 4) and any PL field math still to come. Without this lever
  they do not fit.
- **Exactness.** Integer sums do not depend on order, so the golden no longer has to replay the
  device's summation order, and chunking or reordering the stream cannot change a bit. The scatter-add
  becomes a one-cycle integer add, which leaves slack in the read-modify-write distance that the
  float add used up.
- **Accuracy.** In the recommended model the gradient error against a double reference is at or below
  float's on all seven designs, early and late (late: 0.01 to 0.02 of float's).

## Cost

- **LUT and carry chains.** +33 K LUT in the beat loop (169 K against 136 K) and 2.2 times the carry
  primitives. On a chip whose limit is routing congestion at 35 % LUT, this is the real cost, and
  only a routed build tests it. None exists yet.
- **No clock gain.** At 3.33 ns the float loop meets after synthesis and fx24 misses by 0.079 ns on 54
  endpoints. At 250 MHz both have more than 0.5 ns after synthesis.
- **Format boundaries.** Positions must enter in fixed and gradients leave as float unless the update
  CU also changes: 16 converters each way per beat, estimated 14 to 28 K LUT, 0 DSP.
- **A registered divergence from XPlace**, plus a host change: fixed-pin slots must be built as
  floor(node) + floor(offset), not from the float image.
- **Work.** The CU's beat loop is rewritten, co-simulated and routed again; the bit-exact gates move to
  the fixed model.

## Quality (the device-arithmetic golden, grid 1024 requested, 4 distinct samples per band)

| design | R24 against float, legal-vs-legal |
|---|---|
| adaptec1, bigblue4, mgc_superblue11_a | inside float's band; ratio to XPlace unchanged to the third decimal |
| mgc_fft_a | inside float's band; two final solutions exist and each config picks between them (#33) |
| mgc_pci_bridge32_b | stops on the divergence guard in all configs; bands overlap |
| mms/adaptec1 | inside float's range; XPlace's own DP varies ±0.03 % on identical input |
| mms/adaptec2 | no legal number for any config: XPlace's macro legalizer crashes on it |

Seven designs, not the 44-design suite, and phase 1 only.

## The gap: two different models

| | measured in hardware (fx24) | recommended on quality (R24) |
|---|---|---|
| frame | die: products involve positions | gamma: products in LUT steps from the net's extreme pin |
| reciprocal | exact divider, 55 K LUT for 16 | 1 K-entry table plus one Newton step, no divider |
| position word | 27 bits | 32 bits in fabric, saturated into a 27-bit port |
| error against float, late | 1.4 to 1.9 times worse | 0.01 to 0.02 |
| risk | the `u` word is full on superblue11_a | `u` bounded at 12.1 on any design |
| hardware cost | 400 DSP, 169 K LUT, measured | **not built** |

The hardware report's own estimate for a gamma-frame combiner is about 100 DSP below fx24, and
dropping the dividers should return much of the LUT increase. The Newton step adds multiplies. These
are estimates in opposite directions, so R24's DSP and LUT are unknown until it is synthesized.

## Recommendation

1. Take fixed point for the WA gradient in principle. The DSP is needed and no quality cost was found.
2. Before registering it, build R24 in the `pl/synth/hpwl_fixed/` prototype, bit-exact against the
   R24 model, with Vivado synthesis numbers. Asked of the hardware session on 2026-11-11.
3. Then a routed build of the fixed CU alone, since congestion is the limit and LUT is what fixed
   point spends.
4. Run the 44-design suite once for R24 against float (4 to 6 h) before any quality claim in writing.

## Decision for Mark

**Decided 2026-11-12: Mark registered the R24 fixed-point WA gradient as a deliberate divergence**
(`CLAUDE.md`, "Deliberate divergences from XPlace"). The model and prototype are still on their session
branches; `wa_arith` defaults to float on `pl_algo` until they are merged.

Meow.
