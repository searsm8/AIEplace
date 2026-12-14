# placer_hls_pre.tcl -- HLS settings for update_CU and hpwl_gradient_pl (not density or efield), sourced by build.sh
# (v++ --hls.pre_tcl) and synth_check.tcl. HLS 2022.2 puts every m_axi buffer in block RAM by default, at 16 outstanding x 16-beat bursts:
# ~8 RAMB36 per direction per 512-bit bundle, ~200 of the kernel's 480 RAMB36 (first link's synthesis, 2026-11-27).
# The slot passes take a beat every second cycle, so 64 beats in flight cover a DDR round trip of up to 128 cycles
# (640 ns at 200 MHz); a 64-deep 512-bit buffer is ~600 LUTs of LUTRAM. Bundles with their own pragmas (gmem0, 19,
# 22: 2 x 8) keep them. Meow.
config_interface -m_axi_buffer_impl lutram -m_axi_num_read_outstanding 4 -m_axi_num_write_outstanding 4
