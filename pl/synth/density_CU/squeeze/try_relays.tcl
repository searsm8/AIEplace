# try_relays.tcl -- S7: S6's whole bank columns, plus the gather's quad relays held in the regions they feed (X1Y3's
# relay copies to columns 0-2, X1Y2's to 3-4). Meow.
set relays {X1Y3 3 X1Y2 2}
source [file join [file dirname [info script]] try_whole_cols.tcl]
