# place_only.tcl -- PLACE_DESIGN.TCL.POST hook for build.sh PLACE_ONLY=1: place_reports.tcl, then the deliberate error
# ends impl_1 before routing. Meow.
source [file join [file dirname [info script]] place_reports.tcl]
error "place_only.tcl: stopping after placement on purpose (PLACE_ONLY=1)"
