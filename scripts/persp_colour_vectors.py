#!/usr/bin/env python3
"""Writes sim/ref_model/golden/persp_colour_vectors.txt: a colour channel in perspective as the sibling project's
reference model (https://github.com/sigman78/fpga3d, sim/models/raster_model.py, perspective_colour) divides it, for the C++ model here to be
held to (`pvr_ref test`). Only needed to make it again:

    python scripts/persp_colour_vectors.py VGAFPGA      # a checkout of that project

Lines (whole numbers):
    C c q channel     C, a colour times Q / 256; Q, 1 / w; the channel, 0 .. 255
"""
import random
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(sys.argv[1]) / "sim" / "models"))
import raster_model as m  # noqa: E402


def main():
    rng = random.Random(20261223)
    out = []
    for n in range(6000):
        q = max(1, rng.getrandbits(32) >> rng.choice([0, 1, 1, 2, 4, 8, 16, 24]))
        colour = rng.choice([0, 1, 254, 255, rng.uniform(0, 255), rng.uniform(0, 255), rng.uniform(0, 255), rng.uniform(255, 300), rng.uniform(-30, 0)])
        c = max(-(1 << 31), min((1 << 31) - 1, round(colour * q / 256) + rng.choice([0, 0, -1, 1])))
        out.append(("C", c, q, m.perspective_colour(c & 0xFFFFFFFF, q)))
    path = ROOT / "sim" / "ref_model" / "golden" / "persp_colour_vectors.txt"
    path.write_text("".join(" ".join(str(x) for x in line) + "\n" for line in out))
    print(f"{len(out)} lines to {path}")


if __name__ == "__main__":
    main()
