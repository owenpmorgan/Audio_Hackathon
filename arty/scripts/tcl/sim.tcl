# Behavioral simulation with xsim through a disposable project (handles IP/BD sim models).
# extra tclargs: <project_dir> <testbench top> <runtime> <gui: 0|1>
source [file join [file dirname [info script]] common.tcl]
fpga::init
lassign $::argv proj_dir tb runtime gui

fpga::open_project project $proj_dir sim
fpga::load_sources
fpga::read_hdl [fpga::get sim_hdl {}] sim_1
set_property top $tb [get_filesets sim_1]
set_property top_lib xil_defaultlib [get_filesets sim_1]
set_property -name {xsim.simulate.runtime} -value 0 -objects [get_filesets sim_1]
update_compile_order -fileset sim_1
if {[get_property top [get_filesets sim_1]] ne $tb} {
    error "testbench '$tb' is not a valid top in sim_1"
}

launch_simulation -simset sim_1 -mode behavioral
if {$gui} { return }

if {$runtime eq "all"} { run all } else { run $runtime }
close_sim
