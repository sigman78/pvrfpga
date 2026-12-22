"""cocotb test for rtl/tile/tile_blend.sv: the tile's colours, the blender and
the way out through the dithering.

The expected colours are worked out here from the formulas of the
specification (docs/gpu-spec.md, section 10), one pixel after the other in
the order in which they are given: what the hardware must come to although it
has six of them at work at a time. The pixel pipeline in front is a delay
that cannot wait, as the real one, and `room` must be enough to keep it from
running over.
"""

import random
from collections import deque
from pathlib import Path

import cocotb
from cocotb.clock import Clock
from cocotb.triggers import ClockCycles, FallingEdge, RisingEdge
from cocotb_tools.runner import get_runner

ROOT = Path(__file__).resolve().parents[2]
REPLACE, ADD, ALPHA, MULTIPLY = range(4)
PATTERN = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]


def blended(blend, alpha, s, d):
    w = alpha + (alpha >= 128)
    if blend == ADD:
        return min(255, d + s * w // 256)
    if blend == ALPHA:
        return d + (s - d) * w // 256           # rounded down, below 0 too
    if blend == MULTIPLY:
        return d * (s + 1) // 256
    return s


def to16(rgb, dither, at):
    t = PATTERN[at >> 5 & 3][at & 3] if dither else None
    r, g, b = rgb
    if dither:
        r, g, b = r - r // 32 + t // 2, g - g // 64 + t // 4, b - b // 32 + t // 2
    return r // 8 << 11 | g // 4 << 5 | b // 8


class Bench:
    def __init__(self, dut, delay):
        self.dut, self.delay = dut, delay
        self.pipe = deque([None] * delay)
        self.given = 0

    async def start(self):
        dut = self.dut
        cocotb.start_soon(Clock(dut.clk, 10, unit="ns").start())
        for name in ("sent", "in_valid", "half", "rd_en", "in_over"):
            getattr(dut, name).value = 0
        dut.rst.value = 1
        await ClockCycles(dut.clk, 3)
        await FallingEdge(dut.clk)
        dut.rst.value = 0

    async def clock(self, pixel):
        """One clock; a pixel goes into the pipeline if there is one and room. Says whether it did."""
        dut = self.dut
        took = pixel is not None and int(dut.room.value) == 1
        dut.sent.value = int(took)
        self.pipe.append(pixel if took else None)
        out = self.pipe.popleft()
        dut.in_valid.value = int(out is not None)
        if out is not None:
            at, over, blend, alpha, dither, (r, g, b) = out
            dut.in_id.value, dut.in_over.value, dut.in_blend.value = at, over, blend
            dut.in_alpha.value, dut.in_dither.value, dut.in_rgb.value = alpha, dither, r << 16 | g << 8 | b
        await FallingEdge(dut.clk)
        return took

    async def draw(self, pixels, rng, gaps):
        clocks = 0
        for pixel in pixels:
            while rng.random() < gaps:
                await self.clock(None)
            while not await self.clock(pixel):
                clocks += 1
            clocks += 1
        while int(self.dut.busy.value) or any(self.pipe):
            await self.clock(None)
        return clocks

    async def read(self, rng, stops):
        """The other tile's 1,024 colours."""
        dut, got = self.dut, []
        n = 0
        while len(got) < 1024:
            go = rng.random() >= stops
            dut.rd_en.value = int(go)
            dut.rd_id.value = min(n, 1023)
            await RisingEdge(dut.clk)
            await FallingEdge(dut.clk)
            if go:
                n += 1
                if n >= 3:
                    got.append(int(dut.rd_color.value))
        dut.rd_en.value = 0
        return got


def tile(rng, translucent, places):
    """A tile's pixels: all 1,024 opaque ones, then translucent ones on `places`."""
    def colour():
        return tuple(rng.choice([0, 255, rng.randrange(256)]) for _ in range(3))
    # (What an opaque pixel says about blending must not matter.)
    pixels = [(at, 0, rng.randrange(4), rng.randrange(256), rng.randrange(2), colour()) for at in range(1024)]
    for _ in range(translucent):
        pixels.append((rng.choice(places), 1, rng.randrange(4), rng.choice([0, 127, 128, 255, rng.randrange(256)]), rng.randrange(2), colour()))
    return pixels


def expected(pixels):
    kept = {}
    for at, over, blend, alpha, dither, rgb in pixels:
        if over:
            rgb = tuple(blended(blend, alpha, s, d) for s, d in zip(rgb, kept[at][0]))
        kept[at] = rgb, dither
    return [to16(*kept[at], at) for at in range(1024)]


@cocotb.test()
async def tiles_against_the_formulas(dut):
    """Six tiles, translucent pixels all over, on 200 places, on six and on one: from none that meet to all."""
    rng = random.Random(1)
    bench = Bench(dut, 45)
    await bench.start()
    half = 0
    for n, (count, places) in enumerate([(0, [0]), (3000, range(1024)), (3000, range(0, 1000, 5)), (1500, [1, 5, 33, 40, 700, 1023]),
                                         (600, [1023]), (3000, range(100, 109))]):
        dut.half.value = half
        pixels = tile(rng, count, list(places))
        await bench.draw(pixels, rng, 0.0 if n % 2 == 0 else 0.2)
        half ^= 1
        dut.half.value = half
        got, want = await bench.read(rng, 0.0 if n % 2 else 0.3), expected(pixels)
        wrong = [at for at in range(1024) if got[at] != want[at]]
        assert not wrong, f"tile {n}: {len(wrong)} pixels, the first at {wrong[0]}: {got[wrong[0]]:#06x}, not {want[wrong[0]]:#06x}"


@cocotb.test()
async def opaque_pixels_do_not_wait(dut):
    """A clock each, though they come to the same places again and again, and translucent ones at places of their own too."""
    rng = random.Random(2)
    bench = Bench(dut, 45)
    await bench.start()
    pixels = tile(rng, 0, []) + [(rng.randrange(3), 0, 0, 0, 0, (1, 2, 3)) for _ in range(500)]
    clocks = await bench.draw(pixels, rng, 0.0)
    assert clocks <= len(pixels) + 2, f"{len(pixels)} opaque pixels took {clocks} clocks"
    pixels = [(at % 1024, 1, ALPHA, 99, 0, (9, 8, 7)) for at in range(3000)]
    clocks = await bench.draw(pixels, rng, 0.0)
    assert clocks <= len(pixels) + 2, f"{len(pixels)} translucent pixels took {clocks} clocks"


def test_tile_blend():
    build_dir = ROOT / "build" / "cocotb" / "tile_blend"
    rtl = ROOT / "rtl"
    runner = get_runner("verilator")
    runner.build(
        sources=[rtl / "tile" / "tile_blend.sv", rtl / "shade" / "dither.sv", rtl / "common" / "fifo_sync.sv", rtl / "common" / "ram_sync.sv"],
        hdl_toplevel="tile_blend",
        build_args=["-Wall", "-Wno-fatal", "--assert"],
        timescale=("1ns", "1ps"),
        build_dir=build_dir,
        always=True,
    )
    runner.test(hdl_toplevel="tile_blend", test_module="test_tile_blend", build_dir=build_dir, test_dir=build_dir)
