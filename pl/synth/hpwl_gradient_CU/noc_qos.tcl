# NoC bandwidth requests for hpwl_gradient_CU, applied after the system link:
#   v++ -l ... --advanced.param compiler.userPostSysLinkOverlayTcl=<abs path>/noc_qos.tcl
# v++ asks only ~459 MB/s best-effort on records; this asks what each phase streams (64 B per 250 MHz cycle).
# The NoC compiler caps one NMU512 at 16000 MB/s requested and books a 16000 write as 17004, so these are the
# largest requests that place. S02/S03/S05 = records gmem1 / pos gmem2 / grad gmem8 in build J's link: check
# .local/dr.bd.tcl if the bundles change. Build K: bigblue4 -2.2 % ([[REPORT_45_hpwl_ddr_speed_20261104.md]]). Meow.
set_property CONFIG.CONNECTIONS {M02_INI {read_bw {15000} write_bw {1} read_avg_burst {4} write_avg_burst {4}}} [get_bd_intf_pins axi_noc_kernel0/S02_AXI]
set_property CONFIG.CONNECTIONS {M01_INI {read_bw {15000} write_bw {1} read_avg_burst {4} write_avg_burst {4}}} [get_bd_intf_pins axi_noc_kernel0/S03_AXI]
set_property CONFIG.CONNECTIONS {M02_INI {read_bw {1} write_bw {14000} read_avg_burst {4} write_avg_burst {4}}} [get_bd_intf_pins axi_noc_kernel0/S05_AXI]
puts "QOS_OVERLAY: [get_property CONFIG.CONNECTIONS [get_bd_intf_pins axi_noc_kernel0/S02_AXI]] | [get_property CONFIG.CONNECTIONS [get_bd_intf_pins axi_noc_kernel0/S03_AXI]] | [get_property CONFIG.CONNECTIONS [get_bd_intf_pins axi_noc_kernel0/S05_AXI]]"
