# try_whole_cols.tcl -- S6: no bank column split across clock regions. S5 (try 10's layout) split column 5 over X3Y2 and
# X3Y1 and left column 7 alone in X1Y1, and those columns led the failing endpoints. A bank is 2 URAM; the box's URAM
# is X1Y3 48, X1Y2 36, X1Y1 24, X3Y2 24, X3Y1 24, so 3+2+1+1+1 whole columns is the only fit. Which column goes where
# barely matters: gather_join sends each column its own quad copy and each column sends its sum straight to
# gather_finish, so no wire runs column to column (the chain that did was reverted). Meow.
set bank_groups {
    X1Y3 {0 1 2}
    X1Y2 {3 4}
    X1Y1 {5}
    X3Y1 {6}
    X3Y2 {7}
}
source [file join [file dirname [info script]] pblocks_squeeze.tcl]
