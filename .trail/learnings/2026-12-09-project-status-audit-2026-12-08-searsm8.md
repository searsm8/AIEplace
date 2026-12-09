---
title: "Project status audit 2026-12-08: what finishes AIEplace, workflow fixes"
author: Searsm8
date: 2026-12-09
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
- Full analysis in .claude/1_REVIEW/reports/REPORT_project_status_and_workflow_20261208.md. Steps 1-3 of PLAN_project_completion_20261110 are done on the card (gradient+update, density chain, field solve; AIE FFT blocker gone). Critical path = one xclbin holding every stage + placer_pl host loop on the card.
- Measured-stage sum, bigblue4: ~40 ms/iter (PL gradient) or ~63 ms (AIE gradient, 15.7 ms/axis vs PL 4.26) vs XPlace 10 ms on a 3090. Energy is the winnable claim; XPlace GPU joules/iter never measured.
## Tried and ruled out
- Nothing built. Only the trunk gates were run.
## Watch out
- summary.md and the tasks.md Active Task were 3 weeks stale (11-16) at 12-08; December results live only on unmerged claude/* branches (aie-hpwl-grad, aie-field-math, density-squeeze, placer-pl). Check git branch --no-merged pl_algo before trusting summary.md.
- placer_pl link try 10 outcome is not recorded anywhere in the repo.
- Windows git shows ~25 shell scripts modified in every worktree with no content diff: use WSL git.
