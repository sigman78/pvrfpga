"""cocotb test for rtl/shade/shade_pipe.sv, Pass 2B's pixel pipeline, with
the texture cache behind it (sim/cocotb/tb_shade.sv).

What a pixel's colour is, is said by the reference model's shade_pixel()
(sim/ref_model/pipeline.cpp), and that is held to the recorded cases of
sim/ref_model/golden/pixel_vectors.txt. The same cases are given to the
hardware here: 4,000 whole pixels, each with modes and a texture of its own,
one after the other without a pause between them, as Pass 2B gives pixels of
different triangles. The cases say what the memory holds (memory_word) and
the fog tables.
"""

import random
from collections import deque
from pathlib import Path

import cocotb
from cocotb.clock import Clock
from cocotb.triggers import ClockCycles, FallingEdge, RisingEdge
from cocotb_tools.runner import get_runner

ROOT = Path(__file__).resolve().parents[2]
GOLDEN = ROOT / "sim" / "ref_model" / "golden" / "pixel_vectors.txt"
FOG_COLOURS = [0x0000, 0xFFFF, 0x9D58, 0xF81F, 0x2DEB]


def memory_word(addr):
    return ((addr * 0x9E37 + 0x1234) ^ (addr >> 5)) & 0xFFFF


def fog_table(k):
    return [[0, 255, 4 * i, (i * i) & 255, (i * 73 + 19) & 255][k] for i in range(64)]


def cases():
    """The whole-pixel cases, as dicts, in groups of one fog table each."""
    names = "mode nu nv levels base table fog_colour x y depth r g b s t q word address".split()
    groups = {}
    for line in GOLDEN.read_text().splitlines():
        if line.startswith("X "):
            case = dict(zip(names, map(int, line.split()[1:])))
            assert case["fog_colour"] == FOG_COLOURS[case["table"]]
            groups.setdefault(case["table"], []).append(case)
    return groups


class Memory:
    """Answers the cache's reads in order, a few clocks later, now and then
    not taking a request or holding an answer back."""

    def __init__(self, dut, rng, stall):
        self.dut, self.rng, self.stall = dut, rng, stall
        self.waiting = deque()

    async def run(self):
        dut = self.dut
        dut.req_ready.value = 0
        dut.rsp_valid.value = 0
        clock = 0
        while True:
            await RisingEdge(dut.clk)
            clock += 1
            if int(dut.req_valid.value) and int(dut.req_ready.value):
                self.waiting.append((clock + 2, int(dut.req_addr.value)))
            await FallingEdge(dut.clk)
            dut.req_ready.value = int(self.rng.random() >= self.stall)
            if self.waiting and self.waiting[0][0] <= clock and self.rng.random() >= self.stall:
                dut.rsp_valid.value = 1
                dut.rsp_rdata.value = memory_word(self.waiting.popleft()[1])
            else:
                dut.rsp_valid.value = 0


async def start(dut, seed, stall):
    cocotb.start_soon(Clock(dut.clk, 10, unit="ns").start())
    cocotb.start_soon(Memory(dut, random.Random(seed), stall).run())
    dut.rst.value = 1
    dut.in_valid.value = 0
    dut.fog_we.value = 0
    await ClockCycles(dut.clk, 3)
    await FallingEdge(dut.clk)
    dut.rst.value = 0
    await ClockCycles(dut.clk, 600)       # the cache empties itself after reset
    await FallingEdge(dut.clk)


def give(dut, n, case):
    mode = case["mode"]            # the Voodoo-class model's bits
    dut.in_id.value = n & 0xFFF
    dut.in_x.value = case["x"] & 3
    dut.in_y.value = case["y"] & 3
    dut.in_depth.value = case["depth"]
    # A channel comes with ten bits, signed, and is clamped to 0..255: now and then
    # 255 is given as something above it and 0 as something below.
    def beyond(part):
        if n % 3 == 0 and part == 255:
            return 256 + (n * 37) % 256
        if n % 3 == 1 and part == 0:
            return 1023 - (n * 53) % 512
        return part
    dut.in_rgb.value = beyond(case["r"]) << 20 | beyond(case["g"]) << 10 | beyond(case["b"])
    dut.in_s.value = case["s"]
    dut.in_t.value = case["t"]
    dut.in_q.value = case["q"]
    dut.in_lod.value = case["base"]
    dut.in_dither.value = mode >> 3 & 1
    dut.in_texture.value = mode >> 4 & 1
    dut.in_filter.value = mode >> 5 & 1
    dut.in_mip.value = mode >> 7 & 1
    dut.in_fog.value = mode >> 9 & 1
    dut.in_trilinear.value = mode >> 10 & 1
    dut.in_tex_base.value = case["address"]
    dut.in_tex_nu.value = case["nu"]
    dut.in_tex_nv.value = case["nv"]
    dut.in_tex_levels.value = case["levels"]


async def run_group(dut, k, group, rng, gaps):
    """One fog table's cases through the pipeline; what came out."""
    await FallingEdge(dut.clk)
    while int(dut.busy.value):
        await FallingEdge(dut.clk)
    dut.fog_color.value = FOG_COLOURS[k]
    for at, amount in enumerate(fog_table(k)):
        dut.fog_we.value = 1
        dut.fog_at.value = at
        dut.fog_value.value = amount
        await FallingEdge(dut.clk)
    dut.fog_we.value = 0
    got = []

    async def collect():
        while True:
            await RisingEdge(dut.clk)
            if int(dut.out_valid.value):
                got.append((int(dut.out_id.value), int(dut.out_color.value)))

    collector = cocotb.start_soon(collect())
    for n, case in enumerate(group):
        while rng.random() < gaps:
            dut.in_valid.value = 0
            await FallingEdge(dut.clk)
        give(dut, n, case)
        dut.in_valid.value = 1
        while True:
            await RisingEdge(dut.clk)
            taken = int(dut.in_ready.value)
            await FallingEdge(dut.clk)
            if taken:
                break
    dut.in_valid.value = 0
    for _ in range(200000):
        if len(got) >= len(group) and not int(dut.busy.value):
            break
        await FallingEdge(dut.clk)
    await ClockCycles(dut.clk, 50)
    collector.cancel()
    return got


def compare(group, got):
    assert len(got) == len(group), f"{len(group)} pixels went in, {len(got)} came out"
    wrong = [(n, case, colour) for n, (case, (ident, colour)) in enumerate(zip(group, got))
             if ident != n & 0xFFF or colour != case["word"]]
    for n, case, colour in wrong[:5]:
        cocotb.log.error(f"pixel {n}: {colour:#06x}, the model says {case['word']:#06x}; {case}")
    assert not wrong, f"{len(wrong)} of {len(group)} pixels differ from the model"


@cocotb.test()
async def pixels_one_after_the_other(dut):
    """Every case, back to back, a memory that answers at once."""
    await start(dut, 1, 0.0)
    for k, group in sorted(cases().items()):
        compare(group, await run_group(dut, k, group, random.Random(k), 0.0))


@cocotb.test()
async def with_pauses_and_a_slow_memory(dut):
    """The same with pauses between pixels and a memory that makes the cache wait."""
    await start(dut, 2, 0.4)
    for k, group in sorted(cases().items()):
        compare(group[:300], await run_group(dut, k, group[:300], random.Random(10 + k), 0.3))


def test_shade_pipe():
    build_dir = ROOT / "build" / "cocotb" / "shade_pipe"
    rtl = ROOT / "rtl"
    runner = get_runner("verilator")
    runner.build(
        sources=[ROOT / "sim" / "cocotb" / "tb_shade.sv", rtl / "shade" / "shade_pipe.sv", rtl / "shade" / "rast_persp.sv",
                 rtl / "shade" / "rast_recip.sv", rtl / "shade" / "rast_fog.sv", rtl / "shade" / "rast_queue.sv",
                 rtl / "shade" / "rast_cache.sv", rtl / "shade" / "rast_texram.sv", rtl / "common" / "delay_line.sv",
                 rtl / "common" / "ram_dual_clock.sv", rtl / "common" / "promise.sv"],
        hdl_toplevel="tb_shade",
        build_args=["-Wall", "-Wno-fatal", "--assert"],
        timescale=("1ns", "1ps"),
        build_dir=build_dir,
        always=True,
    )
    runner.test(hdl_toplevel="tb_shade", test_module="test_shade_pipe", build_dir=build_dir, test_dir=build_dir)
