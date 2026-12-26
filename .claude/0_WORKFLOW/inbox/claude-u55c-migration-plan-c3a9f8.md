# claude/u55c-migration-plan-c3a9f8 (#45)

**State (2026-12-26):** U55C port started: the PL-only comparison point against the AI Engine design (Mark, 12-24). Plan steps:
1. Platform: on build02 (Vitis 2022.2). No hardware emulation listed. The cards' shell is not checked (needs a reservation).
2. Place and route of the four kernels with an FFT stand-in (`pl/synth/u55c_card`): started 12-24, `build02:/pub/scratch/msears/u55c_card_1`,
   200 and 250 MHz, no xclbin. **Result not read: the connection to build02 dropped.**
3. 32-bit gradient words (`-DPL_SLOT_BITS=32`, default still 36): done offline, bit-exact vs sw_flat; the 36-bit and float full designs still pass. ISPD needs at most 29 bits (28 designs); MMS not covered.
**Card comparison:** [[EXPLAINER_45_u55c_vs_vck5000_20261224.md]]. The 8-stream AIE gradient (4.98 ms, 89.9 K LUT) against the whole PL one
(4.26 ms, 140.7 K) saves 51 K LUT; REPORT_45_aie_vs_pl_gradient compared it with the PL's main loop only. The VCK5000 is discontinued (last orders 2026-10-30).
**Waiting on Mark:** the portal (`wsl ssh -fN build`).
**Next:** read the routed clocks, then plan section 8's stop rules.
**Card queue:** nothing.
**Found, not fixed:** `check-placer-pl BACKEND=model` fails on "rho, every solve": rho is tiled since `9a536ae`, and `placer_pl_check.cpp:162`
probably still compares it row by row.
**Evidence:** [[PLAN_45_u55c_migration_20261223.md]]
