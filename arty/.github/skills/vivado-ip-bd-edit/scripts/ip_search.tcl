# Search the IP catalog (Xilinx + ip_repo).
# usage: ./fpga.py tcl .github/skills/vivado-ip-bd-edit/scripts/ip_search.tcl -- <glob> [<glob>...]
#   e.g. -- "*fifo*" "*clock*wiz*"
# Matches VLNV or display name (case-insensitive). Hidden/obsolete cores are not listed.
if {![llength $::argv]} { set ::argv [list *] }
foreach pat $::argv {
    puts "\n== $pat =="
    foreach d [lsort -dictionary [get_ipdefs]] {
        set name [get_property DISPLAY_NAME $d]
        if {![string match -nocase $pat $d] && ![string match -nocase $pat $name]} { continue }
        puts [format "  %-50s %s" $d $name]
    }
}
