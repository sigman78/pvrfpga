"""cocotb test for rtl/video/start_screen.sv: every word it writes, against the same picture in Python
(sim/models/start_screen_model.py), with a memory that takes the words at once and with one that makes it wait. That the picture gets
to the screen, and what the PC can do meanwhile, is in test_core.py."""

import sys
from pathlib import Path

import cocotb
import numpy as np
from cocotb.clock import Clock
from cocotb.triggers import ClockCycles, FallingEdge, Timer
from cocotb_tools.runner import get_runner

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "sim" / "models"))
import start_screen_model as model  # noqa: E402

WORDS = model.WIDTH * model.HEIGHT


async def written(dut, often, most):
    """Reset it, let it write, and return the memory: 480 lines of 1,024 words, -1 where nothing was written."""
    dut.often.value = often
    dut.save.value = 0
    dut.rst.value = 1
    await ClockCycles(dut.clk, 3)
    await FallingEdge(dut.clk)
    dut.rst.value = 0
    began = cocotb.utils.get_sim_time("ns")
    assert int(dut.busy.value) == 1, "busy from the reset on"
    await cocotb.triggers.First(FallingEdge(dut.busy), Timer(10 * most, unit="ns"))
    clocks = (cocotb.utils.get_sim_time("ns") - began) / 10
    assert int(dut.busy.value) == 0, "it does not end"
    assert int(dut.words.value) == WORDS
    await ClockCycles(dut.clk, 2000)
    assert int(dut.words.value) == WORDS and int(dut.busy.value) == 0, "it goes on after its end"
    assert int(dut.errors.value) == 0
    await FallingEdge(dut.clk)
    dut.save.value = 1
    await FallingEdge(dut.clk)
    dut.save.value = 0
    rows = [int(word, 16) for word in Path("start_screen.hex").read_text().split() if word[0] != "/"]
    memory = np.array(rows).reshape(512, 1024)
    memory[memory == 0x10000] = -1
    return memory, clocks


def is_the_picture(memory):
    want = model.picture().astype(int)
    differ = np.argwhere(memory[:480, :640] != want)
    assert not len(differ), f"{len(differ)} pixels differ, the first at line, column {differ[0]}"
    assert (memory[480:] == -1).all() and (memory[:, 640:] == -1).all(), "words that are not of the picture"


@cocotb.test()
async def the_picture(dut):
    cocotb.start_soon(Clock(dut.clk, 10, unit="ns").start())
    # A memory that always takes a word: two clocks for each.
    memory, clocks = await written(dut, 255, 3 * WORDS)
    is_the_picture(memory)
    assert 2 * WORDS <= clocks < 2.02 * WORDS, clocks
    # One that lets it wait, after another reset: the same.
    memory, clocks = await written(dut, 90, 8 * WORDS)
    is_the_picture(memory)
    assert clocks > 3 * WORDS


def test_the_reference_is_what_was_asked_for():
    """The picture's meaning, said once more in a few places, as module and reference could share a mistake."""
    image = model.rgb888(model.picture()).astype(int)
    lit = image.any(axis=2)
    ring = np.concatenate([lit[0], lit[1:, -1], lit[-1, -2::-1], lit[-2:0:-1, 0]])        # once round the screen
    assert len(ring) == 2 * (640 + 480) - 4 and ring.sum() == len(ring) / 4
    assert (np.diff(np.flatnonzero(ring)) == 4).all(), "dots at even distances, round the corners too"
    inside = lit[1:-1, 1:-1]
    lines, columns = np.flatnonzero(inside.any(axis=1)) + 1, np.flatnonzero(inside.any(axis=0)) + 1
    assert (columns[0], 639 - columns[-1]) == (100, 100) and (lines[0], 479 - lines[-1]) == (176, 176), "in the middle"
    title, bar = image[176:272, 100:540], image[288:304, 100:540]
    assert (title[lit[176:272, 100:540]][:, 2] == 255).all() and title[0].max() == 255
    reds = [title[line][lit[176 + line, 100:540]][:, 0] for line in range(96)]
    assert all(len(set(red)) == 1 for red in reds) and [red[0] for red in reds] == sorted((red[0] for red in reds), reverse=True)
    for n in range(7):                                                                    # each section one colour, brighter to the right
        section = bar[:, 64 * n:64 * n + 56]
        assert ((section > 0).any(axis=(0, 1)) == [bool(n + 1 & bit) for bit in (2, 4, 1)]).all()
        assert (np.diff(section.max(axis=2).astype(int), axis=1) >= 0).all() and section.max() == 255
        assert not bar[:, 64 * n + 56:64 * n + 64].any()


def test_start_screen():
    build_dir = ROOT / "build" / "cocotb" / "start_screen"
    runner = get_runner("verilator")
    runner.build(
        sources=[ROOT / "sim" / "cocotb" / "tb_start_screen.sv", ROOT / "rtl" / "video" / "start_screen.sv"],
        hdl_toplevel="tb_start_screen",
        build_args=["-Wall", "--assert"],
        build_dir=build_dir,
        always=True,
        timescale=("1ns", "1ps"),
    )
    runner.test(hdl_toplevel="tb_start_screen", test_module="test_start_screen", build_dir=build_dir, test_dir=build_dir)
