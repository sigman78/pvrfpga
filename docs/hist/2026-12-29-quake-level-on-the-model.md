# A level of Quake 2, on the reference model (2026-12-29)

Step 1 of a demo to walk through, for measuring speed, lag and what is missing. The goal behind it is the user's: this board as a graphics card for a real game, through a
substitute for the library the game draws with. Quake 2 was chosen over Quake 3: its renderer is a library of its own, a wall is one texture times a light map, which is one
pass here, and the free demo has the data. Plain Python to begin with. **On the model only; nothing of this has run on the board.**

    python sw/host/quake.py ~/games/quake2-demo/baseq2/pak0.pak --out build/view.png
    python sw/host/quake.py ~/games/quake2-demo/baseq2/pak0.pak --survey

**No pictures here.** The demo's licence allows private use, and neither showing it nor making things from it. So the program takes the path of a `pak0.pak`, the tests make a room of their own,
and what is drawn goes to `build/`, which is not in the repository.

## What there is

- **`sw/host/gl.py`**: the calls of the sibling's `gl.py`, a small part of OpenGL 1.1, on this renderer. `flush()` makes the whole frame in numpy: transform, clipping, vertices, materials, and the
  tiles' lists. What is not there raises `Missing`, a frame beyond the limits `FrameTooLarge`.
- **`sw/host/quake.py`**: the program. The level's reader (`bsp.py`) and the choice of what to draw (`View`) are copies of the sibling's, vgafpga f4b7eb2. At first they were used from
  where they lie; then the sibling's session changed them in the middle of a measurement.
- **`sw/host/refmodel.py`** and **`pvr_ref draw`**: the model in the board's place. It takes a frame that another program made, holds each tile's list to the one it makes itself, and draws.

The C++ API (`graphics-api.md`) is not used and not changed.

## What the frames take

Four directions from each place where a thing or a monster stands:

| | demo1: median | 95% | most | demo2: most | demo3: most | limit |
| --- | --- | --- | --- | --- | --- | --- |
| views | 444 | | | 644 | 724 | |
| triangles | 286 | 1,167 | 1,693 | 1,593 | 1,969 | 4,095 |
| vertices | 507 | 2,037 | 2,951 | 2,752 | 3,334 | 4,096 |
| materials | 100 | 135 | 141 | 169 | 196 | 256 |
| list entries | 1,859 | 3,953 | 5,431 | 5,096 | 5,731 | 16,384 |
| kB | 19 | 67 | 93 | 88 | 106 | |
| PC, ms | 2.0 | 2.9 | | | | |

- **None of these views is beyond a limit** (one place that is was found later: `2026-12-29-quake2-list.md`), without monsters, weapons and the like. Vertices come nearest. Counted: 0.1% of them are the same as another, since each face has its own place in the
  light maps. By position alone 45% are different. Three quarters of a frame's words are vertices.
- **Python is fast enough**: 2 ms a frame, 3 at 95%, for everything but the sending. I had expected the tile lists to be too slow in it. The first frame after the start takes 20 ms.
- **The largest frames may be too much for the link** at 60 frames a second: beside a frame of `lagoon` 53 to 70 kB get in while it is drawn, and the rest after it. How long these frames are drawn is not known yet.

## Open: the level of detail

The board's MIP level is 0.41 of a level above the logarithm (`indexed.cpp`, `MIP_CONSTANT`: 0.5 - 0.086). That rounds to the nearest level, and is right for that. With trilinear filtering it makes every
texture blurrier than OpenGL's, in every scene here, `lagoon` too. A test with a green for each level shows it. A LOD bias of -7/16 takes it back; `gl.py` has the setting (`lod_bias`), and it is
**0, as everywhere else, until the user has decided**. The price in texture blocks fetched: the start 2,596 to 3,479, the view with the most polygons 1,713 to 2,227, glass 2,916 to 3,400, a wall close by 1,219 to 1,196.

## How it was checked

- **Against the sibling's renderer**: four views, with glass and the most polygons. 0.00 to 0.09% of the pixels were clearly different (more than 24 of 255
  from every pixel around the same place), and no pixel was left without a wall. Different set-up, different gateware's model, the same picture.
- **Against rays**: a room from seven places, three ways (texture, second texture, colours): every pixel shows the place of the wall that its ray meets.
- 73 tests in `sim/cocotb/test_gl.py`. Of 37 planted faults the first tests let eight through; now three, and those change nothing that can be seen: two give the same words' meaning, and one
  shifts what is 250,000 times as far as the nearest vertex by less than a pixel.

## Next

The board over the FT232H, with the keyboard: then the drawing times and the lag are known.
