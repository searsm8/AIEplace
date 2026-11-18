# region_map.tcl <dcp> <out.csv>: per clock region, the dynamic region's sites by type (what a CU Pblock can hold) and
# what each CU of the full top uses there now, for sizing per-CU Pblocks (#45). Rows: region,kind,what,count where
# kind = avail (sites inside pblock_dynamic_region) or a CU group. Meow.
lassign $argv dcp out_csv
open_checkpoint $dcp
set kernel top_i/ulp/top_1/inst
set parent [get_pblocks pblock_dynamic_region]
set dyn_sites [get_sites -of_objects $parent]
array set avail {}
foreach s $dyn_sites {
    set key "[get_property CLOCK_REGION $s],[get_property SITE_TYPE $s]"
    if {[info exists avail($key)]} { incr avail($key) } else { set avail($key) 1 }
}
set fh [open $out_csv w]
puts $fh "region,kind,what,count"
foreach key [lsort [array names avail]] {
    lassign [split $key ,] region type
    puts $fh "$region,avail,$type,$avail($key)"
}
set groups {
    hpwl_gradient grp_hpwl_gradient_CU
    deposit grp_bin_density
    gather grp_gather_region_slots
    slow grp_slow_forces
    field_load grp_load_field
    step grp_step_pass
    combine grp_combine_pass
}
array set used {}
foreach c [get_cells -hier -filter "IS_PRIMITIVE && NAME =~ ${kernel}/*"] {
    set site [get_sites -quiet -of_objects $c]
    if {$site eq ""} continue
    set name [get_property NAME $c]
    set group other
    foreach {g pattern} $groups { if {[string match "${kernel}/${pattern}*" $name]} { set group $g; break } }
    if {[string match "*rho_URAM*" $name]} { set group rho_banks }
    if {[regexp {/gmem\d+_m_axi_U|/control_s_axi_U} $name]} { set group m_axi }
    set key "[get_property CLOCK_REGION $site],$group,[get_property PRIMITIVE_GROUP $c]"
    if {[info exists used($key)]} { incr used($key) } else { set used($key) 1 }
}
foreach key [lsort [array names used]] { puts $fh "$key,$used($key)" }
# Which clock regions hold each m_axi adapter's NMU connection (its NoC master unit site). Meow.
foreach nmu [get_cells -quiet -hier -filter {REF_NAME =~ NOC_NMU*}] {
    set site [get_sites -quiet -of_objects $nmu]
    if {$site ne ""} { puts $fh "[get_property CLOCK_REGION $site],nmu,$nmu,1" }
}
close $fh
