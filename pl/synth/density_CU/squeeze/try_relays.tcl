# try_relays.tcl -- S7: S6's whole bank columns, plus the gather's quad relays held in the regions they feed (X1Y3's
# relay copies to columns 0-2, X1Y2's to 3-4). Meow.
set relays {X1Y3 {route_FIFO_0 x1y3_FIFO_0 x1y3_FIFO_1 x1y3_FIFO_2} X1Y2 {route_FIFO_1 x1y2_FIFO_0 x1y2_FIFO_1}}
source [file join [file dirname [info script]] try_whole_cols.tcl]
