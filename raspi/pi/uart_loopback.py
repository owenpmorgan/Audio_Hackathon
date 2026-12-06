#!/usr/bin/env python3
"""
UART loopback test for the Pi 5 -> FPGA link. Put a jumper wire between
pin 8 (GPIO14, TX) and pin 10 (GPIO15, RX), then run:

    python pi/uart_loopback.py                       # /dev/ttyAMA0, several baud rates
    python pi/uart_loopback.py --bauds 921600 --repeat 20

Sends a real coefficient packet (build/mean.dvx, 2876 bytes) if present, else
random bytes of the same size, and checks every byte comes back.
"""
import argparse, os, sys, time
from pathlib import Path
import serial  # pyserial

ROOT = Path(__file__).resolve().parents[1]


def payload():
    blob = ROOT / "build" / "mean.dvx"
    if blob.exists():
        return blob.read_bytes(), "build/mean.dvx coefficient packet"
    return os.urandom(2876), "2876 random bytes (run `make test` to use a real packet)"


def run(port, baud, data, timeout):
    with serial.serial_for_url(port, baud, timeout=0) as s:   # also accepts loop:// for a dry run
        s.reset_input_buffer(); s.reset_output_buffer()
        rx = bytearray(); t0 = time.perf_counter()
        for i in range(0, len(data), 256):           # interleave writes and reads
            s.write(data[i:i + 256])
            rx += s.read(s.in_waiting or 0)
        while len(rx) < len(data) and time.perf_counter() - t0 < timeout:
            rx += s.read(s.in_waiting or 1)
        dt = time.perf_counter() - t0
    errors = sum(a != b for a, b in zip(rx, data)) + abs(len(rx) - len(data))
    return errors, len(rx), dt


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", default="/dev/ttyAMA0")
    ap.add_argument("--bauds", type=int, nargs="+", default=[115200, 460800, 921600, 1000000, 2000000, 3000000])
    ap.add_argument("--repeat", type=int, default=3)
    a = ap.parse_args()
    data, desc = payload()
    print(f"port {a.port}, payload: {desc}")
    ok_any = False
    for baud in a.bauds:
        expect = len(data) * 10 / baud
        results = [run(a.port, baud, data, timeout=expect * 3 + 1.0) for _ in range(a.repeat)]
        bad = sum(r[0] for r in results)
        print(f"{baud:>8} baud: {'PASS' if bad == 0 else 'FAIL'}  "
              f"received {results[-1][1]}/{len(data)} bytes, {results[-1][2]*1000:6.1f} ms "
              f"(theory {expect*1000:5.1f} ms), byte errors over {a.repeat} runs: {bad}")
        ok_any |= bad == 0
    if not ok_any:
        print("No rate passed: check the jumper (pin 8 <-> pin 10), `ls -l /dev/ttyAMA0`, "
              "and that you are in the dialout group (log out/in after setup).")
    sys.exit(0 if ok_any else 1)


if __name__ == "__main__":
    main()
