#!/usr/bin/env bash
# One-time setup for the Raspberry Pi 5 (Raspberry Pi OS Lite 64-bit, Trixie).
# Expects this project unzipped at ~/work/dvx. Takes ~10-20 min (mostly the torch download).
set -euo pipefail
WORK="${WORK:-$HOME/work}"
ENV="${ENV:-$HOME/dvx-env}"

echo "== system packages"
sudo apt-get update
sudo apt-get install -y git python3-venv python3-dev build-essential unzip

echo "== DiffVox source (authors' code, presets, prior)"
mkdir -p "$WORK/ext"
if [ ! -d "$WORK/ext/diffvox" ]; then
  git clone --depth 1 https://github.com/SonyResearch/diffvox.git "$WORK/ext/diffvox"
fi

echo "== Python environment at $ENV"
python3 -m venv "$ENV"
# shellcheck disable=SC1091
. "$ENV/bin/activate"
pip install --upgrade pip
pip install -r "$WORK/dvx/pi/requirements-pi.txt"

echo "== UART0 on GPIO14 (pin 8, TX) / GPIO15 (pin 10, RX), no login console"
sudo raspi-config nonint do_serial_hw 0
sudo raspi-config nonint do_serial_cons 1
sudo usermod -aG dialout "$USER"

echo
echo "Setup finished. Reboot now:  sudo reboot"
echo "Afterwards:  source $ENV/bin/activate && cd $WORK/dvx"
