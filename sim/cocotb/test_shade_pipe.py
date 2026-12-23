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
import sys
from collections import deque
from pathlib import Path

import cocotb
from cocotb.clock import Clock
from cocotb.triggers import ClockCycles, FallingEdge, RisingEdge
from cocotb_tools.runner import get_runner

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "sim" / "models"))

import raster_model as rm  # noqa: E402

GOLDEN = ROOT / "sim" / "ref_model" / "golden" / "pixel_vectors.txt"
FOG_COLOURS = [0x0000, 0xFFFF, 0x9D58, 0xF81F, 0x2DEB]


def memory_word(addr):
    return ((addr * 0x9E37 + 0x1234) ^ (addr >> 5)) & 0xFFFF


GREY = 1 << 22                  # from here up a texel's four parts are one number: its alpha is its red, green and blue


def texel_word(addr):
    return (memory_word(addr) & 15) * 0x1111 if addr >= GREY else memory_word(addr)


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
                dut.rsp_rdata.value = texel_word(self.waiting.popleft()[1])
            else:
                dut.rsp_valid.value = 0


seen_persp = set()              # the colour, the alpha: given linear, given in perspective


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


def in_perspective(c, q):
    """A colour channel from C and Q, as sim/ref_model/pixel.cpp, perspective_channel."""
    zeros = min(32 - q.bit_length(), 31)
    r = (1 << 31) // (0x8000 | (q << zeros) >> 16 & 0x7FFF)
    window = (c << zeros) >> 15 & 0x3FFFF
    window -= (window & 0x20000) << 1
    return max(0, min(255, ((window * r >> 16) + 128) >> 8))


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
    # In the bits above the ten and below the whole number there is anything. Or the channel comes in perspective, as C (every
    # third pixel, if that gives the same channel).
    parts, q = [case["b"], case["g"], case["r"], case.get("vertex", 255)], case["q"]
    junk = random.Random(n)
    linear = [(junk.randrange(64) << 26 | beyond(part) << 16 | junk.randrange(1 << 16)) for part in parts]
    # (255 also as something above it, 0 as something below.)
    divided = [(part * q + 128 >> 8) + (q // 256 * junk.randrange(20) * (part == 255) - q // 256 * junk.randrange(20) * (part == 0) if n % 2 else 0) for part in parts]
    good = [abs(c) < 1 << 31 and in_perspective(c, q) == part for c, part in zip(divided, parts)]
    persp = [all(good[:3]) and n % 3 == 0, good[3] and n // 3 % 3 == 0]
    seen_persp.update({(k, on) for k, on in enumerate(persp)})
    dut.in_persp.value = persp[1] << 1 | persp[0]
    dut.in_color.value = sum((divided if persp[k == 3] else linear)[k] % (1 << 32) << 32 * k for k in range(4))
    dut.in_s.value = case["s"]
    dut.in_t.value = case["t"]
    dut.in_q.value = case["q"]
    # The level is worked out before the pipeline (rtl/shade/rast_level.sv, test_rast_level.py).
    last = max(case["nu"], case["nv"]) if mode >> 7 & 1 and case["levels"] else 0
    level, _, frac = rm.mip_levels(case["q"], case["base"], last)
    level, frac = case.get("level", (level, frac))
    dut.in_dither.value = mode >> 3 & 1
    dut.in_texture.value = mode >> 4 & 1
    dut.in_filter.value = mode >> 5 & 1
    dut.in_fog.value = mode >> 9 & 1
    two = int(mode >> 10 & 1 and mode >> 4 & 1 and frac != 0)
    dut.in_level.value, dut.in_frac.value = level, frac if two else 0
    # The second lookup is the next level of the same texture, or `pair`, another case's: a second texture's.
    pair = case.get("pair")
    other = pair or case
    dut.in_two.value = int(two or pair is not None)
    dut.in_pair.value = int(pair is not None)
    dut.in_sb.value, dut.in_tb.value = other["s"], other["t"]
    dut.in_levelb.value = pair["level"][0] if pair else min(level + 1, 15)
    dut.in_filterb.value = other["mode"] >> 5 & 1
    dut.in_tex_baseb.value = other["address"]
    dut.in_tex_nub.value, dut.in_tex_nvb.value = other["nu"], other["nv"]
    dut.in_wrapb.value, dut.in_tex_formatb.value = other.get("wrap", 0), other.get("format", 0)
    dut.in_first.value, dut.in_second.value = int(case.get("visit") == 1), int(case.get("visit") == 2)
    dut.in_over.value, dut.in_over_alpha.value = case.get("over", 0), case.get("over_alpha", 0)
    dut.in_tex_base.value = case["address"]
    dut.in_tex_nu.value = case["nu"]
    dut.in_tex_nv.value = case["nv"]
    dut.in_wrap.value = case.get("wrap", 0)
    dut.in_fade.value = case.get("fade", 0)
    dut.in_alpha.value = case.get("alpha", 0)
    dut.in_no_vtx.value, dut.in_no_tex.value = case.get("leave", 0) >> 1, case.get("leave", 0) & 1
    dut.in_over_no_vtx.value, dut.in_over_no_tex.value = case.get("over_leave", 0) >> 1, case.get("over_leave", 0) & 1
    dut.in_combine.value, dut.in_color_last.value = case.get("combine", 0), case.get("last", 0)
    dut.in_textured.value = case.get("textured", mode >> 4 & 1)
    dut.in_tex_format.value = case.get("format", 0)


async def run_group(dut, k, group, rng, gaps, fog_colour=None, before=None):
    """One fog table's cases through the pipeline; what came out. `before`: a list for the colours of 24 bits and alphas."""
    before = [] if before is None else before
    await FallingEdge(dut.clk)
    while int(dut.busy.value):
        await FallingEdge(dut.clk)
    dut.fog_color.value = FOG_COLOURS[k] if fog_colour is None else fog_colour
    for at, amount in enumerate(fog_table(k)):
        dut.fog_we.value = 1
        dut.fog_at.value = at
        dut.fog_value.value = amount
        await FallingEdge(dut.clk)
    dut.fog_we.value = 0
    got = []

    async def collect():
        last = None
        while True:
            await RisingEdge(dut.clk)
            if int(dut.out_valid.value):
                got.append((int(dut.out_id.value), int(dut.out_color.value)))
                before.append(last)
            last = int(dut.out_rgb.value), int(dut.out_alpha.value)     # these come a clock before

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
        if len(got) >= len(group) - sum(case.get("visit") == 1 for case in group) and not int(dut.busy.value):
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


@cocotb.test()
async def fading_to_black_and_to_white(dut):
    """What is added over the tile fades to black, what is multiplied to white, whatever the fog's colour is: the
    colours are those of the cases whose fog is black, and white."""
    await start(dut, 4, 0.0)
    for k, fade in ((0, 1), (1, 2)):
        assert FOG_COLOURS[k] == (0x0000 if fade == 1 else 0xFFFF)
        group = [dict(case, fade=fade) for case in cases()[k]]
        compare(group, await run_group(dut, k, group, random.Random(k), 0.0, fog_colour=0x5A3C))


@cocotb.test()
async def fading_to_grey(dut):
    """What is modulated 2x or added signed fades to the grey 128, by the fog's formula (docs/gpu-spec.md, OUT-1)."""
    await start(dut, 5, 0.0)
    rng = random.Random(11)
    k, group, want = 4, [], []
    table = fog_table(k)
    for _ in range(3000):
        own, depth = [rng.choice([0, 127, 128, 255, rng.randrange(256)]) for _ in range(3)], rng.randrange(65536)
        group.append(dict(mode=1 << 9, nu=3, nv=3, levels=0, base=0, x=0, y=0, depth=depth, r=own[0], g=own[1], b=own[2], q=1 << 28, s=0, t=0,
                          address=0, fade=3))
        here, after = table[depth >> 10], table[min((depth >> 10) + 1, 63)]
        amount = here + ((after - here) * (depth >> 2 & 0xFF) >> 8)
        amount += amount >> 7
        out = [c + ((128 - c) * amount >> 8) for c in own]
        want.append(out[0] << 16 | out[1] << 8 | out[2])
    before = []
    await run_group(dut, k, group, rng, 0.0, fog_colour=0x5A3C, before=before)
    wrong = [n for n, (rgb, _) in enumerate(before) if rgb != want[n]]
    assert not wrong, f"{len(wrong)} pixels, the first {before[wrong[0]][0]:#08x}, not {want[wrong[0]]:#08x}: {group[wrong[0]]}"


def channels(form, word):
    """A texel's alpha, red, green, blue in 8 bits (docs/gpu-spec.md, TEX-2)."""
    if form == 1:
        parts = [(word >> 15, 1), (word >> 10 & 31, 5), (word >> 5 & 31, 5), (word & 31, 5)]
    elif form == 2:
        parts = [(word >> at & 15, 4) for at in (12, 8, 4, 0)]
    else:
        parts = [(1, 1), (word >> 11, 5), (word >> 5 & 63, 6), (word & 31, 5)]
    return [int((format(value, f"0{bits}b") * 8)[:8], 2) for value, bits in parts]


@cocotb.test()
async def texels_with_alpha(dut):
    """Each format's nearest texel by the specification, times the pixel's own colour and alpha; pixels without a
    texture keep their own; formats change from pixel to pixel. Fog does nothing to the alpha."""
    await start(dut, 6, 0.1)
    rng = random.Random(8)
    group, want = [], []
    for _ in range(4000):
        form, textured, fog = rng.randrange(3), rng.random() < 0.9, rng.random() < 0.3
        own = [rng.choice([0, 255, rng.randrange(256)]) for _ in range(4)]
        u, v, address = rng.randrange(8), rng.randrange(8), 64 * rng.randrange(300)
        at = sum((u >> i & 1) << 2 * i | (v >> i & 1) << 2 * i + 1 for i in range(3))
        group.append(dict(mode=textured << 4 | fog << 9, nu=3, nv=3, levels=0, base=0, x=0, y=0, depth=65535 if fog else 0, r=own[1], g=own[2],
                          b=own[3], q=1 << 28, s=u << 16 | 0x8000, t=v << 16 | 0x8000, address=address, alpha=own[0], format=form))
        texel = channels(form, memory_word(address + at)) if textured else None
        out = [t * (c + 1) >> 8 for t, c in zip(texel, own)] if textured else own
        want.append((out[0], None if fog else out[1] << 16 | out[2] << 8 | out[3]))
    before = []
    got = await run_group(dut, 1, group, rng, 0.0, before=before)
    assert [n for n, _ in got] == [n & 0xFFF for n in range(len(group))]
    wrong = [n for n, ((rgb, alpha), (a, c)) in enumerate(zip(before, want)) if alpha != a or c not in (None, rgb)]
    for n in wrong[:5]:
        cocotb.log.error(f"{before[n][0]:#08x}, alpha {before[n][1]}, by the specification {want[n]}: {group[n]}")
    assert not wrong, f"{len(wrong)} of {len(group)} pixels differ"
    assert len({a for a, _ in want}) > 200


@cocotb.test()
async def alpha_goes_the_way_of_the_colours(dut):
    """Where a texel's alpha is its red, and the pixel's own too, so is what comes out: filtered, from two levels, beside
    pixels of other formats."""
    await start(dut, 7, 0.1)
    rng = random.Random(9)
    group = []
    for n in range(4000):
        nu, nv, own = rng.randint(0, 6), rng.randint(0, 6), rng.choice([255, rng.randrange(256)])
        group.append(dict(mode=1 << 4 | rng.choice([0, 1, 1]) << 5 | 1 << 7 | rng.randrange(2) << 10, nu=nu, nv=nv, levels=1, base=rng.randrange(-96, 0) & 0xFFFF,
                          x=0, y=0, depth=0, r=own, g=rng.randrange(256), b=rng.randrange(256), q=1 << 28, s=rng.randrange(1 << 23),
                          t=rng.randrange(1 << 23), address=GREY + 64 * rng.randrange(200), alpha=own, format=rng.choice([2, 2, 1, 0]), wrap=rng.choice([0, 5, 10])))
    before = []
    got = await run_group(dut, 0, group, rng, 0.0, before=before)
    assert [n for n, _ in got] == [n & 0xFFF for n in range(len(group))]
    wrong = [n for n, (rgb, alpha) in enumerate(before) if group[n]["format"] == 2 and alpha != rgb >> 16]
    assert not wrong, f"{len(wrong)} of {len(group)} pixels: the first {before[wrong[0]]}, {group[wrong[0]]}"
    assert len({alpha for (_, alpha), case in zip(before, group) if case["format"] == 2}) > 200


REPEAT, CLAMP, MIRROR = 0, 1, 2


@cocotb.test()
async def beyond_a_textures_sides(dut):
    """Clamp and mirror by OpenGL's definitions, against the texture that repeats, which the other tests
    hold to the model. Pixels go in by twos: one with a wrap mode at any place, one with REPEAT at the
    place inside the texture that the definition gives. Mirrored: the coordinate is folded at the sides.
    Then, as for clamped to the edge, it is kept half a texel inside. The two must have one colour."""
    await start(dut, 3, 0.1)
    rng = random.Random(5)

    def inside(at, size, wrap):
        """`at` and `size` in sixteenths of the level's texels."""
        if wrap == REPEAT:
            return at
        if wrap == MIRROR:
            at %= 2 * size
            at = 2 * size - at if at >= size else at
        return max(8, min(size - 8, at))

    group, seen = [], set()
    for _ in range(2500):
        nu, nv, level = rng.randint(0, 8), rng.randint(0, 8), rng.choice([0, 0, 1, 2, 5])
        level = min(level, max(nu, nv))
        wraps = rng.randrange(3), rng.randrange(3)
        places, kept = [], []
        for n, wrap in zip((nu, nv), wraps):
            size = 16 << max(n - level, 0)
            near = rng.choice([0, size, -size, 2 * size, rng.randint(-3 * size, 3 * size)])
            at = near + rng.randint(-40, 40)
            if rng.random() < 0.05:
                at = rng.choice([-1, 1]) * rng.randint(60000, 65000) >> level       # near 4,096 texels
            places.append(at)
            kept.append(inside(at, size, wrap))
            seen.add((wrap, (at > size) - (at < 0)))
        # No perspective: Q is 2**28, a coordinate's sixteenths are S's bits from 12 up. The level is fixed.
        colour = [rng.randrange(256) for _ in range(3)]
        same = dict(mode=1 << 4 | 1 << 5 | 1 << 7, nu=nu, nv=nv, levels=1, base=16 * level - 96 & 0xFFFF, x=0, y=0, depth=0,
                    r=colour[0], g=colour[1], b=colour[2], q=1 << 28, address=64 * rng.randrange(400), word=0)
        for at, wrap in ((places, wraps), (kept, (REPEAT, REPEAT))):
            group.append(dict(same, s=(at[0] << level << 12) & 0xFFFFFFFF, t=(at[1] << level << 12) & 0xFFFFFFFF, wrap=wraps_word(wrap)))
    assert len(seen) == 9
    got = await run_group(dut, 0, group, rng, 0.0)
    assert len(got) == len(group)
    wrong = [n for n in range(0, len(got), 2) if got[n][1] != got[n + 1][1]]
    for n in wrong[:5]:
        cocotb.log.error(f"{got[n][1]:#06x}, inside the texture {got[n + 1][1]:#06x}: {group[n]} {group[n + 1]}")
    assert not wrong, f"{len(wrong)} of {len(got) // 2} places differ"
    assert len({colour for _, colour in got}) > 1000


@cocotb.test()
async def two_levels_are_each_of_them_weighted(dut):
    """A trilinear pixel is its level's colour and the next level's, weighted, whatever the wrap modes, the filter, the
    texel format and the shape of the texture. Pixels go in by threes: of both levels,
    of the one, of the next. Both first, so that it is that pixel which has to ask for the blocks."""
    await start(dut, 8, 0.1)
    rng = random.Random(12)
    group, seen = [], set()
    for _ in range(2000):
        nu, nv = rng.choice([(rng.randint(1, 8), rng.randint(1, 8)), (rng.randint(1, 8), 0), (0, rng.randint(1, 8))])
        level = rng.choice([0, max(nu, nv) - 1, rng.randrange(max(nu, nv))])
        frac, bilinear, wrap, form = rng.randint(1, 15), rng.random() < 0.7, rng.randrange(3) | rng.randrange(3) << 2, rng.randrange(3)
        q = rng.choice([1 << 28, 1 << 31, rng.randrange(1 << 27, 1 << 31)])
        # At most 1.5 textures beyond either side, and close to a side often.
        s, t = (int(rng.choice([rng.uniform(-1.5, 2.5), rng.choice([-1, 0, 1, 2]) + rng.uniform(-0.1, 0.1)]) * (1 << n) * q / 4096) for n in (nu, nv))
        same = dict(nu=nu, nv=nv, levels=1, base=0, x=0, y=0, depth=0, r=255, g=255, b=255, alpha=255, q=q, s=s & 0xFFFFFFFF, t=t & 0xFFFFFFFF,
                    address=64 * rng.randrange(400), wrap=wrap, format=form)
        mode = 1 << 4 | bilinear << 5 | 1 << 7
        group += [dict(same, mode=mode | 1 << 10, level=(level, frac)), dict(same, mode=mode, level=(level, 0)), dict(same, mode=mode, level=(level + 1, 0))]
        seen.add((wrap, bilinear))
    assert len(seen) == 18
    before = []
    got = await run_group(dut, 0, group, rng, 0.0, before=before)
    assert [n for n, _ in got] == [n & 0xFFF for n in range(len(group))]
    wrong = []
    for n in range(0, len(group), 3):
        both, one, two = ([rgb >> 16, rgb >> 8 & 255, rgb & 255, alpha] for rgb, alpha in before[n:n + 3])
        if both != [a + ((b - a) * group[n]["level"][1] >> 4) for a, b in zip(one, two)]:
            wrong.append((n, one, two, both))
    for n, one, two, both in wrong[:5]:
        cocotb.log.error(f"{one} and {two} make {both}: {group[n]}")
    assert not wrong, f"{len(wrong)} of {len(group) // 3} pixels of two levels differ"


def over(how, alpha, s, d):
    """Colour `s` over colour `d` in one of the six ways (docs/gpu-spec.md, OUT-1)."""
    weight = alpha + (alpha >> 7)
    way = [lambda s, d: s, lambda s, d: d + (s * weight >> 8), lambda s, d: d + ((s - d) * weight >> 8), lambda s, d: d * (s + 1) >> 8,
           lambda s, d: 2 * d * (s + 1) >> 8, lambda s, d: d + s - 128][how]
    return [max(0, min(255, way(a, b))) for a, b in zip(s, d)]


@cocotb.test()
async def two_textures(dut):
    """A pixel with two textures is the second's colour over the first's, in each of the six ways, whether it goes through once with a
    lookup of both or twice, once with each: four cases go in for each, the first texture by itself, the second by itself on white, and the two
    ways of both. Where either has two levels only the second way is there. What each has of its own (place, level, size,
    wrap, filter, format, address) differs."""
    await start(dut, 9, 0.1)
    rng = random.Random(13)
    group, plan = [], []

    def texture(q):
        nu, nv = rng.randint(0, 8), rng.randint(0, 8)
        last = max(nu, nv)
        level = rng.randint(0, last)
        return dict(mode=1 << 4 | rng.randrange(2) << 5 | 1 << 7, nu=nu, nv=nv, levels=1, base=0, address=64 * rng.randrange(400), q=q,
                    s=int(rng.uniform(-1.5, 2.5) * (1 << nu) * q / 4096) & 0xFFFFFFFF, t=int(rng.uniform(-1.5, 2.5) * (1 << nv) * q / 4096) & 0xFFFFFFFF,
                    level=(level, rng.randint(1, 15) if level < last else 0), wrap=rng.randrange(3) | rng.randrange(3) << 2, format=rng.randrange(3))

    for _ in range(2500):
        q = rng.choice([1 << 28, 1 << 31, rng.randrange(1 << 27, 1 << 31)])
        own = {k: rng.choice([0, 255, 128, rng.randrange(256)]) for k in ("r", "g", "b", "alpha")}
        one, two = (dict(texture(q), x=0, y=0, depth=0, **own) for _ in range(2))
        if rng.random() < 0.1:
            one["mode"] = 0                     # no first texture: the pixel's own colour
        for case in one, two:
            case["mode"] |= rng.choice([0, 0, 1]) << 10 if case["mode"] else 0
        how, alpha = rng.randrange(6), rng.choice([0, 127, 128, 255, rng.randrange(256)])
        blend = dict(over=how, over_alpha=alpha)
        levels = any(case["mode"] >> 10 & 1 and case["level"][1] for case in (one, two))
        at = len(plan)
        group += [one, dict(two, r=255, g=255, b=255, alpha=255)]
        plan += [("one", at), ("two", at)]
        ways = [[dict(one, visit=1), dict(two, visit=2, textured=one["mode"] >> 4 & 1, **blend)]] + ([] if levels else [[dict(one, pair=two, **blend)]])
        rng.shuffle(ways)
        for way in ways:
            group += way
            plan.append(("both" if len(way) == 1 else "twice", at, how, alpha))
    before = []
    got = await run_group(dut, 0, group, rng, 0.05, before=before)
    assert [n for n, _ in got] == [n & 0xFFF for n, case in enumerate(group) if case.get("visit") != 1]
    colours = [[rgb >> 16, rgb >> 8 & 255, rgb & 255, alpha] for rgb, alpha in before]
    wrong, seen = [], set()
    for n, (kind, at, *blend) in enumerate(plan):
        if not blend:
            continue
        how, alpha = blend
        d, s = colours[at], colours[at + 1]
        want = over(how, s[3] * (alpha + 1) >> 8, s[:3], d[:3]) + [d[3]]
        seen.add((kind, how))
        if colours[n] != want:
            wrong.append((n, kind, how, alpha, s, d, colours[n], want))
    for line in wrong[:5]:
        cocotb.log.error(f"{line}")
    assert not wrong, f"{len(wrong)} pixels differ"
    assert len(seen) == 12


@cocotb.test()
async def colour_and_alpha_combined(dut):
    """The vertices' colour and alpha with one texture and with two, by the specification's formulas (docs/gpu-spec.md, MAT-6 to
    MAT-8, OUT-18): each colour combine mode, each function for the second texture, either order, each alpha left out or not, in one visit
    and in two. The textures' own colours are what the pipeline gives for them alone."""
    await start(dut, 10, 0.1)
    rng = random.Random(14)
    group, plan = [], []

    def texture(q):
        nu, nv = rng.randint(0, 8), rng.randint(0, 8)
        return dict(mode=1 << 4 | rng.randrange(2) << 5 | 1 << 7, nu=nu, nv=nv, levels=1, base=0, address=64 * rng.randrange(400), q=q,
                    s=int(rng.uniform(-1.5, 2.5) * (1 << nu) * q / 4096) & 0xFFFFFFFF, t=int(rng.uniform(-1.5, 2.5) * (1 << nv) * q / 4096) & 0xFFFFFFFF,
                    level=(rng.randint(0, max(nu, nv)), 0), wrap=rng.randrange(3) | rng.randrange(3) << 2, format=rng.choice([0, 1, 2, 2]))

    def some():
        return rng.choice([0, 127, 128, 255, rng.randrange(256), rng.randrange(256)])

    white = dict(r=255, g=255, b=255, alpha=255)
    for n in range(4000):
        q = rng.choice([1 << 28, 1 << 31])
        one, two = (dict(texture(q), x=0, y=0, depth=0) for _ in range(2))
        textured = int(rng.random() < 0.9)
        own = dict(r=some(), g=some(), b=some(), alpha=some(), vertex=some(), leave=rng.randrange(4), combine=n % 6, last=n // 6 % 2, textured=textured,
                   over=rng.randrange(6), over_alpha=some(), over_leave=rng.randrange(4))
        first = dict(one, **own)
        first["mode"] = first["mode"] if textured else 0
        at = len(plan)
        group += [dict(one, **white), dict(two, **white)]
        plan += [None, None]
        ways = [("one", [first]), ("both", [dict(first, pair=two)]), ("twice", [dict(first, visit=1), dict(two, **own, visit=2)])]
        rng.shuffle(ways)
        for kind, visits in ways:
            group += visits
            plan.append((kind, at, own))
    before = []
    got = await run_group(dut, 0, group, rng, 0.05, before=before)
    assert [n for n, _ in got] == [n & 0xFFF for n, case in enumerate(group) if case.get("visit") != 1]
    colours = [[rgb >> 16, rgb >> 8 & 255, rgb & 255, alpha] for rgb, alpha in before]

    def combined(mode, t, a, c):
        weight = a + (a >> 7)
        way = [lambda t, c: t * (c + 1) >> 8, lambda t, c: t * (c + 1) >> 7, lambda t, c: t + c, lambda t, c: t + c - 128,
               lambda t, c: c + ((t - c) * weight >> 8), lambda t, c: t][mode]
        return [max(0, min(255, way(x, y))) for x, y in zip(t, c)]

    wrong, seen = [], set()
    for n, line in enumerate(plan):
        if line is None:
            continue
        kind, at, own = line
        t1, t2, c = colours[at], colours[at + 1], [own["r"], own["g"], own["b"]]

        def alpha(material, leave, texel):
            a = material if leave & 2 else material * (own["vertex"] + 1) >> 8
            return a if leave & 1 else texel * (a + 1) >> 8

        def second(d):
            return d if kind == "one" else over(own["over"], alpha(own["over_alpha"], own["over_leave"], t2[3]), t2[:3], d)

        if not own["textured"]:
            want = second(c)
        elif own["last"] and kind != "one":
            want = combined(own["combine"], second(t1[:3]), t1[3], c)
        else:
            want = second(combined(own["combine"], t1[:3], t1[3], c))
        want.append(alpha(own["alpha"], own["leave"], t1[3] if own["textured"] else 255))
        seen.add((kind, own["combine"], own["last"], own["leave"], own["over_leave"]))
        if colours[n] != want:
            wrong.append((n, kind, own, t1, t2, colours[n], want))
    for line in wrong[:5]:
        cocotb.log.error(f"{line}")
    assert not wrong, f"{len(wrong)} pixels differ"
    assert len(seen) == 3 * 6 * 2 * 4 * 4, len(seen)
    assert len(seen_persp) == 4, seen_persp


def wraps_word(wrap):
    return wrap[0] | wrap[1] << 2


def test_shade_pipe():
    build_dir = ROOT / "build" / "cocotb" / "shade_pipe"
    rtl = ROOT / "rtl"
    runner = get_runner("verilator")
    runner.build(
        sources=[ROOT / "sim" / "cocotb" / "tb_shade.sv", rtl / "shade" / "shade_pipe.sv", rtl / "shade" / "dither.sv", rtl / "shade" / "rast_persp.sv", rtl / "shade" / "rast_persp_color.sv",
                 rtl / "shade" / "rast_recip.sv", rtl / "common" / "leading_zeros.sv", rtl / "shade" / "rast_fog.sv", rtl / "shade" / "rast_queue.sv",
                 rtl / "shade" / "rast_cache.sv", rtl / "shade" / "rast_texram.sv", rtl / "shade" / "rast_bilinear.sv", rtl / "shade" / "rast_over.sv", rtl / "common" / "ram_write_or_read.sv", rtl / "common" / "delay_line.sv",
                 rtl / "common" / "ram_dual_clock.sv", rtl / "common" / "promise.sv"],
        hdl_toplevel="tb_shade",
        build_args=["-Wall", "-Wno-fatal", "--assert"],
        timescale=("1ns", "1ps"),
        build_dir=build_dir,
        always=True,
    )
    runner.test(hdl_toplevel="tb_shade", test_module="test_shade_pipe", build_dir=build_dir, test_dir=build_dir)
