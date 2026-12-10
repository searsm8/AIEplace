# claude/youthful-wilson-bec6cd — U55C vs VCK5000 analysis (2026-12-10)

- **State:** analysis only. Report written; nothing built, nothing run on a card.
  - **Verdict:** the U55C is the better home for a PL-only placer.
    - It relieves the VCK's real blockers: slices 88.9 %, URAM 83 % and DDR ~50 GB/s, all measured. The U55C has
      1.45× the LUT, 2.1× the URAM and ~8× the aggregate memory bandwidth (HBM2, 32 PCs).
    - Losing the AIE costs area, not time: the field solve is DDR-bound on the VCK (measured), and a PL float FFT
      fits in ~13-20 % of the U55C's DSPs (estimate).
    - bigblue4 iteration, all estimated from measured stage times:
      - U55C-native ~13-17 ms; U55C straight port ~30-36 ms;
      - VCK PL route ~40 ms; VCK AIE route ~42 ms (16x7 gradient);
      - 3090: 10 ms.
    - Energy ~0.7-1.4 J against ~1.2-1.7 J for the VCK and ~2.5-3.5 J for the 3090. All three are estimates: the
      U55C and 3090 power figures are unmeasured.
  - **It does not change the VCK plan.** The VCK stays the AIE target (Mark 12-10). The U55C is a second target
    after the VCK loop runs: it reuses the HLS CUs and sw_flat, and a straight port is ~6-9 weeks (estimate).
  - **V80 (added later 12-10, report §6):** the best PL-only chip on paper, with a three-device table in the report.
    - XCV80: 2.6 M LUT, 10,848 DSP58, 541 Mb URAM, 32 GB HBM2e at 819 GB/s, 190 W TDP. No AIE is listed.
    - Estimated bigblue4 ~10-15 ms, about the 3090's 10 ms.
    - No Vitis/XRT platform was found. The route is Vivado 2024.2+ with Coyote, ~8-12 weeks (estimate).
    - Choose between the U55C and the V80 by the claim only after the VCK loop runs.
- **Next:** before any port, one off-card synthesis of a 1024-point float streaming FFT for `xcu55c`, and
  `platforminfo` on the build server, which was unreachable this session.
- **Waiting on Mark:** whether a U55C (or V80) second target belongs in the thesis at all, and when.
- **Card queue:** none from this branch. A future U55C run would be the `ddr_bandwidth` kernel relinked to `HBM[n]`
  plus `xbutil examine -r electrical`. It is not built, so it is not queued.
- **Evidence:** [[REPORT_45_u55c_vs_vck5000_20261210.md]]
