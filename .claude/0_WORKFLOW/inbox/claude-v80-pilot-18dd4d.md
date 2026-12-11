# claude/v80-pilot-18dd4d — V80 pilot (#45)

- **State:**
  - The DDR bandwidth probe now builds as a Coyote V80 bitstream: Vitis HLS core, 16 HBM channels, block-mode HBM, user clock 200 MHz.
  - It **closes timing**: WNS +0.001 ns, Vivado 2025.2 on build02, built in 3h35. The host binary builds.
  - At 250 MHz, Coyote's own shell misses timing; 95–99 % of the failing endpoints are in the shell.
  - Unified (striped) HBM mode misses at 200 MHz, on the 400 MHz HBM clock (WNS −0.131).
  - Nothing has run on a card, so there is no measured bandwidth.
  - Revised full-port estimate: **~5–7 weeks** (was 8–12), estimated.
- **Next:** a card run; then measure per-channel and aggregate HBM bandwidth.
- **Waiting on Mark:**
  - The go-ahead to run on a V80.
  - A booking on `hacc-gpu-v80-01..04` (hacc-booking.inf.ethz.ch).
  - JTAG access through the `vivado_developers` group, requested by email to the HACC admins. Whether Mark already has it was not checked.
- **Card queue** (V80, not `ssh vck`): on the V80 node, from `/pub/scratch/msears/v80_pilot/`:
  1. `cd Coyote/driver && make TARGET_PLATFORM=versal` (first `sudo rmmod ami` if an AVED image is loaded).
  2. `cd .. && bash util/program_hacc_local.sh ../build_block_200/bitstreams/cyt_top.pdi driver/build/coyote_driver.ko`
  3. `../build_block_200/sw/hbm_bandwidth --block`. It exits non-zero on a checksum or readback mismatch.
- **Evidence:** [[REPORT_45_v80_pilot_20261211.md]]. Meow.
