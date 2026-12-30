# What Quake 2 needs: slow, and missing

Step 3 of the demo to walk through (steps 1 and 2: `hist/2026-12-29-quake-level-on-the-model.md`, `hist/2026-12-29-quake-level-by-keyboard.md`). It is for deciding what comes next. Built since: shared corners (`hist/2026-12-29-shared-corners.md`), water and lights that move (`hist/2026-12-29-water-and-lights.md`), monsters, things and the gun as they stand at the start (`hist/2026-12-29-monsters-drawn.md`).
*Board*: measured there. *Counted*: from the game's files, on the PC or the model. *Estimate*: arithmetic. 2026-12-29.

## In short

- **The board is fast enough** for the levels: 6.9 ms of drawing in the middle and 9.4 at most with the game's own filter (`--bench`), of 16.8. (With trilinear filtering 8.1 and 11.7, and 15.2 at most in a flight.)
- **No drawing function of the game is missing in the gateware.** What is missing is in `gl.py`, or is a limit.
- **The first wall is the number of vertices**, 4,096 a frame. One level went beyond it by itself in one place, until faces shared their corners: 3,508 at most then, and 3,742 with water that moves. With monsters all three do, in about one view of 100 before a shot is fired; without the monsters behind walls, 8 of 89,824 frames. The most that one view needs then: 5,026 vertices and 4,069 triangles. **Since 2026-12-30 such a frame is cut into batches of tiles** and drawn, with all its models, on the board too: the fullest view of `demo1` 25 times a second, `build/batches2/top_ulx3s.bit` (`hist/2026-12-30-batches-of-tiles.md`).

## Limits

| | The level alone, most found | With monsters, things and the gun: 95% | most | Limit |
| --- | --- | --- | --- | --- |
| **vertices** | **4,371**; with shared corners 3,508, and with moving water 3,742 | 2,675 to 3,371 | **6,361** on foot, 6,522 flying | 4,096 |
| triangles | 2,527 | 2,076 to 2,726 | 5,146 on foot, 5,243 flying | 4,095 |
| materials | 202 | 122 to 159 | 185 | 256 |
| list entries | 6,789 | 5,487 to 6,170 | 9,393 | 16,384 |

*Counted*, all of it (`hist/2026-12-29-monsters-counted.md`), and before 2026-12-30 with walls in `demo2` and `demo3` that are only there in the games of many: views there have up to 318 vertices less now (`hist/2026-12-30-walking-and-doors.md`). The largest numbers are `demo1`'s, which has none, and stand. The level: 190,000 views, the best of them followed uphill, so there may be a little more still. The place is in `demo1` at about 110 515 13, looking to 130 degrees: **the picture stood still there**, and is drawn since faces share corners.

The other columns are real frames with the game's models where the level's file puts them, on medium and hard; triangles turned away left out by the PC. **0.5 to 1.2% of the views are beyond the vertices**, mostly where the level is full by itself. In play monsters come together, the dead stay, and an explosion is some 880 vertices: with three
soldiers and one explosion more it is 7 to 13% of the views, *estimate*. Not in it: pictures on the screen (numbers, crosshair), which take a material each.

What helps:

| | Vertices | Where | Bitstream |
| --- | --- | --- | --- |
| **Faces of one flat surface share their corners: done.** Their light maps lie together where they agree (`hist/2026-12-29-shared-corners.md`) | the level's down by 16 to 17%, and by 24 to 27% if they are joined where they do not agree too (*counted*, whole frames). | PC | no |
| Triangles turned away left out (counted in the table above already) | a model's down by about a third, its triangles by half; without it 4 to 6% of the views on hard are beyond | PC | no |
| **Models behind walls left out: done.** 48 straight lines from the near plane to points all over it | about 60% of the models sent. One of 10,941 random views is beyond then, but the fullest places still, with up to 4,873 on foot and 5,253 flying (and 4,002 and 4,256 triangles); in a fight 2 to 5% of the views (*estimate*). As built: 8 of 89,824 frames, *counted*. 1.2 ms of the PC in the middle, 2.6 to 3.7 at 95% | PC | no |
| Things behind a shut door left out, as the game does | in one of the three fullest places more than half of the things' vertices, in the others a tenth and none; and what of the level is there | PC | no |
| **6,144 vertices** | enough for all that was counted, and for the fight in all random views, if models behind walls are left out; not for a fight at the fullest place of `demo1` (about 6,400, *estimate*) | frame format, 30 of the 40 block RAMs that are free, *estimate*. As many triangles as well: 43, do not fit as they are laid out | yes |
| 8,192 vertices | more than needed | 56 block RAMs: do not fit | yes |
| **Two frames for one picture: done**, each for a run of the tiles, so that no depth has to outlast a frame (`hist/2026-12-30-batches-of-tiles.md`) | any | PC and gateware | yes, on the board since 2026-12-30 |

## Slow

| | Now | Why | What closes it | Bitstream |
| --- | --- | --- | --- | --- |
| Frames a second, one at a time | 55 with the game's filter, 50 to 52 with trilinear, *board* | PC, link and board take turns: with trilinear 0.8 + 1.9 + 2.5 + 9.1 ms of a middle frame of 19. The rest, 4 to 5 ms, is asking whether it is done (about 1 ms an answer, two or more) and waiting for the screen | the device swaps by itself (CTL-5): about 2 ms, *estimate* | yes |
| Lag, overlapped | 49 ms at 59.6 a second before the sending thread, 33 at 59.4 with it, *board* | the next frame was begun as early as possible, and then waited | begun later, by what the last ones took (`LiveBoard.begin`, `hist/2026-12-30-sending-thread.md`) | done, on the board; no new one |
| Data | 37 kB in the middle, 108.5 at most, *board*. With monsters 90 to 112 at 95% and 207 at the fullest place, *counted* | three quarters are vertices of 24 bytes | shared corners, done: 11 to 14% less at 95%, *counted*; no colour and alpha where a light map does it (4 of the 24 bytes) | the second one |
| A texture changed in every frame | the whole cache is forgotten (TEX-21) | | nothing needed: the cache has 512 blocks, so at most about half a millisecond, *estimate* | no |

## Missing from the picture

Against the source of the game's own renderer (`ref_gl`, published by id Software), its calls of OpenGL one by one.

| In the game | The board | `gl.py`, `quake.py` |
| --- | --- | --- |
| Monsters, things, the gun: triangles with a skin, a colour at each vertex, a pose between two | has it | **done**, as they stand at the start (`md2.py`, `things.py`). Walking, shooting and dying are the game's logic |
| Skins of 308 x 194 and the like | powers of two (TEX-25) | made smaller, as the game itself does |
| The gun in front of walls (`glDepthRange`) | has it | **done** (`depth_range`, `--gun`): depth scaled on the PC. By default a crosshair, 137 vertices less |
| Particles | as triangles, their alpha at the vertices | as for monsters; 3 vertices each |
| Pictures with holes: numbers, crosshair, sprites (`glAlphaFunc`) | has it (TEX-2, DEP-10) | textures with alpha, the alpha test |
| Red when hit, blue under water: a translucent sheet over all | has it | has it |
| Lights that flicker, flashes of shots: parts of the light maps anew (`glTexSubImage2D`) | has it: memory is written | **patterns and timers done** (`animated.py`): 3.3 kB in the middle when something changes, 9.5 at most, *counted*. Flashes of shots: not yet, but the way to write a part is there (`tex_sub_image_2d`). In `demo1` 154 faces flicker by a pattern (styles 4 and 6), and 272 have lamps on timers that flash for 0.1 s every 3 to 7 s (`func_timer`, `trigger_relay`). In `demo2` and `demo3` lamps also wait for doors, buttons, monsters: that is the game's logic |
| Water that moves, belts that run | has it | **water done** (`animated.py`): texture coordinates each frame, water in pieces of 64 units. *Counted*: near water 26 to 55 vertices more in the middle, 355 at most; the fullest view of `demo1` 3,742. No belts in the three levels |
| Doors and lifts that move | has it | **doors and buttons done** (`player.py`, `View.follow`): their corners are moved on the PC, no matrix and no draw call more. Lifts, trains and doors that swing: not yet (`hist/2026-12-30-walking-and-doors.md`) |
| What is behind closed doors left out | | not there; the sibling counted 3% |
| Sky in front of what is behind it | has it | a sky face hides nothing: in 13 of 900 views of the sibling's something showed that should be sky |

Needed for nothing by default: `GL_GEQUAL` (only with `gl_ztrick`, which is off), points (an extension; else triangles), paletted textures (an extension), reading the screen (for screenshots).

**The filter:** the game's default is `GL_LINEAR_MIPMAP_NEAREST`, one MIP level and not two. For that the board's LOD is right (`texture-sharpness.md`). The demo is drawn so now: 55 frames a second, one at a time, and not 51.

## What I would do next

**The pace** (begin later) is built with the sending thread. The monsters are on the board: overlapped they cost no frames, one at a time up to 5 a second. **6,144 vertices I would leave for now** (open: the user's to decide): with everybody standing still 8 of 89,824 frames are too large (`hist/2026-12-29-monsters-drawn.md`). It is a new frame format and a fuller chip, and should wait for monsters that move and shoot, or for frames that were played. If it comes to that, batches of tiles first (`goal-10k-tri.md`, 24; recommended since 2026-12-30): no block RAM, the format as it is, and no limit for the frame. Or the smaller frame (29 to 31): since both passes share one copy of positions and triangles (`hist/2026-12-29-one-copy.md`), 6,144 vertices and as many triangles would take about as many block RAMs as 4,096 did, on paper, and fewer bytes on the link.
