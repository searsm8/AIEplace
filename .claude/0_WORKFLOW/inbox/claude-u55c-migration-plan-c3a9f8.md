# claude/u55c-migration-plan-c3a9f8 (#45)

**State (2026-12-23):** plan for moving the full design to the Alveo U55C written; nothing ported. All our PL kernels compile unchanged
for the U55C (Vitis HLS 2022.2). It fits: ~63 % LUT, 56 % URAM, 44 % DSP (Vivado, each kernel alone). Limits: URAM shape (the gradient's 256 blocks become 512, more than one die has; 32-bit
packed words bring it back to 256, Vivado), then die crossings. At 200 MHz it is about as fast as full_card_12 (~47 vs ~48-53 ms, est.);
the gain needs 250 MHz (~38 ms, est.) and more density lanes.
**Next:** plan steps 1-3: platform check, place-and-route of the existing kernels, 32-bit slot words. No card.
**Waiting on Mark:** the decisions in the plan's section 10; the portal (`wsl ssh -fN build`) to check the U55C platform on the build servers.
**Card queue:** nothing.
**Found, not fixed:** `check-placer-pl BACKEND=model` fails on "rho, every solve": rho is tiled since `9a536ae`, and `placer_pl_check.cpp:162`
probably still compares it row by row.
**Evidence:** [[PLAN_45_u55c_migration_20261223.md]]
