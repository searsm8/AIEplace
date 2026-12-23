# claude/full-card-host-907182 (#45)

**State (2026-12-23):** the XRT host for full_card_12 is written and passes offline against g++ kernel models (grid 1024): each kernel
alone, the loop vs sw_flat on fft_a (2 chunks) and adaptec1 for 10 iterations, bigblue4 for 1, and fft_a over its whole run (821 iterations, final HPWL +1.5e-4). Everything is bit-exact but the
field and the gradient, which are within their bounds. No kernel change needed. Not run on a card.
**Next:** the card run. Staged 2026-12-23: sha256 and argument lists match, hosts compile on vck.
**Waiting on Mark:** the XRT driver on vck (`xocl`/`xclmgmt` not loaded, 2026-12-23 21:15). The login script's revert removed Coyote, but loaded no XRT driver and left e1 off PCIe; c1 is present. `hdev` offers msears no reboot or driver command: HACC admins, or the daily ~06:57 reboot may restore it.
**Card queue:** full_card_12's first run. READY, once a driver is bound to `0000:c1:00.1`.
1. WSL, worktree root: `bash pl/synth/full_card/stage_host.sh` (done 2026-12-23; again only if sources change)
2. On vck: `cd ~/full_card_host && bash pl/synth/full_card/run_card.sh`
   - xclbin: `~/full_card_host/full_card.xclbin`, sha256 `186791292d2ae397bdea8fd9807b810cc735f7df27d2b4e98bd6f82b7c494e9e` (the script checks it).
   - Shows: `ok` for each kernel alone, 1 and 10 iterations vs sw_flat, then ms per phase and per iteration on bigblue4, then adaptec1 to convergence.
   - Time: book 1 hour. Estimated 20-30 min, mostly host CPU; a failure stops it early and resets the card.
**Evidence:** [[REPORT_45_full_card_host_20261223.md]]
