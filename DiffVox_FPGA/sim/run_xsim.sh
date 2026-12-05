#!/usr/bin/env bash
# Regenerate the test data and run the end-to-end testbench in Vivado's simulator.
#   cd sim && ./run_xsim.sh [params.json] [n_samples]
set -euo pipefail
cd "$(dirname "$0")"
PARAMS=${1:-../host/example_params.json}
N=${2:-8820}

python3 ../host/diffvox_pack.py "$PARAMS" --hex frame.hex --coefs coefs.txt --float peq_float.txt \
        --emit-vhdl ../rtl/coef_map_pkg.vhd
gcc -O2 -Wall -o peq_model ../model/peq_model.c -lm
./peq_model coefs.txt peq_float.txt input.txt expected.txt "$N"

xvhdl --2008 ../rtl/coef_map_pkg.vhd ../rtl/uart_rx.vhd ../rtl/uart_tx.vhd ../rtl/coef_ram.vhd \
      ../rtl/coef_loader.vhd ../rtl/biquad_cascade.vhd ../rtl/diffvox_core.vhd \
      ../tb/tb_diffvox_core.vhd
xelab --debug typical tb_diffvox_core -s tb_sim
xsim tb_sim -R
