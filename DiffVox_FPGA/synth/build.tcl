# build.tcl - full build of diffvox_top for the Arty A7-35T: synth, place, route, bitstream.
#   cd <project root> && vivado -mode batch -source synth/build.tcl
# Output: synth/diffvox_top_arty.bit (JTAG, lost at power-off), synth/diffvox_top_arty.mcs (flash image,
# boots at power-up), plus arty_utilization/timing/drc reports in synth/.
# Program from the Vivado Hardware Manager (Program Device, pick the .bit).

set board arty
set part  xc7a35ticsg324-1L
set xdc   rtl/diffvox_top_arty.xdc
set leds  4
puts "Building for $board ($part)"

read_vhdl -vhdl2008 [glob rtl/*.vhd]
read_xdc $xdc

synth_design -top diffvox_top -part $part -generic N_LEDS=$leds
opt_design
place_design
route_design

report_utilization    -file synth/${board}_utilization.txt
report_timing_summary -file synth/${board}_timing.txt
report_drc            -file synth/${board}_drc.txt
write_bitstream -force synth/diffvox_top_${board}.bit

# flash image for the Arty's 16 MB Quad-SPI flash
write_cfgmem -force -format mcs -size 16 -interface SPIx4 \
    -loadbit "up 0x00000000 synth/diffvox_top_${board}.bit" synth/diffvox_top_${board}.mcs
