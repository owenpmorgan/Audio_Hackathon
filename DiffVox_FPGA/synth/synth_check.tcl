# Out-of-context synthesis check of the core for the Arty A7-35T part: does it build, how big, how fast.
#   vivado -mode batch -source synth/synth_check.tcl   (from the project root)
read_vhdl -vhdl2008 [glob rtl/*.vhd]
synth_design -top diffvox_core -part xc7a35ticsg324-1L -mode out_of_context
create_clock -period 10.0 -name clk [get_ports clk]
report_utilization -file synth/utilization.txt
report_timing_summary -file synth/timing.txt
