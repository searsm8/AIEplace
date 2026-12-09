---
title: "hpwl_gradient_CU deck: source facts and a stale INI rule"
author: Searsm8
date: 2026-11-06
branch: pl_algo
---

## Decided
- Deck facts for hpwl_gradient_CU come from: the CU header + pin_record.hpp (code), REPORT_45_hpwl_gradient_cycles_20261102 (per-stage cycles), REPORT_45_two_port_records_cu_20261105 (bigblue4 4.654 -> 4.260 ms/axis, beat loop 1.002 c/beat), REPORT_41_beat_packer_20260922 (naive random DDR: ~92 M accesses/s per port vs 4 G/s needed).
- EXPLAINER_41 predates #47 and two-port records: its 'seven bundles / nine phases / grad zero pass' slides are stale (borrowed exchange left the CU, load now zeroes grad, records use two ports).

## Tried and ruled out
- 'Two record ports must sit on the SAME INI' (11-04 rule): revised 11-05 -- the in-order two-port merge reaches 1.00 c/beat in all three links; the card build has A and B on different INIs.

## Watch out
- Do not quote a whole-iteration time: the field solve has no card measurement yet.
- URAM count: 256 routed for the CU, but C-synth reports 64; check the mapping before explaining it on a slide.
