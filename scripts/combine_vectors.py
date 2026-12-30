#!/usr/bin/env python3
"""Writes sim/ref_model/golden/combine_vectors.txt: how the sibling
project's reference model (https://github.com/sigman78/fpga3d, sim/models/raster_model.py) mixes two
textures, the vertex colour and the alphas, for the C++ model here to be held
to (`pvr_ref test`). A file of its own beside pixel_vectors.txt: that one was
made from an older state of the same model. Only needed to make it again:

    python scripts/combine_vectors.py VGAFPGA      # a checkout of that project

Lines (whole numbers):
    V two mode first second r g b vertex constant leave   red green blue alpha
        two       -1 one texture; else that model's combine mode of the two (0
                  modulate, 1 modulate 2x, 2 add, 3 add signed, 4 mixed by the
                  vertices' alpha, 5 by the second texture's)
        mode      its colour combine mode (0 .. 4)
        first, second   texels, ARGB4444
        r g b vertex    the vertices' colour and alpha at the pixel
        constant  the constant alpha
        leave     1: the texture's alpha is left out of the pixel's, 2: the vertices'
Its order: the two textures, then the vertices' colour.
"""
import random
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(sys.argv[1]) / "sim" / "models"))
import raster_model as m  # noqa: E402


def main():
    rng = random.Random(20261222)
    out = []
    for n in range(12000):
        two, mode, leave = n % 7 - 1, n // 7 % 5, n // 35 % 4
        words = [rng.choice([0xFFFF, 0x0000, 0xF000, 0x0FFF]) if rng.random() < 0.1 else rng.getrandbits(16) for _ in range(2)]
        first, second = ([17 * (w >> s & 15) for s in (8, 4, 0, 12)] for w in words)
        own, (vertex, constant) = [rng.choice([0, 127, 128, 255, rng.randrange(256), rng.randrange(256)]) for _ in range(3)], (
            rng.choice([0, 127, 128, 255, rng.randrange(256), rng.randrange(256)]) for _ in range(2))
        texel = first if two < 0 else m.two_as_one(first, second, vertex, two)
        colour = m.lit(texel, own, mode)
        # RasterModel._pixel's few lines for the alpha
        alpha = constant if leave & 2 else (constant * (vertex + 1)) >> 8
        if not leave & 1:
            alpha = (alpha * (texel[3] + 1)) >> 8
        out.append(("V", two, mode, *words, *own, vertex, constant, leave, *colour, alpha))
    path = ROOT / "sim" / "ref_model" / "golden" / "combine_vectors.txt"
    path.write_text("".join(" ".join(str(x) for x in line) + "\n" for line in out))
    print(f"{len(out)} lines to {path}")


if __name__ == "__main__":
    main()
