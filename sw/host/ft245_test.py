"""Test of the FT232H link on the board: send bytes, get them back, compare, measure.

Needs the test design in the FPGA (`make loop-prog`, boards/ulx3s/top_ft245_loop.sv)
and the breakout wired as docs/ft232h-link.md says. Every byte sent over the
FT232H comes back over it; the design's own counters are read over the
ULX3S's UART.

    python sw/host/ft245_test.py                 # all of it, 100 MB for the main run
    python sw/host/ft245_test.py --mb 1000       # a gigabyte
    python sw/host/ft245_test.py --only clock    # just: does the 60 MHz clock arrive

What it runs, in this order; it stops at the first that fails, since the ones
after it would say nothing new:

    clock      the FPGA sees 60 MHz
    short      1, 2, 3 ... bytes at a time: nothing gets stuck
    loop       the main run: PC -> FPGA -> PC at full speed, every byte compared
    slow_read  the PC reads slowly: the FT232H fills, TXE# holds the FPGA, RXF# and RD# the PC
    slow_write the PC writes slowly: RXF# is high most of the time
    one_way    PC -> FPGA only, checked by the FPGA's CRC: the rate a frame would get

A wrong byte: the report says where, which bits, and whether it was wrong
already in the FPGA (its CRC of what arrived differs) or went wrong on the way
back. The register addresses are those of rtl/host/ft245_loop.sv.
"""

import argparse
import random
import sys
import threading
import time
import zlib

import hostlink

FT_ID = 0x0000
FT_CTRL = 0x0500
FT_CLOCK = 0x0504
FT_TAKEN = 0x0508
FT_GIVEN = 0x050C
FT_CRC = 0x0510
FT_ID_VALUE = 0x4654_0001
CTRL_DROP, CTRL_CLEAR = 1, 2

MB = 1_000_000
NEEDED_MB_S = 6.0          # 60 frames of 4,050 triangles a second (docs/ft232h-link.md)
CHUNK = 65536
SILENCE_S = 2.0            # no byte for this long: the rest is not coming


def ticks_to_mhz(ticks):
    """FT_CLOCK counts how often 8 clocks went by in a hundredth of a second."""
    return ticks * 8 * 100 / 1e6


class Ft232h:
    """The FT232H in synchronous FIFO mode, through pyftdi: write(data) and
    read(). One thread may write while another reads."""

    def __init__(self, url):
        from pyftdi.ftdi import Ftdi
        self.ftdi = ftdi = Ftdi()
        ftdi.open_from_url(url)
        ftdi.set_bitmode(0xFF, Ftdi.BitMode.RESET)
        time.sleep(0.01)
        ftdi.set_bitmode(0xFF, Ftdi.BitMode.SYNCFF)     # the clock runs from here on
        # AN_130's settings.
        ftdi.set_latency_timer(2)
        ftdi.read_data_set_chunksize(16384)
        ftdi.write_data_set_chunksize(CHUNK)
        ftdi.set_flowctrl("hw")
        self.purge()

    def purge(self):
        self.ftdi.purge_buffers()

    def write(self, data):
        self.ftdi.write_data(data)

    def read(self):
        """What has arrived, maybe nothing; does not wait longer than the
        latency timer."""
        return bytes(self.ftdi.read_data(CHUNK))

    def close(self):
        from pyftdi.ftdi import Ftdi
        self.ftdi.set_bitmode(0xFF, Ftdi.BitMode.RESET)  # the clock stops
        self.ftdi.close()


class Result:
    def __init__(self):
        self.sent = self.received = self.wrong = 0
        self.seconds = 0.0
        self.first = None       # (position, byte sent, byte received)
        self.bits = 0           # every bit that was ever wrong
        self.crc = 0            # of what was sent
        self.error = None       # the writer's exception

    @property
    def ok(self):
        return self.error is None and self.wrong == 0 and self.received == self.sent

    @property
    def mb_s(self):
        return self.received / MB / self.seconds if self.seconds else 0.0


def blocks(total, seed):
    """Pseudo-random bytes, `total` of them, in chunks; the same again for the
    same seed, so that nothing has to be kept."""
    rng = random.Random(seed)
    while total:
        count = min(total, CHUNK)
        yield rng.randbytes(count)
        total -= count


def loop(port, total, seed=1, read_pause=0.0, write_size=CHUNK, write_pause=0.0):
    """Send `total` bytes and compare what comes back. The writing is in a
    thread of its own: with one thread that writes first and reads after, the
    bytes on their way back fill every buffer and the write never ends."""
    result = Result()
    stop = threading.Event()

    def send():
        try:
            for block in blocks(total, seed):
                for at in range(0, len(block), write_size):
                    if stop.is_set():
                        return
                    part = block[at:at + write_size]
                    port.write(part)
                    result.crc = zlib.crc32(part, result.crc)
                    result.sent += len(part)
                    if write_pause:
                        time.sleep(write_pause)
        except Exception as error:  # noqa: BLE001 (USB errors of every kind: reported by the caller)
            result.error = error

    expected = blocks(total, seed)
    want = b""
    writer = threading.Thread(target=send, daemon=True)
    started = last = time.perf_counter()
    writer.start()
    while result.received < total:
        got = port.read()
        now = time.perf_counter()
        if not got:
            if now - last > SILENCE_S and (result.error or not write_pause or not writer.is_alive()):
                break
            continue
        last = now
        if result.received + len(got) > total:
            result.error = result.error or ValueError("more bytes came back than were sent")
            got = got[:total - result.received]
        while len(want) < len(got):
            want += next(expected)
        if got != want[:len(got)]:
            for at, (a, b) in enumerate(zip(want, got)):
                if a != b:
                    result.wrong += 1
                    result.bits |= a ^ b
                    if result.first is None:
                        result.first = (result.received + at, a, b)
        want = want[len(got):]
        result.received += len(got)
        if read_pause:
            time.sleep(read_pause)
    result.seconds = last - started
    stop.set()
    writer.join(timeout=10.0)
    # Anything that comes after the last byte is one too many.
    if result.received == total and port.read():
        result.error = result.error or ValueError("more bytes came back than were sent")
    return result


class Test:
    def __init__(self, port, regs, mb=100):
        self.port, self.regs, self.mb = port, regs, mb

    def clear(self, drop=False):
        """Empty the link in the FPGA and in the FT232H, and zero the counters."""
        for _ in range(2):      # what the FT232H still held may have gone in between
            self.regs.write(FT_CTRL, CTRL_CLEAR | (CTRL_DROP if drop else 0))
            self.regs.read(FT_ID)
            self.port.purge()
            time.sleep(0.01)
            while self.port.read():
                pass
        self.regs.write(FT_CTRL, CTRL_CLEAR | (CTRL_DROP if drop else 0))
        self.regs.read(FT_ID)

    def run_clock(self):
        time.sleep(0.03)
        mhz = ticks_to_mhz(self.regs.read(FT_CLOCK))
        ok = abs(mhz - 60.0) < 0.5
        hint = "" if ok else ("; no clock: is C5 on GP0, and the EEPROM written (step 2)?" if mhz < 1
                              else "; edges lost or doubled: shorter wires, a second ground wire")
        print(f"clock       {'ok' if ok else 'FAIL'}   {mhz:.3f} MHz{hint}")
        return ok

    def _report(self, name, result):
        if result.ok:
            print(f"{name:<11} ok   {result.received / MB:.3f} MB there and back, no wrong byte, {result.mb_s:.2f} MB/s each way")
            return True
        print(f"{name:<11} FAIL   sent {result.sent}, came back {result.received}, wrong {result.wrong}")
        if result.error:
            print(f"            {type(result.error).__name__}: {result.error}")
        taken, given, crc = self.regs.read(FT_TAKEN), self.regs.read(FT_GIVEN), self.regs.read(FT_CRC)
        print(f"            the FPGA took {taken} bytes and gave {given}")
        if result.first:
            at, a, b = result.first
            print(f"            first wrong byte at {at}: sent {a:#04x}, got {b:#04x}; bits ever wrong {result.bits:#010b}")
        if taken == result.sent:
            print("            " + ("they arrived right: it is the way back" if crc == result.crc
                                   else "they were wrong already when they arrived: it is the way there"))
        elif taken < result.sent:
            print("            the FPGA did not get all of them")
        else:
            print("            the FPGA took more bytes than were sent: RD# or RXF# is read wrongly")
        return False

    def run_short(self):
        for count in list(range(1, 20)) + [63, 64, 65, 511, 512, 513, 1023, 1024, 1025, 2047, 2048, 2049, 5000]:
            self.clear()
            result = loop(self.port, count, seed=count)
            if not result.ok:
                return self._report(f"short {count}", result)
        print("short       ok   1 to 5000 bytes at a time")
        return True

    def run_loop(self):
        self.clear()
        result = loop(self.port, int(self.mb * MB))
        ok = self._report("loop", result)
        if ok and result.mb_s < NEEDED_MB_S:
            print(f"            slower than the {NEEDED_MB_S:.0f} MB/s that are needed; 'one way' says whether that is the PC's reading")
        return ok

    def run_slow_read(self):
        self.clear()
        return self._report("slow read", loop(self.port, int(self.mb * MB / 50), seed=2, read_pause=0.005))

    def run_slow_write(self):
        self.clear()
        return self._report("slow write", loop(self.port, int(self.mb * MB / 500), seed=3, write_size=700, write_pause=0.0005))

    def run_one_way(self):
        self.clear(drop=True)
        total, crc = int(self.mb * MB), 0
        # Made beforehand, and sent over and over: making them takes time too.
        data = list(blocks(min(total, 64 * CHUNK), seed=4))
        started, sent = time.perf_counter(), 0
        error = None
        try:
            while sent < total:
                block = data[(sent // CHUNK) % len(data)][:total - sent]
                self.port.write(block)
                crc = zlib.crc32(block, crc)
                sent += len(block)
        except Exception as problem:  # noqa: BLE001
            error = problem
        seconds = time.perf_counter() - started
        time.sleep(0.05)
        taken, there = self.regs.read(FT_TAKEN), self.regs.read(FT_CRC)
        ok = error is None and taken == sent & 0xFFFF_FFFF and there == crc
        print(f"one way     {'ok' if ok else 'FAIL'}   {sent / MB:.3f} MB to the FPGA, {sent / MB / seconds:.2f} MB/s"
              + ("" if ok else f"; it took {taken} of {sent} bytes, CRC {there:#010x}, sent {crc:#010x}"
                               + (f"; {type(error).__name__}: {error}" if error else "")))
        if ok and sent / MB / seconds < NEEDED_MB_S:
            print(f"            slower than the {NEEDED_MB_S:.0f} MB/s that are needed")
        return ok

    ORDER = ["clock", "short", "loop", "slow_read", "slow_write", "one_way"]

    def run(self, only=None):
        for name in [only] if only else self.ORDER:
            if not getattr(self, f"run_{name}")():
                return False
        return True


def main(argv=None):
    parser = argparse.ArgumentParser(description="Test the FT232H link with the loopback design in the FPGA.")
    parser.add_argument("--url", default="ftdi://ftdi:232h/1", help="the FT232H, as pyftdi names it")
    parser.add_argument("--port", default="/dev/ttyUSB0", help="the ULX3S's serial port, for the counters")
    parser.add_argument("--mb", type=float, default=100, help="megabytes in the main run")
    parser.add_argument("--only", choices=Test.ORDER)
    args = parser.parse_args(argv)
    # The serial port first: opening the FT232H can make the ports move.
    with hostlink.HostLink(args.port) as regs:
        ident = regs.read(FT_ID)
        if ident != FT_ID_VALUE:
            print(f"the FPGA does not hold the loopback design (ID {ident:#010x}): make loop-prog")
            return 1
        port = Ft232h(args.url)
        try:
            return 0 if Test(port, regs, args.mb).run(args.only) else 1
        finally:
            port.close()


if __name__ == "__main__":
    sys.exit(main())
