---
title: Running the field-solve xclbins on the card by hand
author: Searsm8
date: 2026-12-07
branch: pl_algo
touches:
  - host/sw_flat/placer/placer.hpp
  - host/sw_flat/placer/wirelength.cpp
  - vck5000/bring_up/dct_fft_aie/src/host/host.cpp
  - ".manuscript/density_math"
  - aie/wa_group/Makefile
  - aie/wa_group/env.sh
  - aie/wa_group/remote_aiesim.sh
  - aie/wa_group/src/graph.cpp
  - aie/wa_group/src/wa_group_format.hpp
  - aie/wa_group/src/wa_group_kernel.cpp
---

## Decided
- Both field-solve xclbins are already built on the shared NFS home: Geert's in ~/geert_card/build/geert_field/hw, efield_CU's in ~/efield_card/build/efield_card/hw (plus _2port and _loopback variants). Each has a link_summary and a compile_summary for vitis_analyzer.
- Manual card run: `ssh vck 'cd ~/<kit> && bash pl/synth/<geert_field|efield_card>/run_card.sh'`. It builds the XRT host, loads the xclbin (the host calls load_xclbin itself), compares against the model, and writes card_<ts>.log in the kit.
- vitis_analyzer 2022.2 runs locally in WSL through WSLg (DISPLAY=:0). Copy the reports back instead of using X forwarding, which Mark finds unreliable.
- Pending Mark's choice: a Makefile with run-vck / analyzer / reports targets, either WSL-only or with hostname auto-detect.

## Tried and ruled out
- Nothing run yet: vck was booked by someone else on 2026-12-07.

## Watch out
- run_card.sh only works inside a kit made by stage.sh (it needs geert_src/ and build/.../hls_include), not in ~/AIEplace.
- The run_card.sh files are mode 644, so `./run_card.sh` fails; call them with `bash`.
- The xclbins were built without --profile. A host-side XRT timeline via xrt.ini needs no rebuild; kernel or AIE trace needs a ~3 h rebuild each.
