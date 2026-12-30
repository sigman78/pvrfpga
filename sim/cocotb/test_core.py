"""cocotb test for the whole system: rtl/pvr_core.sv driven over its
serial line, with the SDRAM model behind the pin registers (sim/cocotb/tb_core.sv).

The test is the PC. It checks that the register blocks answer at their
addresses, that memory accesses work through the extra register stages of the
board's pins, and that the memory self-test passes on a good memory, reports a
broken data line correctly, and keeps the PC's own accesses waiting meanwhile.
It also plays the monitor: with an image in the SDRAM it compares whole lines
of the video output with the memory contents, while the PC and the self-test
use the memory at the same time.
Every test ends by checking that the SDRAM model saw no rule broken.

All of it runs twice, side by side in parts (PARTS): with the PC on the serial line, and with
the PC on the FT232H link (rtl/host/host_ft245.sv, against the model of the
FT232H). In the second run come the tests of the two ports together.
"""

import os
import random
import re
import sys
from pathlib import Path

import cocotb
import cocotb.utils
import pytest
from cocotb.clock import Clock
from cocotb.triggers import ClockCycles, FallingEdge, RisingEdge, Timer
from cocotb_tools.runner import get_runner

from ft245_pc import Ft245Pc, idle
from serial_pc import SerialPc

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "sim" / "models"))
import start_screen_model  # noqa: E402
LINK = os.environ.get("CORE_LINK", "uart")    # which of the two runs this is

CLK_HZ = 100_000_000
CLK_NS = 10
PIX_NS = 40
BIT_NS = 333      # 3 Mbaud, as on the board
H_ACTIVE, V_ACTIVE = 640, 480
FB_W, FB_H, FB_STRIDE = 640, 480, 1024

ID, SCRATCH, BUTTONS, FRAMES = 0x0000, 0x0004, 0x000C, 0x0010
STATUS = 0x0014   # [0]: a byte from the PC was lost
LINKS, FT_TAKEN, FT_GIVEN = 0x0018, 0x001C, 0x0020
MEM_ADDR, MEM_DATA, MEM_STATUS = 0x0100, 0x0104, 0x0108
BIST_CTRL, BIST_END, BIST_SEED, BIST_ERRORS, BIST_ADDR, BIST_DATA = (
    0x0200, 0x0204, 0x0208, 0x020C, 0x0210, 0x0214)
FB_CTRL, FB_BASE, FB_STATUS, FB_SIZE, FB_STRIDE_REG = 0x0300, 0x0304, 0x0308, 0x030C, 0x0310
ID_VALUE = 0x5056_0001
RUNNING, FINISHED, FAILED = 1, 2, 4


def lfsr_next(v):
    """One step of the self-test's sequence, as in rtl/mem/mem_bist.sv."""
    return (v >> 1) ^ (0xB400 if v & 1 else 0)


def sequence(seed, count):
    out, v = [], seed
    for _ in range(count):
        out.append(v)
        v = lfsr_next(v)
    return out


async def start(dut):
    """Clocks, reset, and the PC on the link this run is for."""
    cocotb.start_soon(Clock(dut.clk, CLK_NS, unit="ns").start())
    cocotb.start_soon(Clock(dut.clk_pix, PIX_NS, unit="ns").start())
    dut.rst.value = 1
    dut.rst_pix.value = 1
    dut.buttons.value = 0
    dut.fault_stuck0.value = 0
    dut.uart_rxd.value = 1
    idle(dut)
    pc = Ft245Pc(dut) if LINK == "ft245" else SerialPc(dut.uart_rxd, dut.uart_txd, BIT_NS)
    pc.start_receiver()
    await ClockCycles(dut.clk_pix, 3)
    await FallingEdge(dut.clk)
    dut.rst.value = 0
    dut.rst_pix.value = 0
    await Timer(3, unit="ns")  # serial bits at an odd phase to the clock

    # The SDRAM takes 200 us to start up.
    for _ in range(10):
        if await pc.read(MEM_STATUS) & 1:
            break
        await Timer(25, unit="us")
    else:
        raise AssertionError("memory never became ready")
    return pc


async def mem_write(pc, addr, words):
    await pc.write(MEM_ADDR, addr)
    for w in words:
        await pc.write(MEM_DATA, w)


async def mem_read(pc, addr, count):
    await pc.write(MEM_ADDR, addr)
    return [await pc.read(MEM_DATA) for _ in range(count)]


async def run_bist(pc, end, seed, polls=200):
    """Run the self-test and return its final BIST_CTRL value."""
    await pc.write(BIST_END, end)
    await pc.write(BIST_SEED, seed)
    await pc.write(BIST_CTRL, 1)
    seen_running = False
    for _ in range(polls):
        ctrl = await pc.read(BIST_CTRL)
        if ctrl & RUNNING:
            seen_running = True
            assert not ctrl & FINISHED
        else:
            assert ctrl & FINISHED
            assert seen_running, "the run was over before the first look"
            return ctrl
        if LINK == "ft245":
            await Timer(20, unit="us")      # its reads take a fraction of the serial line's time
    raise AssertionError("self-test never finished")


def no_model_errors(dut):
    assert int(dut.model_errors.value) == 0, "the SDRAM model saw a rule broken"
    assert int(dut.ft_errors.value) == 0, "the FT232H model saw a rule broken"


@cocotb.test()
async def registers_answer(dut):
    pc = await start(dut)
    assert await pc.read(ID) == ID_VALUE
    await pc.write(SCRATCH, 0x1234ABCD)
    assert await pc.read(SCRATCH) == 0x1234ABCD
    assert await pc.read(0x0500) == 0  # nothing there

    dut.buttons.value = 0b0100101
    assert await pc.read(BUTTONS) == 0b0100101

    # The frame counter counts the vsync pulses of the video output, which
    # come from the pixel clock. Two of them are 16.7 ms apart.
    before = await pc.read(FRAMES)
    await RisingEdge(dut.video_vsync)
    await RisingEdge(dut.video_vsync)
    await Timer(100, unit="us")
    assert await pc.read(FRAMES) == before + 2

    # Framebuffer registers after reset: off, at address 0, nothing late.
    assert await pc.read(FB_CTRL) == 0
    assert await pc.read(FB_BASE) == 0
    assert await pc.read(FB_STATUS) == 0
    assert await pc.read(FB_SIZE) == (FB_H << 16) | FB_W
    assert await pc.read(FB_STRIDE_REG) == FB_STRIDE

    # Self-test registers before any run.
    assert await pc.read(BIST_CTRL) == 0
    assert await pc.read(BIST_END) == 1 << 24
    assert await pc.read(BIST_SEED) == 0xACE1
    no_model_errors(dut)


@cocotb.test()
async def memory_through_pin_registers(dut):
    pc = await start(dut)
    cells = {0x000000: 0x1111, 0x000001: 0x2222, 0x0001FF: 0x3333, 0x000200: 0x4444,
             0x3FFFFF: 0x5555, 0x400000: 0x6666, 0xFFFFFF: 0xA5C3, 0xABCDEF: 0x0F1E}
    for addr, value in cells.items():
        await mem_write(pc, addr, [value])
    for addr, value in cells.items():
        assert await mem_read(pc, addr, 1) == [value], f"address {addr:#08x}"

    block = [(0x9E37 * (i + 1)) & 0xFFFF for i in range(12)]
    await mem_write(pc, 0x123450, block)
    assert await mem_read(pc, 0x123450, len(block)) == block
    no_model_errors(dut)


@cocotb.test()
async def memory_in_blocks(dut):
    """Block commands on the memory data register: one memory word per value."""
    pc = await start(dut)
    block = [(0x6C8F * (i + 3)) & 0xFFFF for i in range(40)]
    await pc.write(MEM_ADDR, 0x0FFFF0)  # crosses a row boundary
    await pc.write_block(MEM_DATA, block)
    assert await pc.read(MEM_ADDR) == 0x0FFFF0 + len(block)

    await pc.write(MEM_ADDR, 0x0FFFF0)
    assert await pc.read_block(MEM_DATA, len(block)) == block
    # Word by word gives the same, and the blocks touched nothing around them.
    assert await mem_read(pc, 0x0FFFF0 + 7, 2) == block[7:9]
    await mem_write(pc, 0x0FFFF0 - 1, [0x1234])
    await mem_write(pc, 0x0FFFF0 + len(block), [0x5678])
    await pc.write(MEM_ADDR, 0x0FFFF0 - 1)
    assert await pc.read_block(MEM_DATA, len(block) + 2) == [0x1234] + block + [0x5678]
    no_model_errors(dut)


@cocotb.test()
async def self_test_passes(dut):
    pc = await start(dut)
    end, seed = 12000, 0xBEEF   # about 0.25 ms: long enough to be seen running
    ctrl = await run_bist(pc, end, seed)
    assert ctrl == FINISHED
    assert await pc.read(BIST_ERRORS) == 0

    # The memory now holds the sequence, and nothing beyond its end was touched.
    want = sequence(seed, end)
    assert await mem_read(pc, 0, 6) == want[:6]
    assert await mem_read(pc, end - 3, 3) == want[-3:]
    await mem_write(pc, end, [0x7777])
    ctrl = await run_bist(pc, end, 0x0001)
    assert ctrl == FINISHED
    assert await mem_read(pc, end, 1) == [0x7777]
    assert await mem_read(pc, end - 1, 1) == [sequence(0x0001, end)[-1]]
    no_model_errors(dut)


@cocotb.test()
async def self_test_finds_a_broken_data_line(dut):
    pc = await start(dut)
    end, seed, line = 12000, 0xACE1, 5
    dut.fault_stuck0.value = 1 << line
    ctrl = await run_bist(pc, end, seed)
    assert ctrl == FINISHED | FAILED

    want = sequence(seed, end)
    wrong = [i for i, v in enumerate(want) if v & (1 << line)]
    assert await pc.read(BIST_ERRORS) == len(wrong)
    assert await pc.read(BIST_ADDR) == wrong[0]
    expected = want[wrong[0]]
    assert await pc.read(BIST_DATA) == (expected << 16) | (expected & ~(1 << line))

    # Repaired, the next run is clean and the old report is gone.
    dut.fault_stuck0.value = 0
    ctrl = await run_bist(pc, end, seed)
    assert ctrl == FINISHED
    assert await pc.read(BIST_ERRORS) == 0
    no_model_errors(dut)


@cocotb.test()
async def pc_access_waits_for_self_test(dut):
    pc = await start(dut)
    end = 96000  # about 2 ms: 96000 words written and read at a little over a clock each
    await pc.write(BIST_END, end)
    await pc.write(BIST_CTRL, 1)

    # Settings cannot be changed and a second start is ignored during a run.
    await pc.write(BIST_END, 5)
    await pc.write(BIST_CTRL, 1)

    # A memory access from the PC is held until the run is over, then done.
    # The commands sent behind it wait in the host port's FIFO, so the answer
    # to the next read comes about 2 ms later instead of at once.
    await mem_write(pc, end + 100, [0xC0DE])
    sent_at = cocotb.utils.get_sim_time("ns")
    assert await pc.read(BIST_CTRL, timeout_us=4000) == FINISHED
    waited_ns = cocotb.utils.get_sim_time("ns") - sent_at
    assert 1_000_000 < waited_ns < 2_500_000, f"waited {waited_ns} ns"
    assert await pc.read(BIST_ERRORS) == 0
    assert await pc.read(BIST_END) == end
    assert await mem_read(pc, end + 100, 1) == [0xC0DE]
    assert await mem_read(pc, end - 1, 1) == [sequence(0xACE1, end)[-1]]
    no_model_errors(dut)


def rgb565_to_888(word):
    r5, g6, b5 = word >> 11, (word >> 5) & 0x3F, word & 0x1F
    return (r5 << 3) | (r5 >> 2), (g6 << 2) | (g6 >> 4), (b5 << 3) | (b5 >> 2)


async def capture_lines(dut, lines, wait_for_vsync=True):
    """Play the monitor for one frame: return {display line: [640 x (r, g, b)]}
    for the display lines asked for, starting at the next top of image.
    With wait_for_vsync=False the caller has seen this frame's vsync already."""
    if wait_for_vsync:
        await RisingEdge(dut.video_vsync)
    got = {}
    for line in range(max(lines) + 1):
        await RisingEdge(dut.video_de)
        if line in lines:
            pixels = []
            for _ in range(H_ACTIVE):
                await FallingEdge(dut.clk_pix)
                assert int(dut.video_de.value) == 1
                pixels.append((int(dut.video_r.value), int(dut.video_g.value), int(dut.video_b.value)))
            await FallingEdge(dut.clk_pix)
            assert int(dut.video_de.value) == 0, "line longer than 640 pixels"
            got[line] = pixels
    return got


@cocotb.test()
async def framebuffer_on_screen(dut):
    pc = await start(dut)

    # An image without sending 307200 words down the serial line: the
    # self-test's sequence, which it leaves behind in the memory. The base is
    # no multiple of the SDRAM's row of 512 words, so lines cross rows at an
    # odd position.
    base, seed = 0x000437, 0x5EED
    assert await run_bist(pc, base + FB_STRIDE * FB_H, seed, polls=2000) == FINISHED
    words = sequence(seed, base + FB_STRIDE * FB_H)

    def image_line(display_line, at=base):
        row = at + display_line * FB_STRIDE
        return [rgb565_to_888(words[row + x]) for x in range(H_ACTIVE)]

    # Off: the test pattern, whose outline is white.
    lines = [0, 1, 2, 3, 240, 241, 477, 478, 479]
    off = await capture_lines(dut, [0, 5])
    assert off[0] == [(255, 255, 255)] * H_ACTIVE
    assert off[5][0] == (255, 255, 255) and off[5][-1] == (255, 255, 255)
    assert len(set(off[5])) == 8, "eight colour bars"

    await pc.write(FB_BASE, base)
    await pc.write(FB_CTRL, 1)
    await RisingEdge(dut.video_vsync)   # let a whole frame start with it on
    got = await capture_lines(dut, lines)
    for line in lines:
        assert got[line] == image_line(line), f"display line {line}"

    # The PC uses the memory while the image is shown.
    await mem_write(pc, 0x200000, [0x1357, 0x2468])
    assert await mem_read(pc, 0x200000, 2) == [0x1357, 0x2468]

    # So does the self-test, for a whole frame: started right after a vsync,
    # a run with the same seed over 880,000 words (18 ms; it writes the same
    # values over the image again) is still going when the last line is
    # shown; its writing pass covers the upper part of the image and its
    # reading pass the lower part. Display and self-test each get their own
    # answers: the image is right and the self-test finds no error.
    await pc.write(BIST_END, 880_000)
    await RisingEdge(dut.video_vsync)
    await pc.write(BIST_CTRL, 1)
    got = await capture_lines(dut, lines, wait_for_vsync=False)
    assert await pc.read(BIST_CTRL) == RUNNING, "the self-test should outlast the frame"
    for line in lines:
        assert got[line] == image_line(line), f"display line {line}, self-test running"
    for _ in range(2000):
        if await pc.read(BIST_CTRL) != RUNNING:
            break
        await Timer(5, unit="us")
    assert await pc.read(BIST_CTRL) == FINISHED
    assert await pc.read(BIST_ERRORS) == 0

    # A new base shows a different part of the memory from the next frame on.
    shifted = base - 7
    await pc.write(FB_BASE, shifted)
    await RisingEdge(dut.video_vsync)
    got = await capture_lines(dut, [8, 9, 479])
    for line in [8, 9, 479]:
        assert got[line] == image_line(line, shifted), f"display line {line}, moved"

    assert await pc.read(FB_STATUS) == 0, "a line arrived too late"
    no_model_errors(dut)


PVR = 0x0400      # the tile renderer's registers, rtl/tile/tile_render.sv
PVR_CTRL, PVR_TRIANGLES, PVR_FRAME, PVR_FB, PVR_BACKGROUND = (
    PVR + 0x00, PVR + 0x04, PVR + 0x08, PVR + 0x14, PVR + 0x18)
PVR_CLOCKS, PVR_PASSED, PVR_QUADS, PVR_TILES = PVR + 0x24, PVR + 0x30, PVR + 0x34, PVR + 0x50


def frame_words(boxes):
    """The frame of sim/ref_model/indexed.hpp for rectangles (x0, x1, y0, y1, depth, colour), both ends
    included: four vertices of that colour and two triangles each, one material, and every tile's list by
    bounding box."""
    positions, colours, triangles = [], [], []
    lists = [[] for _ in range(300)]
    for x0, x1, y0, y1, depth, colour in boxes:
        first = len(positions)
        positions += [(16 * x, 16 * y, depth) for y in (y0, y1 + 1) for x in (x0, x1 + 1)]
        colours += [colour] * 4
        for corners in ((0, 1, 2), (1, 3, 2)):
            for ty in range(y0 // 32, y1 // 32 + 1):
                for tx in range(x0 // 32, x1 // 32 + 1):
                    lists[ty * 20 + tx].append(len(triangles))
            triangles.append([first + c for c in corners])
    entries = [n for tile in lists for n in tile]
    words = [len(positions), len(triangles), 1, len(entries)]
    for x, y, z in positions:
        v = x | y << 14 | z << 28
        words += [v & 0xFFFF, v >> 16 & 0xFFFF, v >> 32]
    for r, g, b in colours:                                 # attributes: q, s, t (no texture), then the colour
        words += [0, 0x80, 0, 0, r << 8, b << 8 | g]
    for a, b, c in triangles:
        words += [a, b, c]                                  # material 0
    words += [0] * 8                                        # which has every switch off
    at = 0
    for tile in lists:
        words.append(at)
        at += len(tile)
    words.append(at)
    return words + entries


def pixel_of(boxes, background, x, y):
    """What a frame of these rectangles has there; the nearer one is the later."""
    colour = background
    for x0, x1, y0, y1, _depth, c in boxes:
        if x0 <= x <= x1 and y0 <= y <= y1:
            colour = (c[0] >> 3) << 11 | (c[1] >> 2) << 5 | (c[2] >> 3)
    return colour


@cocotb.test()
async def renderer_draws_a_frame(dut):
    """The tile renderer behind the PC's port, with the display reading the
    same framebuffer while it is drawn: two rectangles of two triangles each,
    the nearer over the farther, over a background."""
    pc = await start(dut)
    frame, fb = 0x200000, 0x080000
    far, near, background = (200, 100, 50), (10, 250, 130), 0x1234
    #            x0   x1   y0   y1  depth
    boxes = [(100, 299, 50, 199, 0x4000, far), (250, 421, 150, 301, 0x2000, near)]
    await mem_write(pc, frame, frame_words(boxes))

    await pc.write(FB_BASE, fb)
    await pc.write(FB_CTRL, 1)
    await pc.write(FB_STATUS, 1)
    for reg, value in ((PVR_FRAME, frame), (PVR_FB, fb), (PVR_BACKGROUND, background)):
        await pc.write(reg, value)
    await pc.write(PVR_CTRL, 1)
    for _ in range(2000):
        if not await pc.read(PVR_CTRL) & 1:
            break
        await Timer(5, unit="us")
    else:
        raise AssertionError("the frame never finished")

    positions = [(0, 0), (639, 479), (99, 50), (100, 50), (100, 49), (299, 199), (300, 199), (249, 150), (250, 150),
              (250, 149), (299, 199), (299, 200), (300, 200), (421, 301), (422, 301), (421, 302), (175, 120),
              (320, 250), (275, 175), (31, 31), (32, 32), (607, 447), (608, 448)]
    for x, y in positions:
        got = (await mem_read(pc, fb + FB_STRIDE * y + x, 1))[0]
        right = pixel_of(boxes, background, x, y)
        assert got == right, f"pixel {x},{y}: 0x{got:04x}, should be 0x{right:04x}"

    assert await pc.read(PVR_PASSED) == 0
    assert await pc.read(PVR_TRIANGLES) == 2 * len(boxes)
    clocks = await pc.read(PVR_CLOCKS)
    assert 300_000 < clocks < 2_000_000, clocks

    # The same once more over another background, but only a run of tiles: from the third of column 7 to the fifth of column 8. The rest stays.
    other = 0xF00F
    run = 1 << 31 | (4 << 8 | 8) << 16 | 2 << 8 | 7
    for reg, value in ((PVR_BACKGROUND, other), (PVR_TILES, run)):
        await pc.write(reg, value)
    assert await pc.read(PVR_TILES) == run
    await pc.write(PVR_CTRL, 1 | 1 << 2)
    while await pc.read(PVR_CTRL) & 1:
        await Timer(5, unit="us")
    assert await pc.read(PVR_CLOCKS) < clocks / 10
    drawn = lambda tx, ty: 7 * 15 + 2 <= 15 * tx + ty <= 8 * 15 + 4  # noqa: E731
    for tx, ty in ((6, 14), (7, 1), (7, 2), (7, 7), (7, 14), (8, 0), (8, 4), (8, 5), (9, 0), (0, 0), (19, 14)):
        for x, y in ((32 * tx, 32 * ty), (32 * tx + 31, 32 * ty + 31)):
            got = (await mem_read(pc, fb + FB_STRIDE * y + x, 1))[0]
            right = pixel_of(boxes, other if drawn(tx, ty) else background, x, y)
            assert got == right, f"tile {tx},{ty}, pixel {x},{y}: 0x{got:04x}, should be 0x{right:04x}"
    dut._log.info(f"a frame of two rectangles with the display on: {clocks} clocks")
    assert not await pc.read(FB_STATUS) & 1, "a display line arrived too late while the frame was drawn"
    no_model_errors(dut)


@cocotb.test(skip=LINK != "ft245")
async def frames_sent_while_others_are_drawn(dut):
    """What `hostlink.py live` does: a frame's words arrive in one place while the frame in the other is drawn, with the display on, and it is
    drawn next into another framebuffer, while the first place is written again. As many words as a real frame has (28,000 and more), those behind
    the frame's own only there to be written and read back."""
    pc = await start(dut)
    slots, buffers, background = (0x200000, 0x218000), (0x080000, 0x100000, 0x180000), 0x1234
    rng = random.Random(5)
    frames = [[(rng.randrange(0, 300), rng.randrange(320, 640), rng.randrange(0, 200), rng.randrange(240, 480), 0x6000 - 0x1000 * n,
                tuple(rng.randrange(256) for _ in range(3))) for n in range(3)] for _ in range(3)]
    filler = [rng.getrandbits(16) for _ in range(28000)]
    sent = [frame_words(boxes) for boxes in frames]

    async def put(at, words):
        await pc.write(MEM_ADDR, at)
        await pc.write_block(MEM_DATA, words)

    async def get(at, count):
        await pc.write(MEM_ADDR, at)
        return list(await pc.read_block(MEM_DATA, count))

    async def ask(addr):              # behind an upload the answer takes as long as that does: milliseconds while a frame is drawn
        return await pc.read(addr, timeout_us=20000)

    async def draw(n):
        for reg, value in ((PVR_FRAME, slots[n % 2]), (PVR_FB, buffers[n]), (PVR_CTRL, 1)):
            await pc.write(reg, value)

    await put(slots[0], sent[0])
    await pc.write(PVR_BACKGROUND, background)
    await pc.write(FB_BASE, buffers[2])
    await pc.write(FB_CTRL, 1)
    await pc.write(FB_STATUS, 1)
    await draw(0)
    for n in range(3):
        if n < 2:
            # (These frames are little more than the flush, which leaves the PC hardly a turn at the memory: the first words arrive while one is
            # drawn, and the others after it. How much gets in beside a real frame: tb_render -upload.)
            words = sent[n + 1] + filler
            await put(slots[(n + 1) % 2], words[:400])
            assert await ask(PVR_CTRL) & 1, "the frame was over before anything of the next one had arrived: nothing was tried"
            await put(slots[(n + 1) % 2] + 400, words[400:])
        for _ in range(4000):
            if not await ask(PVR_CTRL) & 1:
                break
            await Timer(5, unit="us")
        else:
            raise AssertionError("the frame never finished")
        assert await ask(PVR_TRIANGLES) == 6 and await pc.read(PVR_PASSED) == 0
        dut._log.info(f"frame {n}: {await pc.read(PVR_CLOCKS)} clocks")
        if n < 2:
            await draw(n + 1)
    assert not await pc.read(FB_STATUS) & 1, "a display line arrived too late"
    for n, boxes in enumerate(frames):
        for y in (0, 100, 239, 300, 479):
            got = await get(buffers[n] + FB_STRIDE * y, 640)
            assert got == [pixel_of(boxes, background, x, y) for x in range(640)], f"frame {n}, line {y}"
    for slot, n in ((slots[1], 1), (slots[0], 2)):
        at = slot + len(sent[n])
        assert await get(at, 2000) == filler[:2000] and await get(at + 26000, 2000) == filler[26000:]
    no_model_errors(dut)


# ---- the two host ports together -----------------------------------------------------

two_ports_test = cocotb.test(skip=LINK != "ft245")


async def start_both(dut):
    ft = await start(dut)
    uart = SerialPc(dut.uart_rxd, dut.uart_txd, BIT_NS)
    uart.start_receiver()
    return ft, uart


@two_ports_test
async def link_counts_its_bytes(dut):
    """The FT232H link says that it is there, and its counters agree with what
    the PC sent and got: only so does a byte too many or too few show."""
    ft, uart = await start_both(dut)
    assert await uart.read(LINKS) == 1
    before, ft.sent = await uart.read(FT_TAKEN), 0
    given = await uart.read(FT_GIVEN)
    await ft.write_block(SCRATCH, list(range(300)))
    assert await ft.read_block(SCRATCH, 50) == [299] * 50
    await Timer(1, unit="us")
    assert await uart.read(FT_TAKEN) - before == ft.sent == 5 + 600 + 5
    assert await uart.read(FT_GIVEN) - given == 100
    # Read over the link itself, the command that reads it is counted too.
    assert await ft.read(FT_TAKEN) - before == ft.sent
    no_model_errors(dut)


@two_ports_test
async def two_ports_at_once(dut):
    """Both PCs ask all the time, one for memory words and one for a register:
    each gets its own answers, all of them."""
    ft, uart = await start_both(dut)
    rng = random.Random(4)
    done = []

    async def over_ft():
        for turn in range(12):
            at, block = 0x040000 + 0x1000 * turn, [rng.getrandbits(16) for _ in range(150)]
            await ft.write(MEM_ADDR, at)
            await ft.write_block(MEM_DATA, block)
            await ft.write(MEM_ADDR, at)
            assert await ft.read_block(MEM_DATA, len(block)) == block, f"block {turn}"
        done.append("ft")

    async def over_uart():
        turns = 0
        while not done or turns < 10:
            value = rng.getrandbits(32)
            await uart.write(SCRATCH, value)
            assert await uart.read(SCRATCH) == value, f"turn {turns}"
            assert await uart.read(ID) == ID_VALUE
            turns += 1

    tasks = [cocotb.start_soon(over_ft()), cocotb.start_soon(over_uart())]
    for task in tasks:
        await task
    assert await uart.read(STATUS) == 0
    no_model_errors(dut)


@two_ports_test
async def one_port_waits_for_the_self_test(dut):
    """The FT232H link is sent far more than its buffers hold while the memory self-test
    runs (2 ms) and holds memory accesses back: the PC has to wait, and nothing is lost. The bus
    is taken meanwhile by the access that waits, so the serial line's read
    waits as well, and gets its answer after."""
    ft, uart = await start_both(dut)
    end, block = 96000, [(0x9E37 * (i + 1)) & 0xFFFF for i in range(3000)]
    before, ft.sent = await uart.read(FT_TAKEN), 0
    await ft.write(BIST_END, end)
    await ft.write(BIST_CTRL, 1)
    await ft.write(MEM_ADDR, 0x200000)
    started = cocotb.utils.get_sim_time("us")
    sending = cocotb.start_soon(ft.write_block(MEM_DATA, block))
    await Timer(200, unit="us")
    assert ft.out, "the PC is not made to wait"
    assert await uart.read(ID, timeout_us=4000) == ID_VALUE
    await sending
    assert ft.sent > 4 * (64 + 1024), "less than the buffers hold: this shows nothing"
    assert cocotb.utils.get_sim_time("us") - started > 900, "nobody waited"
    assert await ft.read(BIST_CTRL) == FINISHED
    await ft.write(MEM_ADDR, 0x200000)
    assert await ft.read_block(MEM_DATA, len(block), timeout_us=3000) == block
    await Timer(1, unit="us")
    assert await uart.read(FT_TAKEN) - before == ft.sent
    assert await uart.read(STATUS) == 0
    no_model_errors(dut)


@two_ports_test
async def replies_nobody_fetches(dut):
    """A PC that asks for a block over the FT232H link and goes away: its
    replies stop in the buffers, and the serial line goes on working. When
    they are fetched after all, they are right."""
    ft, uart = await start_both(dut)
    await ft.write(SCRATCH, 0xBEEF)
    ft.taking = False
    ft.received.clear()
    await ft.send(bytes([0x72]) + SCRATCH.to_bytes(2, "little") + (1999).to_bytes(2, "little"))
    await Timer(200, unit="us")
    for turn in range(5):
        assert await uart.read(ID) == ID_VALUE, f"turn {turn}"
    ft.taking = True
    for _ in range(400):
        if len(ft.received) >= 4000:
            break
        await Timer(1, unit="us")
    assert bytes(ft.received) == b"\xef\xbe" * 2000
    assert await ft.read(ID) == ID_VALUE
    no_model_errors(dut)


START_BASE = 0xF80000


@cocotb.test()
async def start_screen_on_the_monitor(dut):
    """After a reset the screen shows the start screen, without a word from the PC. The memory is the PC's meanwhile, too."""
    pc = await start(dut)
    assert await pc.read(FB_CTRL) == 1 and await pc.read(FB_BASE) == START_BASE
    # It is not there yet: the test pattern is on, and not half a picture.
    early = await capture_lines(dut, [0], wait_for_vsync=False)
    assert len(set(early[0])) == 8, "not the bars of the test pattern"
    block = [(0x6C8F * (i + 3)) & 0xFFFF for i in range(20)]
    await mem_write(pc, 0x080000, block)
    assert await mem_read(pc, 0x080000, len(block)) == block
    assert cocotb.utils.get_sim_time("us") < 2000, "that was to be while the picture is written"
    await RisingEdge(dut.video_vsync)

    # From here on it is a framebuffer like any other: the PC reads it and writes into it, and the display shows both.
    want = start_screen_model.picture()
    row = START_BASE + 400 * FB_STRIDE + 100
    assert await mem_read(pc, START_BASE + 200 * FB_STRIDE + 100, 20) == want[200, 100:120].tolist()
    await mem_write(pc, row, block)
    want[400, 100:120] = block
    want = start_screen_model.rgb888(want).tolist()
    lines = [0, 1, 4, 175, 176, 199, 271, 288, 295, 296, 303, 304, 400, 476, 479]
    got = await capture_lines(dut, lines, wait_for_vsync=False)
    for line in lines:
        assert got[line] == [tuple(pixel) for pixel in want[line]], f"display line {line}"
    assert await pc.read(FB_STATUS) == 0, "a line came too late"
    no_model_errors(dut)


# Which tests run together, by name. Each part has its own simulation.
PARTS = {
    "registers": "registers_answer",
    "memory": "memory_|self_test_|pc_access_",
    "framebuffer": "framebuffer_",
    "renderer": "renderer_draws_",
    "stream": "frames_sent_",
    "start": "start_screen_",
    "ports": "link_counts_|two_ports_at_|one_port_waits_|replies_nobody_",
}


def test_every_test_is_in_a_part():
    names = re.findall(r"^@(?:cocotb\.test\(.*\)|two_ports_test)\nasync def (\w+)", Path(__file__).read_text(), re.M)
    assert len(names) >= 12
    for name in names:
        assert sum(bool(re.search(part, name)) for part in PARTS.values()) == 1, name


@pytest.mark.parametrize("link, part", [(link, part) for link in ("uart", "ft245") for part in PARTS
                                        if link == "ft245" or part not in ("ports", "stream", "start")])
def test_core(link, part):
    build_dir = ROOT / "build" / "cocotb" / f"core_{link}_{part}"
    rtl = ROOT / "rtl"
    runner = get_runner("verilator")
    runner.build(
        sources=[
            ROOT / "sim" / "cocotb" / "tb_core.sv",
            ROOT / "sim" / "models" / "sdram_model.sv",
            rtl / "pvr_core.sv",
            *sorted((rtl / "tile").glob("*.sv")),
            *sorted((rtl / "shade").glob("*.sv")),
            rtl / "common" / "delay_line.sv",
            rtl / "common" / "leading_zeros.sv",
            rtl / "common" / "ram_sync.sv",
            rtl / "host" / "host_uart.sv",
            rtl / "host" / "host_bridge.sv",
            rtl / "host" / "host_arbiter.sv",
            rtl / "host" / "host_ft245.sv",
            rtl / "host" / "ft245_sync.sv",
            rtl / "host" / "ft245_bus.sv",
            rtl / "common" / "fifo_async.sv",
            rtl / "common" / "reset_sync.sv",
            ROOT / "sim" / "models" / "ft232h_model.sv",
            ROOT / "sim" / "models" / "ft_wires.sv",
            rtl / "host" / "sys_regs.sv",
            rtl / "uart" / "uart_rx.sv",
            rtl / "uart" / "uart_tx.sv",
            rtl / "common" / "fifo_sync.sv",
            rtl / "common" / "fifo_late.sv",
            rtl / "common" / "pipe_reg.sv",
            rtl / "common" / "promise.sv",
            rtl / "common" / "sync_ff.sv",
            rtl / "common" / "cdc_event.sv",
            rtl / "common" / "ram_dual_clock.sv",
            rtl / "common" / "ram_write_or_read.sv",
            rtl / "mem" / "mem_regs.sv",
            rtl / "mem" / "mem_bist.sv",
            rtl / "mem" / "mem_arbiter.sv",
            rtl / "mem" / "sdram_ctrl.sv",
            rtl / "mem" / "mem_same_row.sv",
            rtl / "video" / "video_timing.sv",
            rtl / "video" / "test_pattern.sv",
            rtl / "video" / "start_screen.sv",
            rtl / "video" / "fb_regs.sv",
            rtl / "video" / "fb_scanout.sv",
            rtl / "video" / "fb_display.sv",
            rtl / "video" / "fb_fetch.sv",
        ],
        hdl_toplevel="tb_core",
        parameters={"START_SCREEN": int(part == "start")},     # (only there: it takes 8 ms)
        build_args=["-Wall", "--timing", "--assert"],
        build_dir=build_dir,
        always=True,
        timescale=("1ns", "1ps"),
    )
    runner.test(
        hdl_toplevel="tb_core",
        test_module="test_core",
        build_dir=build_dir,
        test_dir=build_dir,
        test_filter=PARTS[part],
        extra_env={"CORE_LINK": link},
    )
