"""
Pi <-> FPGA UART protocol v1 (see docs/UART_PROTOCOL.md), plus a software FPGA
emulator so the Pi side can be tested before the FPGA implements it.

Frame:  A5 5A | type u8 | seq u8 | len u16 LE | payload[len] | crc32 u32 LE
        crc32 = zlib CRC-32 over type, seq, len and payload.
"""
import struct, time, zlib
from collections import deque

SOF = b"\xA5\x5A"
PROTO_VERSION = 1

# Pi -> FPGA
PING, WRITE_BANK, COMMIT, READ_BANK, BYPASS, ECHO = 0x01, 0x02, 0x03, 0x04, 0x05, 0x06
# FPGA -> Pi (request type | 0x80), NAK
NAK = 0xFF
NAK_CODES = {1: "bad CRC", 2: "bad length", 3: "unknown type", 4: "busy / not ready", 5: "bad bank version or sample rate"}
NAMES = {PING: "PING", WRITE_BANK: "WRITE_BANK", COMMIT: "COMMIT", READ_BANK: "READ_BANK", BYPASS: "BYPASS",
         ECHO: "ECHO", NAK: "NAK"}
NAMES.update({k | 0x80: NAMES[k] + "_REPLY" for k in list(NAMES) if k != NAK})


def frame(ftype: int, seq: int, payload: bytes = b"") -> bytes:
    body = struct.pack("<BBH", ftype, seq & 0xFF, len(payload)) + payload
    return SOF + body + struct.pack("<I", zlib.crc32(body) & 0xFFFFFFFF)


class FrameParser:
    """Byte-at-a-time parser (the same state machine the FPGA needs)."""
    def __init__(self):
        self.buf = bytearray()

    def feed(self, data: bytes):
        self.buf += data
        frames = []
        while True:
            i = self.buf.find(SOF)
            if i < 0:
                del self.buf[:-1]; break
            del self.buf[:i]
            if len(self.buf) < 6:
                break
            ftype, seq, n = struct.unpack_from("<BBH", self.buf, 2)
            total = 2 + 4 + n + 4
            if len(self.buf) < total:
                break
            body = bytes(self.buf[2:6 + n])
            crc, = struct.unpack_from("<I", self.buf, 6 + n)
            ok = (zlib.crc32(body) & 0xFFFFFFFF) == crc
            frames.append((ftype, seq, bytes(self.buf[6:6 + n]), ok))
            del self.buf[:total]
        return frames


class Link:
    def __init__(self, port, timeout=2.0, verbose=False):
        self.port, self.timeout, self.verbose = port, timeout, verbose
        self.parser, self.seq = FrameParser(), 0

    def request(self, ftype, payload=b"", timeout=None):
        self.seq = (self.seq + 1) & 0xFF
        self.port.reset_input_buffer()
        f = frame(ftype, self.seq, payload)
        if self.verbose:
            print(f"  -> {NAMES.get(ftype, hex(ftype))} seq={self.seq} len={len(payload)} ({len(f)} bytes on the wire)")
        self.port.write(f); self.port.flush()
        t_end = time.monotonic() + (timeout or self.timeout)
        while time.monotonic() < t_end:
            data = self.port.read(self.port.in_waiting or 1)
            for rtype, rseq, rpay, ok in self.parser.feed(data):
                if self.verbose:
                    print(f"  <- {NAMES.get(rtype, hex(rtype))} seq={rseq} len={len(rpay)} crc={'ok' if ok else 'BAD'}")
                if not ok:
                    raise IOError("reply failed CRC check")
                if rseq != self.seq:
                    continue                      # stale reply
                if rtype == NAK:
                    code = rpay[0] if rpay else 0
                    raise IOError(f"FPGA NAK: {NAK_CODES.get(code, code)}")
                if rtype != (ftype | 0x80):
                    raise IOError(f"unexpected reply type {rtype:#x}")
                return rpay
        raise TimeoutError(f"no reply to {NAMES.get(ftype)} within {timeout or self.timeout:.1f} s")

    # convenience wrappers ---------------------------------------------------
    def ping(self):
        p = self.request(PING)
        ver, flags, sr, bank_size = struct.unpack("<BBIH", p[:8])
        return dict(version=ver, flags=flags, sample_rate=sr, bank_size=bank_size)

    def write_bank(self, bank: bytes):
        p = self.request(WRITE_BANK, bank, timeout=self.timeout + len(bank) * 12 / 9600)
        status, crc = struct.unpack("<BI", p[:5])
        return status, crc

    def commit(self):
        return self.request(COMMIT)[0]

    def read_bank(self, which=0):
        return self.request(READ_BANK, bytes([which]), timeout=self.timeout + 5)

    def bypass(self, on: bool):
        return self.request(BYPASS, bytes([1 if on else 0]))[0]

    def echo(self, data: bytes):
        return self.request(ECHO, data)


class FakeFPGA:
    """Software model of the FPGA side, presented as a serial-port object.
    Use with --port emu:// . Mirrors what the hardware is expected to do."""
    def __init__(self, sample_rate=44100, bank_size=None, corrupt_every=0):
        import dvx_bank
        self.sr, self.bank_size = sample_rate, bank_size or dvx_bank.BANK_SIZE
        self.shadow = bytes(self.bank_size); self.active = bytes(self.bank_size)
        self.bypassed, self.parser, self.out = False, FrameParser(), deque()
        self.corrupt_every, self.n_writes = corrupt_every, 0

    # serial-like API
    in_waiting = property(lambda self: len(self.out))
    def reset_input_buffer(self): self.out.clear()
    def flush(self): pass
    def close(self): pass
    def read(self, n=1):
        n = min(n, len(self.out)); return bytes(self.out.popleft() for _ in range(n))

    def write(self, data):
        for ftype, seq, pay, ok in self.parser.feed(bytes(data)):
            self._reply(*self._handle(ftype, pay, ok), seq)
        return len(data)

    def _reply(self, rtype, payload, seq):
        self.out.extend(frame(rtype, seq, payload))

    def _handle(self, ftype, pay, ok):
        if not ok:
            return NAK, bytes([1, ftype])
        if ftype == PING:
            return PING | 0x80, struct.pack("<BBIH", PROTO_VERSION, 0, self.sr, self.bank_size)
        if ftype == WRITE_BANK:
            if len(pay) != self.bank_size:
                return NAK, bytes([2, ftype])
            sr, = struct.unpack_from("<I", pay, 0)
            if sr != self.sr:
                return NAK, bytes([5, ftype])
            self.n_writes += 1
            if self.corrupt_every and self.n_writes % self.corrupt_every == 0:   # fault injection for testing
                pay = pay[:100] + bytes([pay[100] ^ 0xFF]) + pay[101:]
            self.shadow = pay
            return WRITE_BANK | 0x80, struct.pack("<BI", 0, zlib.crc32(pay) & 0xFFFFFFFF)
        if ftype == COMMIT:
            self.active = self.shadow
            return COMMIT | 0x80, bytes([0])
        if ftype == READ_BANK:
            which = pay[0] if pay else 0
            return READ_BANK | 0x80, (self.active if which == 0 else self.shadow)
        if ftype == BYPASS:
            self.bypassed = bool(pay and pay[0])
            return BYPASS | 0x80, bytes([0])
        if ftype == ECHO:
            return ECHO | 0x80, pay
        return NAK, bytes([3, ftype])


def open_port(url, baud):
    if url.startswith("emu://"):
        opts = dict(kv.split("=") for kv in url[6:].split("&") if "=" in kv)
        return FakeFPGA(sample_rate=int(opts.get("sr", 44100)), corrupt_every=int(opts.get("corrupt", 0)))
    import serial
    return serial.serial_for_url(url, baud, timeout=0, write_timeout=5)
