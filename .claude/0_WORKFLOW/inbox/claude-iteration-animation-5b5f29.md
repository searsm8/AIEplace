# claude/iteration-animation-5b5f29 (#45)

**State (2026-12-24):** stage 1 done: three storyboard drafts of the 97.4 ms bigblue4 iteration (A timeline, B chip map, C dial). Waiting for Mark to pick; no animation built.
**Recommended:** B, ending on A's last frame.
**Drafts:** `.claude/2_ARTIFACTS/iteration_animation_20261224/draft_*_20261224.png` in this worktree (untracked).
**Scripts:** `pl/synth/full_card/animation/`: `iteration_timing.json` (all numbers), `storyboards.py`, `software_picture.py` (C's picture, from a sw_only bigblue4 dump).
**Timing facts from the card CSVs and `placer_pl_loop.cpp`:** gather x and y are timed separately (13.76 ms each); gradient x+y and COMBINE x+y are one block each.
The 3.6 ms schedule is two pieces with one total: the lambda/gamma update before the gathers, the norms and the trace row after COMBINE. The drafts draw it as one block at the end.
The 0.3 ms residual is argument writes and scalar reads (0.38 ms an iteration on the longest path, measured).
**Inferred, not measured:** most of the 3.6 ms is probably `dump_schedule_trace` opening and appending a CSV on NFS each iteration; the rest of that code is a few scalar operations. Test: time a run with the trace off.
**Next:** Mark's pick. An MP4 needs ffmpeg, which is not installed; a GIF needs nothing new. C also needs a sw_flat run that dumps forces.
