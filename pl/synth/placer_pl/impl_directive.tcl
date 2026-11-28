# impl_directive.tcl <prj.xpr> <place directive>: set impl_1's place_design directive in a kept v++ link project.
# v++ --from_step vpl.impl reopens the project and never applies a changed --vivado.prop (try 6, 2026-11-28, placed
# with the default directive although _vivado_impl_props.tcl named AltSpreadLogic_high), so build.sh sets it here
# first. An empty directive restores the default. Meow.
lassign $argv xpr directive
open_project $xpr
set_property STEPS.PLACE_DESIGN.ARGS.DIRECTIVE $directive [get_runs impl_1]
puts "impl_directive.tcl: impl_1 place_design directive = '[get_property STEPS.PLACE_DESIGN.ARGS.DIRECTIVE [get_runs impl_1]]'"
close_project
