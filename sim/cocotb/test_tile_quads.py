"""cocotb test for rtl/tile/tile_quads.sv: quads in, pixels out, and the look before shading.

The test is Pass 2A in front of it, and behind it the shading and the blender: a pixel that comes
out lands some clocks later, or does not, and its depth goes back in.

What has to come out is every pixel that went in, in order, but for those that may be left out:
behind a depth that has landed at their place, no ALWAYS, and no triangle before them in the tile that can
move a depth away (docs/alpha-test.md, "What must stay exact"). Which of them are left out is up to
the design, but where all depths have landed long ago it has to be all of them, a quad a clock.
"""

import random
from collections import deque
from pathlib import Path

import cocotb
from cocotb.clock import Clock
from cocotb.triggers import ClockCycles, FallingEdge
from cocotb_tools.runner import get_runner

ROOT = Path(__file__).resolve().parents[2]
LESS, ALWAYS, LEQUAL, EQUAL = range(4)


class Bench:
    def __init__(self, dut):
        self.dut = dut
        self.skipped = 0
        self.tag = 0
        self.landed = {}

    async def start(self):
        dut = self.dut
        cocotb.start_soon(Clock(dut.clk, 10, unit="ns").start())
        for name in ("in_valid", "out_ready", "tile_start", "land"):
            getattr(dut, name).value = 0
        dut.rst.value = 1
        await ClockCycles(dut.clk, 3)
        await FallingEdge(dut.clk)
        dut.rst.value = 0

    def quad(self, rng, func, writes, depth, places):
        """(tag, address, mask, won, func, writes, four depths)"""
        self.tag = (self.tag + 1) % 4095
        return (self.tag, rng.choice(places), rng.randrange(1, 16), rng.randrange(16), func, writes, [depth(rng) for _ in range(4)])

    def may_skip(self, pixel):
        _tag, at, depth, _won, func, _writes, farther = pixel
        return func != ALWAYS and not farther and at in self.landed and depth > self.landed[at]

    async def tile(self, rng, quads, given, taken, delay, opaque_first=False):
        """A tile: `given` and `taken` say how often a quad is given and a pixel is taken. Returns the clocks from
        the first quad to the last pixel."""
        dut = self.dut
        dut.tile_start.value = 1
        await FallingEdge(dut.clk)
        dut.tile_start.value = 0
        self.landed = {}
        # The tile's own pixels come first, each with a depth that means nothing.
        landing = deque((0, at, None) for at in range(1024))
        pending, waiting, farther = deque(), deque(quads), False
        clock, began, last = 0, None, 0
        while True:
            opaque_done = not landing or landing[0][2] is not None
            if waiting and int(dut.room.value) and rng.random() < given and (opaque_done or not opaque_first):
                tag, addr, mask, won, func, writes, depths = waiting.popleft()
                dut.in_valid.value, dut.in_mask.value, dut.in_won.value, dut.in_addr.value, dut.in_tag.value = 1, mask, won, addr, tag
                dut.in_always.value, dut.in_farther.value = int(func == ALWAYS), int(func == ALWAYS and writes)
                dut.in_depth.value = sum(d << 16 * k for k, d in enumerate(depths))
                farther |= func == ALWAYS and writes
                for k in range(4):
                    if mask >> k & 1:
                        at = (addr >> 4) << 6 | (k >> 1) << 5 | (addr & 15) << 1 | (k & 1)
                        pending.append((tag, at, depths[k], won >> k & 1, func, writes, farther))
                began = clock if began is None else began
            else:
                dut.in_valid.value, dut.in_mask.value = 0, 15
                dut.in_depth.value = rng.getrandbits(64)
            # What lands: the opaque ones one a clock, then those that came out `delay` clocks ago.
            dut.land.value = 0
            dut.land_id.value, dut.land_depth.value = rng.randrange(1024), 1 << 16
            write = None
            if landing and landing[0][0] <= clock:
                _when, at, depth = landing.popleft()
                dut.land.value, dut.land_id.value = 1, at
                dut.land_depth.value = rng.randrange(65536) if depth is None else 1 << 16 | depth
                write = (at, depth)
            # Out. (Nothing is taken before the tile's own pixels are on their way, as in tile_shade.)
            ready = rng.random() < taken and (opaque_done or clock > 900)
            dut.out_ready.value = int(ready)
            await cocotb.triggers.ReadOnly()
            if ready and int(dut.out_valid.value):
                got = (int(dut.out_tag.value), int(dut.out_id.value), int(dut.out_depth.value), int(dut.out_won.value))
                while pending and pending[0][:4] != got:
                    assert self.may_skip(pending[0]), f"left out, or not in its turn: {pending[0]}; there is {self.landed.get(pending[0][1])}; out came {got}"
                    pending.popleft()
                    self.skipped += 1
                assert pending, f"{got} came out and had not gone in"
                _tag, at, depth, _won, func, writes, far = pending.popleft()
                last = clock
                # The blender's rule, near enough: it is drawn if its function holds among those that have landed or will.
                before = next((d for _w, a, d in reversed(landing) if a == at and d is not None),
                              write[1] if write and write[0] == at and write[1] is not None else self.landed.get(at))
                holds = before is None or func == ALWAYS or depth < before or (depth == before and func in (LEQUAL, EQUAL))
                if writes and holds and rng.random() < 0.7:
                    landing.append((max(clock + delay, landing[-1][0] if landing else 0), at, depth))
            elif int(dut.empty.value) and not waiting:
                for pixel in pending:
                    assert self.may_skip(pixel), f"empty, but {pixel} is still to come"
                self.skipped += len(pending)
                pending.clear()
                if not landing:
                    assert not int(dut.out_valid.value)
                    await FallingEdge(dut.clk)
                    dut.land.value = 0
                    break
            if int(dut.empty.value):
                assert not int(dut.out_valid.value), "empty, with a pixel at the door"
                assert all(self.may_skip(p) for p in pending), "empty, with pixels to come"
            await FallingEdge(dut.clk)
            if write and write[1] is not None:
                self.landed[write[0]] = write[1]
            clock += 1
            assert clock < 60000, "it does not come to an end"
        for _ in range(4):
            await FallingEdge(dut.clk)
        assert int(dut.skipped.value) == self.skipped, f"{int(dut.skipped.value)} counted, {self.skipped} left out"
        return last - (began or 0)


@cocotb.test()
async def nothing_is_lost_and_nothing_left_out_wrongly(dut):
    rng = random.Random(5)
    bench = Bench(dut)
    await bench.start()
    everywhere = list(range(256))
    for n in range(90):
        places = everywhere if n % 3 == 0 else rng.sample(everywhere, 4 if n % 3 == 1 else 40)
        levels = [rng.randrange(65536) for _ in range(6)] + [0, 65535]
        def depth(r):
            return r.choice(levels) if r.random() < 0.7 else r.randrange(65536)
        # In every third tile a triangle that can move depths away, somewhere on the way.
        count = rng.choice([0, 1, 5, 60, 300, 700])
        away = rng.randrange(count + 1) if n % 3 == 2 else count
        quads = [bench.quad(rng, ALWAYS if i == away or rng.random() < 0.1 else rng.choice([LESS, LESS, LEQUAL, EQUAL]), True, depth, places) for i in range(count)]
        quads = [q if i >= away or q[4] != ALWAYS else (*q[:5], False, q[6]) for i, q in enumerate(quads)]
        quads = [q if rng.random() < 0.8 or i == away else (*q[:5], False, q[6]) for i, q in enumerate(quads)]
        await bench.tile(rng, quads, rng.choice([0.02, 0.3, 1.0]) if count < 100 else rng.choice([0.4, 1.0]), rng.choice([0.4, 1.0]), rng.choice([3, 50, 120]))
    assert bench.skipped > 2000, f"only {bench.skipped} left out"


@cocotb.test()
async def what_is_hidden_costs_a_clock_a_quad(dut):
    rng = random.Random(6)
    bench = Bench(dut)
    await bench.start()
    for _ in range(2):
        near = [(bench.tag + 1 + i, i, 15, 15, LESS, True, [100] * 4) for i in range(256)]
        # A pause between: what is near has landed. (The last quads of it wait for it in the queue otherwise.)
        gap = [(0, 0, 1, 1, ALWAYS, False, [0] * 4)] * 130
        far = [(2000 + i, i % 256, 15, 15, LESS, True, [200] * 4) for i in range(400)]
        rng.random = lambda: 0.0                    # every quad at once, every pixel taken, everything drawn
        before = bench.skipped
        clocks = await bench.tile(rng, near + gap + far + [(1, 7, 2, 2, LESS, True, [5] * 4)], 1.0, 1.0, 40, opaque_first=True)
        assert bench.skipped - before == 1600, f"{bench.skipped - before} of 1600 hidden pixels left out"
        assert clocks < 1024 + 130 + 400 + 30, f"{clocks} clocks"
        del rng.random


def test_tile_quads():
    build_dir = ROOT / "build" / "cocotb" / "tile_quads"
    rtl = ROOT / "rtl"
    runner = get_runner("verilator")
    runner.build(
        sources=[rtl / "tile" / "tile_quads.sv", rtl / "common" / "fifo_sync.sv", rtl / "common" / "ram_sync.sv"],
        hdl_toplevel="tile_quads",
        build_args=["-Wall", "-Wno-fatal", "--assert"],
        timescale=("1ns", "1ps"),
        build_dir=build_dir,
        always=True,
    )
    runner.test(hdl_toplevel="tile_quads", test_module="test_tile_quads", build_dir=build_dir, test_dir=build_dir)
