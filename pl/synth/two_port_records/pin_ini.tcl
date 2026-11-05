# pin_ini <ini for port A> <ini for port B>: points the NMUs of two_port_records_top's read bundles gmem0 / gmem1 at
# the given axi_noc_kernel0 INIs (M00_INI..M02_INI), read_bw 8500 each (two on one INI stay under the platform's
# 17,280 MB/s per kernel INI). Sourced by same_ini.tcl / diff_ini.tcl through
#   v++ -l ... --advanced.param compiler.userPostSysLinkOverlayTcl=<abs path>
# Finds each NMU from the kernel pin, so it does not depend on v++'s S0x numbering. Prints the address segments
# before and after, because moving an NMU to another INI may drop its address map. Meow.
proc two_port_addr_segs {kernel} {
    foreach space [get_bd_addr_spaces -of_objects $kernel] {
        foreach seg [get_bd_addr_segs -of_objects $space] {
            puts "TWO_PORT_OVERLAY:   $space -> $seg offset [get_property OFFSET $seg] range [get_property RANGE $seg]"
        }
    }
}
proc pin_ini {ini_a ini_b} {
    set kernel [get_bd_cells -hierarchical -filter {VLNV =~ *two_port_records_top*}]
    puts "TWO_PORT_OVERLAY: kernel cell $kernel"
    puts "TWO_PORT_OVERLAY: address segments before"
    two_port_addr_segs $kernel
    foreach bundle {gmem0 gmem1 gmem2} ini [list $ini_a $ini_b {}] {
        set net [get_bd_intf_nets -of_objects [get_bd_intf_pins $kernel/m_axi_$bundle]]
        set nmu [get_bd_intf_pins -of_objects $net -filter {MODE == Slave}]
        puts "TWO_PORT_OVERLAY: $bundle -> $nmu was [get_property CONFIG.CONNECTIONS $nmu]"
        if {$ini eq {}} continue
        set_property CONFIG.CONNECTIONS [list $ini {read_bw {8500} write_bw {1} read_avg_burst {4} write_avg_burst {4}}] $nmu
        puts "TWO_PORT_OVERLAY: $bundle -> $nmu now [get_property CONFIG.CONNECTIONS $nmu]"
    }
    puts "TWO_PORT_OVERLAY: address segments after"
    two_port_addr_segs $kernel
}
