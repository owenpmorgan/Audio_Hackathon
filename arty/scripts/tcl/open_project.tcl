# Opens the disposable project in the GUI. extra tclargs: <project.xpr>
source [file join [file dirname [info script]] common.tcl]
fpga::init
open_project [lindex $::argv 0]
