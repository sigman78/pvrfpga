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
"""

import random
from pathlib import Path

import cocotb
import cocotb.utils
from cocotb.clock import Clock
from cocotb.triggers import ClockCycles, FallingEdge, RisingEdge, Timer
from cocotb_tools.runner import get_runner

from serial_pc import SerialPc

ROOT = Path(__file__).resolve().parents[2]

CLK_HZ = 100_000_000
CLK_NS = 10
PIX_NS = 40
BIT_NS = 333      # 3 Mbaud, as on the board
H_ACTIVE, V_ACTIVE = 640, 480
FB_W, FB_H, FB_STRIDE = 640, 480, 1024

ID, SCRATCH, BUTTONS, FRAMES = 0x0000, 0x0004, 0x000C, 0x0010
STATUS = 0x0014   # [0]: a byte from the PC was lost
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
    cocotb.start_soon(Clock(dut.clk, CLK_NS, unit="ns").start())
    cocotb.start_soon(Clock(dut.clk_pix, PIX_NS, unit="ns").start())
    dut.rst.value = 1
    dut.rst_pix.value = 1
    dut.buttons.value = 0
    dut.fault_stuck0.value = 0
    pc = SerialPc(dut.uart_rxd, dut.uart_txd, BIT_NS)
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
    raise AssertionError("self-test never finished")


def no_model_errors(dut):
    assert int(dut.model_errors.value) == 0, "the SDRAM model saw a rule broken"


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
PVR_CLOCKS, PVR_PASSED, PVR_QUADS = PVR + 0x24, PVR + 0x30, PVR + 0x34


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
    else:
        raise AssertionError("the frame never finished")

    to565 = lambda c: (c[0] >> 3) << 11 | (c[1] >> 2) << 5 | (c[2] >> 3)

    def right(x, y):
        colour = background
        for x0, x1, y0, y1, _depth, c in boxes:       # the nearer one is the later
            if x0 <= x <= x1 and y0 <= y <= y1:
                colour = to565(c)
        return colour

    positions = [(0, 0), (639, 479), (99, 50), (100, 50), (100, 49), (299, 199), (300, 199), (249, 150), (250, 150),
              (250, 149), (299, 199), (299, 200), (300, 200), (421, 301), (422, 301), (421, 302), (175, 120),
              (320, 250), (275, 175), (31, 31), (32, 32), (607, 447), (608, 448)]
    for x, y in positions:
        got = (await mem_read(pc, fb + FB_STRIDE * y + x, 1))[0]
        assert got == right(x, y), f"pixel {x},{y}: 0x{got:04x}, should be 0x{right(x, y):04x}"

    assert await pc.read(PVR_PASSED) == 0
    assert await pc.read(PVR_TRIANGLES) == 2 * len(boxes)
    clocks = await pc.read(PVR_CLOCKS)
    assert 300_000 < clocks < 2_000_000, clocks
    dut._log.info(f"a frame of two rectangles with the display on: {clocks} clocks")
    assert not await pc.read(FB_STATUS) & 1, "a display line arrived too late while the frame was drawn"
    no_model_errors(dut)


def test_core():
    build_dir = ROOT / "build" / "cocotb" / "core"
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
            rtl / "video" / "fb_regs.sv",
            rtl / "video" / "fb_scanout.sv",
            rtl / "video" / "fb_display.sv",
            rtl / "video" / "fb_fetch.sv",
        ],
        hdl_toplevel="tb_core",
        build_args=["-Wall"],
        build_dir=build_dir,
        always=True,
        timescale=("1ns", "1ps"),
    )
    runner.test(
        hdl_toplevel="tb_core",
        test_module="test_core",
        build_dir=build_dir,
        test_dir=build_dir,
    )
