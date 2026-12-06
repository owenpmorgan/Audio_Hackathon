#!/usr/bin/env python3
"""
Talk to the FPGA over UART using protocol v1 (docs/UART_PROTOCOL.md).

  python pi/fpga_link.py --port /dev/ttyAMA0 raw-echo                 # stage 0: FPGA wires RX->TX
  python pi/fpga_link.py --port /dev/ttyAMA0 ping                     # stage 1: frames + CRC
  python pi/fpga_link.py --port /dev/ttyAMA0 verify --preset 37       # stages 2-3: write, CRC ack, read back, commit
  python pi/fpga_link.py --port /dev/ttyAMA0 verify --theta results/run1/theta_best.npy
  python pi/fpga_link.py --port /dev/ttyAMA0 bypass on|off            # A/B the effects
  python pi/fpga_link.py --port emu:// verify --preset 37             # no hardware: software FPGA

Parameter sources (pick one): --theta FILE.npy | --preset N | --mean | --bank FILE.bin
Banks are designed at --sr (default 44100) unless --bank is given.
"""
import argparse, os, struct, sys, time, zlib
from pathlib import Path
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "golden"), str(ROOT / "pi")]
import dvx_bank as B          # noqa: E402
import dvx_proto as P         # noqa: E402


def build_bank(a):
    if a.bank:
        return Path(a.bank).read_bytes(), a.bank
    import dvx_golden as G
    import export_coefs as E
    if a.theta:
        th, desc = np.load(a.theta).astype(np.float64).ravel(), a.theta
    else:
        th, desc = E.load_theta(argparse.Namespace(mean=a.mean, preset=a.preset, theta=None))
    return B.pack(G.design(G.decode(th), a.sr)), f"{desc} @ {a.sr} Hz"


def summary(bank):
    import dvx_inspect as I
    print("   " + "\n   ".join(I.describe(B.unpack(bank))))


def cmd_raw_echo(port, a):
    data = os.urandom(a.bytes)
    port.reset_input_buffer(); t0 = time.monotonic(); port.write(data); port.flush()
    rx = bytearray()
    while len(rx) < len(data) and time.monotonic() - t0 < 3 + len(data) * 12 / a.baud:
        rx += port.read(port.in_waiting or 1)
    bad = sum(x != y for x, y in zip(rx, data)) + abs(len(rx) - len(data))
    print(f"raw echo: sent {len(data)}, got {len(rx)} bytes, {bad} errors -> {'PASS' if bad == 0 else 'FAIL'}")
    return bad == 0


def cmd_verify(link, a):
    bank, desc = build_bank(a)
    print(f"bank: {desc}, {len(bank)} bytes, CRC32 {zlib.crc32(bank) & 0xFFFFFFFF:08X}")
    if not a.quiet:
        summary(bank)
    info = link.ping()
    print(f"PING  ok: protocol v{info['version']}, FPGA runs at {info['sample_rate']} Hz, expects {info['bank_size']} B banks")
    ok = True
    if info["bank_size"] != len(bank):
        print("FAIL: bank size mismatch"); return False
    sr_bank, = struct.unpack_from("<I", bank, 0)
    if info["sample_rate"] != sr_bank:
        print(f"FAIL: bank designed for {sr_bank} Hz, FPGA runs at {info['sample_rate']} Hz (use --sr)"); return False
    t0 = time.monotonic(); status, crc = link.write_bank(bank)
    exp = zlib.crc32(bank) & 0xFFFFFFFF
    print(f"WRITE {'ok ' if status == 0 and crc == exp else 'FAIL'}: FPGA received CRC32 {crc:08X} "
          f"({'matches' if crc == exp else 'expected %08X' % exp}), {1000*(time.monotonic()-t0):.0f} ms")
    ok &= status == 0 and crc == exp
    shadow = link.read_bank(1)
    same = shadow == bank
    print(f"READ  {'ok ' if same else 'FAIL'}: shadow bank read back {'byte-identical' if same else 'DIFFERENT'}")
    if not same:
        diffs = [i for i, (x, y) in enumerate(zip(bank, shadow)) if x != y]
        print(f"      {len(diffs)} differing bytes, first at offset {diffs[0] if diffs else '?'}")
    ok &= same
    if ok and not a.no_commit:
        link.commit()
        active = link.read_bank(0)
        print(f"COMMIT ok: active bank {'byte-identical' if active == bank else 'DIFFERENT'}")
        ok &= active == bank
        if a.save_readback:
            Path(a.save_readback).write_bytes(active); print(f"readback saved -> {a.save_readback}")
    print("RESULT:", "PASS" if ok else "FAIL")
    return ok


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", default="/dev/ttyAMA0")
    ap.add_argument("--baud", type=int, default=921600)
    ap.add_argument("--timeout", type=float, default=2.0)
    ap.add_argument("-v", "--verbose", action="store_true", help="print every frame")
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("raw-echo"); r.add_argument("--bytes", type=int, default=2900)
    sub.add_parser("ping")
    e = sub.add_parser("echo"); e.add_argument("--bytes", type=int, default=64)
    for name in ("verify", "send"):
        v = sub.add_parser(name)
        g = v.add_mutually_exclusive_group(required=True)
        g.add_argument("--theta"); g.add_argument("--preset", type=int); g.add_argument("--mean", action="store_true")
        g.add_argument("--bank")
        v.add_argument("--sr", type=int, default=44100)
        v.add_argument("--no-commit", action="store_true")
        v.add_argument("--save-readback")
        v.add_argument("-q", "--quiet", action="store_true", help="don't print the decoded settings")
    sub.add_parser("commit")
    b = sub.add_parser("bypass"); b.add_argument("state", choices=["on", "off"])
    rb = sub.add_parser("readback"); rb.add_argument("out"); rb.add_argument("--shadow", action="store_true")
    a = ap.parse_args()

    port = P.open_port(a.port, a.baud)
    link = P.Link(port, timeout=a.timeout, verbose=a.verbose)
    try:
        if a.cmd == "raw-echo":
            ok = cmd_raw_echo(port, a)
        elif a.cmd == "ping":
            print(link.ping()); ok = True
        elif a.cmd == "echo":
            d = os.urandom(a.bytes); ok = link.echo(d) == d; print("echo", "PASS" if ok else "FAIL")
        elif a.cmd in ("verify", "send"):
            if a.cmd == "send":
                a.no_commit = False
            ok = cmd_verify(link, a)
        elif a.cmd == "commit":
            ok = link.commit() == 0; print("commit", "ok" if ok else "FAIL")
        elif a.cmd == "bypass":
            ok = link.bypass(a.state == "on") == 0; print(f"bypass {a.state}:", "ok" if ok else "FAIL")
        elif a.cmd == "readback":
            data = link.read_bank(1 if a.shadow else 0); Path(a.out).write_bytes(data)
            print(f"{len(data)} bytes -> {a.out}"); ok = True
    except (IOError, TimeoutError) as ex:
        print("ERROR:", ex); ok = False
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
