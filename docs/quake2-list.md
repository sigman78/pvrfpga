# What Quake 2 needs: slow, and missing

Step 3 of the demo to walk through (steps 1 and 2: `hist/2026-12-29-quake-level-on-the-model.md`, `hist/2026-12-29-quake-level-by-keyboard.md`). It is for deciding what comes next. Built since: shared corners (`hist/2026-12-29-shared-corners.md`), water and lights that move (`hist/2026-12-29-water-and-lights.md`).
*Board*: measured there. *Counted*: from the game's files, on the PC or the model. *Estimate*: arithmetic. 2026-12-29.

## In short

- **The board is fast enough** for the levels: 6.9 ms of drawing in the middle and 9.4 at most with the game's own filter (`--bench`), of 16.8. (With trilinear filtering 8.1 and 11.7, and 15.2 at most in a flight.)
- **No drawing function of the game is missing in the gateware.** What is missing is in `gl.py`, or is a limit.
- **The first wall is the number of vertices**, 4,096 a frame. One level went beyond it by itself in one place, until faces shared their corners: 3,508 at most then, and 3,742 with water that moves. With monsters all three do.

## Limits

| | The level alone, most found | With monsters, things and the gun: 95% | most | Limit |
| --- | --- | --- | --- | --- |
| **vertices** | **4,371**; with shared corners 3,508, and with moving water 3,742 | 3,390 to 4,150 | 7,079 | 4,096 |
| triangles | 2,527 | 2,490 to 3,120 | 5,315 | 4,095 |
| materials | 202 | 138 to 168 | 213 | 256 |
| list entries | 6,789 | not counted | | 16,384 |

*Counted.* The level: 190,000 views, the best of them followed uphill, so there may be a little more still. The place is in `demo1` at about 110 515 13, looking to 130 degrees: **the picture stood still there**, and is drawn since faces share corners. Before this I had written that no view is beyond a limit;
the 55,000 random views of that had missed it.

The other columns are an *estimate*: every thing where the level's file puts it, in its first pose, if the level's table says that its place can be seen; triangles turned away left out by the PC. In play the monsters move and
come together. The views are from where things are, so rather full ones. 1.7 to 5.4% of them are beyond the vertices. Without leaving out what is turned away it is 6 to 13%. Not in it: particles (an explosion is up to 256 triangles
with 768 vertices), pictures on the screen (numbers, crosshair), which take a material each.

What helps:

| | Vertices | Where | Bitstream |
| --- | --- | --- | --- |
| **Faces of one flat surface share their corners: done.** Their light maps lie together where they agree (`hist/2026-12-29-shared-corners.md`) | the level's down by 16 to 17%, and by 24 to 27% if they are joined where they do not agree too (*counted*, whole frames). With monsters 0.5 to 2.6% of the views were still beyond with the second (*estimate*), so somewhat more with the first | PC | no |
| Triangles turned away left out (counted in the table above already) | a model's down by about 40%, its triangles by half | PC | no |
| A vertex index of 13 bits | 8,192 | frame format, block RAM | yes |
| Two frames for one picture | any | the depths would have to outlast a frame: they are in the tile only (OUT-12) | no way today |

## Slow

| | Now | Why | What closes it | Bitstream |
| --- | --- | --- | --- | --- |
| Frames a second, one at a time | 55 with the game's filter, 50 to 52 with trilinear, *board* | PC, link and board take turns: with trilinear 0.8 + 1.9 + 2.5 + 9.1 ms of a middle frame of 19. The rest, 4 to 5 ms, is asking whether it is done (about 1 ms an answer, two or more) and waiting for the screen | the device swaps by itself (CTL-5): about 2 ms, *estimate* | yes |
| Lag, overlapped | 49 ms at 59.6 a second, *board* | the next frame is begun as early as possible, and then waits | begin it later, by what the last ones took: about 25 to 30 ms at 60 a second, *estimate* | no |
| Data | 37 kB in the middle, 108.5 at most, *board*. With monsters about 100 to 125 at 95%, *estimate* | three quarters are vertices of 24 bytes | shared corners, done: 11 to 14% less at 95%, *counted*; no colour and alpha where a light map does it (4 of the 24 bytes) | the second one |
| A texture changed in every frame | the whole cache is forgotten (TEX-21) | | nothing needed: the cache has 512 blocks, so at most about half a millisecond, *estimate* | no |

## Missing from the picture

Against the source of the game's own renderer (`ref_gl`, published by id Software), its calls of OpenGL one by one.

| In the game | The board | `gl.py`, `quake.py` |
| --- | --- | --- |
| Monsters, things, the gun: triangles with a skin, a colour at each vertex, a pose between two | has it | the reader of the models and their poses |
| Skins of 308 x 194 and the like | powers of two (TEX-25) | made smaller, as the game itself does |
| The gun in front of walls (`glDepthRange`) | has it | depth scaled on the PC |
| Particles | as triangles, their alpha at the vertices | as for monsters; 3 vertices each |
| Pictures with holes: numbers, crosshair, sprites (`glAlphaFunc`) | has it (TEX-2, DEP-10) | textures with alpha, the alpha test |
| Red when hit, blue under water: a translucent sheet over all | has it | has it |
| Lights that flicker, flashes of shots: parts of the light maps anew (`glTexSubImage2D`) | has it: memory is written | **patterns and timers done** (`animated.py`): 3.3 kB in the middle when something changes, 9.5 at most, *counted*. Flashes of shots: not yet, but the way to write a part is there (`tex_sub_image_2d`). In `demo1` 154 faces flicker by a pattern (styles 4 and 6), and 272 have lamps on timers that flash for 0.1 s every 3 to 7 s (`func_timer`, `trigger_relay`). In `demo2` and `demo3` lamps also wait for doors, buttons, monsters: that is the game's logic |
| Water that moves, belts that run | has it | **water done** (`animated.py`): texture coordinates each frame, water in pieces of 64 units. *Counted*: near water 26 to 55 vertices more in the middle, 355 at most; the fullest view of `demo1` 3,742. No belts in the three levels |
| Doors and lifts that move | has it | a matrix for each |
| What is behind closed doors left out | | not there; the sibling counted 3% |
| Sky in front of what is behind it | has it | a sky face hides nothing: in 13 of 900 views of the sibling's something showed that should be sky |

Needed for nothing by default: `GL_GEQUAL` (only with `gl_ztrick`, which is off), points (an extension; else triangles), paletted textures (an extension), reading the screen (for screenshots).

**The filter:** the game's default is `GL_LINEAR_MIPMAP_NEAREST`, one MIP level and not two. For that the board's LOD is right (`texture-sharpness.md`). The demo is drawn so now: 55 frames a second, one at a time, and not 51.

## What I would do next

Shared corners are done, and water and lights that move. Next **monsters and the gun**: they are what makes a walk a game's frame, and whether
4,096 vertices are enough should be known before the gateware is touched. The pace (begin later) after that or in between; it changes nothing else.
