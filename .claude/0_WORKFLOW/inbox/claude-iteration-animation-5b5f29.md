# claude/iteration-animation-5b5f29 (#45)

**State (2026-12-24):** done. Mark chose the timeline as a still and the chip map as the animation. Both show the measured 97.4 ms bigblue4 iteration.
**Files (untracked, this worktree):** `.claude/2_ARTIFACTS/iteration_animation_20261224/`: `iteration_timeline_20261224.png` / `.pdf`, `iteration_chip_map_20261224.gif` and `.mp4` (1920x1080, 10 s + 2 s hold). ffmpeg comes from `pip install --user --no-deps imageio-ffmpeg` in WSL.
**Redo after a speedup:** edit `pl/synth/full_card/animation/iteration_timing.json`, then `python3 iteration_figures.py <out dir>` (about 12 s). It exits if the phases do not add up to the wall time or if the
gradient is no longer the longer parallel branch. If the gathers move beside the gradient, `load_schedule` needs the new order.
**Timing facts from the card CSVs and `placer_pl_loop.cpp`:** gather x and y are timed separately (13.76 ms each); gradient x+y and COMBINE x+y are one block each.
The 3.6 ms schedule is two pieces with one total (before the gathers, after COMBINE); the figures draw it at the end and say so.
The 0.3 ms residual is argument writes and scalar reads (0.38 ms an iteration on the longest path, measured).
**Inferred, not measured:** most of the 3.6 ms is probably `dump_schedule_trace` appending a CSV on NFS each iteration. Test: time a run with the trace off.
