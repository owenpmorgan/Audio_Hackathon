#!/bin/bash
# Simulate biquad_fixed (generic-set filter) on its own. Run from sim/.
set -e
export PATH=/Tools/Xilinx/2025.2/Vivado/bin:$PATH
xvhdl --2008 ../rtl/biquad_cascade.vhd ../rtl/biquad_fixed.vhd ../tb/tb_biquad_fixed.vhd
xelab --debug typical tb_biquad_fixed -s tb_bq
xsim tb_bq -R
