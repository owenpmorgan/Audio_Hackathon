# Create the disposable on-disk project used for GUI editing of block designs and IP.
# extra tclargs: <project_dir>
# Edits made here must be written back with `fpga.py export`.
source [file join [file dirname [info script]] common.tcl]
fpga::init
set proj_dir [lindex $::argv 0]

fpga::open_project project $proj_dir [fpga::get name]
fpga::load_sources

# Simulation sources go to sim_1 so the GUI can run them too.
fpga::read_hdl [fpga::get sim_hdl {}] sim_1
if {[fpga::get sim_top ""] ne ""} {
    set_property top [fpga::get sim_top] [get_filesets sim_1]
}
set_property top_lib xil_defaultlib [get_filesets sim_1]
update_compile_order -fileset sim_1

# Mirror build settings so GUI runs match the batch flow.
set dict {}
dict for {k v} [fpga::get generics {}] { lappend dict "$k=$v" }
if {[llength $dict]} { set_property generic $dict [get_filesets sources_1] }
if {[llength [fpga::get include_dirs {}]]} {
    set_property include_dirs [fpga::get include_dirs] [get_filesets sources_1]
}

fpga::log "project created: [get_property DIRECTORY [current_project]]"
