#!/usr/bin/env python3
"""Writes sim/ref_model/golden/pixel_vectors.txt: what the sibling
project's reference model (https://github.com/sigman78/fpga3d, sim/models/raster_model.py) makes of a
pixel's numbers, for the C++ model here to be held to (`pvr_ref test`).

The per-pixel arithmetic of Pass 2B is that project's, word for word:
perspective division, choice of MIP level, where a texel is in the memory,
the filter, fog, dithering. Its hardware units are proven and run on the
board, and are used here as they are; so the model here must not drift
from them. The file is committed; this script is only needed to make
it again:

    python scripts/pixel_vectors.py             # from sim/models/raster_model.py, the part of it that is kept here
    python scripts/pixel_vectors.py VGAFPGA      # from a checkout of that project

Lines (whole numbers):
    E word r g b                          expand565
    D r g b x y dither word               to565
    F table depth weight                  fog_weight, table as fog_table() below
    P s t q u v                           perspective
    L q base last own next frac level     mip_levels and mip_level
    T nu nv levels level filter u v r g b the texture's colour at u, v
    X mode nu nv levels base table fog_colour x y depth r g b s t q word address
                                          a whole pixel: the word written. `mode` is that
                                          model's (shading and perspective always on, no
                                          depth test); r, g, b are 0 .. 255; `address` is
                                          the texture's, for this case
The texture memory holds memory_word(address) everywhere; the texture is at
TEX_BASE.
"""
import random
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sibling = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT
sys.path.insert(0, str(sibling / "sim" / "models"))
import raster_model as m  # noqa: E402

TEX_BASE = 0x4C0


def memory_word(addr):
    return ((addr * 0x9E37 + 0x1234) ^ (addr >> 5)) & 0xFFFF


FOG_COLOURS = [0x0000, 0xFFFF, 0x9D58, 0xF81F, 0x2DEB]


def fog_table(k):
    return [[0, 255, 4 * i, (i * i) & 255, (i * 73 + 19) & 255][k] for i in range(64)]


class Memory:
    def __init__(self):
        self.written = {}

    def __getitem__(self, addr):
        return memory_word(addr)

    def __setitem__(self, addr, word):
        self.written[addr] = word


def main():
    rng = random.Random(20261220)
    out = []
    for word in [0, 0xFFFF, 0x8410, 0xF800, 0x07E0, 0x001F] + [rng.getrandbits(16) for _ in range(40)]:
        out.append(("E", word, *m.expand565(word)))
    for _ in range(600):
        r, g, b = (rng.choice([0, 255, 248, 7, rng.randrange(256)]) for _ in range(3))
        x, y, dither = rng.randrange(640), rng.randrange(480), rng.randrange(2)
        out.append(("D", r, g, b, x, y, dither, m.to565(r, g, b, x, y, bool(dither))))
    for k in range(5):
        table = fog_table(k)
        for depth in [0, 1, 1023, 1024, 1025, 64511, 64512, 65535] + [rng.randrange(65536) for _ in range(120)]:
            out.append(("F", k, depth, m.fog_weight(table, depth)))
    for n in range(1500):
        kind = n % 5
        if kind == 0:      # no perspective: Q a power of two
            q = 1 << rng.randrange(32)
        elif kind == 1:    # as the host makes it: large
            q = rng.randrange(1 << 19, 1 << 32)
        elif kind == 2:
            q = rng.getrandbits(rng.randrange(1, 33))
        elif kind == 3:
            q = rng.choice([0, 1, 2, 3, 0xFFFFFFFF, 0x80000000, 0x7FFFFFFF, 0x8000FFFF, 0xFFFF0000])
        else:
            q = rng.getrandbits(32)
        s, t = (rng.getrandbits(32) if rng.random() < 0.5 else rng.randrange(-(1 << 20), 1 << 20) & m.M32 for _ in range(2))
        out.append(("P", s, t, q, *m.perspective(s, t, q)))
        base, last = rng.choice([0x8000, 0, 0x7FFF, rng.getrandbits(16), (rng.randrange(-700, 100)) & 0xFFFF]), rng.randrange(9)
        out.append(("L", q, base, last, *m.mip_levels(q, base, last), m.mip_level(q, base, last)))
    model = m.RasterModel(Memory())
    model.write(m.TEX_BASE, TEX_BASE)
    for _ in range(2500):
        nu, nv, levels = rng.randrange(9), rng.randrange(9), rng.randrange(2)
        level = rng.randrange(max(nu, nv) + 1) if levels else 0
        filt = rng.randrange(2)
        u, v = (rng.choice([0, 7, 8, 9, 4095, 4088, rng.randrange(4096)]) for _ in range(2))
        model.write(m.TEX_SIZE, nu | nv << 4 | (m.TEX_LEVELS if levels else 0))
        model.mode = m.MODE_FILTER if filt else 0
        out.append(("T", nu, nv, levels, level, filt, u, v, *model.texel(u, v, level)))
    mem = Memory()
    model = m.RasterModel(mem)
    model.write(m.TEX_BASE, TEX_BASE)
    model.write(m.DST_BASE, 0x800000)
    model.write(m.DST_SIZE, 640 | 480 << 16)
    for _ in range(4000):
        mode = m.MODE_SHADE | m.MODE_PERSP | (m.MODE_TEXTURE if rng.random() < 0.8 else 0)
        for bit in (m.MODE_DITHER, m.MODE_FILTER, m.MODE_MIP, m.MODE_FOG, m.MODE_TRILINEAR):
            mode |= bit if rng.random() < 0.6 else 0
        nu, nv, levels = rng.randrange(9), rng.randrange(9), int(rng.random() < 0.7)
        base = rng.randrange(-700, 100) & 0xFFFF
        k = rng.randrange(5)
        fog_colour = FOG_COLOURS[k]      # one for each table: they are the frame's, not the pixel's
        x, y, depth = rng.randrange(640), rng.randrange(480), rng.randrange(65536)
        r, g, b = (rng.choice([0, 255, rng.randrange(256)]) for _ in range(3))
        q = rng.randrange(1 << 19, 1 << 32)
        s, t = (rng.randrange(-(1 << 30), 1 << 30) & m.M32 for _ in range(2))
        address = rng.choice([TEX_BASE, TEX_BASE + 64, 0x15540, 0x30000])
        model.write(m.TEX_BASE, address)
        model.write(m.MODE, mode)
        model.write(m.TEX_SIZE, nu | nv << 4 | (m.TEX_LEVELS if levels else 0))
        model.write(m.FOG_COLOR, fog_colour)
        for i, amount in enumerate(fog_table(k)):
            model.write(m.FOG_TABLE, i << 8 | amount)
        model.params[m.P_LOD] = base
        mem.written.clear()
        here = [depth << 16 | rng.getrandbits(16)] + [c << 16 | rng.getrandbits(16) for c in (r, g, b)] + [s, t, q]
        model._pixel(x, y, here, True, bool(mode & m.MODE_TEXTURE))
        (word,) = mem.written.values()
        out.append(("X", mode, nu, nv, levels, base, k, fog_colour, x, y, depth, r, g, b, s, t, q, word, address))
    path = ROOT / "sim" / "ref_model" / "golden" / "pixel_vectors.txt"
    path.write_text("".join(" ".join(str(x) for x in line) + "\n" for line in out))
    print(f"{len(out)} lines to {path}")


if __name__ == "__main__":
    main()
