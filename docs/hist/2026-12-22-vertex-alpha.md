# Vertex alpha and colour combine modes (frame format 9)

2026-12-22, branch `dual-texturing`. The user: alpha at the vertex next, with what the sibling can do in mixing the vertex colour and alpha with textures. Its design is
[vgafpga's `docs/vertex-alpha.md`](https://github.com/sigman78/fpga3d/blob/main/docs/vertex-alpha.md) (ATT-06, TEX-26, TEX-37). What was built is in `../gpu-spec.md`: OUT-18, MAT-6, MAT-7, MAT-8; the bits in `sim/ref_model/indexed.hpp`.

**What there is of the sibling's, and where**

| vgafpga | here |
| --- | --- |
| vertex alpha, a factor beside the constant alpha and the texture's | the same (OUT-18). It was planned here in place of the material's; as a factor it needs no bit to turn it on, 255 changes nothing |
| `RAST_COMBINE`: modulate, modulate 2x, add, add signed, decal | MAT-6, per material, the same sums; and the texture alone, which was planned as a "white" bit |
| the texture's, the vertices' alpha left out | MAT-7, two bits. In a second material they do the same to the weight of its texture |
| two textures mixed by the vertices' alpha, by the second texture's | function 2 of the second material with the one or the other left out; with none left out by both |
| first the two textures, then the vertex colour | MAT-8, a bit. Here the vertex colour went into the first texture only: right for a glow, wrong for sand on lit grass |

**Not the same.** The pixel's alpha is a product of three; ours starts from the material's and the vertices', then the texel's as before, so that old frames stay as they are. The sibling
rounds the last product the other way round: a step apart in 985 of 12,000 cases, never more. Not in this step: colour and alpha in perspective (its ATT-07, our SHD-3), so a mix by the vertex alpha
moves over large triangles seen at an angle; premultiplied alpha (its BLD-16).

**The RTL**

- `tile_load`: the alpha stands in the 8 bits that were kept free for it, 2 block RAMs more. Vertices of 9 words get 255.
- `tile_attr`: one plane more through the same stages, behind the last that the triangle has: a clock, and none if all three alphas are 255 or a LOD is worked out.
- `tile_shade`: a ninth plane, 4 multipliers.
- `shade_pipe`: two `rast_over` in a row, each a choice, a product and a sum. The first has the first texture and, by the order bit, the vertex colour or the second texture; the second has the third of them.
  So the order costs two choices and no multiplier. The modulate that was a stage of its own is gone into the first. The alphas are multiplied beside it: material by vertices while the pixel waits for the division, then by the texels'. Three stages more.
- On two visits what is kept of the first is the texture's colour, not the lit one, and the second visit goes on as if both had been looked up at once.

**Checks**

- 12,000 pixels against the sibling's model (`golden/combine_vectors.txt`, `scripts/combine_vectors.py`; its commit 81fc24e): colours the same, all modes of both kinds.
- 90 images of the scenes there were: the model's before and after are the same.
- New scenes: `combines`, 96 squares with every combination, from seed 5 on with translucent triangles over them; without the order bit the same as a second pass at every pixel. `fades`: what it is for.
- `test_shade_pipe`: 4,000 pixels by the specification's formulas, each with one texture, with two in one visit and in two.
- 58 frames the model's images and set-up records. The old ones take 0.05% more clocks, 0.22% at most.
- 26 deliberate faults, all stopped (one, new triangles on the way not counted, by `fine` alone). At first 2 were not: no triangle of `combines` with an alpha had the other winding, and none had a second texture without a first. The scene has both now.

**Clock.** As first written 11 of 16 seeds met 83.33 MHz (79.88 the worst). Two paths, neither of them in what is new:

- `tile_shade`, whether X's triangle is new and, in the same clock, its record's bit among 32 cleared: 10 cells, spread out by a wider record. The bit is cleared from Y's registers now,
  and `span` counts there: a clock later, which nobody sees, as W does not look at a pixel before the clock after. The bound of 16 new triangles on the way still holds, with nothing to spare (it was 15): counting later still would break it.
- The chip's reset on its way to the host's bridge, in a corner: 8.7 ns of wire. It was among the slow ones before. The host port has a reset of its own now, two clocks behind.

With both: 16 of 16, 87.77 / 91.47 / 93.80 MHz (worst / middle / best; before this step 84.31 / 88.87 / 92.06), the default seed 6 91.37. 166 block RAMs (164), 111 multipliers (105), 26,106 LUT4 (25,488),
33,441 registers (32,282). Slowest now: the fog's amount and the product of the second texture's weight, each a multiplier behind or before logic.

**On the board** (seed 6, 83.33 MHz): 70 of 70 scenes the model's image at every pixel, the 63 of before and 7 of the new ones, and no display line late in any of them. `halls`, medians of 15 frames,
3 views each of 4 kinds: within 0.3% of frame format 8.
