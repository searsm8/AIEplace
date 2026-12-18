---
title: "Combined AIE link: field mover timing at 250 MHz beside the WA mover"
author: Msears
date: 2026-12-05
touches:
  - pl/synth/combined_card/no_bufg.tcl
---

## Decided
- Combined link (field + WA movers, 250 MHz unscalable clock): field mover missed on wire, not logic. Fixes kept in
  pl/synth/combined_card/no_bufg.tcl (pblock_efield X0Y3:X3Y4) and efield_aie_CU.hpp (load_and_send split per lane:
  route_beats -> 8 FIFOs -> lane_load_and_send<LANE>). Field -1.381 ns / 2,310 endpoints -> -0.878 / 159.
## Tried and ruled out
- FORCE_MAX_FANOUT on the send-address register: it replicates, but the miss just moves to the next net that reaches
  all 128 banks (reset, FSM enables). Fanout is a placement-spread symptom here.
- Post-route phys_opt -force_replication_on_nets (unsupported) and route_design -unroute + re-place on the DFX design
  (Place 30-887 pblock clock rule).
- HLS-level register copies: synthesis merges equal registers.
## Watch out
- A child pblock of pblock_dynamic_region must use site ranges clipped to the parent's; CLOCKREGION ranges pull in
  static sites (HDPR-23). Test a pblock on a routed dcp with report_drc before spending a 2-3 h link.
- Left on the field side: dataflow handshake (route_beats waits on 8 FIFOs' full_n), 7 levels.
