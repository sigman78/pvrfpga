# Design and state

A tile-based deferred renderer in the manner of PowerVR for the ULX3S (ECP5-85F): 640x480 at
60 Hz, RGB565, triangles sorted into 32x32 tiles, hidden surfaces removed in block RAM four
pixels a clock, and only the pixels that are visible are shaded. Progress is logged in `worklog.md`,
the longer stories in `hist/`.

It is the second project on this board. The first, [fpga3d](https://github.com/sigman78/fpga3d)
(`../vgafpga` in these documents, "the sibling"), drew triangles one after the other straight
into the SDRAM. The goal here was reasonable parity with its rasteriser: depth, a colour per
vertex, textures in perspective with filtering and MIP levels from a cache in front of the
SDRAM, fog, dithering. That is reached and checked on the board (table below).

## The machine in one page

| Pass | Module | What it does | Speed | Where the data is |
| --- | --- | --- | --- | --- |
| load | `tile_load` | copies the frame's vertices, triangles, materials and tile lists into block RAM (the PC has sorted the triangles into the tiles) | a word a clock, 40,000 to 50,000 clocks for a full frame | the frame in SDRAM, its copy in block RAM (one copy: of positions and triangles Pass 2A reads through the port that filled them, Pass 2B through the other) |
| set-up | `tile_setup` | for each entry of a tile's list: culling, bounding box, edge functions and depth plane from the triangle's three vertices | 41 clocks a triangle, one reciprocal | block RAM |
| 2A, hidden surfaces | `tile_hsr` | for one tile: clears depth and tag, walks the list in 2x2 quads, keeps for each pixel the nearest depth and its triangle's tag. It is at the tile after the one 2B shades | 4 pixels a clock, adders only | depth and tag in block RAM, four memories by {x[0], y[0]}, each with two sets: one is filled while 2B reads the other |
| shading set-up | `tile_attr` | for each triangle with a visible pixel: the planes of red, green, blue, S, T, Q from its three vertices, and the MIP word | 44 clocks a triangle without a texture, 70 with; one reciprocal | block RAM |
| 2B, shading | `tile_shade`, `shade_pipe` | reads the tags up to 64 pixels ahead so that a triangle is set up before its first pixel is due; colours each of the 1,024 pixels from its triangle's planes: perspective, texture, Gouraud, fog, dither | 1 pixel a clock | colour in block RAM; textures through a cache from SDRAM |
| 2C, flush | `tile_render` | writes the finished tile to the framebuffer, 32 runs of 32 words, while the next tile is in 2B | 1 word a clock | SDRAM |

300 tiles a frame, three of them under way at a time: one in 2A, the one before it in 2B,
the one before that in 2C, so a tile costs the longest of its passes and not their sum.
The PC does transform, clipping and the sorting into tiles, and writes a
frame of shared vertices, triangles that name them, materials and tile lists, up to 4,095
triangles and 4,096 vertices (`sim/ref_model/indexed.hpp`), or several of these, each for a run of the tiles
(`submission.md`). The board sets every triangle
up from it, geometry and shading, and of the SDRAM the passes read only textures. What a
set-up gives is still called a record: `sim/ref_model/format.hpp` says what is in one, and
the model's `board_setup` is the arithmetic the hardware has, bit for bit.
The header of `rtl/tile/tile_render.sv` has the memory map and the registers; the order of
the remaining steps is in `goal-10k-tri.md`.

What is drawn is defined by the C++20 reference model in `sim/ref_model/` (`pvr_ref`). The
hardware is held to it frame for frame, in every pixel and counter, by the Verilator bench
`sim/verilator/tb_render.cpp` and on the board by `sw/host/hostlink.py render`.

The block diagram is in `README.md` beside this file.

## Decisions

1. **One clock, 83.33 MHz, for the renderer and the SDRAM** (500 MHz / 6; CAS latency 2).
   4,666 clocks a tile, 1,388,889 a frame. The frame alone met 100 MHz and ran there on the
   board; with the renderer in, the design places at 84 to 98 MHz over 16 seeds after nineteen
   rounds of cuts, none at 100 (`hist/2026-12-20-renderer-in-the-design.md`).
   `make bit SYS_DIV=5 SDRAM_PHASE_DEG=234` is the 100 MHz build.
2. **The image is 59.52 frames a second**: the pixel clock is 25 MHz exactly, not 25.175.
   Monitors have accepted it.
3. **Framebuffer lines are 1,024 words apart** (`FB_STRIDE`), not 640. A tile's 32 words of a
   line then lie in one SDRAM row whenever the base is a multiple of 32, so each is one run
   at a word a clock. A frame is 491,520 words, 3% of the memory.
4. **The reference model is C++20**: it draws whole frames of thousands of triangles many
   times over and is linked into the Verilator bench that compares frames. Unit tests of
   modules are in cocotb.
5. **Both passes decide coverage with the same edge functions on the same grid**, so a tag
   never names a triangle that does not cover its pixel.
6. **Two set-ups a triangle.** Pass 2A sets up only what it needs (edges, depth), and
   Pass 2B sets up colour and texture only for the triangles that are visible: about 40%
   of the list entries in scenes with overdraw.
7. **Shading scans the tags and keeps the last 16 triangles' planes**, not by
   walking the visible triangles again: 1,100 to 1,314 clocks a tile against 1,730 to 7,382,
   counted in the model (`hist/2026-12-20-colour-per-vertex.md`). The scan looks ahead, so a
   set-up is mostly over when its first pixel comes (`hist/2026-12-21-shading-set-up-on-the-board.md`).
8. **Tile lists are as long as they need to be**, 16,384 entries for the frame; the PC
   makes them and knows before it sends whether they fit.
9. **Depth is 16 bits, linear on the screen, smaller is nearer**, as in the sibling.
10. **The per-pixel arithmetic is the sibling's, word for word** (`rtl/shade/`, `pixel.hpp`),
    held to the sibling's model by 10,786 recorded cases (`scripts/pixel_vectors.py`).

## Against the sibling's rasteriser

| the sibling's | here | checked |
|---|---|---|
| depth buffer, nearer wins | Pass 2A, 16 bits | every scene, bench and board |
| depth test off, depth write off (mode bits 0, 1) | record bits 30, 29; a pixel keeps the visible depth beside the depth that is tested | scene `switches` |
| flat colour, or Gouraud: a colour a vertex (bit 2) | colour planes in the shading record | all scenes |
| dither (bit 3) | the same arithmetic | `town`, `demo` |
| texture, sides any powers of two to 256 (bit 4) | the same order of texels, the same cache | `town` (64, 32, 128x16), `demo` |
| filter (bit 5) | the sibling's stages | `town`, `demo`, 10,786 recorded pixels |
| perspective, or not (bit 6) | S, T, Q planes; not: Q the same at all vertices | `town`, `demo`; `live`'s MIP passes without |
| MIP levels (bit 7), trilinear (bit 10), LOD bias, a fixed level | the same level arithmetic | `town`, `demo`, `live` |
| fog, table of 64 (bit 9) | the same | `town`, `demo` |
| render to texture, its MIP levels drawn from it (bit 8) | register TARGET, passes | `live` |
| its demo: 320x240, 59.5 frames a second | 640x480, 59.5 frames a second | on the board, 3,600 frames |
| vertices or values worked out in the FPGA (bits 11, 12) | always: a frame is vertices, and the board sets up edges, depth, colour, texture and MIP word | every scene; each set-up compared with the model's word for word |
| - | depth functions LEQUAL and EQUAL, a depth bias (Glide's), textures clamped or mirrored at their sides (`hist/2026-12-21-material-modes.md`) | `decals`, `wraps` |
| - | translucent triangles: added, blended by an alpha, multiplied (`hist/2026-12-21-translucent-triangles.md`) | `glass` |
| - | textures with alpha: ARGB1555 and ARGB4444 (`hist/2026-12-21-texture-alpha.md`) | `sprites` |
| - | alpha test, against a reference of the material's (`hist/2026-12-22-alpha-test.md`) | `leaves`, `forest` |
| 2D fills, outlines, copies (`rtl/blit/`) | not here: not the rasteriser | - |


## Open

| What | Notes |
| --- | --- |
| Leaves that cost less | Pixels hidden by a leaf are left out before shading (`hist/2026-12-22-look-before-shading.md`). A leaf's own holes are still shaded: their alpha is known only then |
| How 4,095 triangles a frame reach the board | The 3 Mbaud UART carries 5,000 bytes in a 60th of a second: about 100 triangles as vertices and lists, so larger moving scenes are loaded whole and played from the board's memory. Ways out: the ESP32 over SPI, a soft processor |
| Sharper textures | `texture-sharpness.md`: with trilinear filtering the MIP level is 0.41 too high, by mistake; a LOD bias of -7/16 puts it right. The Quake demo takes one level instead, as the game does. Open for the scenes |
| **Is the Quake demo's picture blurred more than it has to be?** | User, 2026-12-30, to be done later: go through how the demo looks textures up (MIP level and its bias, smoothing between texels and between levels, the texel offset, how the MIP levels are made, the light maps, skins made smaller, `GAMMA`), against what the game's own renderer does, look for plain mistakes, and tune it. Begin with `texture-sharpness.md` and `FILTERS` in `quake.py`. *Counted* already: walls are at their own size but for one to five a level, only two of `demo2` smaller (320 x 128 to 256 x 128); every skin is resized to powers of two, none below 0.72 of a side |
| What a real game needs | `quake2-list.md`. Faces share their corners since 2026-12-29 (`hist/2026-12-29-shared-corners.md`). Water and lights move since the same day (`hist/2026-12-29-water-and-lights.md`). Monsters, things and the gun are counted (`hist/2026-12-29-monsters-counted.md`): about 1% of the views are beyond 4,096 vertices. They are drawn, on the board too (`hist/2026-12-29-monsters-drawn.md`): without those behind walls 8 of 89,824 frames are too large while nobody moves, and with a frame in batches of tiles none (`hist/2026-12-30-batches-of-tiles.md`; on the board, a whole level in view at 17 to 18 frames a second). Next: the pace, that is, to begin a frame later for less lag |
| `live` and `play` may leave pictures unseen | They hand over the next one as soon as `FRAMES` counts, 1.1 ms before the display takes the last (`hist/2026-12-29-quake-level-by-keyboard.md`). `liveboard.py` waits; or the hardware swaps, next line |
| Double buffering: front and back buffer swapped at vsync by the hardware | The PC swaps now |
| 100 MHz with the renderer in | Decision 1 |
| How Pass 2A walks a triangle | By blocks of 8 x 8 pixels since 2026-12-21: a block is left out if the triangle has no pixel in it or cannot win one (`step5-walk.md`). Still to try, with their counts there: first and last quad of a row from the edges; a tile's triangles nearest first; the exact farthest depth of a block |
| More than one tile core, other boards | Tiles are independent, so N cores could take tiles in turn |

## From the sibling

Taken over with little or no change: the tooling (`scripts/`, `Makefile`), the board files
(`boards/ulx3s/`, `docs/board/`), the SDRAM controller and arbiter (`rtl/mem/`), the video
chain (`rtl/video/`; the scan-out changed from 320x240 doubled to 640x480 with a stride), the
host link (`rtl/host/`, `rtl/uart/`, `sw/host/hostlink.py`), `rtl/common/`, and the per-pixel
units in `rtl/shade/` with their tests and proofs. Its 2D accelerator and its rasteriser's
triangle walk are not here.

## Tooling

As the sibling: yosys with the `slang` frontend, nextpnr-ecp5, Verilator, cocotb under pytest,
SymbiYosys, openFPGALoader, all pinned and inside the checkout (`make bootstrap`). The
reference model needs the host's `g++` with C++20.
