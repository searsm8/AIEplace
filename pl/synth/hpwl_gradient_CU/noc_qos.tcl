# NoC bandwidth requests for hpwl_gradient_CU, applied after the system link:
#   v++ -l ... --advanced.param compiler.userPostSysLinkOverlayTcl=<abs path>/noc_qos.tcl
# v++ asks only ~459 MB/s best-effort on records; this asks what each phase streams (64 B per 250 MHz cycle).
# The NoC compiler caps one NMU512 at 16000 MB/s requested and books a 16000 write as 17004, so 15000/14000 are
# the largest one-port requests that place. Build K: bigblue4 -2.2 % ([[REPORT_45_hpwl_ddr_speed_20261104.md]]).
#
# Each request is keyed by the kernel's m_axi bundle, not by NoC slave number: v++ numbers the slaves in
# argument order, so records_b (#45) and the counters port renumber them. The NMU is found from the kernel pin
# as in pl/synth/two_port_records/pin_ini.tcl, and keeps the INI v++ gave it. Meow.
proc request_noc_bw {bundle read_bw write_bw} {
    set kernel [get_bd_cells -hierarchical -filter {VLNV =~ *hpwl_gradient_CU_top*}]
    set net [get_bd_intf_nets -of_objects [get_bd_intf_pins $kernel/m_axi_$bundle]]
    set nmu [get_bd_intf_pins -of_objects $net -filter {MODE == Slave}]
    if {[llength $nmu] != 1} { error "QOS_OVERLAY: m_axi_$bundle reaches no single NoC slave: '$nmu'" }
    set ini [lindex [get_property CONFIG.CONNECTIONS $nmu] 0]
    # Every value in braces, as the NoC IP writes them: bare values (read_bw 8000) leave the NMU "not connected"
    # (BD 41-2275 at generate_target, 2026-11-05). Meow.
    set_property CONFIG.CONNECTIONS "$ini {read_bw {$read_bw} write_bw {$write_bw} read_avg_burst {4} write_avg_burst {4}}" $nmu
    puts "QOS_OVERLAY: m_axi_$bundle -> $nmu [get_property CONFIG.CONNECTIONS $nmu]"
}
# records (gmem1) and records_b (gmem6) read alternate 4 KB blocks: half the beat loop's 16000 MB/s each. Meow.
request_noc_bw gmem1 8000 1
request_noc_bw gmem6 8000 1
request_noc_bw gmem2 15000 1
request_noc_bw gmem8 1 14000
