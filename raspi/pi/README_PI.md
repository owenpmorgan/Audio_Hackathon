# Raspberry Pi 5 bring-up

Goal of this stage: confirm the Pi can run the authors' DiffVox code, measure how long the
style-transfer optimisation takes, and prove the UART link, before any FPGA work depends on it.

Assumes Raspberry Pi OS Lite (64-bit, Trixie) with SSH enabled. Commands run on the Pi unless marked **PC**.

## 0. Copy the project to the Pi

**PC:**
```
scp dvx-phase0.zip <user>@<hostname>.local:~
ssh <user>@<hostname>.local
```
**Pi:**
```
sudo apt-get install -y unzip
mkdir -p ~/work && unzip ~/dvx-phase0.zip -d ~/work      # gives ~/work/dvx
```

## 1. Install (once, ~10–20 min)
```
bash ~/work/dvx/pi/setup_pi.sh
sudo reboot
```
This installs build tools, clones the DiffVox repo to `~/work/ext/diffvox`, creates a Python
environment at `~/dvx-env` with PyTorch and the DiffVox dependencies, and enables UART0 on GPIO14/15.

After the reboot, every session starts with:
```
source ~/dvx-env/bin/activate
cd ~/work/dvx
```

## 2. Tests and pass criteria

### A. Environment check
```
python3 -c "import torch, numba, torchlpc, torchcomp, serial; print('torch', torch.__version__, 'threads', torch.get_num_threads())"
```
**Pass:** prints a torch version and `threads 4`, with no import errors.

### B. Authors' model runs on the Pi and matches the reference model
```
python3 golden/test_vs_torch.py
```
**Pass:** six rows, each with `SNR exact` ≥ 65 dB and `SNR rt` ≥ 45 dB. Takes a minute or two.

### C. C library and tools
```
make test
```
**Pass:** `header vs blob: identical`, `PASS`, `RESULT: PASS`, and every `f32/1s` value ≥ 60 dB.
This also creates `build/mean.dvx`, which test E sends over the UART.

### D. Style-transfer timing (the key number)
Make sure the Pi has its active cooler fitted, then run:
```
python3 pi/ito_step_bench.py presets/fx_config.yaml 11 8     # paper's clip length
python3 pi/ito_step_bench.py presets/fx_config.yaml 5 8      # shorter clip
vcgencmd measure_temp; vcgencmd get_throttled
```
Each run prints per-step times, a median, and estimates for 1000 and 200 steps.
`theta finite: True` must appear. `get_throttled` should print `throttled=0x0`; anything else
means the Pi slowed down from heat or power, and the timing is pessimistic.

How to read the 11 s median (reference: this was 1.8 s on a 2-core 2.3 GHz Xeon):

| Median s/step | Meaning |
|---|---|
| ≤ 1.5 | The paper's full 1000 steps take ≤ 25 min; trimmed settings take ~1–3 min |
| 1.5 – 3 | Plan on trimmed settings (≈ 200 steps, 5 s clip) for the demo |
| > 3 | Check cooling, power supply (official 27 W) and `get_throttled` before concluding |

There's no pass/fail here; we just need the numbers.

### E. UART loopback
Power off, put a jumper wire between **pin 8 (GPIO14, TX)** and **pin 10 (GPIO15, RX)**, power on, then:
```
ls -l /dev/ttyAMA0
python3 pi/uart_loopback.py
```
**Pass:** `PASS` at 115200 and 921600 baud at minimum. Higher rates (1–3 Mbaud) are a bonus and
tell the FPGA engineer the fastest rate the Pi side can handle. Remove the jumper afterwards.

If `/dev/ttyAMA0` is missing, run `pinctrl get 14-15`; it should show `TXD0` / `RXD0`.
If you get a permission error, log out and back in (setup added you to the `dialout` group).

## 3. Style transfer: `pi/match.py`

### Updating an existing install
**PC:** `scp dvx-phase0.zip gear@noidea.local:~`
**Pi:**
```
cd ~ && unzip -o dvx-phase0.zip -d ~/work
source ~/dvx-env/bin/activate && pip install pyloudnorm
cd ~/work/dvx
```

### F. Smoke test with synthetic audio (~3–5 min on an uncooled Pi)
```
python3 pi/make_test_wavs.py --preset 37 --out test_audio
python3 pi/match.py --ref test_audio/ref.wav --dry test_audio/dry.wav --out results/smoke --steps 20
```
**Pass:**
* a line every 10 steps, with the `fingerprint distance` numbers falling
* `best loss ... at step` and `packet -> results/smoke/packet_best.dvx`
* `results/smoke/` contains `packet_best.dvx`, `settings_best.json` and `preview_best.wav`

Synthetic audio only proves the pipeline runs. Judge the sound with real recordings.

### Real use
```
python3 pi/match.py --ref my_ref.wav --dry my_dry.wav --out results/run1 --steps 200 --time-limit 900
```
* `--ref`: a processed vocal on its own (stereo, 5–10 s). `--dry`: the same kind of vocal, unprocessed.
* `--steps` / `--time-limit`: it stops at whichever comes first and keeps the best settings found.
* `--uart /dev/ttyAMA0 --baud 921600 --send-every 25`: sends the current best packet to the FPGA
  every 25 steps (the live "morphing" demo) and again at the end.
* `--encoder mir`, `--alpha 0.1`, `--lr 0.01`, `--full-reverb`: the paper's other settings, for comparison.

To listen on your PC: `scp gear@noidea.local:~/work/dvx/results/run1/*.wav .` then compare
`ref_norm.wav`, `dry_norm.wav` and `preview_best.wav`.

Packets are currently designed for **44.1 kHz** and use the provisional Phase 0 format (header +
coefficients + CRC). The 48 kHz conversion and the final UART protocol come next.

## 4. Demo workflow: extreme reference → matching → FPGA

Long jobs run with `nohup` so a dropped SSH connection doesn't stop them. Watch them with `tail -f`.

### G. Find the most extreme references (~10–15 min)
```
cd ~/work/dvx
nohup ~/dvx-env/bin/python3 pi/find_extreme_refs.py --dry demo_audio/anchor.wav --out extreme_refs --top 5 --rank eq > ~/extreme.log 2>&1 &
tail -f ~/extreme.log
```
`--rank eq` ranks by the main EQ only (instant), right while the FPGA has only the EQ block. Leave it out to
rank by the whole chain (~10–15 min). It prints a ranked table and writes:
`ref_pNNN.wav` (full effects: the reference), `eqonly_pNNN.wav` (only the EQ: what the FPGA can play today),
`dry.wav` (the input), and `theta_pNNN.npy` (true settings). Copy the WAVs to your laptop, listen, and pick the harshest. To see a preset's true settings:
`~/dvx-env/bin/python3 tools/dvx_inspect.py extreme_refs/theta_pNNN.npy`

### H. Match it
Use a dry recording of your live singer, made through the demo mic, as `--dry`. `demo_audio/anchor.wav`
works for a first test. Use a lower prior strength so the result can move far from "average vocal":
```
nohup ~/dvx-env/bin/python3 pi/match.py --ref extreme_refs/ref_pNNN.wav --dry demo_audio/anchor.wav \
      --out results/extreme --steps 100 --alpha 0.1 > ~/match_ext.log 2>&1 &
tail -f ~/match_ext.log
```

### H2. Fast EQ-only matching (for the demo while the FPGA has only the EQ block)
```
~/dvx-env/bin/python3 pi/match.py --ref demo_audio/audacity_radio.wav --dry demo_audio/audacity_dry.wav \
      --out results/radio_eq --eq-only --alpha 0.01 --uart /dev/ttyUSB1 --send-every 10
```
This optimises only the 14 EQ settings (step size 1.0, 60 steps by default). Each step is about 5–6× cheaper
than full matching. On a synthetic test of the radio reference it reached a recognisable radio EQ in 60 steps:
bass −27 dB (true −30), treble −28 dB (true −30), mid boost +14 dB (true +8).

### I. Check what will be sent
```
~/dvx-env/bin/python3 tools/dvx_inspect.py results/extreme/bank_best.bin --theta results/extreme/theta_best.npy
~/dvx-env/bin/python3 tools/dvx_inspect.py extreme_refs/theta_pNNN.npy      # the truth, for comparison
```
The first command decodes the 48 kHz bank from its raw coefficients (EQ gains and frequencies, compressor
ratio, delay time, reverb T60…) and confirms it's byte-identical to what the raw parameters produce.

### J. Send to the FPGA and verify
**With the FPGA team's frame** (`diffvox_pack.py` format, Arty plugged into the Pi by USB):
```
~/dvx-env/bin/python3 pi/arty_link.py --theta results/extreme/theta_best.npy --port /dev/ttyUSB1
```
**Pass:** the decoded settings look right and the last line reads `send: ACK`. `pi/match.py` sends this frame
automatically with `--uart /dev/ttyUSB1` (`--protocol arty` is the default). See `docs/ARTY_FRAME_PROPOSAL.md`.

**With `docs/UART_PROTOCOL.md`** (adds readback), the final check is:
```
~/dvx-env/bin/python3 pi/fpga_link.py --port /dev/ttyAMA0 verify --bank results/extreme/bank_best.bin --save-readback readback.bin
```
**Pass:** `WRITE ok` (the FPGA's CRC matches), `READ ok` (byte-identical readback), `COMMIT ok`, `RESULT: PASS`.
Rehearse it now without hardware by using `--port emu://` instead.

## 5. What to send back

* The full output of D (both runs, plus the temperature and throttle lines) and of E
* Any test in A–C that doesn't pass, with its output
* `cat /proc/device-tree/model; free -h; python3 --version`

## Notes

* The authors' eval-mode delay produces NaN gradients for three parameters (delay time and its
  low-pass). The benchmark zeroes them, and the real pipeline will handle it the same way.
* `torchlpc` is pinned to 0.6 because it's the newest version with a prebuilt Arm package.
  Results are identical to 0.7; it's ~20 % slower.
* torchaudio isn't installed yet. It's only needed later for the MFCC and AFx-Rep fingerprints.
