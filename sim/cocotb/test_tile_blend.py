"""cocotb test for rtl/tile/tile_blend.sv: the tile's colours, the blender and
the way out through the dithering.

The expected colours are worked out here from the formulas of the
specification (docs/gpu-spec.md, section 10), one pixel after the other in
the order in which they are given: what the hardware must come to although it
has six of them at work at a time. The pixel pipeline in front is a delay
that cannot wait, as the real one, and `room` must be enough to keep it from
running over.

Whether a translucent pixel is drawn at all is worked out here too (DEP-10):
its alpha against the reference, its depth against the last one written there.
What that takes goes in when a pixel is sent, not when it comes out of the
pipeline.
"""

import random
from collections import deque
from pathlib import Path

import cocotb
from cocotb.clock import Clock
from cocotb.triggers import ClockCycles, FallingEdge, RisingEdge
from cocotb_tools.runner import get_runner

ROOT = Path(__file__).resolve().parents[2]
REPLACE, ADD, ALPHA, MODULATE, MODULATE2, SIGNED = range(6)
LESS, ALWAYS, LEQUAL, EQUAL = range(4)
PATTERN = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]


def blended(blend, alpha, s, d):
    w = alpha + (alpha >= 128)
    if blend == ADD:
        return min(255, d + s * w // 256)
    if blend == ALPHA:
        return d + (s - d) * w // 256           # rounded down, below 0 too
    if blend == MODULATE:
        return d * (s + 1) // 256
    if blend == MODULATE2:
        return min(255, d * (s + 1) // 128)
    if blend == SIGNED:
        return max(0, min(255, d + s - 128))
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
        for name in ("sent", "in_valid", "half", "rd_en", "in_over", "sent_depth", "sent_ref", "sent_func", "sent_no_write", "sent_won"):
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
        # (Between two pixels there is something else on these wires.)
        depth, ref, func, no_write, won = pixel[6] if took else (0, 255, EQUAL, 0, 0)
        dut.sent_depth.value, dut.sent_ref.value, dut.sent_func.value = depth, ref, func
        dut.sent_no_write.value, dut.sent_won.value = no_write, won
        self.pipe.append(pixel if took else None)
        out = self.pipe.popleft()
        dut.in_valid.value = int(out is not None)
        if out is not None:
            at, over, blend, alpha, dither, (r, g, b), _ = out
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


DRAWN = (100, 0, ALWAYS, 1, 1)          # depth, reference, depth function, no depth write, "won": drawn whatever is there


def tile(rng, translucent, places, tests=False):
    """A tile's pixels: all 1,024 opaque ones, then translucent ones on `places`; with `tests`, some of these fail them."""
    def test():
        if not tests:
            return DRAWN
        # Few depths, which meet, and some that differ in one bit.
        depth = rng.choice([5, 6, 7, 0x8000, 0x8001, 0x0100, 0x0101, 0xFFFE])
        return depth, rng.choice([0, 0, 1, 127, 128, 129, 255, rng.randrange(256)]), rng.randrange(4), rng.randrange(2), rng.randrange(2)
    def colour():
        return tuple(rng.choice([0, 255, rng.randrange(256)]) for _ in range(3))
    # (What an opaque pixel says about blending must not matter.)
    pixels = [(at, 0, rng.randrange(8), rng.randrange(256), rng.randrange(2), colour(), (rng.randrange(65536), rng.randrange(256), rng.randrange(4), rng.randrange(2), rng.randrange(2)))
              for at in range(1024)]
    for _ in range(translucent):
        pixels.append((rng.choice(places), 1, rng.randrange(8), rng.choice([0, 127, 128, 255, rng.randrange(256)]), rng.randrange(2), colour(), test()))
    return pixels


def expected(pixels):
    kept, last = {}, {}
    for at, over, blend, alpha, dither, rgb, (depth, ref, func, no_write, won) in pixels:
        if over:
            if at in last:
                won = {LESS: depth < last[at], ALWAYS: True, LEQUAL: depth <= last[at], EQUAL: depth == last[at]}[func]
            if alpha < ref or not won:
                continue
            if not no_write:
                last[at] = depth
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
async def pixels_that_are_not_drawn(dut):
    """Ten tiles, one behind the other, with alpha and depth tests: places far apart and the same ones again and again;
    no depth of one tile may be left in the next."""
    rng = random.Random(3)
    bench = Bench(dut, 45)
    await bench.start()
    half = 0
    for n in range(10):
        places = [range(1024), range(0, 1000, 5), [1, 5, 33, 40, 700, 1023], [512], range(100, 109)][n % 5]
        dut.half.value = half
        pixels = tile(rng, 600 if n % 5 == 3 else 3000, list(places), True)
        await bench.draw(pixels, rng, 0.0 if n % 3 else 0.2)
        half ^= 1
        dut.half.value = half
        got, want = await bench.read(rng, 0.0), expected(pixels)
        wrong = [at for at in range(1024) if got[at] != want[at]]
        assert not wrong, f"tile {n}: {len(wrong)} pixels, the first at {wrong[0]}: {got[wrong[0]]:#06x}, not {want[wrong[0]]:#06x}"


@cocotb.test()
async def each_reference_and_function(dut):
    """Every alpha against every reference, 0 to 255 each; every function with a depth below, at and above the one there."""
    rng = random.Random(4)
    bench = Bench(dut, 45)
    await bench.start()
    half = 0
    alphas = [(alpha, ref) for alpha in range(256) for ref in range(256)]
    rng.shuffle(alphas)
    funcs = [(func, there + step, there, wrote, won) for func in range(4) for there in (1, 0x7FFF, 0x8000, 0xFF00) for step in (-1, 0, 1)
             for wrote in (0, 1) for won in (0, 1)]
    while alphas or funcs:
        opaque = tile(rng, 0, [])
        pixels = [(at, 1, REPLACE, alpha, 0, (at % 256, 255 - at % 256, 90), (9, ref, LESS, 0, 1)) for at, (alpha, ref) in enumerate(alphas[:1024])]
        del alphas[:1024]
        if not pixels:
            first = [(at, 1, REPLACE, 0, 0, (0, 0, 0), (there, 0, ALWAYS, 1 - wrote, 1)) for at, (_, _, there, wrote, _) in enumerate(funcs)]
            pixels = first + [(at, 1, REPLACE, 0, 0, (255, 255, 255), (depth, 0, func, 0, won)) for at, (func, depth, _, _, won) in enumerate(funcs)]
            funcs = []
        dut.half.value = half
        await bench.draw(opaque + pixels, rng, 0.0)
        half ^= 1
        dut.half.value = half
        got, want = await bench.read(rng, 0.0), expected(opaque + pixels)
        wrong = [at for at in range(1024) if got[at] != want[at]]
        assert not wrong, f"{len(wrong)} pixels, the first at {wrong[0]}: {pixels[wrong[0]]}"


@cocotb.test()
async def every_shade_over_every_shade(dut):
    """All 256 x 256 pairs, for the functions that are cut off at 0 or 255 (the alpha, where it counts, is 255)."""
    rng = random.Random(5)
    bench = Bench(dut, 45)
    await bench.start()
    half = 0
    # Three channels take a pair each.
    pairs = [(s, d) for s in range(256) for d in range(256)]
    rng.shuffle(pairs)
    pairs += pairs[:-len(pairs) % 3]
    for blend in (ADD, MODULATE2, SIGNED):
        for first in range(0, len(pairs), 3 * 1024):
            of = [pairs[n:n + 3] for n in range(first, min(first + 3 * 1024, len(pairs)), 3)]
            of += [of[0]] * (1024 - len(of))
            pixels = [(at, 0, 0, 0, 0, tuple(d for _, d in three), DRAWN) for at, three in enumerate(of)]
            pixels += [(at, 1, blend, 255, 0, tuple(s for s, _ in three), DRAWN) for at, three in enumerate(of)]
            # The lower bits are cut off on the way out: added signed once more, they come to where they are seen.
            for low in ((None,) if blend == ADD else (None, 128 + 4)):
                more = [] if low is None else [(at, 1, SIGNED, 0, 0, (low,) * 3, DRAWN) for at in range(1024)]
                dut.half.value = half
                await bench.draw(pixels + more, rng, 0.0)
                half ^= 1
                dut.half.value = half
                got, want = await bench.read(rng, 0.0), expected(pixels + more)
                wrong = [at for at in range(1024) if got[at] != want[at]]
                assert not wrong, f"function {blend}: {len(wrong)} pixels, the first at {wrong[0]}: {of[wrong[0]]} (new, there)"


@cocotb.test()
async def opaque_pixels_do_not_wait(dut):
    """A clock each, though they come to the same places again and again, and translucent ones at places of their own too."""
    rng = random.Random(2)
    bench = Bench(dut, 45)
    await bench.start()
    pixels = tile(rng, 0, []) + [(rng.randrange(3), 0, 0, 0, 0, (1, 2, 3), DRAWN) for _ in range(500)]
    clocks = await bench.draw(pixels, rng, 0.0)
    assert clocks <= len(pixels) + 2, f"{len(pixels)} opaque pixels took {clocks} clocks"
    pixels = [(at % 1024, 1, ALPHA, 99, 0, (9, 8, 7), DRAWN) for at in range(3000)]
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
