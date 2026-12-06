#!/usr/bin/env python3
"""
Send DiffVox settings to the Arty in the FPGA team's frame format
(host/diffvox_pack.py, FRAME_VERSION 1), with every section filled.

    python pi/arty_link.py --preset 37 --port /dev/ttyUSB1              # build, show, send, wait for ACK
    python pi/arty_link.py --theta results/run1/theta_best.npy --port /dev/ttyUSB1
    python pi/arty_link.py --preset 37 --port emu://                      # software FPGA, no hardware
    python pi/arty_link.py --flat --port /dev/ttyUSB1                     # neutral EQ (the "before" sound)
    python pi/arty_link.py --toggle 37 --interval 4 --port /dev/ttyUSB1   # A/B: flat <-> preset 37 every 4 s
    python pi/arty_link.py --toggle demo_audio/radio_theta.npy --port /dev/ttyUSB1   # A/B flat <-> radio
    python pi/arty_link.py --cycle 30 9 101 --port /dev/ttyUSB1           # step through presets
    python pi/arty_link.py --preset 37 --hex frame.hex --coefs coefs.txt  # testbench files
    python pi/arty_link.py --preset 37 --their-json params.json           # input for diffvox_pack.py
    python pi/arty_link.py --preset 37 --cross-check path/to/diffvox_pack.py

Frame (unchanged from diffvox_pack.py):
    A5 5A | version u8 | nwords u16 | nwords x s32 | checksum u32 = sum of words mod 2^32
    reply: 0x06 ACK or 0x15 NAK

PEQ is exactly diffvox_pack.py's PEQ (verified word-for-word). The sections their
LAYOUT marks "provisional" are filled as proposed in docs/ARTY_FRAME_PROPOSAL.md:
values that fit go in Q4.28; dB values and the expander slope in Q16.16; sample
counts as plain integers.
"""
import argparse, json, math, struct, sys, time
from collections import deque
from pathlib import Path
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "golden"), str(ROOT / "tools"), str(ROOT / "pi")]
import dvx_golden as G   # noqa: E402

FRAME_VERSION, SYNC, ACK, NAK = 1, b"\xA5\x5A", 0x06, 0x15
LAYOUT = [("PEQ", 30), ("COMP", 16), ("DELAY", 16), ("FDN_B", 12), ("FDN_C", 12),
          ("FDN_U", 36), ("FDN_FIR", 6 * 97), ("FDN_EQ", 20), ("MIX", 8)]
OFF, o = {}, 0
for name, n in LAYOUT:
    OFF[name] = (o, n); o += n
TOTAL_WORDS = o                                    # 732, same as diffvox_pack.py
FDN_LINES = {44100: [949, 1105, 1279, 1511, 1753, 2051],    # line lengths after FIR centring,
             48000: [1037, 1207, 1396, 1649, 1912, 2237]}   # fixed in RTL (not in the frame)

Q428, Q1616 = 28, 16


def q(x, frac, what):
    v = int(round(float(x) * (1 << frac)))
    if not -(1 << 31) <= v < (1 << 31):
        raise ValueError(f"{what} = {x} does not fit Q{32 - frac}.{frac}")
    return v


def gain_stage_peq(peq, sr, trim=True):
    """Rebalance gain between the six series biquads for the FPGA cascade, which saturates every
    stage to 24 bits (biquad_cascade.vhd). The EQ *shape* is unchanged.

    c_k is the cumulative gain applied after stage k; stage k's b-coefficients are multiplied by
    c_k / c_(k-1). Intermediate stages: c_k = min(1, 1/M_k), M_k = peak magnitude of stages 1..k,
    so no intermediate signal exceeds the input level. Output: c_6 = min(1, 1/M_6) with trim=True
    (the output never exceeds the input level at any frequency, so a non-clipping input can't
    clip: boosted settings play quieter instead of distorting), or 1 with trim=False (exact
    designed level). Any rescale that would leave Q4.28 (|coef| < 8) is reduced to fit.
    Returns (scaled_peq, cumulative peak dB per stage before, after, output trim dB)."""
    from scipy.signal import freqz
    f = np.geomspace(5, sr / 2 * 0.999, 3000)
    cum = np.ones_like(f); M = []
    for bq in peq:
        _, h = freqz(bq[:3], [1, bq[3], bq[4]], worN=f, fs=sr); cum = cum * np.abs(h); M.append(cum.max())
    target = [min(1.0, 1.0 / m) for m in M[:-1]] + [min(1.0, 1.0 / M[-1]) if trim else 1.0]
    out, prev, c = np.array(peq, dtype=np.float64).copy(), 1.0, []
    for k in range(6):
        g = target[k] / prev
        bmax = np.max(np.abs(out[k, :3]))
        if g * bmax >= 7.99:                       # Q4.28 limit: scale up as far as it allows
            g = 7.99 / bmax
        out[k, :3] *= g; prev *= g; c.append(prev)
    before = [20 * np.log10(m) for m in M]
    after = [20 * np.log10(m * ck) for m, ck in zip(M, c)]
    return out, before, after, 20 * np.log10(c[-1])


def build_words(c: dict, gain_stage: bool = True, trim: bool = True) -> list:
    """golden.design() output (at the FPGA's rate) -> 732 signed 32-bit words.
    gain_stage: rebalance the PEQ stage gains for the FPGA's per-stage 24-bit saturation;
    trim: also cap the overall gain at 0 dB (see gain_stage_peq)."""
    w = [0] * TOTAL_WORDS
    if gain_stage:
        c = dict(c); c["peq"] = gain_stage_peq(c["peq"], c["sr"], trim)[0]

    def put(section, idx, val, frac=Q428, what=None, integer=False):
        base, n = OFF[section]
        assert idx < n
        w[base + idx] = int(val) if integer else q(val, frac, what or f"{section}[{idx}]")

    for i, bq in enumerate(c["peq"]):                       # PK1 PK2 LS HS LP HP
        for j, x in enumerate(bq):
            put("PEQ", 5 * i + j, x)
    cc = c["comp"]
    N = int(math.ceil(cc["lookahead_samples"]))
    put("COMP", 0, cc["avg_coef"]); put("COMP", 1, cc["at"]); put("COMP", 2, cc["rt"])
    put("COMP", 3, cc["cmp_th"], Q1616); put("COMP", 4, cc["exp_th"], Q1616)
    put("COMP", 5, cc["cmp_slope"]); put("COMP", 6, cc["exp_slope"], Q1616)
    put("COMP", 7, cc["make_up_lin"])
    put("COMP", 8, N, integer=True); put("COMP", 9, N - cc["lookahead_samples"])
    d = c["delay"]
    put("DELAY", 0, d["n"], integer=True)
    for j, x in enumerate(d["fb_biquad"]):
        put("DELAY", 1 + j, x)
    put("DELAY", 6, d["gain"])
    put("DELAY", 7, d["odd_pan"][0]); put("DELAY", 8, d["odd_pan"][1])
    put("DELAY", 9, d["even_pan"][0]); put("DELAY", 10, d["even_pan"][1])
    f = c["fdn"]
    for k, x in enumerate(np.ravel(f["b"])): put("FDN_B", k, x)
    for k, x in enumerate(np.ravel(f["c"])): put("FDN_C", k, x)
    for k, x in enumerate(np.ravel(f["U"])): put("FDN_U", k, x)
    for k, x in enumerate(np.ravel(f["firs"])): put("FDN_FIR", k, x)
    for k, x in enumerate(np.ravel(c["rev_eq"])): put("FDN_EQ", k, x)
    put("MIX", 0, c["send"]); put("MIX", 1, c["pan"][0]); put("MIX", 2, c["pan"][1])
    put("MIX", 3, c["sr"], integer=True)
    return w


def words_to_coefs(w: list) -> dict:
    """Dequantise a frame's words back into golden.design()-style coefficients."""
    sec = lambda s: np.array(w[OFF[s][0]:OFF[s][0] + OFF[s][1]], dtype=np.float64)
    q28 = lambda a: np.asarray(a, dtype=np.float64) / (1 << Q428)
    q16 = lambda a: float(a) / (1 << Q1616)
    peq, comp, dly, mix = sec("PEQ"), sec("COMP"), sec("DELAY"), sec("MIX")
    N = int(comp[8])
    return {
        "sr": int(mix[3]),
        "peq": q28(peq).reshape(6, 5),
        "comp": dict(avg_coef=q28(comp[0]), at=q28(comp[1]), rt=q28(comp[2]), cmp_th=q16(comp[3]),
                     exp_th=q16(comp[4]), cmp_slope=q28(comp[5]), exp_slope=q16(comp[6]),
                     make_up_lin=q28(comp[7]), lookahead_samples=N - q28(comp[9])),
        "delay": dict(n=int(dly[0]), fb_biquad=q28(dly[1:6]), gain=q28(dly[6]),
                      odd_pan=q28(dly[7:9]), even_pan=q28(dly[9:11])),
        "fdn": dict(b=q28(sec("FDN_B")).reshape(6, 2), c=q28(sec("FDN_C")).reshape(2, 6),
                    U=q28(sec("FDN_U")).reshape(6, 6), firs=q28(sec("FDN_FIR")).reshape(6, 97),
                    delays=np.array(FDN_LINES.get(int(mix[3]), list(G.FDN_DELAYS - 48)))),
        "rev_eq": q28(sec("FDN_EQ")).reshape(4, 5),
        "send": q28(mix[0]), "pan": q28(mix[1:3]),
    }


def build_frame(words: list) -> bytes:
    payload = struct.pack(f"<{len(words)}i", *words)
    checksum = sum(x & 0xFFFFFFFF for x in words) & 0xFFFFFFFF
    return SYNC + struct.pack("<BH", FRAME_VERSION, len(words)) + payload + struct.pack("<I", checksum)


def parse_frame(frame: bytes):
    if frame[:2] != SYNC:
        raise ValueError("no sync")
    ver, n = struct.unpack_from("<BH", frame, 2)
    words = list(struct.unpack_from(f"<{n}i", frame, 5))
    chk, = struct.unpack_from("<I", frame, 5 + 4 * n)
    return ver, words, chk == (sum(x & 0xFFFFFFFF for x in words) & 0xFFFFFFFF)


class FakeArty:
    """Software model of the FPGA's receiver: checks version, length, checksum; ACK/NAK."""
    def __init__(self, echo=False):
        self.buf, self.out, self.active, self.echo = bytearray(), deque(), None, echo
    in_waiting = property(lambda self: len(self.out))
    def reset_input_buffer(self): self.out.clear()
    def flush(self): pass
    def close(self): pass
    def read(self, n=1):
        n = min(n, len(self.out)); return bytes(self.out.popleft() for _ in range(n))
    def write(self, data):
        self.buf += data
        while True:
            i = self.buf.find(SYNC)
            if i < 0 or len(self.buf) - i < 5:
                break
            ver, n = struct.unpack_from("<BH", self.buf, i + 2)
            total = 5 + 4 * n + 4
            if len(self.buf) - i < total:
                break
            frm = bytes(self.buf[i:i + total]); del self.buf[:i + total]
            v, words, ok = parse_frame(frm)
            good = ok and v == FRAME_VERSION and n == TOTAL_WORDS
            if good:
                self.active = words
            self.out.append(ACK if good else NAK)
            if good and self.echo:      # proposed: ACK followed by the checksum the FPGA computed
                self.out.extend(struct.pack("<I", sum(x & 0xFFFFFFFF for x in words) & 0xFFFFFFFF))
        return len(data)


def open_port(url, baud):
    if url.startswith("emu://"):
        return FakeArty(echo="echo" in url)
    import serial
    return serial.serial_for_url(url, baud, timeout=0, write_timeout=5)


def send(frame, port, timeout=1.0, echo_wait=0.1, attempts=2):
    """Send a frame and wait for ACK/NAK, retrying once on NAK or timeout (the FPGA drops a frame
    if its bytes stall for > 1 ms, e.g. under heavy USB/CPU load). If the FPGA follows ACK with the
    4-byte checksum it computed (agreed addition), compare it with ours."""
    for i in range(attempts):
        ok, msg = _send_once(frame, port, timeout, echo_wait)
        if ok:
            return ok, msg + (f" (attempt {i + 1})" if i else "")
        time.sleep(0.005)                # > 1 ms of silence: the FPGA resyncs
    return ok, msg + (f" after {attempts} attempts" if attempts > 1 else "")


def _send_once(frame, port, timeout, echo_wait):
    port.reset_input_buffer(); t0 = time.monotonic()
    port.write(frame); port.flush()
    sent_sum, = struct.unpack_from("<I", frame, len(frame) - 4)
    while time.monotonic() - t0 < timeout + len(frame) * 12 / 115200:
        r = port.read(1)
        if r:
            dt = 1000 * (time.monotonic() - t0)
            if r[0] == ACK:
                echo, t1 = bytearray(), time.monotonic()
                while len(echo) < 4 and time.monotonic() - t1 < echo_wait:
                    echo += port.read(4 - len(echo))
                if len(echo) == 4:
                    got, = struct.unpack("<I", bytes(echo))
                    if got != sent_sum:
                        return False, f"ACK but FPGA checksum {got:08X} != sent {sent_sum:08X}"
                    return True, f"ACK, FPGA checksum {got:08X} matches ({len(frame)} bytes, {dt:.0f} ms)"
                return True, f"ACK ({len(frame)} bytes, {dt:.0f} ms; FPGA doesn't echo its checksum yet)"
            if r[0] == NAK:
                return False, f"NAK ({dt:.0f} ms): FPGA rejected version, length or checksum"
            return False, f"unexpected reply byte {r[0]:#04x}"
    return False, "no reply (timeout)"


def eq_curve_readout(words) -> str:
    """Overall EQ the FPGA cascade applies, decoded from the frame's own words (gain staging included)."""
    from scipy.signal import freqz
    c = words_to_coefs(words); sr = c["sr"]
    f = np.array([100, 300, 1000, 1500, 3000, 6000, 10000], dtype=float)
    H = sum(20 * np.log10(np.abs(freqz(b[:3], [1, b[3], b[4]], worN=f, fs=sr)[1]) + 1e-12) for b in c["peq"])
    return "curve " + " ".join(f"{(str(int(x)) if x < 1000 else f'{x/1000:g}k')}:{h:+.0f}" for x, h in zip(f, H)) + " dB"


def eq_readout(words_or_coefs) -> str:
    """One-line summary of the six EQ filters (from the design, i.e. before gain staging)."""
    import dvx_inspect as I
    c = words_or_coefs if isinstance(words_or_coefs, dict) else words_to_coefs(words_or_coefs)
    sr = c["sr"]
    pk = lambda bq: I.peak_info(bq, sr).replace(" dB at ", " dB @ ").replace("  ", " ").strip()
    sh = lambda bq, hi: I.shelf_info(bq, sr, hi).split(" dB")[0].strip() + " dB"
    cut = lambda bq, k: I.cutoff_info(bq, sr, k).split(",")[0].replace("-3 dB at", "").strip()
    q = c["peq"]
    if np.allclose(q, np.tile([1.0, 0, 0, 0, 0], (6, 1)), atol=1e-6):
        return "EQ flat (pass-through)"
    return (f"PK1 {pk(q[0])} | PK2 {pk(q[1])} | LS {sh(q[2], False)} | HS {sh(q[3], True)} | "
            f"LP {cut(q[4], 'lp')} | HP {cut(q[5], 'hp')}")


def flat_coefs(sr):
    """Neutral EQ (all six biquads pass-through); other sections from the prior mean."""
    import export_coefs as E
    th, _ = E.load_theta(argparse.Namespace(mean=True, preset=None, theta=None))
    c = G.design(G.decode(th), sr)
    c["peq"] = np.tile([1.0, 0.0, 0.0, 0.0, 0.0], (6, 1))
    return c


def their_json(p: dict, fs: int) -> dict:
    """Physical parameters in diffvox_pack.py's JSON format."""
    return {"fs": fs, "peq": {
        "pk1": {"freq": p["peq0"]["freq"], "gain": p["peq0"]["gain"], "Q": p["peq0"]["q"]},
        "pk2": {"freq": p["peq1"]["freq"], "gain": p["peq1"]["gain"], "Q": p["peq1"]["q"]},
        "ls": {"freq": p["ls"]["freq"], "gain": p["ls"]["gain"]},
        "hs": {"freq": p["hs"]["freq"], "gain": p["hs"]["gain"]},
        "lp": {"freq": p["lp"]["freq"], "Q": p["lp"]["q"]},
        "hp": {"freq": p["hp"]["freq"], "Q": p["hp"]["q"]}}}


def quantisation_report(c, w):
    back = words_to_coefs(w)
    c = dict(c)
    if not np.allclose(back["peq"], c["peq"], atol=1e-6):      # gain-staged PEQ: compare with the staged design
        for tr in (True, False):
            st = gain_stage_peq(c["peq"], c["sr"], tr)[0]
            if np.allclose(back["peq"], st, atol=1e-6):
                c["peq"] = st; break
    rows = [("PEQ", c["peq"], back["peq"]), ("FDN FIR", c["fdn"]["firs"], back["fdn"]["firs"]),
            ("FDN U", c["fdn"]["U"], back["fdn"]["U"]), ("reverb EQ", c["rev_eq"], back["rev_eq"]),
            ("delay fb", c["delay"]["fb_biquad"], back["delay"]["fb_biquad"])]
    return "  ".join(f"{n} {np.max(np.abs(np.asarray(a) - np.asarray(b))):.1e}" for n, a, b in rows)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--theta"); g.add_argument("--preset", type=int); g.add_argument("--mean", action="store_true")
    g.add_argument("--flat", action="store_true", help="neutral EQ (pass-through): the 'before' sound")
    g.add_argument("--toggle", metavar="N|FILE.npy", help="alternate flat <-> preset N (or a theta .npy) every --interval s (Ctrl+C stops)")
    g.add_argument("--cycle", type=int, nargs="+", metavar="N", help="step through these presets every --interval s")
    ap.add_argument("--sr", type=int, default=44100)
    ap.add_argument("--port", help="e.g. /dev/ttyUSB1 (Arty USB-UART) or /dev/ttyAMA0 (GPIO UART), or emu://")
    ap.add_argument("--baud", type=int, default=921600)
    ap.add_argument("--hex"); ap.add_argument("--bin"); ap.add_argument("--coefs")
    ap.add_argument("--their-json", help="write the physical parameters in diffvox_pack.py's JSON format")
    ap.add_argument("--cross-check", help="path to the FPGA team's diffvox_pack.py: compare PEQ words")
    ap.add_argument("-q", "--quiet", action="store_true")
    ap.add_argument("--interval", type=float, default=4.0, help="seconds between frames for --toggle/--cycle")
    ap.add_argument("--no-gain-stage", action="store_true",
                    help="send the PEQ biquads exactly as designed (no inter-stage gain rebalancing, no trim)")
    ap.add_argument("--no-trim", action="store_true",
                    help="keep the designed output level even where it boosts above the input level (may clip)")
    a = ap.parse_args()

    if a.toggle is not None or a.cycle:
        if not a.port:
            sys.exit("--toggle/--cycle need --port")
        import export_coefs as E
        port = open_port(a.port, a.baud)
        gs, tr = not a.no_gain_stage, not a.no_trim
        def preset_words(n):
            th, _ = E.load_theta(argparse.Namespace(mean=False, preset=n, theta=None))
            cd = G.design(G.decode(th), a.sr); return cd, build_words(cd, gs, tr)
        def toggle_words(t):
            if str(t).endswith(".npy"):
                cd = G.design(G.decode(np.load(t).astype(np.float64).ravel()), a.sr)
                return (Path(t).stem,) + (cd, build_words(cd, gs, tr))
            return (f"preset {t}",) + preset_words(int(t))
        fc = flat_coefs(a.sr)
        seq = ([("flat", fc, build_words(fc, gs, tr)), toggle_words(a.toggle)]
               if a.toggle is not None else [(f"preset {n}",) + preset_words(n) for n in a.cycle])
        print(f"sending to {a.port} every {a.interval:g} s at {a.sr} Hz; Ctrl+C to stop", flush=True)
        k = 0
        try:
            while True:
                name, cd, w = seq[k % len(seq)]
                good, msg = send(build_frame(w), port)
                trim_db = gain_stage_peq(cd["peq"], cd["sr"], tr)[3] if gs else 0.0
                print(f"[{time.strftime('%H:%M:%S')}] {name:10s} {'OK ' if good else 'ERR'} {eq_readout(cd)}"
                      f"{f' | trim {trim_db:+.1f} dB' if trim_db < -0.05 else ''}", flush=True)
                if not good:
                    print("   ", msg)
                k += 1; time.sleep(a.interval)
        except KeyboardInterrupt:
            print("\nstopped")
        return

    import export_coefs as E
    if a.flat:
        th, desc = None, "flat EQ"
        c = flat_coefs(a.sr); p = None
    else:
        if a.theta:
            th, desc = np.load(a.theta).astype(np.float64).ravel(), a.theta
        else:
            th, desc = E.load_theta(argparse.Namespace(mean=a.mean, preset=a.preset, theta=None))
        p = G.decode(th)
        c = G.design(p, a.sr)
    words = build_words(c, not a.no_gain_stage, not a.no_trim)
    frame = build_frame(words)
    print(f"{desc} @ {a.sr} Hz -> frame v{FRAME_VERSION}: {TOTAL_WORDS} words, {len(frame)} bytes, "
          f"{len(frame) * 10 / a.baud * 1000:.1f} ms at {a.baud} baud")
    if not a.no_gain_stage:
        _, bef, aft, trim_db = gain_stage_peq(c["peq"], c["sr"], not a.no_trim)
        print("gain staging (peak gain after each filter, dB): designed " + " ".join(f"{x:+.1f}" for x in bef)
              + " | sent " + " ".join(f"{x:+.1f}" for x in aft)
              + (f" | output trim {trim_db:+.1f} dB" if trim_db < -0.05 else ""))
    print(f"EQ readout: {eq_readout(c)}")
    print(f"EQ {eq_curve_readout(words)}  (decoded from the frame)")
    if not a.quiet:
        import dvx_bank as B, dvx_inspect as I
        print("what the FPGA will compute (decoded from the frame's own words):")
        print("   " + "\n   ".join(I.describe(B.unpack(B.pack(words_to_coefs(words))))))
    ok = True
    if a.cross_check and p is not None:
        import importlib.util
        spec = importlib.util.spec_from_file_location("diffvox_pack", a.cross_check)
        DP = importlib.util.module_from_spec(spec); spec.loader.exec_module(DP)
        theirs = DP.build_words(their_json(p, a.sr))
        mine = build_words(c, gain_stage=False)        # their packer doesn't gain-stage: compare like with like
        same = theirs[:30] == mine[:30] and DP.TOTAL_WORDS == TOTAL_WORDS
        print(f"cross-check vs {a.cross_check} (before gain staging): PEQ words {'IDENTICAL' if theirs[:30] == mine[:30] else 'DIFFERENT'}, "
              f"frame length {'matches' if DP.TOTAL_WORDS == TOTAL_WORDS else 'DIFFERS'}")
        ok &= same
    if a.bin: Path(a.bin).write_bytes(frame)
    if a.hex: Path(a.hex).write_text("".join(f"{b:02X}\n" for b in frame))
    if a.coefs: Path(a.coefs).write_text("".join(f"{x}\n" for x in words))
    if a.their_json and p is not None:
        Path(a.their_json).write_text(json.dumps(their_json(p, a.sr), indent=1)); print("their JSON ->", a.their_json)
    if a.port:
        good, msg = send(frame, open_port(a.port, a.baud))
        print("send:", msg); ok &= good
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
