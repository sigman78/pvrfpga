"""cocotb test for rtl/shade/rast_level.sv: a pixel's MIP level, the way to the next one, and whether that one counts.

Compared with `mip_level` and `mip_levels` in the reference model (sim/models/raster_model.py), a new pixel in every clock,
each with a triangle's numbers of its own. (formal/rast_level.sby proves the arithmetic for every input against the
definition as the module's file says it; this holds it to the model.)
"""

import random
import sys
from collections import deque
from pathlib import Path

import cocotb
from cocotb.clock import Clock
from cocotb.triggers import FallingEdge
from cocotb_tools.runner import get_runner

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "sim" / "models"))

import raster_model as rm  # noqa: E402

LATENCY = 4
M32 = 0xFFFFFFFF


@cocotb.test()
async def levels(dut):
    """Any Q with any number for the triangle, and numbers that put the pixel just at the border between two levels, where one
    sixteenth more or less decides; levels below 0 and above the last."""
    rng = random.Random(4)

    def near_a_border(q):
        last = rng.choice([0, 1, 3, 8, 8, 8, 15])
        if rng.random() < 0.1:
            return rng.getrandbits(16), last
        # A base that brings this q to a whole level, or just beside it.
        level = rng.randint(-2, 10)
        return (16 * level - rm.mip_lod(q, 0) + rng.choice([-1, 0, 0, 1, rng.randint(-20, 20)])) & 0xFFFF, last

    qs = [0, 1, 2, 3, M32, 1 << 31, (1 << 31) - 1, rm.Q_ONE, 0xFC000000, 0x83FFFFFF, 0x84000000] * 30
    qs += [rng.getrandbits(rng.randint(1, 32)) for _ in range(40000)]
    cocotb.start_soon(Clock(dut.clk, 10, unit="ns").start())
    on_the_way = deque()
    seen, fractions, twos, on_a_level = set(), set(), 0, 0
    for q in qs + [0] * LATENCY:
        await FallingEdge(dut.clk)
        if len(on_the_way) == LATENCY:
            q_was, base, last, trilinear, fixed = on_the_way.popleft()
            q_was = 1 << 31 if fixed else q_was        # a fixed MIP level: `base` alone
            own, after, frac = rm.mip_levels(q_was, base, last)
            got = int(dut.level.value), int(dut.frac.value), int(dut.two.value)
            assert own == rm.mip_level(q_was, base, last)
            assert got == (own, frac, int(trilinear and frac != 0)), f"q {q_was:#x}, base {base:#x}, last {last}"
            assert not got[2] or after == own + 1
            seen.add(own)
            fractions.add(frac)
            twos += got[2]
            on_a_level += trilinear and frac == 0 and after != own
        base, last = near_a_border(q)
        dut.q.value, dut.lod_base.value, dut.last_level.value = q, base, last
        dut.trilinear.value = trilinear = rng.getrandbits(1)
        dut.fixed.value = fixed = int(rng.random() < 0.2)
        on_the_way.append((q, base, last, trilinear, fixed))
    assert seen >= set(range(11)) | {15} and fractions == set(range(16)) and twos > 3000 and on_a_level > 1000


def test_rast_level():
    build_dir = ROOT / "build" / "cocotb" / "rast_level"
    runner = get_runner("verilator")
    runner.build(
        sources=[ROOT / "rtl" / "shade" / "rast_level.sv", ROOT / "rtl" / "common" / "leading_zeros.sv"],
        hdl_toplevel="rast_level",
        build_args=["-Wall"],
        timescale=("1ns", "1ps"),
        build_dir=build_dir,
        always=True,
    )
    runner.test(hdl_toplevel="rast_level", test_module="test_rast_level", build_dir=build_dir, test_dir=build_dir)
