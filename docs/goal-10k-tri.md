# Performance: where the time goes, and what comes next

The running record of the performance discussion: the target, what limits a frame now, the ideas by number, what is decided. The first ten days,
with every table, estimate and correction, are in `hist/2026-12-30-performance-record.md`; the numbers of the ideas are the same.

*Measured* is on the board or in simulation (`tb_render`), as said; *counted* is by the reference model or a program;
an *estimate* is arithmetic. Update this file whenever performance ideas come up.

## Target

**8,000 triangles a frame at 30 to 40 frames a second** (the user, 2026-12-30). Just met: a whole level of Quake 2 in view, 7,700 to 8,100
triangles, is 30.5 to 32.5 frames a second on the board. The file's name is the first target, 10,000 triangles.

## Where the time goes now

On the board over the FT232H, 2026-12-30, ms a frame. The three go on at the same time, so a frame takes as long as the longest.

| | Triangles | PC makes it | Link | Board draws | Frames a second |
| --- | --- | --- | --- | --- | --- |
| Quake 2, the level's start, turning | 942 in the first view | 6.0 | 4.8 | 11.5 | 59.4, the screen's rate |
| Quake 2, the fullest view of `demo1` | 4,017 | 15.4 | **20.6** | 14.8 | 48.5 |
| Quake 2, all of `demo1` in view | 8,082 | 23.4 | **32.2** | 14.5 | 31.0 |
| `lagoon`, 600 frames | 1,015 | 2.0 | 6.7 | 14.2, at most 15.8 | 59.5, the screen's rate |

- **The link is the limit in every large frame.** It carries 14.7 MB/s to an idle board and about 9 beside a drawing, since the PC is last at the memory.
- **The floor of a frame is 4.6 ms**: 307,200 pixels written to the framebuffer, about 6 with the display reading (simulation: 6.1). Whatever the triangles.
- **Then pixels**: a pixel is one clock of shading, two with trilinear filtering and a second texture; a translucent or cut-out pixel is one more each.
- **Geometry** is 41 clocks a triangle in each tile for the hidden surfaces and 44 to 70 for the shading, both ahead of the pixels. It shows only where triangles are small and many.
- **Loading** a full frame takes about 0.6 to 0.8 ms, three batches 2.5.

A gain in shading has to be judged with the display's load (`tb_render -load 1`): what is 22% without can be 12% with it. On the board medians of 16 frames
differ by up to 3% between two loads of the same bitstream.

## Ideas that are open

In the order in which I would take them.

| # | Idea | What it buys | What it costs | State |
|---|---|---|---|---|
| 38 | **A better place at the memory for the PC** while the board draws: a turn now and then, or before the renderer's passes as long as those have work in hand | sending 165 kB takes 18.5 ms beside a drawing and 11.2 without (*measured*). At the full rate the fullest view would be at some 60 a second, all of a level at 40 (*estimate*) | a change in `mem_arbiter`, no block RAM; the drawing gets longer, by how much is to be simulated. The display stays first | the first to try |
| 29 | A smaller vertex. **a, 10 words, nothing lost:** the second pair of coordinates, or colour and alpha, in the same 40 bits. **b, 8 words, rounded** | with 30 and 31, 23% (a) or 33% (b) fewer bytes, *counted* over 750 views; 6 or 14 block RAMs fewer | a vertex that has both takes two places; b: up to 12 products a triangle more. A new frame format | after 38 |
| 30 | Indices as distances from the vertex that came last, a byte each, three for a far one; in places of the store if the PC picks them (40); the material once for a run of triangles | 3 bytes a triangle and not 6; no longer tied to 4,096 vertices | a counter and a subtraction in `tile_load` | with 29, one new format |
| 31 | A tile's list as steps from one entry to the next | 8 block RAMs and not 13, a third fewer bytes | an adder where Pass 2A reads the list; 20% more places used | with 29 |
| 35 | Long and short vertices in one frame | 35 to 50% of the vertices would do with 6 words and not 9: 10 to 32 kB of a large frame (*counted*) | how many are short, in the header | with 29. Built between batches: one without long vertices has 6 words each |
| 36 | The light map page in the triangle and not in the material | `demo3`, all in view: 118 materials and not 249 | one look-up more in `tile_attr` | only with a new format; 256 a frame are plenty for now (the user, 2026-12-30) |
| 40 | **A store in block RAM that is filled while the frame is drawn, the PC picks the places** (from the user's wish to give the PC more of the work): `flexible-render-buf.md`, with the format | a quarter fewer bytes with 29a, 30 and 31 in it, about 43 block RAMs fewer, 0.3 to 1.7 ms less on the board (*counted* and *estimate*) | a new frame format, a new loader, picking on the PC in C++ | proposed, 2026-12-30; whether and when is the user's to decide |
| 42 | The board begins with a frame while its last tiles are still on the link | the picture is there sooner, by up to the time on the link; no more frames a second | a register that says how far the words are there | only with 40 |
| 41 | A vertex without a texture in 5 words, position and colour | 8 bytes of 18 for each | a layout more in 40's format | not counted |
| 39 | A gather unit (the user's, 2026-12-30): the frame stays in the SDRAM, each tile's things are fetched from there ahead of the passes | block RAM, no limit a frame | each vertex is read 1.6 to 2.7 times, and a jump to another row costs 8 clocks (*counted*, `flexible-render-buf.md`, "The ways that were compared") | 40 gives the same without it |
| 25 | A queue of draw commands on the board, 4 to 8 deep, "show it when done" among them (CTL-5) | no answer to wait for between batches or frames, about 1 ms each | some 300 LUTs (*estimate*) | worth less since 37 |
| 27 | Triangles that touch no pixel's centre left out by the PC, and their vertices | 57 to 110 vertices of the fullest frames (*counted*) | some lines in `gl.py` | PC only |
| 16 | Geometry set-up faster than a triangle every 46 clocks | a quarter of `mesh`, where triangles are small | multipliers no longer shared, or edges kept for the next tile | not needed for the target; with large triangles over one another it is as long as the link, 21 to 25 ms (*estimate*, made scenes) |
| 17 | Shading set-up that overlaps triangles | 6% in `town`, 20% in `mesh`, a third in `fine` (*measured*, 2026-12-21) | what a triangle holds, kept once a stage group | not needed for the target |
| 23 | 32 shading set-ups kept, not 16 | 7.5% in the fine corridor, under 1% elsewhere (*measured*) | 26 block RAMs | tried in a copy |
| 10 | The rest of the walk: a row's first and last quad from the edges; nearest first within a tile; a block's exact farthest depth | nearest first: `large` 19% to 8% of the first walk's quads (*counted*). Only `large` waits for Pass 2A | `sim/ref_model/walk.hpp` counts all three | open since the blocks are built |
| 21 | A second MIP level of weight 1/16 or 15/16 taken as 0 or 1 | not counted | changes the picture a little | idea only |
| 26 | The next batch copied into block RAM while this one is drawn | about 1.1 ms a full frame (*estimate*) | the frame's memories in two halves; in the way of 28 | only if the loading counts |
| 15 | Vertex attributes in the SDRAM behind a cache | 34 block RAMs, and more vertices a batch | reads come back to the SDRAM; it hits half at best (*counted*) | only for larger batches |
| 33 | Tile lists read from the SDRAM as they are needed | 12 block RAMs, no limit on entries | a row change a tile, 14,000 clocks a frame (*estimate*) | with 15 |
| 12 | A compressed framebuffer, 8 bits a pixel | halves both framebuffer streams | loses colour detail | only when 4.6 ms are the limit |
| 13 | Tile signatures: a tile that has not changed is not written | the flush of what stands still | a checksum a tile; nothing where all moves | with 12 |
| 14 | A second memory on the header for the framebuffers | both streams off the SDRAM | an add-on board | not planned |
| 11 | A second tile core | where pixels of one tile dominate | logic, and more users at the one memory | not planned |
| 9 | Tags of 14 bits | more than 4,095 triangles a batch | tags, lists, keys | not needed with batches |

## Ideas that are built

| # | Idea | Where |
|---|---|---|
| 1, 2, 6 | Geometry in block RAM, set up on the board from vertices; tile lists in block RAM, made by the PC | `hist/2026-12-21-geometry-set-up-on-the-board.md` |
| 3, 7 | Shading set up on the board from the vertices, ahead of the pixels | `hist/2026-12-21-shading-set-up-on-the-board.md` |
| 4 | Pass 2A a tile ahead of Pass 2B | `hist/2026-12-21-passes-overlapped.md` |
| 10, 18 | Blocks of 8 x 8 left out by edges and by depth (18 is the user's) | `hist/2026-12-21-walk-by-blocks.md` |
| 19 | The second MIP level only where it has a weight: 14 to 25% of a trilinear frame | `hist/2026-12-22-second-level.md` |
| 20 | No MIP word for a texture without levels | `hist/2026-12-22-mipmapping-one-bit.md` |
| 22 | Two look-ups in one clock: both MIP levels, or two textures | `hist/2026-12-22-two-levels-a-clock.md`, `hist/2026-12-22-two-textures.md` |
| 24, 34 | A picture in batches of tiles; only the materials that a batch uses | `hist/2026-12-30-batches-of-tiles.md` |
| 28, 32 | One copy of positions and triangles, one RAM for both sets of depths: 20 block RAMs fewer | `hist/2026-12-29-one-copy.md` |
| 37 | Making, sending and drawing at the same time: 23.7 to 48.5 frames a second in the fullest view | `hist/2026-12-30-sending-thread.md` |

Gone with the records in the SDRAM: 3b, 5 and 8.

## Decided

By the user:

- 2026-12-21: one number names a vertex, for position and attributes alike.
- 2026-12-30: 8,000 triangles at 30 to 40 frames a second is the target for now, the link comes later. Then batches of tiles were built (24).
- 2026-12-30: 256 materials a frame are plenty for now.
- 2026-12-30: a tile is drawn at most once. What one tile may use is a limit of the board.
- 2026-12-30: the target is general 3D, any reasonable workload; Quake's frames are examples, not what sizes are made for.

My recommendations, not decided:

- If a new format comes (29 to 31), three things should go in from its start, since each would be another format later: a number for the vertex's layout, the run of tiles
  with "another batch follows", and the limits in a register for the PC to read. Whether and when it comes is the user's to decide.
- No 6,144 vertices a frame: batches have made them needless.

## Log

New entries go here, newest last. Before 2026-12-31: `hist/2026-12-30-performance-record.md`, "Log".

- 2026-12-30: User: more vertices through the tile unit, the data in the SDRAM or more of the work on the PC, for general 3D and not for Quake's frames. Compared by counting: a gather unit (39), batches, two halves, a ring, and a store whose places the PC picks (40). The last one is proposed, with a format that was tried on 22 scenes: `flexible-render-buf.md`. None of them makes the set-up faster (16), and the link stays the limit (38).
  What limits 14 made scenes in today's format (*estimate*): the link, 7 to 148 ms a frame, most where no vertex is shared; the set-up, 2 to 25 ms.
