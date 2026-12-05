#!/usr/bin/env bash
# Simulate the audio path as wired in diffvox_top (Pmod I2S2 models, clock crossing), passthrough.
#   cd sim && ./run_top.sh
set -euo pipefail
cd "$(dirname "$0")"
python3 ../host/diffvox_pack.py --emit-vhdl ../rtl/coef_map_pkg.vhd > /dev/null
xvhdl --2008 ../rtl/coef_map_pkg.vhd ../rtl/uart_rx.vhd ../rtl/uart_tx.vhd ../rtl/coef_ram.vhd \
      ../rtl/coef_loader.vhd ../rtl/biquad_cascade.vhd ../rtl/diffvox_core.vhd \
      ../rtl/i2s2_pmod.vhd ../tb/tb_diffvox_top.vhd
xelab --debug typical tb_diffvox_top -s tb_top
xsim tb_top -R
