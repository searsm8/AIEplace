# Slide deck brief: How bounded number ranges cut the FPGA cost of a placement gradient

*For Claude Design. Written 2026-11-12 from TODO #45's hardware work. Sources:
[[REPORT_45_wa_fixed_hardware_20261110.md]] (hardware, sections 1-8b) and
[[REPORT_45_wa_fixed_quality_20261110.md]] (accuracy). Every number below is measured unless marked "estimate".*

---

## 0. Instructions to the designer

**Audience.** An engineer or examiner who knows basic digital hardware (multipliers, adders, lookup tables, fixed
point) but has **never seen this project**. They do not know what chip placement is, what the WA gradient is, or what
a DSP58 is. Each concept must be introduced, in plain words, before it is used.

**Purpose.** This deck will feed a PhD dissertation chapter. It must explain *exactly* how a hardware block was made
cheaper, down to the bit widths, so that the reader could rebuild the argument. Depth is wanted; hand-waving is not.

**The one message.** *Choose a number format in which every intermediate value has a small, known range. Once every
range is known, each multiply fits one hardware multiplier, the divider becomes a small table lookup plus one
correction step, and the circuit shrinks.* The ranges are the hero of the story; the savings are the consequence.

**Tone and style.**
- Clean, technical, academic. One idea per slide. No marketing language, no stock imagery.
- Prefer diagrams over bullet walls: number lines showing ranges, bit-field diagrams showing words, dataflow
  pipelines, before/after bar charts.
- Use one consistent colour for "float baseline", one for "first fixed-point attempt (fx24)", one for "final design
  (R24)". Suggested: grey, amber, teal.
- Put equations in proper math typesetting. Bit widths in a monospace font.
- Every slide below has **Content** (what goes on the slide), **Visual** (suggested figure) and **Notes** (speaker
  notes, the detail the presenter says aloud; put these in the slide's notes field, not on the slide).
- About 22 slides. An appendix section of backup slides follows the main deck.

**Naming used throughout (keep consistent).**
- **Float**: the original design, 32-bit floating point.
- **fx24**: the first fixed-point version, a direct translation of the float maths into 24-bit integers.
- **R24**: the final design, 24-bit integers in the "gamma frame" (defined on slide 9). **R22** is the same at 22 bits.

---

## Part 1 — Context

### Slide 1. Title
**Content.** "Bounded ranges, cheaper hardware: a fixed-point wirelength gradient for FPGA placement." Subtitle:
"How restricting every intermediate value to a known range removed 506 of 794 multipliers." Author, date.
**Visual.** None, or a faint background of a bit-field diagram.

### Slide 2. The problem in one picture: chip placement
**Content.**
- Placement decides where each of up to millions of logic cells goes on a chip.
- Analytical placers (ePlace, XPlace, DREAMPlace) treat it as smooth optimization: move cells downhill on
  *wirelength + density* using gradients, for hundreds of iterations.
- This project ports such a placer (following XPlace) onto an AMD Versal VCK5000 accelerator card, with the whole
  iteration running in the FPGA fabric (the "PL").

**Visual.** A die with scattered cells and a few nets drawn as lines; an arrow showing cells moving to shorten wires.
**Notes.** The design being optimized is a netlist: cells (gates, macros) connected by nets. Wirelength is measured
per net as the half-perimeter of the box around its pins (HPWL). The placer's inner loop computes a gradient of a
smooth wirelength approximation for every pin, every iteration; that gradient is the block this deck is about.

### Slide 3. The smooth wirelength: weighted average (WA)
**Content.** HPWL uses max and min, which are not differentiable. WA replaces them with soft versions.
For one net and one axis, with pins at positions $x_i$ and a smoothing parameter $\gamma$:

$$\mathrm{WA}^{+} = \frac{\sum_i x_i\, e^{x_i/\gamma}}{\sum_i e^{x_i/\gamma}} \approx \max_i x_i,\qquad
\mathrm{WA}^{-} = \frac{\sum_i x_i\, e^{-x_i/\gamma}}{\sum_i e^{-x_i/\gamma}} \approx \min_i x_i$$

Wirelength $\approx \mathrm{WA}^{+} - \mathrm{WA}^{-}$. Small $\gamma$: close to the true max/min. Large $\gamma$: smoother.

**Visual.** A number line of 5 pin positions; bars above each pin showing its weight $e^{x_i/\gamma}$, tallest at the
rightmost pin; a marker for the weighted average sitting just left of the true max.
**Notes.** $\gamma$ starts large and shrinks over the run (in this placer it starts around 125,000 database units
on one design and falls by orders of magnitude), so the hardware cannot assume a fixed $\gamma$.

### Slide 4. The gradient each pin needs
**Content.** Per pin $i$, for the max side (the min side is the mirror image):

$$\frac{\partial\,\mathrm{WA}^{+}}{\partial x_i} = \frac{a_i}{B}\left(1 + \frac{x_i - \mathrm{wa}}{\gamma}\right),
\qquad a_i = e^{(x_i - x_{\max})/\gamma},\quad B = \sum_j a_j,\quad \mathrm{wa} = \frac{C}{B},\quad C = \sum_j a_j x_j$$

Pin gradient = (max-side term) − (min-side term), summed over every net the cell is on.

**Visual.** The formula with its pieces colour-coded: the exponentials $a$ (lookup), the sums $B$, $C$ (adder trees),
the division by $B$ (reciprocal), the final combine (multiply-add).
**Notes.** Subtracting $x_{\max}$ inside the exponent is the standard trick to stop $e^{x/\gamma}$ overflowing; it
does not change the ratio. This form, $\frac{a}{B}(1 + \frac{x - C/B}{\gamma})$, is also algebraically rearranged
from the textbook form to avoid subtracting two large, nearly equal numbers.

### Slide 5. The hardware block and its pipeline
**Content.** One compute unit processes a stream of pin records, **16 pins per clock cycle** ("a beat"), every cycle
(initiation interval II = 1). A beat can hold up to 8 nets (2-pin nets) or part of a large net. Three stages:
- **Stage A: gather.** Read each pin's cell position, add its pin offset, find each net's max and min (also yields HPWL).
- **Stage B: exponentials and sums.** For each pin and side, look up $a$; build $B$ and $C$ per net with adder trees.
- **Stage C: combine and scatter.** Per net and side, $1/B$ and the mean; per pin, the gradient; add it into the
  cell's gradient accumulator in on-chip memory.

**Visual.** A left-to-right pipeline: record stream → A → B → C → gradient memory. Show "16 lanes × 2 sides = 32
exponentials per cycle" in B and "8 nets × 2 sides = 16 reciprocals per cycle" in C.
**Notes.** Everything is replicated: 32 lane-sides need 32 copies of every per-pin operation, 16 net-sides need 16
copies of every per-net operation. That replication is why a single extra multiplier per operation costs 32 DSPs.

### Slide 6. Why multipliers are the scarce resource
**Content.**
- The FPGA (Versal VC1902) has **1,968 DSP blocks** — hard multiply-add units.
- The float version of this one block uses **794** of them, 40 % of the chip, for a block that is a fraction of the
  full placer.
- The full placer design did not fit: it was short by roughly 450 DSPs (estimate, from the project's offload plan).
- A float multiply or add occupies one DSP in floating-point mode (DSPFP32). Fixed-point multiplies can be much
  cheaper, *if* their operands are narrow enough.

**Visual.** A bar showing 1,968 DSPs, with 794 shaded for this block, and a marker for "~450 short".
**Notes.** Float baseline breakdown, matching the real compute unit exactly: 16 (gather) + 9 (HPWL) + 448 (sums
stage) + 321 (gradient stage) = 794. The float version also spends 16 floating-point dividers in general logic
(about 23 K LUTs).

### Slide 7. The one hardware fact the whole design hangs on: the DSP58 multiplier
**Content.**
- One DSP58 multiplies a **27-bit signed** number by a **24-bit signed** number (27 × 24), and can add the result to
  a 58-bit accumulator in the same block.
- For unsigned values that means up to **26 bits × 23 bits**.
- One bit too wide on either side and the tools spend a **second DSP** (or a third) on that multiply.

**Visual.** A DSP58 block diagram with two input ports labelled `27 bits` and `24 bits`, a multiplier, a post-adder.
Next to it: a "27 × 24 rectangle" and a "29 × 32 rectangle" tiled by DSP rectangles, showing 1 vs 2–3 blocks.
**Notes.** This is the constraint that turns "how wide is this number?" into "how many DSPs does this operation
cost?". The design rule that follows: *every multiply should have one operand of at most 26 bits and one of at most
23 bits (unsigned).* Where an operand is only a few bits too wide, the overflow bits can be multiplied in general
logic (a small "partial product in fabric") and added back, which is far cheaper than a second DSP.

---

## Part 2 — The first attempt and why it disappointed

### Slide 8. fx24: a direct translation into 24-bit integers
**Content.** Same formula, same operation order, integers instead of floats. Positions as integers in units of
the whole die ("die frame"); exponentials and sums as 24-bit fractions; exact integer division for $1/B$.

Result (Vivado, block alone):

| | DSP | LUT | FF | carry chains (LOOKAHEAD8) | timing at 3.33 ns |
|---|---|---|---|---|---|
| float | 794 | 136.0 K | 186.8 K | 3,300 | meets (+0.037 ns) |
| fx24 | **400** | **169.4 K** | 159.7 K | **7,189** | **misses (−0.079 ns)** |

Half the DSPs, but **25 % more logic**, twice the carry chains, and it misses timing.

**Visual.** The table, with the fx24 LUT and carry cells highlighted in amber as "got worse".
**Notes.** fx24 was bit-exact against its software model on six designs, so the problem is not a bug; it is the
arithmetic itself. The next slide shows why.

### Slide 9. Why fx24 stayed expensive: unbounded quantities
**Content.** Three quantities still carried the whole die's range or a runtime-varying factor:
1. **$C = \sum a_j x_j$ multiplies by absolute positions.** $x$ spans the whole die: 27 bits. $a$ is 25 bits. 27s ×
   25u → **2 DSPs** per lane-side.
2. **$(x - \mathrm{wa})/\gamma$ needs a runtime multiply by $1/\gamma$.** $|x - \mathrm{wa}|/\gamma$ can reach
   die/γ ≈ 2^10, so this is a 52-bit × 23-bit product → **3 DSPs** per lane-side. And wa = C/B is a 58-bit × 25-bit
   product → **3 DSPs** per net-side.
3. **Exact division $1/B$.** 16 integer dividers in fabric: **55 K LUTs** by themselves, with ~50-stage pipelines (FF).

Also a runtime shift by the position scale P sat on the slowest timing path.

**Visual.** fx24's DSP-by-operation table (below) as a stacked bar, with the three culprits coloured.

| operation (per lane and side unless noted) | operand widths | DSP each | copies | DSP |
|---|---|---|---|---|
| index t = d · (1/0.05γ) | 27u × 23u | 1 | 32 | 32 |
| exp interpolation | 20u × 16u | 1 | 32 | 32 |
| C term a · x | 27s × 25u | 2 | 32 | 64 |
| u = (x − wa) · (1/γ) | 52s × 23u | 3 | 32 | 96 |
| w = a · (1/B) | 25u × 25u | 2 | 32 | 64 |
| w · u | 25u × 32s | 2 | 32 | 64 |
| wa = C · (1/B), per net-side | 58s × 25u | 3 | 16 | 48 |
| 1/B, per net-side | divider | 0 (55 K LUT) | 16 | 0 |
| **total** | | | | **400** |

**Notes.** The lesson: converting float to fixed keeps float's *structure*, and float's structure never had to care
about ranges, because the exponent field absorbs them. In fixed point, every unbounded range shows up as width, and
every width shows up as DSPs and LUTs.

---

## Part 3 — The fix: make every range small and known

### Slide 10. The key idea: measure from the net's extreme pin, in table steps
**Content.** Instead of absolute positions, describe each pin by its **distance from its net's extreme pin**, in units
of the exponential table's step, 0.05γ:

$$d^{+}_i = x_{\max} - x_i \ \ (\ge 0),\qquad t_i = \frac{d^{+}_i}{0.05\,\gamma}\quad\text{(the table index)}$$

$\gamma$ now appears in **exactly one place**: the single multiply that converts $d$ to $t$, by a per-iteration
constant $1/(0.05\gamma)$ sent from the host. Everything after it is free of $\gamma$ and of the die size.
This is called the **gamma frame**.

**Visual.** Two number lines for the same net. Top: "die frame", positions 0 … die width, a ruler in database units.
Bottom: "gamma frame", the extreme pin at 0, other pins at t = 0 … 241 steps, a ruler in steps of 0.05γ; pins past
241 piled at the end and greyed ("weight exactly 0").
**Notes.** This is mathematically identical to the die frame: $x = x_{\max} - 0.05\gamma\,t$, so every die-frame
quantity has an exact gamma-frame counterpart. The min side is the mirror image: $d^{-} = x - x_{\min}$. The idea came
from the project's accuracy study (a sibling study), building on a "net-local frame" proposed after fx24; the
hardware work then laid each operation onto the DSPs.

### Slide 11. Range 1: the exponential lives in (0, 1]
**Content.**
$$a_i = e^{-0.05\,t_i}\in(0,\,1],\qquad a = 1 \text{ exactly only at the extreme pin } (t = 0)$$
- Past $t = 241$ (that is, more than 12.05 γ from the extreme pin), $a < 6\times10^{-6}$: the design sets it to
  **exactly 0**.
- So $a$ is a pure fraction: 24 fraction bits, no integer part, except the single value 1.0 at the extreme pin.

**Visual.** The curve $e^{-0.05t}$ for t = 0 … 241, y-axis 0 to 1, with the point (0, 1) circled and labelled "only
here does a need a 25th bit"; the tail past 241 flattened to 0.
**Notes.** In the die frame, the exponent $(x - x_{\max})/\gamma$ was also ≤ 0, so $a$ was already ≤ 1; the change
is that *the other operands* ($t$ instead of $x$) are now bounded too. The value 1.0 = 2^24 would need 25 bits; the
hardware handles it with a multiplexer (slide 15) instead of a wider multiplier.

### Slide 12. Range 2: the sums are bounded by the net size
**Content.**
- $B = \sum a_j$. The extreme pin contributes exactly 1, every other pin at most 1, and nets above 96 pins are
  excluded from the gradient. So **$1 \le B \le 96$**: 7 integer bits + 24 fraction bits.
- $C = \sum a_j t_j$, with $0 \le t \le 241$: **$C \le 96 \cdot 241$**, about 15 integer bits.
- Because $B \ge 1$ always, $1/B \le 1$: the reciprocal is also a pure fraction, and $B$'s exponent (position of its
  leading one) is one of only **7 values, 0 … 6**, which fits 3 bits.

**Visual.** Two horizontal range bars: B from 1 to 96 (log scale), C from 0 to 23,136; a bit-field for B showing
`[7 integer bits | 24 fraction bits]`.
**Notes.** The 96-pin cap is an existing, documented project decision (the hardware's record format's largest
net); it is what makes B's range finite. B ≥ 1 comes from subtracting $x_{\max}$ in the exponent, which
guarantees one term equals exactly 1. fx24 had this bound too but did not use it: it divided by B with a general
exact divider. R24 exploits the bound (slide 17).

### Slide 13. Range 3: the mean and the correction term are bounded
**Content.**
$$m = \frac{C}{B} = \frac{\sum a_j t_j}{\sum a_j}\in[0,\,241]\qquad\text{(a weighted mean of values in [0, 241])}$$
$$u = \frac{x_i - \mathrm{wa}}{\gamma} = 0.05\,(m - t_i)\in[-12.05,\ 12.05]$$
$$\text{gradient per side} = w\,(1 + u),\qquad w = \frac{a_i}{B}\in(0,\,1]$$

- In fx24, $u$ could be as large as ~2^10 and needed $1/\gamma$. Now $|u| \le 12.1$ and the factor is the
  **compile-time constant 0.05**.
- Every quantity in the pipeline now has a range fixed at design time, independent of the design, the die and the
  iteration.

**Visual.** A summary "range card" table, one row per quantity, with a mini number line in each row:

| quantity | meaning | range | stored as |
|---|---|---|---|
| d | distance from extreme pin | 0 … die (saturated, slide 14) | 32 bits, adds/compares only |
| t | distance in table steps | 0 … 241 | 28 bits, 20 fraction |
| a | exponential weight | 0 … 1 | 24 fraction bits (+1.0 by mux) |
| B | sum of weights | 1 … 96 | 31 bits |
| C | weighted sum of t | 0 … 23,136 | 40 bits |
| 1/B | reciprocal | 1/96 … 1 | 24-bit mantissa + 3-bit exponent |
| m | weighted mean t | 0 … 241 | 32 bits |
| w | a/B | 0 … 1 | 24 bits |
| u | correction term | −12.05 … +12.05 | 29 bits signed |

**Notes.** That m lies between 0 and 241 is just the fact that a weighted average of numbers in an interval stays in
that interval; no clamp is needed. The identity $u = 0.05(m - t)$ follows from substituting
$x = x_{\max} - 0.05\gamma t$ and $\mathrm{wa} = x_{\max} - 0.05\gamma m$ into $(x - \mathrm{wa})/\gamma$; $\gamma$
cancels.

### Slide 14. Positions are wide, but they never meet a multiplier
**Content.**
- Positions stay 32-bit integers (wide enough for the largest designs), but in the gamma frame they are only
  **compared** (max/min) and **subtracted** ($d = x_{\max} - x$). Adders and comparators are cheap at any width.
- Before the one multiply $t = d \cdot k$, $d$ is **saturated**: if $d \ge d_{\text{sat}} = 12.05\gamma$ (the table's
  end), the pin's weight is 0, so $t$ is forced to the end and $a = 0$ exactly. Otherwise $d$ is shifted right by a
  few bits (3–5 on real designs) to fit the 27-bit port.
- The host computes $d_{\text{sat}}$ and the shift each iteration, as it already did for the scale factor $k$.

**Visual.** A flow: `x (32 b)` → subtract → `d (32 b)` → compare with `d_sat` → mux (to `t_last`) / shift → `27-bit
port` → DSP → `t (28 b)`.
**Notes.** A subtle point found during the accuracy study: saturating $d$ without forcing $t$ to the exact end could
leave $a \approx 6\times10^{-6}$ instead of 0. On a 2-pin net the far pin has $1 + u \approx -11$, so that tiny weight
became a visible gradient error (max error 3e-3). Forcing $a = 0$ with one comparator dropped it to 6e-5. "Exactly 0
outside the range" is part of the format, not an approximation.

---

## Part 4 — How each range turns into cheaper hardware

### Slide 15. Trick 1: a value that is 1.0 in only one place gets a multiplexer, not a wider multiplier
**Content.**
- $a \in [0, 1]$ is 24 fraction bits, but $a = 1.0$ needs a 25th bit. Rather than widen the multiplier for one value:
  - **C term $a \cdot t$:** if $a = 1.0$ the product is just $t$ shifted (no multiply); otherwise $a$ has 24 bits and
    fits the 27-bit port, with $t$ (reduced to 23 bits) on the 24-bit port. **1 DSP** (fx24: 2).
  - **Weight $w = a \cdot (1/B)$:** $a$'s top two bits (0, 1 or 2 in units of 2^23) select a pre-shifted copy of
    $1/B$; the remaining 23 bits go through the DSP. **1 DSP** (fx24: 2).

**Visual.** Bit-field of `a` (25 bits) with the top bit(s) split off into a mux, the low bits into a DSP, and an adder
combining them.
**Notes.** Equivalent identity: $a \cdot r = a_{\text{top}} \cdot 2^{23} r + a_{\text{low}} \cdot r$, and
$a_{\text{top}} \cdot 2^{23} r$ is just $r$ shifted, chosen by a 3-way mux. The result is bit-for-bit the full
product.

### Slide 16. Trick 2: replacing γ with a constant
**Content.**
- $u = 0.05\,(m - t)$: the multiplier is the **fixed constant 0.05**, stored as the 24-bit mantissa 13,421,773
  ($\approx 0.05 \cdot 2^{28}$).
- Its top bit (2^23) is a shift; the remaining 23 bits multiply the difference's low 26 bits on **1 DSP**; the
  difference's few high bits multiply the constant in fabric.
- fx24 multiplied a 52-bit difference by the runtime value $1/\gamma$: **3 DSPs**.

**Visual.** Before/after: `(x − wa) [52 b] × 1/γ [23 b, runtime] = 3 DSP` vs `(m − t) [33 b] × 0.05 [const] = 1 DSP +
small fabric`.
**Notes.** The same "24-bit mantissa = 2^23 + 23-bit remainder" trick is used for the host's scale factor in
$t = d \cdot k$: the leading 1 is folded into the DSP's post-adder, so a 24-bit unsigned constant fits the 24-bit
signed port. The design asserts in its test that the hardware constant equals the software model's rounding of
0.05 exactly.

### Slide 17. Trick 3: the divider becomes a lookup table plus one Newton step
**Content.** Because $B \in [1, 96]$, normalize it: shift left until its leading 1 sits at a fixed bit. Now its
mantissa is in $[1, 2)$ and its exponent $k$ is one of 0…6.
1. **Seed table (1,024 entries):** the 10 bits after the leading 1 pick a cell of $[1, 2)$. The cell stores
   $y_0 = \lfloor 2^{F} / \text{cell midpoint}\rfloor$, a first guess at $1/B$ good to about 11 bits ($F$ = 28).
2. **One Newton–Raphson step:** $y_1 = y_0\,(2 - B\,y_0)$ roughly doubles the correct bits: about 22.
3. Keep 24 bits; the exponent $k$ becomes a shift later.

Cost: **2 DSPs and one small ROM per net-side**, instead of a 55 K-LUT divider bank.

**Visual.** A number line [1, 2) cut into 1,024 cells, one highlighted with its midpoint and $y_0$; then a curve
$1/x$ with the Newton tangent step from $y_0$ to $y_1$.
**Notes.** This is only possible because B's range is bounded and normalizable; the 1,024-entry table is a
constant (it does not depend on the design or the iteration). The accuracy study found the Newton reciprocal
indistinguishable from exact division in gradient error. Newton from below never overshoots, so $1/B$ stays
strictly below $2^{24}$ and $w = a/B$ fits 24 bits.

### Slide 18. Inside the Newton step: why it costs only 2 DSPs
**Content.** Two more range facts make the step cheap:
- **Most of $B \cdot y_0$ is precomputed.** $B$'s mantissa = leading 1 + cell bits + remaining bits ($b_{\text{frac}}$).
  The table stores $\text{cell} \cdot y_0$ alongside $y_0$, so the only live multiply is $b_{\text{frac}} \cdot y_0$
  with $b_{\text{frac}}$ just 20 bits: **1 DSP**.
- **The error term is tiny.** $\varepsilon = B y_0 - 1$ is below $2^{-11}$ (checked for every one of the 1,024
  cells at both ends), so it needs only 20 bits, and $y_1 = y_0 - y_0\varepsilon$ is one 20-bit × 28-bit product:
  **1 DSP** (the low 5 bits of $y_0$ in fabric).

Each table entry: $y_0$ (28 bits) + $\text{cell}\cdot y_0$ (38 bits) = 66 bits. 16 copies (8 nets × 2 sides), one
per net-side, so all 16 reciprocals run every cycle.

**Visual.** A bit-field of normalized B: `[1 | cell: 10 bits | b_frac: 20 bits]`, arrows: cell → ROM →
($y_0$, cell·$y_0$); b_frac × $y_0$ → DSP; sum → ε (small) → DSP → $y_1$.
**Notes.** Formally $B_n y_0 = y_0 + (\text{cell}\cdot y_0\cdot 2^{20} + b_{\text{frac}}\, y_0)/2^{30}$ in the
fixed-point scaling; $\varepsilon = B_n y_0 - 2^{F}$; $y_1 = y_0 + \lfloor -y_0 \varepsilon / 2^{F}\rfloor$. The cost
is memory: 16 copies of the table add 57.5 BRAM tiles (182.5 vs 125), a cheap trade on this chip.

### Slide 19. The exponential table, and why its slope is small
**Content.**
- $a$ comes from a **242-entry table** of $e^{-0.05 i}$ (24-bit fractions), linearly interpolated with $t$'s 20
  fraction bits: $a = \text{lo}[i] - (\Delta[i] \cdot \text{frac}) / 2^{20}$.
- Range fact: on $(0, 1]$ the curve's step between entries is at most $1 - e^{-0.05} \approx 0.049 < 1/16$, so
  $\Delta$ needs only **20 bits**, not 24. The interpolation is a 20 × 20 product: **1 DSP**.
- The table is a constant: $\gamma$ is folded into $t$, so the same table serves every iteration.
- 2 copies per lane (one per side): 32 small tables, both lookups every cycle.

**Visual.** The curve with table points as dots, one interval zoomed in showing lo[i], lo[i+1], Δ and the
interpolated point.
**Notes.** The float design already used this same table; the fixed version stores it as integers. The table's 242
entries come from $\gamma$-scaled steps of 0.05 out to 12.05 γ.

### Slide 20. Putting it together: the DSP budget, operation by operation
**Content.**

| operation | fx24 operands → DSP | R24 operands → DSP | range fact that made it cheaper |
|---|---|---|---|
| index t = d · k | 27u×23u → 1 | 26u×23u → 1 | d saturated into the port |
| exp interpolation | 20u×16u → 1 | 20u×20u → 1 | slope < 1/16 |
| C term | a·x, 27s×25u → **2** | a·t, 24u×23u → **1** | t ≤ 241; a = 1 by mux |
| u | 52s×23u by 1/γ → **3** | 26u×23u by 0.05 → **1** | \|u\| ≤ 12.1; constant factor |
| w = a/B | 25u×25u → **2** | 23u×24u + mux → **1** | a ≤ 1; 1/B ≤ 1 |
| w·u | 25u×32s → 2 | 29s×24u → 2 (R22: **1**) | \|u\| ≤ 12.1 |
| per net-side: C/B | 58s×25u → **3** | 40u×24u → **2** | C ≤ 96·241 |
| per net-side: 1/B | divider, 0 DSP, 55 K LUT | Newton, **2** DSP | 1 ≤ B ≤ 96 |
| **total (32 lane-sides, 16 net-sides)** | **400** | **288** (R22: 256) | |

Per lane-side: 11 → 7 DSPs. Per net-side: 3 → 4 (the Newton step costs 2). The frame alone saves 144; the Newton
reciprocal spends 32 of it back. Net: **−112** vs fx24, **−506** vs float.

**Visual.** A grouped bar chart per operation (fx24 amber vs R24 teal), plus a stacked total bar for float / fx24 /
R24 / R22.
**Notes.** R22 (22-bit words) saves one more DSP per lane-side because w·u then fits a single slice, but the
accuracy study prefers R24's margin. Counts come from the HLS report's operand widths and match Vivado's totals.

### Slide 21. It is not only multipliers: logic, registers, timing
**Content.** Vivado, block synthesized alone, 3.33 ns target:

| | DSP | LUT | FF | carry chains | BRAM tiles | slowest-path margin |
|---|---|---|---|---|---|---|
| float | 794 | 136.0 K | 186.8 K | 3,300 | 146.5 | +0.037 ns |
| fx24 | 400 | 169.4 K | 159.7 K | 7,189 | 125 | −0.079 ns |
| **R24** | **288** | **102.8 K** | **63.2 K** | **3,239** | 182.5 | −0.027 ns |
| R22 | 256 | 99.1 K | 61.0 K | — | — | −0.028 ns |

- Stage C logic: 104 K → 41 K LUTs. The dividers alone were 55 K; narrower sums and products return the rest.
- Registers −96 K: no 50-stage divider pipelines. Pipeline depth 105 → 69 cycles.
- The slowest path in fx24 was a runtime shift by the position scale; the gamma frame has no such shift. R24's
  slowest path is control (the gather's fan-out), not arithmetic.

**Visual.** Four small bar charts (DSP, LUT, FF, carry) with the three main variants side by side.
**Notes.** R24 uses 24 % less logic than float as well as 64 % fewer DSPs. The price is 57.5 extra BRAM tiles for the
16 seed-table copies.

### Slide 22. Placed and routed at 250 MHz: congestion
**Content.** Both designs placed and routed alone on the chip at 4.0 ns (250 MHz):

| | DSP | LUT | FF | BRAM | margin | routing errors | worst congestion | router time |
|---|---|---|---|---|---|---|---|---|
| float | 794 | 111.4 K | 177.8 K | 146.5 | +0.001 ns | 0 | level 5: 3 placer + 6 router hot-spots | 2 h 34 min |
| **R24** | **288** | **95.2 K** | **57.2 K** | 182.5 | **+0.015 ns** | 0 | **no hot-spots** | ~30 min (whole run) |

- Both meet 250 MHz. Float only just closes (1 ps), after the router climbs back from −0.27 ns; R24 closes with less
  effort and no congestion hot-spots.
- Less logic and fewer wires matter for the full chip, where this block shares the fabric with the rest of the
  placer.

**Visual.** Two die thumbnails (schematic, not screenshots) with hot-spot rectangles drawn for float and none for
R24; the table below.
**Notes.** "Level 5" is Vivado's congestion scale (a window of 2^5 × 2^5 tiles is congested); both stay at or below
5, so neither is unroutable, but float's hot-spots sit in its float datapath. This is the block alone: the effect on
the full design is an estimate (~537 of the compute unit's 826 DSPs freed), not yet a routed result.

---

## Part 5 — Does it still compute the right thing?

### Slide 23. Two separate questions, two separate checks
**Content.**
1. **Is the hardware equal to its software model?** A test harness runs the unchanged software model, captures
   every gradient value as an exact integer, and compares it with the hardware C code **bit for bit**, no
   tolerance. Also asserts that no value ever exceeds its declared width. Result: **18 of 18 pass** (fx, R24, R22 on
   6 benchmark designs from 3 benchmark suites, up to 925,632 pins).
2. **Is the model accurate enough for placement?** (accuracy study)
   - Gradient error vs a double-precision reference: R24 is **at or below float's own error** on all 7 designs
     tested, early and late in the run (e.g. 0.16× float early, 0.01× late on one design).
   - Full placements through legalization and detailed placement: final wirelength **within float's run-to-run
     noise** on the representative set.

**Visual.** Two boxes side by side: "hardware = model (exact)" and "model ≈ ideal (measured)", with arrows to a
"float" reference.
**Notes.** Fixed point can beat float here because float's sums lose low bits when adding many terms of different
size, while the fixed sums are exact integers and independent of order. The full 44-design suite has not been run
with R24. Moving from float to fixed is a recorded, deliberate departure from the reference placer (XPlace).

### Slide 24. Summary: the recipe
**Content.**
1. **Bound every quantity.** Choose a frame (here: distance from the extreme pin, in table steps) in which each
   intermediate value has a range known at design time.
2. **Fold the variable scale into one place.** γ and die size enter only at the first multiply; everything after
   uses constants.
3. **Force zero outside the range.** Saturate, and make "beyond the table" exactly 0.
4. **Size each operand to the multiplier port.** 26 × 23 unsigned; handle rare extreme values (1.0) with a mux and
   a few overflow bits in fabric.
5. **Normalize, then look up.** A bounded divisor becomes a mantissa in [1, 2): a 1 K table + one Newton step
   replaces a divider.

Outcome: **794 → 288 DSPs** (−64 %), **136 K → 103 K LUTs**, **187 K → 63 K FFs**, exact against its model and as
accurate as float.

**Visual.** The five steps as a vertical flow with a small icon each; outcome numbers in a footer band.

---

## Appendix (backup slides)

### A1. Fixed-point notation used in the deck
"Q.F" means an integer that represents value × 2^F: Q.20 = 20 fraction bits. Every shift rounds down, so the
arithmetic is exactly reproducible and sums do not depend on order. "26u" = 26-bit unsigned, "27s" = 27-bit
signed.

### A2. The full R24 operation list (one net, one axis, max side)

| step | operation | word |
|---|---|---|
| x | integer position, scale 2^P with P = 31 − ⌈log2(2·die)⌉ | 32 bits signed |
| hi, lo | max, min over the net's pins | 32 |
| d | hi − x | 32 |
| saturate | if d ≥ d_sat: t = t_last (a = 0); else d_port = d >> d_shift | 27 |
| t | (d_port · k) >> shift, clamped at t_last = 241·2^20 | Q.20, 28 bits |
| a | lo[i] − (Δ[i] · frac) >> 20, i = t >> 20 | Q.24 |
| B | Σ a | Q.24, 31 bits |
| C | Σ (a · (t >> 5)) >> 15 | Q.24, 40 bits |
| 1/B | normalize; seed y0 from 1,024-entry table; one Newton step; keep 24 bits; exponent k ∈ 0..6 | 24 + 3 |
| m | (C · (1/B)) | Q.24, < 242 |
| w | (a · (1/B)) | Q.24, < 1 |
| u | (m − t) · 0.05 | Q.24, \|u\| ≤ 12.1 |
| g | w + (w · u) per side; pin gradient g⁺ − g⁻ | Q.24 |
| node | exact sum over the cell's pins, then one conversion to float | Q.24, ≤ 42 bits needed; 48-bit accumulator |

### A3. Why 26 bits was not the answer
An earlier option was to widen fx24 to 26 bits for accuracy. It cost 144–176 more DSPs, almost all in the final
combine, because 25-bit operands became 27-bit and crossed the DSP port limit. The gamma frame achieved better
accuracy at 24 bits than the die frame at 26.

### A4. Glossary
- **HPWL**: half-perimeter wirelength, the bounding box of a net's pins.
- **WA**: weighted-average wirelength, a smooth approximation of HPWL.
- **γ (gamma)**: WA's smoothing length; shrinks during the run.
- **Beat / lane**: one clock cycle's 16 pins; one of those 16 positions.
- **DSP58 / DSPFP32**: Versal's hard multiply-add block, in integer or floating-point mode.
- **LUT / FF / BRAM / URAM**: general logic / registers / block memory / larger block memory.
- **LOOKAHEAD8**: Versal's carry-chain primitive (wide adders and comparators use them).
- **II = 1**: a new beat enters the pipeline every clock cycle.
- **OOC**: out-of-context synthesis, the block built alone.
- **Slack / WNS**: timing margin of the slowest path; positive = meets the clock.
- **Congestion level**: Vivado's measure of wiring demand; higher is harder to route.
- **Newton–Raphson**: an iteration $y \leftarrow y(2 - By)$ that refines an estimate of 1/B, doubling correct bits.

### A5. Where the evidence lives (for the presenter, not for slides)
- Hardware report: `.claude/1_REVIEW/reports/REPORT_45_wa_fixed_hardware_20261110.md` (sections 1–4 fx24, 8 R24,
  8b routed).
- Accuracy report: `.claude/1_REVIEW/reports/REPORT_45_wa_fixed_quality_20261110.md` (sections 2, 4, 5).
- Hardware source: `pl/synth/hpwl_fixed/wa_gamma_hw.hpp` (R24), `wa_fixed_hw.hpp` (fx24, stage A, scatter).
- Software model: `host/sw_flat/placer/wa_fixed.cpp`.
