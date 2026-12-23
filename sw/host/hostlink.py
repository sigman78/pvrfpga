"""PC side of the host port: read and write the design's registers over USB serial.

As a library:

    from hostlink import HostLink, SCRATCH
    with HostLink() as link:
        link.write(SCRATCH, 0x12345678)
        print(hex(link.read(SCRATCH)))

From the shell (after `source scripts/env.sh`):

    python sw/host/hostlink.py info
    python sw/host/hostlink.py read 0x0004
    python sw/host/hostlink.py write 0x0008 0x1ff
    python sw/host/hostlink.py test
    python sw/host/hostlink.py memtest
    python sw/host/hostlink.py bist
    python sw/host/hostlink.py fb pattern        # a test image in the framebuffer
    python sw/host/hostlink.py fb image cat.png  # any image Pillow can open
    python sw/host/hostlink.py fb scroll         # move the image with FB_BASE
    python sw/host/hostlink.py fb off            # back to the built-in test pattern
    python sw/host/hostlink.py render build/scenes/town.pvrs   # the tile renderer draws a scene
    python sw/host/hostlink.py play build/scenes/demo600.pvrm  # frames of a moving scene, from the board's memory

The wire format is in rtl/host/host_bridge.sv and the register tables in
rtl/host/sys_regs.sv, rtl/mem/mem_regs.sv, rtl/mem/mem_bist.sv and
rtl/video/fb_regs.sv, rtl/tile/tile_render.sv; the addresses below must stay in step with those tables.
"""

import argparse
import random
import shutil
import struct
import subprocess
import sys
import time

import serial

ID = 0x0000
SCRATCH = 0x0004
LED = 0x0008
BUTTONS = 0x000C
FRAMES = 0x0010
STATUS = 0x0014

MEM_ADDR = 0x0100
MEM_DATA = 0x0104
MEM_STATUS = 0x0108
MEM_WORDS = 1 << 24  # 16-bit words in the SDRAM

BIST_CTRL = 0x0200
BIST_END = 0x0204
BIST_SEED = 0x0208
BIST_ERRORS = 0x020C
BIST_ADDR = 0x0210
BIST_DATA = 0x0214
BIST_RUNNING, BIST_FINISHED, BIST_FAILED = 1, 2, 4

FB_CTRL = 0x0300
FB_BASE = 0x0304
FB_STATUS = 0x0308
FB_SIZE = 0x030C
FB_STRIDE = 0x0310

# The tile renderer, rtl/tile/tile_render.sv.
PVR_CTRL = 0x0400          # write [0] draw, [1] forget the textures in the cache; read [0] busy
PVR_TRIANGLES = 0x0404     # read only: the triangles of the frame last loaded
PVR_FRAME_BASE = 0x0408    # the frame's words, sim/ref_model/indexed.hpp
PVR_FB_BASE = 0x0414
PVR_BACKGROUND = 0x0418
PVR_FOG_COLOR = 0x041C
PVR_FOG_TABLE = 0x0420     # write: [13:8] entry, [7:0] value
PVR_CLOCKS = 0x0424
PVR_LOAD_CLOCKS = 0x0428   # of them, the frame's copy into the block RAM
PVR_TILE_CLOCKS = 0x042C
PVR_PASSED = 0x0430        # list entries that named no triangle, since reset
PVR_QUADS = 0x0434
PVR_RECORDS = 0x0438
PVR_TEX_BLOCKS = 0x043C
PVR_OVER = 0x0440
PVR_ID = 0x0448            # read only: [31:16] 0x5056, [15:0] the form of the frame it reads (PVR_FRAME_FORMAT)
PVR_SKIPPED = 0x044C       # translucent pixels not shaded, as they were hidden by then, since reset
PVR_FRAME_FORMAT = 10      # sim/ref_model/indexed.hpp, FRAME_FORMAT: 10 since a material can have its vertex colour in perspective
PVR_TARGET = 0x0444        # [8] draw into a texture at FB_BASE, 2^[3:0] wide, 2^[7:4] high
# Where a scene goes in the memory (as in sim/verilator/tb_render.cpp):
# textures from word 0, then the framebuffer, the frame.
SCENE_FB, SCENE_FRAME = 0x080000, 0x200000
SCREEN_W, SCREEN_H = 640, 480

ID_VALUE = 0x5056_0001
LED_OVERRIDE = 0x100
BUTTON_NAMES = ["PWR", "FIRE1", "FIRE2", "UP", "DOWN", "LEFT", "RIGHT"]

# The bridge abandons a half-received command after 100 ms of silence.
QUIET_S = 0.15

# The serial line: 3 Mbaud is the most the board's USB chip does. The FPGA
# counts 28 of its 83.33 MHz clocks for a bit, which makes 2.976 Mbaud, near
# enough (its receiver takes 6 % slow to 4 % fast). The bitstream has the rate
# built in (UART_BAUD in the Makefile); both ends must agree.
BAUD = 3_000_000

# The FPGA cannot tell the PC to wait. What it has not got to yet (a write to
# one of the drawing units waits for the drawing before it, for as long as
# that takes) is kept in a FIFO of this many bytes, and a byte that finds it
# full is lost. But the FIFO cannot hold more than has been sent since the
# last reply came back: a reply means that the FPGA has taken everything
# before it. So the link never has more than UNANSWERED_MAX bytes out without
# one, and asks for one when it would (HostLink._send). No guess of how long
# anything takes is needed.
FIFO_BYTES = 4096
UNANSWERED_MAX = FIFO_BYTES - 96

# Reads sent without waiting for replies pile up in the FPGA's FIFO at about
# one byte per read. One batch of this many fits in it whole.
READ_BATCH = 256
# Most values in one block command, and in one block read. A read of this many
# takes a ninth of a second to arrive, well inside the serial timeout.
BLOCK_MAX = 65536
BLOCK_READ_MAX = 16384

class HostLinkError(Exception):
    pass

def ask_for_the_board(port):
    """The one board is shared with other projects: `fpga-lease` (`fpga-lease --help`) knows who has it. HostLinkError if
    somebody else does; if nobody has, it is taken for five minutes. Where there is no such command, or no real
    port, nobody is asked."""
    if str(port).startswith("/dev/tty") and shutil.which("fpga-lease"):
        answer = subprocess.run(["fpga-lease", "guard"], capture_output=True, text=True)
        if answer.returncode:
            raise HostLinkError(answer.stderr.strip() or "fpga-lease guard failed")


class HostLink:
    def __init__(self, port="/dev/ttyUSB0", baud=BAUD):
        ask_for_the_board(port)
        self.ser = serial.Serial(port, baud, timeout=1.0)
        self.sent = 0        # bytes sent so far,
        self._answered = 0   #   and when the last reply had come back
        self.catch_ups = 0   # times the link has had to stop and ask
        self._midway = False # a read or a write was cut short: see _send
        try:
            # Without this the USB serial chip holds replies back for up to
            # 16 ms waiting for more bytes to send in the same USB packet.
            self.ser.set_low_latency_mode(True)
            self.low_latency = True
        except (AttributeError, OSError, ValueError):
            self.low_latency = False
        self.sync()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.ser.close()

    def sync(self):
        """Get in step with the bridge: wait until nothing has arrived for
        longer than its timeout, and discard what did arrive. Returns the
        number of bytes discarded."""
        discarded = 0
        self.ser.timeout = QUIET_S
        while chunk := self.ser.read(4096):
            discarded += len(chunk)
        self.ser.timeout = 1.0
        self._midway = False
        return discarded

    def write(self, addr, value):
        self.write_many([(addr, value)])

    def _send(self, data):
        """Send whole commands. If that would make more bytes without a
        reply than the FPGA can hold, ask for a reply first and wait for it.
        (One command longer than that goes out whole all the same: such are
        blocks of memory words, which the FPGA takes as fast as they come.)

        A read or a write that did not finish (Ctrl-C while waiting for a
        reply, or a reply that came short) leaves the two ends out of step:
        the reply is still on its way, and the next read would get it in
        place of its own. So the link notes that it is midway, and gets in
        step again here before it sends anything more."""
        if self._midway:
            self.sync()
        if self.sent - self._answered + len(data) > UNANSWERED_MAX:
            self.catch_ups += 1
            self._put(_read_cmd(ID))
            if len(self._get(4)) != 4:
                raise HostLinkError("no reply: the FPGA is not taking what was sent")
            self._answered = self.sent
        self._put(data)

    def _put(self, data):
        self._midway = True
        self.sent += len(data)
        self.ser.write(data)
        self._midway = False

    def _get(self, count):
        """Up to `count` bytes of reply; fewer if they do not come in time."""
        self._midway = True
        reply = self.ser.read(count)
        self._midway = len(reply) != count
        return reply

    def write_many(self, pairs):
        commands = [_write_cmd(addr, value) for addr, value in pairs]
        per_send = UNANSWERED_MAX // 7
        for i in range(0, len(commands), per_send):
            self._send(b"".join(commands[i : i + per_send]))

    def read(self, addr):
        return self.read_many([addr])[0]

    def read_many(self, addrs):
        values = []
        for i in range(0, len(addrs), READ_BATCH):
            batch = addrs[i : i + READ_BATCH]
            self._send(b"".join(_read_cmd(addr) for addr in batch))
            reply = self._get(4 * len(batch))
            if len(reply) != 4 * len(batch):
                raise HostLinkError(f"expected {4 * len(batch)} reply bytes, got {len(reply)}")
            self._answered = self.sent
            values += [int.from_bytes(reply[j : j + 4], "little") for j in range(0, len(reply), 4)]
        return values

    def write_block(self, addr, values):
        """Write each of the 16-bit values to the same register, in order: for
        registers that step on every access, such as MEM_DATA. Two bytes per
        value on the wire instead of seven."""
        for i in range(0, len(values), BLOCK_MAX):
            chunk = values[i : i + BLOCK_MAX]
            self._send(struct.pack("<BHH", 0x77, addr, len(chunk) - 1)
                       + struct.pack(f"<{len(chunk)}H", *chunk))

    def read_block(self, addr, count):
        """Read the same register count times; returns the low 16 bits of each."""
        values = []
        while len(values) < count:
            n = min(count - len(values), BLOCK_READ_MAX)
            self._send(struct.pack("<BHH", 0x72, addr, n - 1))
            reply = self._get(2 * n)
            if len(reply) != 2 * n:
                raise HostLinkError(f"expected {2 * n} reply bytes, got {len(reply)}")
            self._answered = self.sent
            values += struct.unpack(f"<{n}H", reply)
        return values

    def mem_write(self, addr, words):
        """Write 16-bit words to the SDRAM, starting at word address addr."""
        self.write(MEM_ADDR, addr)
        self.write_block(MEM_DATA, words)

    def mem_read(self, addr, count):
        """Read count 16-bit words from the SDRAM, starting at word address addr."""
        self.write(MEM_ADDR, addr)
        return self.read_block(MEM_DATA, count)

    def fb_size(self):
        """(width, height) of the framebuffer in pixels."""
        size = self.read(FB_SIZE)
        return size & 0xFFFF, size >> 16

    def fb_stride(self):
        """Memory words from the start of one framebuffer line to the next."""
        return self.read(FB_STRIDE)

    def fb_load(self, image, base=0):
        """Write a Pillow image into the SDRAM at word address `base`, one
        RGB565 word per pixel, each line a stride after the one above.
        Returns the seconds it took."""
        width = image.width
        stride = self.fb_stride()
        pixels = image.convert("RGB").tobytes()
        words = [((pixels[i] >> 3) << 11) | ((pixels[i + 1] >> 2) << 5) | (pixels[i + 2] >> 3)
                 for i in range(0, len(pixels), 3)]
        started = time.perf_counter()
        for line in range(image.height):
            self.mem_write(base + line * stride, words[line * width:(line + 1) * width])
        self.read(ID)  # the reply comes once everything before it has been done
        return time.perf_counter() - started

    def fb_show(self, base=0, on=True):
        """Show the framebuffer at `base` (from the next frame), or the test pattern."""
        self.write(FB_BASE, base)
        self.write(FB_CTRL, int(on))

    def bist(self, words=MEM_WORDS, seed=0xACE1, timeout=30.0):
        """Run the in-FPGA memory self-test over the first `words` words.
        Returns (errors, seconds, first) where `first` is None or the first
        wrong word as (address, expected, read)."""
        self.write(BIST_END, words)
        self.write(BIST_SEED, seed)
        started = time.monotonic()
        self.write(BIST_CTRL, 1)
        while True:
            ctrl = self.read(BIST_CTRL)
            if not ctrl & BIST_RUNNING:
                break
            if time.monotonic() - started > timeout:
                raise HostLinkError(f"self-test still running after {timeout:.0f} s")
            time.sleep(0.02)
        seconds = time.monotonic() - started
        if not ctrl & BIST_FINISHED:
            raise HostLinkError("self-test did not start")
        errors, addr, data = self.read_many([BIST_ERRORS, BIST_ADDR, BIST_DATA])
        first = (addr, data >> 16, data & 0xFFFF) if errors else None
        return errors, seconds, first

def _write_cmd(addr, value):
    return b"W" + addr.to_bytes(2, "little") + value.to_bytes(4, "little")

def _read_cmd(addr):
    return b"R" + addr.to_bytes(2, "little")

def cmd_info(link, _args):
    ident, scratch, led, buttons, frames, status = link.read_many([ID, SCRATCH, LED, BUTTONS, FRAMES, STATUS])
    # PWR is wired active low; the others read 1 while pressed.
    pressed = [name for bit, name in enumerate(BUTTON_NAMES) if ((buttons >> bit) & 1) != (bit == 0)]
    print(f"ID       0x{ident:08x}  {'ok' if ident == ID_VALUE else 'UNEXPECTED, wanted 0x%08x' % ID_VALUE}")
    print(f"SCRATCH  0x{scratch:08x}")
    print(f"LED      0x{led:03x}       {'driven by the PC' if led & LED_OVERRIDE else 'off'}")
    print(f"BUTTONS  0b{buttons:07b}   pressed: {', '.join(pressed) or 'none'}")
    print(f"FRAMES   {frames}  ({frames / 59.52 / 60:.1f} min of video since reset)")
    print(f"STATUS   0x{status:x}         {'a received byte was dropped' if status & 1 else 'ok'}")
    return 0 if ident == ID_VALUE else 1

def cmd_read(link, args):
    for i in range(args.count):
        addr = args.addr + 4 * i
        print(f"0x{addr:04x}: 0x{link.read(addr):08x}")
    return 0

def cmd_write(link, args):
    link.write(args.addr, args.value)
    return 0

def cmd_test(link, args):
    failures = []

    def check(name, ok, detail=""):
        print(f"{name:<34s} {'ok' if ok else 'FAIL'}{'  ' + detail if detail else ''}")
        if not ok:
            failures.append(name)

    rng = random.Random(args.seed)
    print(f"low-latency mode: {'on' if link.low_latency else 'not available'}")

    ident = link.read(ID)
    check("ID register", ident == ID_VALUE, f"0x{ident:08x}")
    link.write(STATUS, 1)

    # Block commands on a plain register: every value is written, the last
    # one stays, with zeros in the upper half; a block read returns it each time.
    link.write(SCRATCH, 0xFFFFFFFF)
    link.write_block(SCRATCH, [0x1111, 0x2222, 0xA5C3])
    whole, parts = link.read(SCRATCH), link.read_block(SCRATCH, 3)
    check("block write and read", whole == 0x0000A5C3 and parts == [0xA5C3] * 3,
          f"0x{whole:08x}, {[hex(v) for v in parts]}")

    # One write and one read at a time, each waiting for its reply.
    values = [rng.getrandbits(32) for _ in range(args.count)]
    start = time.perf_counter()
    back = []
    for value in values:
        link.write(SCRATCH, value)
        back.append(link.read(SCRATCH))
    took = time.perf_counter() - start
    check(f"{args.count} write/read round trips", back == values, f"{1000 * took / args.count:.2f} ms each")

    # Many commands per USB packet: writes in one go, then reads in batches.
    count = 20 * args.count
    values = [rng.getrandbits(32) for _ in range(count)]
    start = time.perf_counter()
    link.write_many((SCRATCH, value) for value in values)
    last = link.read(SCRATCH)
    took = time.perf_counter() - start
    check(f"{count} writes in one burst", last == values[-1], f"{count / took / 1000:.1f} k writes/s")

    start = time.perf_counter()
    back = link.read_many([SCRATCH, ID] * (count // 2))
    took = time.perf_counter() - start
    check(f"{count} reads in batches", back == [values[-1], ID_VALUE] * (count // 2), f"{count / took / 1000:.1f} k reads/s")

    # The frame counter against the PC's clock: 25 MHz / (800 x 525) = 59.52 Hz.
    t0, f0 = time.perf_counter(), link.read(FRAMES)
    time.sleep(2.0)
    t1, f1 = time.perf_counter(), link.read(FRAMES)
    rate = (f1 - f0) / (t1 - t0)
    check("video frame rate", abs(rate - 59.52) < 0.5, f"{rate:.2f} frames/s")

    # A light runs across the LEDs and back, then they go dark again.
    for bit in list(range(8)) + list(range(6, -1, -1)):
        link.write(LED, LED_OVERRIDE | (1 << bit))
        time.sleep(0.04)
    led = link.read(LED)
    link.write(LED, 0)
    check("LED register", led == (LED_OVERRIDE | 1) and link.read(LED) == 0, "did a light run across the LEDs?")

    # Half a command, then silence: the bridge must drop it and stay in step.
    link.ser.write(_write_cmd(SCRATCH, 0xDEADBEEF)[:5])
    link.sync()
    check("half a command is abandoned", link.read(ID) == ID_VALUE and link.read(SCRATCH) == values[-1])

    status = link.read(STATUS)
    check("no bytes dropped so far", status == 0, f"STATUS 0x{status:x}")

    # Now overflow the FPGA's FIFO on purpose: thousands of reads with nobody
    # waiting for replies. Every byte is 'R', so however the stream is cut up
    # it only ever reads the unmapped address 0x5252.
    # (A read is 3 bytes in and 4 out, so one byte in four stays behind: the
    # FIFO's 4096 are full after 16,000 or so.)
    link.ser.write(b"R" * 36000)
    link.ser.flush()
    discarded = link.sync()
    status = link.read(STATUS)
    link.write(STATUS, 1)
    check("deliberate overflow is flagged", status == 1 and discarded < 48000, f"{discarded} of 48000 reply bytes came back")
    check("flag clears, link back in step", link.read(STATUS) == 0 and link.read(ID) == ID_VALUE)

    print("FAILED: " + ", ".join(failures) if failures else "all ok")
    return 1 if failures else 0

def cmd_memtest(link, args):
    failures = []

    def check(name, ok, detail=""):
        print(f"{name:<34s} {'ok' if ok else 'FAIL'}{'  ' + detail if detail else ''}")
        if not ok:
            failures.append(name)

    def first_difference(want, got):
        for i, (a, b) in enumerate(zip(want, got)):
            if a != b:
                return f"first difference at +{i}: wrote 0x{a:04x}, read 0x{b:04x}"
        return ""

    rng = random.Random(args.seed)
    check("SDRAM start-up finished", link.read(MEM_STATUS) == 1)

    # Data lines: one bit set, then one bit clear, in a single word.
    patterns = [1 << bit for bit in range(16)] + [0xFFFF ^ (1 << bit) for bit in range(16)] + [0x0000, 0xFFFF]
    back = []
    for pattern in patterns:
        link.mem_write(0x000000, [pattern])
        back += link.mem_read(0x000000, 1)
    check("data lines (walking bit)", back == patterns, first_difference(patterns, back))

    # Address lines: a different value at address 0 and at each address with a
    # single bit set. A stuck or shorted line makes two of them the same cell.
    addrs = [0] + [1 << bit for bit in range(24)]
    values = [rng.getrandbits(16) for _ in addrs]
    for addr, value in zip(addrs, values):
        link.mem_write(addr, [value])
    back = [link.mem_read(addr, 1)[0] for addr in addrs]
    check("address lines (bank, row, column)", back == values, first_difference(values, back))

    # A block of random words across a row boundary and a bank boundary.
    base = (1 << 22) - args.words // 2
    block = [rng.getrandbits(16) for _ in range(args.words)]
    start = time.perf_counter()
    link.mem_write(base, block)
    wrote = time.perf_counter() - start
    start = time.perf_counter()
    back = link.mem_read(base, args.words)
    took = time.perf_counter() - start
    check(f"block of {args.words} words", back == block,
          first_difference(block, back) or f"{args.words / wrote / 1000:.1f} k words/s written, {args.words / took / 1000:.1f} k read")

    # Single words at random addresses all over the memory (but not inside
    # the block, which is read again further down).
    scattered = {}
    while len(scattered) < min(args.words // 8, 2048):
        addr = rng.randrange(MEM_WORDS)
        if not base <= addr < base + args.words:
            scattered[addr] = rng.getrandbits(16)
    for addr, value in scattered.items():
        link.mem_write(addr, [value])
    back = [link.mem_read(addr, 1)[0] for addr in scattered]
    check(f"{len(scattered)} words at random addresses", back == list(scattered.values()),
          first_difference(list(scattered.values()), back))

    # Leave everything alone for a while, then read it all again. Without
    # refresh an SDRAM starts losing data within about a second.
    print(f"waiting {args.wait:.0f} s ...", flush=True)
    time.sleep(args.wait)
    back = link.mem_read(base, args.words)
    check(f"block still intact after {args.wait:.0f} s", back == block, first_difference(block, back))
    back = [link.mem_read(addr, 1)[0] for addr in scattered]
    check(f"random words intact after {args.wait:.0f} s", back == list(scattered.values()))

    status = link.read(STATUS)
    check("no bytes dropped on the link", status == 0, f"STATUS 0x{status:x}")
    print("FAILED: " + ", ".join(failures) if failures else "all ok")
    return 1 if failures else 0

def cmd_bist(link, args):
    if link.read(MEM_STATUS) != 1:
        print("SDRAM start-up has not finished")
        return 1
    rng = random.Random(args.seed)
    total = 0
    for n in range(args.passes):
        seed = rng.randrange(1, 1 << 16)
        errors, seconds, first = link.bist(args.words, seed)
        total += errors
        rate = 2 * args.words / seconds / 1e6
        line = f"pass {n + 1}: {args.words} words, seed 0x{seed:04x}, {seconds:.2f} s ({rate:.1f} M accesses/s): "
        if errors:
            addr, expected, got = first
            line += (f"{errors} wrong ({100 * errors / args.words:.3g}%), first at 0x{addr:06x}: "
                     f"expected 0x{expected:04x}, read 0x{got:04x} (bits 0x{expected ^ got:04x})")
        else:
            line += "ok"
        print(line)
    print("all ok" if total == 0 else "FAILED")
    return 1 if total else 0

def take_frame(data, at):
    """A frame as `pvr_ref` writes it: (triangles, the frame's words), and where it ends."""
    count, triangles = struct.unpack_from("<2I", data, at)
    at += 8
    words = list(struct.unpack_from(f"<{count}H", data, at))
    return (triangles, words), at + 2 * count


class SceneFile:
    """A scene as `build/ref/pvr_ref export` writes it: what goes into the
    memory and the registers, and the image and counters that are right."""

    def __init__(self, path):
        data = open(path, "rb").read()
        if data[:4] != b"PVRS" or struct.unpack_from("<I", data, 4)[0] != 7:
            raise HostLinkError(f"{path} is no scene file of version 7 (pvr_ref export writes one)")
        (self.background, self.fog_colour, self.quads, self.records, self.behind, texture_words, passes) = struct.unpack_from("<7I", data, 8)
        at = 36
        self.fog = list(data[at : at + 64])
        at += 64

        def words(count):
            nonlocal at
            out = list(struct.unpack_from(f"<{count}H", data, at))
            at += 2 * count
            return out

        self.textures = words(texture_words)
        (self.triangles, self.frame), at = take_frame(data, at)
        self.image = words(SCREEN_W * SCREEN_H)
        # The render-to-texture passes before the frame:
        # (address, log2 width, log2 height, quads, set-ups for shading, pixels that may be skipped, triangles, the frame's words)
        self.passes = []
        for _ in range(passes):
            head = struct.unpack_from("<6I", data, at)
            frame, at = take_frame(data, at + 24)
            self.passes.append(head + frame)
        self.textures_after = words(texture_words)
        if at != len(data):
            raise HostLinkError(f"{path}: {len(data) - at} bytes too many")
        if texture_words > SCENE_FB:
            raise HostLinkError(f"{path}: the textures do not fit below the framebuffer")


def set_ups_right(records, skipped, want, behind):
    """The triangles set up for shading are the model's, if no pixel of the frame can be hidden by one that has an alpha
    test. If some can, how many are not shaded for it is a matter of clocks, and some triangles are not needed at all."""
    return skipped <= behind and (records == want or skipped > 0)


def save_image(path, words):
    from PIL import Image
    rgb = bytearray()
    for c in words:
        r, g, b = c >> 11, (c >> 5) & 0x3F, c & 0x1F
        rgb += bytes((r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2))
    Image.frombytes("RGB", (SCREEN_W, SCREEN_H), bytes(rgb)).save(path)


def frame_format(link):
    """Whether the bitstream takes the frame as it is sent now. (One from before there was a register for
    it answers 0.)"""
    ident = link.read(PVR_ID)
    if ident == 0x5056 << 16 | PVR_FRAME_FORMAT:
        return True
    reads = f"the frame's form {ident & 0xFFFF}" if ident >> 16 == 0x5056 else "an older form of the frame"
    newer = ident >> 16 == 0x5056 and ident & 0xFFFF > PVR_FRAME_FORMAT
    print(f"this bitstream reads {reads}, this tool sends form {PVR_FRAME_FORMAT}: "
          + ("the tool is the older one" if newer else "make bit, make prog"))
    return False


def pvr_fill(link, base, colour):
    """The whole screen at `base` in one colour (RGB565), by the tile renderer: a frame without triangles is
    its background everywhere, and takes the board 5 ms where 307,200 words over the link take 2 s. The
    renderer's registers and the memory the empty frame is put into are left as they were. False if the
    bitstream has no renderer that can."""
    regs = [PVR_FRAME_BASE, PVR_FB_BASE, PVR_BACKGROUND, PVR_TARGET]
    before = link.read_many(regs)
    link.write(PVR_FRAME_BASE, SCENE_FRAME)
    if link.read(PVR_FRAME_BASE) != SCENE_FRAME:
        return False
    empty = [0, 0, 0, 0] + [0] * 301        # no vertices, triangles, materials or entries; 301 list offsets
    kept = link.mem_read(SCENE_FRAME, len(empty))
    link.mem_write(SCENE_FRAME, empty)
    link.write_many([(PVR_FB_BASE, base), (PVR_BACKGROUND, colour), (PVR_TARGET, 0), (PVR_CTRL, 1)])
    deadline = time.monotonic() + 2.0
    while link.read(PVR_CTRL) & 1:
        if time.monotonic() > deadline:
            raise HostLinkError("the renderer did not finish a frame without triangles in 2 s")
    drawn = link.read(PVR_TRIANGLES) == 0
    link.mem_write(SCENE_FRAME, kept)
    link.write_many(list(zip(regs, before)))
    return drawn


def cmd_render(link, args):
    """Load a scene, let the tile renderer draw it, read the framebuffer back
    and compare it with the reference model's image, every pixel."""
    scene = SceneFile(args.scene)
    stride = link.fb_stride()
    started = time.perf_counter()
    if scene.textures:
        link.mem_write(0, scene.textures)
    link.write_many([(PVR_FRAME_BASE, SCENE_FRAME), (PVR_BACKGROUND, scene.background),
                     (PVR_FOG_COLOR, scene.fog_colour)]
                    + [(PVR_FOG_TABLE, i << 8 | v) for i, v in enumerate(scene.fog)])
    if link.read(PVR_FRAME_BASE) != SCENE_FRAME:
        print("this bitstream has no tile renderer (its register does not keep a value)")
        return 1
    if not frame_format(link):
        return 1
    failed = False
    if scene.passes:
        # Into textures first: each pass a frame of its own, with a texture as its target.
        link.write(PVR_TARGET, 0x100)
        if not link.read(PVR_TARGET) & 0x100:
            print("this bitstream's renderer cannot draw into a texture")
            return 1
        pass_clocks = 0
        for n, (base, nu, nv, quads, records, behind, triangles, frame_words) in enumerate(scene.passes):
            link.mem_write(SCENE_FRAME, frame_words)
            quads0, records0, passed0, skipped0 = link.read_many([PVR_QUADS, PVR_RECORDS, PVR_PASSED, PVR_SKIPPED])
            link.write_many([(PVR_FB_BASE, base), (PVR_TARGET, 0x100 | nv << 4 | nu), (PVR_CTRL, 3)])
            deadline = time.monotonic() + 5.0
            while link.read(PVR_CTRL) & 1:
                if time.monotonic() > deadline:
                    print(f"pass {n} did not finish in 5 s")
                    return 1
            clocks, got_quads, got_records, passed, loaded, skipped = link.read_many(
                [PVR_CLOCKS, PVR_QUADS, PVR_RECORDS, PVR_PASSED, PVR_TRIANGLES, PVR_SKIPPED])
            pass_clocks += clocks
            if ((got_quads - quads0) & 0xFFFFFFFF != quads
                    or not set_ups_right((got_records - records0) & 0xFFFFFFFF, (skipped - skipped0) & 0xFFFFFFFF, records, behind)
                    or passed != passed0 or loaded != triangles):
                print(f"pass {n}: the counters are not the model's")
                failed = True
        got = link.mem_read(0, len(scene.textures))
        wrong = sum(1 for a, b in zip(got, scene.textures_after) if a != b)
        changed = sum(1 for a, b in zip(scene.textures, scene.textures_after) if a != b)
        print(f"{len(scene.passes)} passes into textures: {pass_clocks} clocks; of {len(got)} texture words {changed} were to change, "
              + ("all are the model's" if not wrong else f"{wrong} DIFFER from the model's"))
        failed |= bool(wrong)
    link.write(PVR_TARGET, 0)
    if args.check:
        # A colour no scene has, so that a pixel never written shows. The renderer fills the screen with
        # it; three lines are read back, in case it wrote nothing at all and an older image is still there.
        if not pvr_fill(link, SCENE_FB, 0xDEAD):
            print("the renderer did not draw the frame without triangles")
            return 1
        for line in (0, SCREEN_H // 2 - 1, SCREEN_H - 1):
            if link.mem_read(SCENE_FB + line * stride, SCREEN_W) != [0xDEAD] * SCREEN_W:
                print(f"line {line} of the screen was not filled by the frame without triangles")
                return 1
    link.mem_write(SCENE_FRAME, scene.frame)
    link.write(PVR_FB_BASE, SCENE_FB)
    print(f"{args.scene}: {scene.triangles} triangles, {len(scene.frame)} words of frame, {len(scene.textures)} texture words, "
          f"loaded in {time.perf_counter() - started:.2f} s")
    link.fb_show(SCENE_FB)
    link.write(FB_STATUS, 1)

    for frame in range(args.frames):
        quads0, records0, passed0, skipped0 = link.read_many([PVR_QUADS, PVR_RECORDS, PVR_PASSED, PVR_SKIPPED])
        link.write(PVR_CTRL, 3 if frame == 0 else 1)
        deadline = time.monotonic() + 10.0
        while link.read(PVR_CTRL) & 1:
            if time.monotonic() > deadline:
                print("the frame did not finish in 10 s")
                return 1
        clocks, bin_clocks, tile_clocks, passed, quads, records, blocks, over, loaded, skipped = link.read_many(
            [PVR_CLOCKS, PVR_LOAD_CLOCKS, PVR_TILE_CLOCKS, PVR_PASSED, PVR_QUADS, PVR_RECORDS, PVR_TEX_BLOCKS, PVR_OVER,
             PVR_TRIANGLES, PVR_SKIPPED])
        skipped = (skipped - skipped0) & 0xFFFFFFFF
        quads, records = (quads - quads0) & 0xFFFFFFFF, (records - records0) & 0xFFFFFFFF
        dropped = (passed - passed0) & 0xFFFF or loaded != scene.triangles
        if frame == 0 or frame == args.frames - 1:
            hz = args.clock * 1e6
            print(f"frame {frame}: {clocks} clocks ({hz / clocks:.1f} frames a second at {args.clock:.2f} MHz): the load {bin_clocks}, "
                  f"a tile {(clocks - bin_clocks) / 300:.0f} on average, {tile_clocks} the longest, {over} of 300 over the budget")
            print(f"  quads {quads} (the model {scene.quads}), triangles set up for shading {records}"
                  f"{f' (the model {scene.records})' if frame == 0 and not scene.behind else ''}, texture blocks {blocks}, triangles loaded {loaded}, list entries passed over {(passed - passed0) & 0xFFFF}")
            if scene.behind or skipped:
                print(f"  translucent pixels not shaded, as they were hidden by then: {skipped} (at most {scene.behind} can be); "
                      f"with all of them shaded {scene.records} triangles would have been set up")
        if quads != scene.quads or dropped or skipped > scene.behind or (frame == 0 and not set_ups_right(records, skipped, scene.records, scene.behind)):
            print(f"frame {frame}: the counters are not the model's")
            failed = True

    if args.check:
        started = time.perf_counter()
        got = []
        for line in range(SCREEN_H):
            got += link.mem_read(SCENE_FB + line * stride, SCREEN_W)
        wrong = [i for i in range(len(got)) if got[i] != scene.image[i]]
        print(f"framebuffer read back in {time.perf_counter() - started:.2f} s: "
              + ("the model's image, every pixel" if not wrong else
                 f"{len(wrong)} pixels DIFFER, the first at {wrong[0] % SCREEN_W},{wrong[0] // SCREEN_W} "
                 f"(0x{got[wrong[0]]:04x}, the model 0x{scene.image[wrong[0]]:04x})"))
        failed |= bool(wrong)
        if args.save:
            save_image(args.save, got)
            print(f"the board's image: {args.save}")
    late = link.read(FB_STATUS) & 1
    lost = link.read(STATUS) & 1
    if late:
        print("a display line arrived too late while drawing")
    if lost:
        print("a byte from the PC was lost")
    return 1 if failed or lost else 0


class FramesFile:
    """Frames of a moving scene as `build/ref/pvr_ref frames` writes them."""

    def __init__(self, path):
        data = open(path, "rb").read()
        if data[:4] != b"PVRM" or struct.unpack_from("<I", data, 4)[0] != 5:
            raise HostLinkError(f"{path} is no file of frames, version 5 (pvr_ref frames writes one)")
        count, self.background, self.fog_colour, texture_words = struct.unpack_from("<4I", data, 8)
        at = 24
        self.fog = list(data[at : at + 64])
        at += 64

        def words(n):
            nonlocal at
            out = list(struct.unpack_from(f"<{n}H", data, at))
            at += 2 * n
            return out

        self.textures = words(texture_words)
        self.frames = []           # (triangles, quads, set-ups for shading, the frame's words)
        for _ in range(count):
            quads, records = struct.unpack_from("<2I", data, at)
            (triangles, frame), at = take_frame(data, at + 8)
            self.frames.append((triangles, quads, records, frame))
        self.first_image = words(SCREEN_W * SCREEN_H)
        self.last_image = words(SCREEN_W * SCREEN_H)
        if at != len(data):
            raise HostLinkError(f"{path}: {len(data) - at} bytes too many")


PLAY_PAGE = 0x78000                    # a framebuffer: 480 lines of 1,024 words
DISPLAY_HZ = 59.5


def cmd_play(link, args):
    """A moving scene from the board's own memory: every frame's words are
    put there once, then each frame is a handful of register writes.

    Three framebuffers: one is shown, one waits for the display's next frame, one is drawn into. With two the renderer would
    have to wait for the display as well, and what the link takes to say so (about 3 ms a frame) would come on top of the drawing."""
    movie = FramesFile(args.file)
    first_page = (len(movie.textures) + 0x7FFF) & ~0x7FFF
    pages = [first_page + i * PLAY_PAGE for i in range(3)]
    records = first_page + 3 * PLAY_PAGE
    started = time.perf_counter()
    memory, frame_addrs = [], []
    for _triangles, _quads, _records, frame_words in movie.frames:
        frame_addrs.append(records + len(memory))
        memory += frame_words
    if records + len(memory) > MEM_WORDS:
        raise HostLinkError("the frames do not fit into the memory")
    if movie.textures:
        link.mem_write(0, movie.textures)
    link.mem_write(records, memory)
    link.write_many([(PVR_FRAME_BASE, records), (PVR_BACKGROUND, movie.background), (PVR_FOG_COLOR, movie.fog_colour)]
                    + [(PVR_FOG_TABLE, i << 8 | v) for i, v in enumerate(movie.fog)])
    if link.read(PVR_FRAME_BASE) != records:
        print("this bitstream has no tile renderer")
        return 1
    if not frame_format(link):
        return 1
    seconds = time.perf_counter() - started
    print(f"{args.file}: {len(movie.frames)} frames, {sum(f[0] for f in movie.frames) / len(movie.frames):.1f} triangles a frame, "
          f"{len(memory) + len(movie.textures)} words loaded in {seconds:.1f} s")

    def start(n, page, forget=False):
        return [(PVR_FRAME_BASE, frame_addrs[n]), (PVR_FB_BASE, page), (PVR_CTRL, 3 if forget else 1)]

    def finish():
        """Waits for the frame. Everything in one question, as an answer takes about a millisecond: (the display's frame, clocks,
        quads counted since reset, entries passed over since reset)."""
        deadline = time.monotonic() + 5.0
        while True:
            busy, *said = link.read_many([PVR_CTRL, FRAMES, PVR_CLOCKS, PVR_QUADS, PVR_PASSED])
            if not busy & 1:
                return said
            if time.monotonic() > deadline:
                raise HostLinkError("a frame did not finish in 5 s")

    # There and back, so that the last frame shown is next to the first; or forward only, for a scene that ends where it begins.
    order = list(range(len(movie.frames)))
    order = (order if args.forward else order + order[::-1]) * args.loops
    link.write(FB_STATUS, 1)
    link.fb_show(pages[0])
    wrong, times = 0, []
    link.write_many(start(order[0], pages[1], forget=True))
    shown_first, _clocks, quads_before, passed_before = finish()
    queued = shown_first - 1           # the display's frame in which the last picture was given to it: in the next one it is shown
    started = time.perf_counter()
    link.write_many(start(order[0], pages[1]))
    for k, n in enumerate(order):
        frame, clocks, quads, dropped = finish()
        if (quads - quads_before) & 0xFFFFFFFF != movie.frames[n][1] or dropped != passed_before:
            wrong += 1
        quads_before, passed_before = quads, dropped
        times.append(clocks)
        while frame == queued:         # the picture before this one has to be shown first; then the one before that is free
            frame = link.read(FRAMES)
        link.write_many([(FB_BASE, pages[(k + 1) % 3])] + (start(order[k + 1], pages[(k + 2) % 3]) if k + 1 < len(order) else []))
        queued = link.read(FRAMES)
    seconds = time.perf_counter() - started
    shown = (link.read(FRAMES) - shown_first) & 0xFFFFFFFF
    hz = args.clock * 1e6
    print(f"{len(order)} frames drawn in {seconds:.1f} s: {len(order) / seconds:.1f} a second; the display showed {shown} meanwhile")
    ranked, budget = sorted(times), hz / DISPLAY_HZ
    print("a frame's drawing: " + ", ".join(f"{name} {clocks:.0f} clocks ({1000 * clocks / hz:.1f} ms)" for name, clocks in (
        ("average", sum(times) / len(times)), ("median", ranked[len(ranked) // 2]), ("99%", ranked[len(ranked) * 99 // 100]), ("longest", ranked[-1])))
        + f"; {sum(c > budget for c in times)} of {len(times)} longer than the display's {1000 / DISPLAY_HZ:.1f} ms")
    if args.csv:
        with open(args.csv, "w") as out:
            out.write("frame,clocks,ms,triangles\n")
            out.writelines(f"{n},{c},{1000 * c / hz:.3f},{movie.frames[n][0]}\n" for n, c in zip(order, times))
    print(f"frames whose count of quads was not the model's, or with list entries passed over: {wrong}")

    # The first and the last frame once more, read back and compared.
    stride = link.fb_stride()
    failed = wrong != 0
    for n, right in ((0, movie.first_image), (len(movie.frames) - 1, movie.last_image)):
        spare = pages[(len(order) + 1) % 3]
        link.write_many(start(n, spare))
        finish()
        got = []
        for line in range(SCREEN_H):
            got += link.mem_read(spare + line * stride, SCREEN_W)
        differ = sum(1 for a, b in zip(got, right) if a != b)
        print(f"frame {n} read back: " + ("the model's image, every pixel" if not differ else f"{differ} pixels DIFFER"))
        failed |= bool(differ)
    link.write(FB_BASE, spare)
    late = link.read(FB_STATUS) & 1
    lost = link.read(STATUS) & 1
    if late:
        print("a display line arrived too late")
    if lost:
        print("a byte from the PC was lost")
    return 1 if failed or lost else 0


def test_image(width, height):
    """An image that shows at a glance whether every pixel is where it should
    be: a white outline one pixel wide, colour ramps, colour bars, a patch of
    single-pixel checkerboard, and a marker in the top left corner."""
    from PIL import Image, ImageDraw

    image = Image.new("RGB", (width, height))
    px = image.load()
    for y in range(height):
        for x in range(width):
            px[x, y] = (255 * x // (width - 1), 255 * y // (height - 1), 255 - 255 * (x + y) // (width + height - 2))
    draw = ImageDraw.Draw(image)
    bars = [(255, 255, 255), (255, 255, 0), (0, 255, 255), (0, 255, 0),
            (255, 0, 255), (255, 0, 0), (0, 0, 255), (0, 0, 0)]
    top, bar_w = height * 3 // 4, width // len(bars)
    for i, colour in enumerate(bars):
        draw.rectangle([i * bar_w, top, (i + 1) * bar_w - 1, height - 1], fill=colour)
    for y in range(64):          # one framebuffer pixel = 2x2 on screen
        for x in range(64):
            px[width // 2 - 32 + x, height // 2 - 48 + y] = (255, 255, 255) if (x ^ y) & 1 else (0, 0, 0)
    draw.rectangle([0, 0, width - 1, height - 1], outline=(255, 255, 255))
    draw.rectangle([4, 4, 19, 11], fill=(255, 0, 0))   # top left: red, then green, then blue
    draw.rectangle([20, 4, 35, 11], fill=(0, 255, 0))
    draw.rectangle([36, 4, 51, 11], fill=(0, 0, 255))
    draw.text((8, 16), f"pvrfpga framebuffer {width}x{height} RGB565", fill=(255, 255, 255))
    return image

def cmd_fb(link, args):
    width, height = link.fb_size()
    if (width, height) == (0, 0):
        print("this bitstream has no framebuffer")
        return 1

    if args.action == "off":
        link.fb_show(on=False)
    elif args.action == "on":
        link.fb_show(args.base)
    elif args.action == "fill":
        colour = ((args.colour >> 16) & 0xFF, (args.colour >> 8) & 0xFF, args.colour & 0xFF)
        started = time.perf_counter()
        by = "the renderer"
        if (width, height) != (SCREEN_W, SCREEN_H) or link.fb_stride() != 1024 or not pvr_fill(
                link, args.base, (colour[0] >> 3) << 11 | (colour[1] >> 2) << 5 | colour[2] >> 3):
            from PIL import Image
            link.fb_load(Image.new("RGB", (width, height), colour), args.base)
            by = "the link"
        link.fb_show(args.base)
        print(f"{width}x{height} filled by {by} in {time.perf_counter() - started:.2f} s")
    elif args.action in ("pattern", "image"):
        if args.action == "pattern":
            image = test_image(width, height)
        else:
            from PIL import Image, ImageOps
            image = ImageOps.pad(Image.open(args.file).convert("RGB"), (width, height))
        seconds = link.fb_load(image, args.base)
        link.fb_show(args.base)
        print(f"{width}x{height} image loaded in {seconds:.2f} s ({width * height / seconds / 1000:.1f} k pixels/s)")
    elif args.action == "scroll":
        # Two copies of the image one above the other; moving FB_BASE down a
        # line at a time rolls it. Each change takes effect between frames.
        image = test_image(width, height)
        link.fb_load(image, args.base)
        stride = link.fb_stride()
        link.fb_load(image, args.base + stride * height)
        link.write(FB_STATUS, 1)
        frames_before = link.read(FRAMES)
        started = time.perf_counter()
        for step in range(args.frames):
            link.fb_show(args.base + (step % height) * stride)
            time.sleep(max(0.0, started + (step + 1) / 60 - time.perf_counter()))
        link.fb_show(args.base)
        print(f"{args.frames} base changes over {link.read(FRAMES) - frames_before} frames")

    late = link.read(FB_STATUS) & 1
    print(f"framebuffer {'shown' if link.read(FB_CTRL) & 1 else 'off (test pattern)'}, "
          f"base 0x{link.read(FB_BASE):06x}, {'a line arrived too late' if late else 'no late lines'}")
    return 1 if late else 0

def main():
    number = lambda text: int(text, 0)  # accepts 0x.. as well as decimal
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--port", default="/dev/ttyUSB0")
    parser.add_argument("--baud", type=int, default=BAUD, help="as the bitstream was built: UART_BAUD in the Makefile")
    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser("info", help="show all system registers").set_defaults(func=cmd_info)

    p = sub.add_parser("read", help="read one or more registers")
    p.add_argument("addr", type=number)
    p.add_argument("count", type=int, nargs="?", default=1)
    p.set_defaults(func=cmd_read)

    p = sub.add_parser("write", help="write one register")
    p.add_argument("addr", type=number)
    p.add_argument("value", type=number)
    p.set_defaults(func=cmd_write)

    p = sub.add_parser("test", help="exercise the link and the system registers")
    p.add_argument("--count", type=int, default=200)
    p.add_argument("--seed", type=int, default=1)
    p.set_defaults(func=cmd_test)

    p = sub.add_parser("memtest", help="test the SDRAM through the memory registers")
    p.add_argument("--words", type=int, default=131072)
    p.add_argument("--wait", type=float, default=10.0)
    p.add_argument("--seed", type=int, default=1)
    p.set_defaults(func=cmd_memtest)

    p = sub.add_parser("bist", help="run the in-FPGA self-test over the SDRAM")
    p.add_argument("--words", type=number, default=MEM_WORDS)
    p.add_argument("--passes", type=int, default=2)
    p.add_argument("--seed", type=int, default=1)
    p.set_defaults(func=cmd_bist)

    p = sub.add_parser("render", help="the tile renderer draws a scene file (build/ref/pvr_ref export)")
    p.add_argument("scene")
    p.add_argument("--frames", type=int, default=1, help="draw it this many times")
    p.add_argument("--no-check", dest="check", action="store_false", help="do not read the framebuffer back")
    p.add_argument("--save", help="write the board's image to this file (PNG)")
    p.add_argument("--clock", type=float, default=500 / 6, help="the system clock in MHz, for frames a second")
    p.set_defaults(func=cmd_render)

    p = sub.add_parser("play", help="frames of a moving scene (build/ref/pvr_ref frames), drawn from the board's memory")
    p.add_argument("file")
    p.add_argument("--loops", type=int, default=1, help="times through the frames, there and back")
    p.add_argument("--forward", action="store_true", help="not back: for a scene that ends where it begins (lagoon, stroll)")
    p.add_argument("--csv", help="write each frame's clocks to this file")
    p.add_argument("--clock", type=float, default=500 / 6, help="the system clock in MHz")
    p.set_defaults(func=cmd_play)

    p = sub.add_parser("fb", help="framebuffer: load and show an image")
    p.add_argument("action", choices=["pattern", "image", "fill", "scroll", "on", "off"])
    p.add_argument("file", nargs="?", help="image file, for `image`")
    p.add_argument("--base", type=number, default=0, help="memory word address of the image")
    p.add_argument("--colour", type=number, default=0x204080, help="0xRRGGBB, for `fill`")
    p.add_argument("--frames", type=int, default=480, help="steps, for `scroll`")
    p.set_defaults(func=cmd_fb)

    args = parser.parse_args()
    try:
        with HostLink(args.port, args.baud) as link:
            return args.func(link, args)
    except (HostLinkError, serial.SerialException) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1

if __name__ == "__main__":
    sys.exit(main())
