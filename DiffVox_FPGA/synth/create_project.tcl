# create_project.tcl - make a normal Vivado project (vivado/diffvox.xpr) from the sources,
# for using the GUI: RTL schematic, simulation waveforms, building, programming.
#   cd <project root> && vivado -mode batch -source synth/create_project.tcl
#   then: vivado vivado/diffvox.xpr
# The project only REFERENCES rtl/, tb/ and sim/ (nothing is copied), so editing the .vhd files
# in place is fine. Regenerate any time; the vivado/ folder is disposable.

set board arty
set part  xc7a35ticsg324-1L
set xdc   diffvox_top_arty.xdc
set leds  4
set root [file normalize [file dirname [info script]]/..]
create_project diffvox $root/vivado -part $part -force

# design
add_files -norecurse [glob $root/rtl/*.vhd]
set_property file_type {VHDL 2008} [get_files -of_objects [get_filesets sources_1] *.vhd]
add_files -fileset constrs_1 -norecurse [list $root/rtl/$xdc]   ;# [list]: the path has a space
set_property top diffvox_top [get_filesets sources_1]
set_property generic N_LEDS=$leds [get_filesets sources_1]

# simulation: both testbenches, plus the data files tb_diffvox_core reads
# (regenerate those with sim/run_xsim.sh if you change the parameters)
add_files -fileset sim_1 -norecurse [glob $root/tb/*.vhd]
set_property file_type {VHDL 2008} [get_files -of_objects [get_filesets sim_1] *.vhd]
add_files -fileset sim_1 -norecurse [list $root/sim/frame.hex $root/sim/input.txt $root/sim/expected.txt]
set_property top tb_diffvox_top [get_filesets sim_1]
set_property -name {xsim.simulate.runtime} -value {all} -objects [get_filesets sim_1]

puts "Created $root/vivado/diffvox.xpr for $board ($part)"
