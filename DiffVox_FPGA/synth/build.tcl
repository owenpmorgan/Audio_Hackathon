# build.tcl - full build of diffvox_top for the Nexys A7-100T: synth, place, route, bitstream.
#   cd <project root> && vivado -mode batch -source synth/build.tcl
# Output: synth/diffvox_top.bit, plus utilization/timing reports in synth/.
# Program the board from the Vivado Hardware Manager (or: open_hw_manager; ... program_hw_devices).

set part xc7a100tcsg324-1
read_vhdl -vhdl2008 [glob rtl/*.vhd]
read_xdc rtl/diffvox_top.xdc

synth_design -top diffvox_top -part $part
opt_design
place_design
route_design

report_utilization    -file synth/top_utilization.txt
report_timing_summary -file synth/top_timing.txt
report_drc            -file synth/top_drc.txt
write_bitstream -force synth/diffvox_top.bit
