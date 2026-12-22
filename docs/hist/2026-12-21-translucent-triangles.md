# Translucent triangles

2026-12-21. The user: "i think you can made more features while i wire up". The first part of
alpha, the largest functional gap in the specification: triangles that go over what is there,
with one alpha a material. In the model, in the RTL and run on the board.

## What there is

| | spec | how |
|---|---|---|
| translucent triangles | OUT-3, OUT-6 | after a tile's opaque ones, in the order of its list |
| replace, add, blend by an alpha, multiply | OUT-4, OUT-5 | material word 6: [1:0] which, [15:8] the alpha |
| 8 bits a channel until the tile is written out | OUT-15 | dithered once, at the end |
| fog on what is added or multiplied | OUT-17 | fades to black, or to white |
| opaque entries first in a tile's list | FRM-9 | `ID` now reads format 2 |

## How

Pass 2A hands the tile over as before. If the list goes on with translucent entries it then
walks those too, against the depths it has just made, and Pass 2B takes the pixels they win from a
queue once it is through with the tile's own 1,024. They are shaded like any other pixel and
meet the tile's colours at the end of the pixel pipeline.

- `tile_hsr.sv`: the second pass. The depths that triangles are tested against have moved into
  memories of their own; before, they were in the two sets that change hands with Pass 2B.
- `tile_quads.sv` (new): 512 quads in, a pixel a clock out, in order.
- `tile_blend.sv` (new): the two tiles of colours, the blender, the way out.
- `dither.sv` (new): the last two stages of the pixel pipeline, now behind the tile.

## Decisions

- **No sorting and no layers.** The other way, a tag buffer for each layer, costs at least
  1,024 clocks a layer however little is in it. The queue costs a clock a pixel drawn. The order
  is the host's, as in OpenGL and Glide.
- **The same pixel twice in a row.** From reading a colour to writing it back takes six
  clocks. A pixel whose place is still being worked on waits, in a queue in front of the
  blender, as the pipeline itself cannot stop. Whether it must wait is worked out a clock
  ahead: in one clock with the queue it was the slowest path of the design (below). Handing the new colour forward instead would
  have needed a multiplication and two sums in one clock.
- **A translucent triangle may write depth**, as an opaque one, if its material lets it. It
  costs nothing: the depths are Pass 2A's own.
- **8 bits a channel in the tile.** Two block RAMs more. Blending in 16 bits, as a Voodoo does,
  adds a dithering pattern on top of another with each layer.
- **Alpha in textures is left out**: it needs a fourth channel through the filter. The
  blender takes any alpha.

## Checks

- The 64 images of the old scenes and seeds are what they were, in the model; in the bench the
  17 old frames, with quads and set-ups. A frame takes 41 to 2,055 clocks longer, at most 0.4% (the way through
  the blender, once a tile).
- New scene `glass`, eight seeds, and once with three quarters of the memory's time taken: the
  model's image and counts. `odd` now has its translucent entries drawn, and an opaque one
  behind them that has to be passed over.
- `test_tile_blend.py`: the blender against the specification's formulas, with pixels on
  1,024, 200, nine, six and one places. `test_shade_pipe.py`: the fade to black and white.
- 28 deliberate faults: 27 stopped, two of them only by the blender's own test. One cannot show:
  letting the second pass write tags, which go into the set that is cleared next. Three were not
  stopped at first. For two, `glass` had no tile where the translucent pixels come long after
  the tile's own (now sixty hidden triangles come before one that is seen); for the third, the
  model's test of the blender allowed a step either way (now exact). After the timing work 13
  more, in what it had changed: all stopped, three of them only by the blender's own test.
- The queues' margins, by measuring and by cutting them down: the quads' queue is filled to 506
  of 512, and an assertion stops the bench when two quads more than there is room for are let
  in; the queue in front of W has 2 places to spare, the blender's is checked by its own test.
- No proof covers the new modules: `make formal` passes, but reads none of them.
- Scene files keep their versions (5 and 4): the layout is the same and word 6 was zero. Only
  `odd` had translucent entries, which were not drawn before: write it again. It cannot pass
  the PC tool's check anyway, which wants no entry passed over, and is for the bench.
- A mistake in the scene on the way: it had 701 materials, and a frame holds 256. The test now
  asks whether it fits.

## Cost

31,725 LUTs of 83,640 (30,546 before), 141 block RAMs of 208 (139 before), 90 multipliers of
156. `glass`: 929,953 clocks (89.6 a second), 1.4 pixels drawn for each on the screen; its
longest tile, under twenty layers, takes 21,618, and 27 of 300 tiles are over the budget of
5,600.

The clock, 83.33 MHz needed, over seeds 1 to 8:

| | worst | best | meet it |
|---|---|---|---|
| before (material modes) | 84.00 | 92.41 | 8 of 8 |
| three slow paths cut (`tile_attr`, `tile_setup`, `tile_load`), no blending | 82.92 | 93.61 | 7 of 8 |
| with blending, as first built | 69.66 | 83.78 | 1 of the 7 seeds looked at |
| the wait worked out a clock ahead, `room` and `fr_ready` in registers | 87.67 | 93.46 | 8 of 8 |

Cutting the three paths did not by itself raise the worst seed: other paths took their place,
and which one is worst is mostly the placement's luck.

## On the board

The placement of seed 7 (90.46 MHz), into SRAM. Link test and memory self-test pass; the
renderer's `ID` reads 0x50560002. Each scene drawn three times and the last frame read back: the model's image at
every pixel, with the model's quads and shading set-ups, no list entry passed over. First frame of each:

| scene | clocks | a second |
|---|---|---|
| `glass`, seed 1 | 951,398 | 87.6 |
| `glass`, seed 2 | 954,484 | 87.3 |
| `decals` | 651,021 | 128.0 |
| `wraps` | 543,001 | 153.5 |
| `town` | 770,188 | 108.2 |
| `looks` | 670,890 | 124.2 |
| `switches` | 748,652 | 111.3 |
| `large` | 662,974 | 125.7 |

`demo`, 600 frames there and back: 59.5 a second with the display, 7.0 ms of drawing a frame, no
frame with other counts than the model's, first and last frame the model's image.

Not run there: `odd`, so the passing over of an opaque entry behind a translucent one is checked
in simulation only.

## Left

- Alpha in textures, the alpha test, alpha at the vertices.
