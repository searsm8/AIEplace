# inbox: claude/aie-vs-pl-grad-1567b6 (#45, AIE vs PL WA gradient), 2026-12-09

- **State:**
  - **Measured 2026-12-10 (vck c1): wider PLIO brings the AIE gradient to 1.10x the PL.** bigblue4, axis 0, one launch:
    **16x7 4.70 ms, 8x14 4.98 ms**, against 15.7 ms (4x28) and the PL's 4.26 ms. fft_a 0.251 / 0.290 ms. Bit-exact
    checks PASS on both designs for both builds. 16x7 energy: **154 mJ a launch, 27.2 mJ above idle** (4x28: 507). The
    leftover 1.9x was PLIO saturation plus the `rows` depth, not a card factor. Basis and commands are in the report's
    "Card results, wider PLIO".
  - **The AIE gradient is I/O-bound, not compute-bound.** Model: `make -C host/sw_flat aie-pump-sim`, the pump plus
    112 tiles, cycle-stepped on the real record stream, tile cost fitted to aiesim. On bigblue4, axis 0: tiles are
    46 % busy, compute x2 moves the beat loop +0.6 %, and 56 tiles do as well as 112. The answers leave one tile at a
    time through each PLIO's pktmerge.
  - At aiesim's tile I/O rate (2 AIE cycles a word) the model explains 45 % of the card's time: 6.99 vs 15.7 ms on
    bigblue4, 0.80 vs 2.06 on adaptec1, 0.17 vs 0.41 on fft_a. A tile I/O rate of 5.4 cycles a word reproduces
    bigblue4 (15.85 ms, +1 %); adaptec1 lands at -15 % and fft_a at -34 %, where the rest fits a fixed per-launch
    cost (the exp LUT sent to every tile every call; the LUT never changes).
  - **The 2.7x, mostly found (later 12-09):** aiesim with 28 tiles on one PLIO pair shows it (the 2-tile calibration
    could not). A PLIO pair saturates at ~3.3 packets / 1000 AIE cycles whatever the tile count: the pktsplit and
    pktmerge block on busy tiles, which read and write their streams from the core. `aie/wa_group/test/plio_scaling.py`
    asserts it (7 / 14 / 28 tiles). aiesim now explains 53 % of the card's beat loop; ~1.9x remains unexplained.
    Clocks ruled out (AIE 1250 MHz, kernel 250 MHz, read from the xclbin). ADF stream FIFOs on the tile nets do not
    route.
  - **Wider PLIO built:** `PL_AIE_PLIOS` / `PL_AIE_ROWS_DEPTH` (pump) and `WA_PLIOS` (graph). 16x7 and 8x14 with rows 64
    map and pass HLS at II=1. **Both route at 250 MHz**; xclbins in `/pub/scratch/msears/wa_route_p{16x7,8x14}_20261209/`.
    8x14: WNS +0.035 ns, 89.9 K LUT, 256 BRAM, 137 DSP. 16x7: WNS +0.001 ns (791 paths within 0.1 ns), 120.0 K LUT,
    316 BRAM, 145 DSP. The card's 4x28 build is 76.4 K LUT, 196 BRAM, 133 DSP (kernel, routed). Prediction for
    bigblue4: 16x7 between 4.8 ms (no extra card factor) and ~7.6 ms (the 1.9x persists), vs 15.7 today and PL 4.26.
  - Best case: 8 PLIO pairs (same 112 tiles), receiver not blocking (rows depth 64), two records ports, I/O at aiesim's
    rate or better. That gives 4.3-4.5 ms on bigblue4, **parity with the PL's 4.26 ms, never better**: both share the
    16-lane URAM gather and scatter. With 4 PLIO pairs the ceiling is 5.0 ms.
  - PL budget: fully explained by build L's counters (beat loop 1.002 c/beat).
  - Merge of `claude/aie-hpwl-grad-38318e` done on this branch. The semantic fixes are in `05bfa34`. All gates pass:
    `make -C pl test`, `check-aie-gradient`, `check-record-stream`, `test-regress`.
- **Two-port records fetch in the AIE pump: DONE in code 2026-12-10** (Mark's go). All gates and the tier-1 harnesses pass,
  and 8x14 C-synthesis gives II 1 everywhere. Model for bigblue4: 8x14 4.49 ms, 16x7 4.37 ms (PL 4.26). The kernel
  args moved (`records_b` = arg 4), so the host and xclbin must be built from the same commit.
  **Routed 2026-12-11** (build02, 250 MHz, from `dc5bd5f`): 8x14 WNS +0.008 ns, 93.1 K LUT, 278.5 BRAM; 16x7 WNS
  +0.003 ns, 123.2 K LUT, 338.5 BRAM. xclbins: `/pub/scratch/msears/wa_route_2port_p{8x14,16x7}_20261210/wa_aie.xclbin`.
- **Next:** drain the Card Queue below when vck is back, then PL-side power (build L) and the LUT sent once at load.
- **Waiting on Mark:**
  - **DECIDED 2026-12-10 by Mark: the VCK design uses the AIE gradient.** With the PL gradient the whole design would
    use only the FFT's 24 AIE tiles, which defeats the project's choice of the VCK5000. A PL-only version would target
    a different chip; HACC also has Alveo U55C (12 servers with 1 each, 2 more on hacc-gpu-u55c-01), Alveo V80
    (hacc-gpu-v80-01..04) and U250 + U280 (hacc-legacy-01/02), per fpgasystems/hacc `docs/topology.md`. Open: 8x14
    (89.9 K LUT, 137 DSP, 4.98 ms, timing margin) or 16x7 (120.0 K LUT, 145 DSP, 4.70 ms, WNS +0.001 ns).
  - Lesson from 12-09: `xbutil program` was denied by the Claude Code auto-mode classifier ("Destructive or Unwanted
    Actions"), not by XRT or the card. Mark's explicit go-ahead in chat clears it per session.
  - Whether the thesis carries "the WA gradient is boundary-bound on the VC1902" as a characterization result.
  - Merging this branch into `pl_algo` (it carries the AIE branch's merge).
- **Card queue** (details in the report):
  **vck hour, 2026-12-09.** Mark booked it, and the parent session relayed it. Mark approved programming the card in
  this session.
  - **Results:**
    - **4. Power, AIE side: DONE.**
      - Card: e1:00.1.
      - xclbin: `/pub/scratch/msears/aie_card_1/build/combined_card/combined_card.xclbin`.
      - Design: ispd2005/bigblue4, axis 0, the first launch's data.
      - Host: the 12-08 kit `/pub/scratch/msears/wa_card_20261208` plus the `[bench]` loop.
      - Command: `XRT_DEVICE_BDF=0000:e1:00.1 IDLE_S=8 bash host/sw_flat/test/aie_gradient_power.sh <xclbin>
        power_aie_bigblue4`, then `power_report.py`.
      - Result: **1,272 launches in 20 s, median 15.73 ms. Card power 32.2 W in the loop (24 samples), 29.3 W idle
        with the xclbin loaded (10). 507 mJ a launch, 46 mJ of it above idle.**
      - The check itself PASSES (62 launches, 15.709 ms). Data: `.claude/2_ARTIFACTS/aie_vs_pl_grad_20261209/power_aie_bigblue4/`.
    - **4. Power, PL side (build L): skipped.** The hour was used up, so the AIE number has no measured PL partner yet.
    - **1. AIE clock: not readable on the card.** After `xrt-smi program` of combined_card, `xrt-smi examine -r aie`
      says "No AIE columns are active", and `-r all` lists no AIE clock. The 1250 MHz from the xclbin's
      AIE_METADATA stands as the basis.
    - **0. 16x7 / 8x14: not run.** The links were still placing at 21:31 on build02.
    - **2, 3: skipped.** They need new builds.
  - **Lessons, keep:**
    - **This branch's host does not match `combined_card.xclbin`.** That xclbin carries the pump from af43960, from
      before the pl_algo merge. Its first launch hangs (state 8 after 10 s) with this branch's host. Use the 12-08
      kit's host for that xclbin, and this branch's host for the new route builds.
    - **A hung launch wedges the card's AIE side.** Reloading the same xclbin does not clear it, and on c1 a hot
      reset did not either. **Loading a different xclbin first** (`r24_C_250/.../hpwl_gradient_CU_top.xclbin`)
      does. Both cards were wedged this way during the hour and both were recovered: fft_a PASSES on c1 and e1
      afterwards.
  0. **DONE 2026-12-10 (c1): 16x7 4.70 ms, 8x14 4.98 ms on bigblue4, both PASS.** 16x7 and 8x14 xclbins: `make -C host/sw_flat card-aie-gradient XCLBIN=<run_dir>/wa_aie.xclbin`,
     with this branch's host.
  1. Done as far as XRT allows (above).
  2. Pass-through tile build (no math, right answer lengths), then `make -C host/sw_flat card-aie-gradient
     XCLBIN=<it>`; read the `[info] card: ... ms a launch` line. Needs a build first.
  3. Pump counters build (serializer blocked cycles, answer beats per active cycle, release stalls, per PLIO).
     Needs a build first.
  4. PL side still to do: build L's `hpwl_gradient_CU_top.xclbin` the same way, for a measured mJ-per-call pair.
  5. **Two-port 8x14 and 16x7, READY (routed 2026-12-11).** Build this branch's host at `dc5bd5f` or later (the new arg
     layout), then for each of `/pub/scratch/msears/wa_route_2port_p{8x14,16x7}_20261210/wa_aie.xclbin`:
     `XRT_DEVICE_BDF=0000:c1:00.1 CHECK=$PWD/build/aie_gradient_card AIE_GRADIENT_XCLBIN=<xclbin> bash
     test/aie_gradient_check.sh ispd2015/mgc_fft_a ispd2005/adaptec1 ispd2005/bigblue4`. Model: bigblue4 4.49 / 4.37 ms.
  **Card Window 2026-12-11: nothing run.** vck (`hacc-gpu-u55c-01`) was down: Mark's login hung after the jumphost
  password, and from build02 it drops pings and port 22 is closed. Skipped: 1 (the AIE clock; already shown unreadable
  through XRT on 12-09), 5 (the two-port builds) and 4 (power).
- **Evidence:** [[REPORT_45_aie_vs_pl_gradient_20261209.md]]; logs in `.claude/2_ARTIFACTS/aie_vs_pl_grad_20261209/`.
