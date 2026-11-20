# HANDOFF #45: Geert's 96-lane field solve on the card, synthetic rho (2026-11-20)

**State: the kit is built and checked offline and in sw_emu; the hw xclbin is NOT built yet.** SSH to the build
nodes now asks for a password (the key is refused), so the hw build could not be started from here. Mark: the three
commands under *Run it* do everything. Meow.

## What it runs
Geert's design as he pushed it (`origin/geert` a36dce8), his sources unchanged:
- **AIE:** `vck5000/aie/src/v2` graph, `DENSITY_CHANNELS=96`, each lane a DSPLib `fft_ifft_dit_1ch` (1024-point cfloat,
  cascade 3), 64-bit PLIO. 384 tiles. The graph free-runs from load; the host never touches `xrt::graph` (XRT 2.18
  refuses graph control anyway).
- **PL:** `density_accelerator` (v4_density_accelerator_96lanes), 12 m_axi ports on one buffer, 96 + 96 AXIS.
- **Link:** his own `generate_link_cfg.py -d 96`, so 225 MHz (`defaultFreqHz=225000000`).
- **DSPLib is 2022.2's** (`/tools/Xilinx/Model_Composer/2022.2/tps/xf_dsp`), not his submodule. His pin moved to the
  2025.2 branch, and this platform builds only with 2022.2 (dct_fft_aie HANDOFF: 2023.2 fails NoC placement, 2024.x is
  refused). His graph compiles against 2022.2's DSPLib unchanged (sw_emu build below), which answers the open
  "does 2025.2 build on 2022.2" question for now: it does not need to.
- **Not reproduced: his `design.cfg`.** His `common.mk` passes `--config $(PL_DIR)/design.cfg` at `v++ -c`, but no
  `design.cfg` is in his branch (`*.cfg` is gitignored). The build here runs without one. **Ask Geert what it held.**

## The host: `host/sw_flat/test/geert_card.cpp`
Synthetic rho (`pl/test/field_solve_reference.hpp`, the two maps efield_CU_test uses: uniform noise and
placement-like), each launched RUNS times (default 3) without reloading. Every launch refills the whole buffer (NaN,
then rho), so a region the kernel never wrote shows up as NaN. Verdicts, per launch, exit non-zero on any FAIL:
- **[1] model:** all six regions (input, tmp, freq without DC, potential, Ex, Ey) vs his PL code in g++ with a double
  FFT (`geert_model.hpp`, the same code `check-geert-field` validated against `Placer::field_solve`). rel_rms < 1e-4,
  no NaN. A broken pass shows first in its own region: freq_no_dc is passes 1-2, potential 3-4, Ex/Ey 5-8.
- **[2] golden:** Ex, Ey × 0.25 vs `field_solve_reference` (sw_only's own DCT.cpp, independent of his code), < 1e-4.
- **[3] done:** the kernel finished within 10 s (GEERT_TIMEOUT_S). If frames do not come back from the AIE the kernel
  never finishes; the host reports it instead of hanging.
- The launch time (start to done) is printed per launch: the first card timing of his design.

Bound: a float FFT stand-in is ~2e-7 from the double one; the November first-frame failure read rel_rms 1.4. 1e-4
sits far from both.

## Checked here
| check | result |
|---|---|
| offline host (`make -C host/sw_flat geert-card`: device = his code with a float FFT) | PASS, regions 0 .. 1.7e-6, [2] 1.7e-6 / 2.9e-7 (noise), 1.4e-7 / 1.8e-7 (placement-like) |
| planted error (Ex numerator ω_u → ω_v in his mm2s, `GEERT_EDIT`) | [2] FAILs: Ex 0.85 / 0.96 |
| planted error (TLAST on point 1022) | FAILs at the model's own stream check |
| `check-geert-field` after the refactor (hooks moved into `geert_model.hpp`) | 3/3 PASS, unchanged numbers |
| `make -C pl test` after moving the reference into `field_solve_reference.hpp` | 8/8 PASS |
| sw_emu build of the full xclbin (`TARGET=sw_emu build.sh`: x86sim graph, xo, link with his link.cfg, package) | built, 0 errors |
| sw_emu run of the XRT host against it | xclbin loads, kernel and BO open, graph `aieplace` opens and runs; then **hangs**: x86sim writes `CS_FAILED` at start, all 483 device-model threads wait on futexes. Not diagnosed (time-boxed) |
| `stage.sh` (with a stand-in ssh) | stages 2.8 MB: this branch's committed tree + his two source dirs |

The sw_emu hang means the AIE side has not run anywhere outside g++. It may be an x86sim limit (192 PLIO, DSPLib
window ports under a free-running PL) rather than his design; the card is the test that decides. The host starts the
graph only under `XCL_EMULATION_MODE`; on the card it leaves it free-running as his host does.

Not checked here: the hw AIE compile (the local AIE license is locked to a MAC WSL no longer has), synthesis,
placement and timing of the 384-tile graph plus his PL, and anything on the card.

## Run it
```bash
bash pl/synth/geert_field/stage.sh        # WSL: copies the committed tree + his sources to build:~/geert_card
ssh build 'cd ~/geert_card && GEERT_SRC=$PWD/geert_src SCRATCH=/pub/scratch/$USER/geert_field nohup bash pl/synth/geert_field/build.sh > build.log 2>&1 &'
ssh vck 'cd ~/geert_card && bash pl/synth/geert_field/run_card.sh'     # once build/geert_field/hw/xclbin.done exists
```
- `build.sh` skips finished steps on a rerun (`<step>.done`), and `STOP_AFTER=aie|xo|xsa` stops early. The link is
  the long step (dct_fft_aie's 8-lane link took ~2 h; this one has 12× the AIE tiles). If the link misses 225 MHz,
  v++ lowers the clock; `build/geert_field/hw/xclbin_info.txt` shows what it chose.
- `run_card.sh` builds the XRT host on vck from the staged tree (HLS headers copied by `build.sh` into
  `build/geert_field/hw/hls_include`), uses `XRT_DEVICE_BDF=0000:c1:00.1` (device 0 on vck is a U55C), and tees a
  `card_<time>.log` into `~/geert_card`.

## Reading the card result
- All PASS: his design runs on the card; the per-launch time is the number for the field solve.
- [3] NOT DONE: frames are not coming back from the AIE (graph not running, a PLIO mis-wired, or a lane stalled).
- [1] fails on every region from freq_no_dc on, launch 0 included, but no NaN: the AIE output is wrong from the
  start. If launch 0 passes and later launches fail, or the error grows launch to launch, it is the November
  first-frame failure (EXPLAINER_45 § 9, Q5) in his build too.
- NaN in a region: the kernel finished without writing it.

## Open questions (Mark / Geert)
- His `design.cfg`: what was in it (kernel frequency, HLS options)?
- Did his own card run pass, and on which XRT? (Q5: the first-frame failure.)
- The ×0.25 and the two potential passes (REPORT_45_geert_field_check_20261120.md).

## Next, once it passes on the card
Integrate it into the larger design: bin_density_CU's rho feeds his INPUT region, and his Ex/Ey regions feed the force
gather, for a full iteration on the card.
