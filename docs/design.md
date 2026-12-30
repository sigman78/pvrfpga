# Design

A tile-based deferred renderer in the manner of PowerVR, for the ULX3S (ECP5-85F): 640x480, RGB565, triangles sorted into
32x32 tiles, hidden surfaces removed in block RAM four pixels a clock, and only visible pixels shaded.

This is how it is built and why, as it is now. What it can do is in `gpu-spec.md`, how a frame is written in `submission.md`, how it
came to be in `hist/`. What is drawn is defined by the C++20 reference model in `sim/ref_model/` (`pvr_ref`): the hardware is held to
it frame for frame, in every pixel and count, by `sim/verilator/tb_render.cpp`, and on the board by `sw/host/hostlink.py render`.

## The machine in one page

| Pass | Module | What it does | Speed | Where the data is |
| --- | --- | --- | --- | --- |
| load | `tile_load` | copies the frame's vertices, triangles, materials and tile lists into block RAM (the PC has sorted the triangles into the tiles) | a word a clock, up to about 65,000 clocks for a full frame | the frame in SDRAM, its copy in block RAM: one copy, which Pass 2A reads through the port that filled it and Pass 2B through the other |
| set-up | `tile_setup` | for each entry of a tile's list: culling, bounding box, edge functions and depth plane from the triangle's three vertices | 41 clocks a triangle, one reciprocal | block RAM |
| 2A, hidden surfaces | `tile_hsr` | for one tile: clears depth and tag, walks the list by blocks and 2x2 quads, keeps for each pixel the nearest depth and its triangle's tag | 4 pixels a clock, adders only | depth and tag in block RAM, two sets: one is filled while 2B reads the other |
| translucent pixels | `tile_quads` | queues the quads of translucent triangles in their order, and leaves out what is already hidden | a quad a clock | block RAM |
| shading set-up | `tile_attr` | for each triangle with a visible pixel: the planes of colour, alpha and texture coordinates from its vertices, and the MIP word | 44 clocks a triangle without MIP levels, 70 with; one reciprocal | block RAM |
| 2B, shading | `tile_shade`, `shade_pipe` | reads the tags up to 64 pixels ahead, so that a triangle is set up before its first pixel is due; perspective, one or two textures, vertex colour, fog | 1 pixel a clock; 2 clocks if it has two textures and either is blended from two MIP levels | textures through a two-way cache of 512 blocks, from SDRAM |
| blending | `tile_blend` | alpha test, last depth test, blending, dithering | 1 pixel a clock | the tile's colours and depths in block RAM |
| 2C, flush | `tile_render` | writes the finished tile to the framebuffer, 32 runs of 32 words, while the next tile is in 2B | 1 word a clock | SDRAM |

Of the 300 tiles three are under way at a time: one in 2A, the one before it in 2B, the one before that in 2C. So a tile costs the longest
of its passes and not their sum.

The PC does transform, clipping and the sorting into tiles. It writes a frame of shared vertices, triangles that name them, materials and
tile lists: up to 4,095 triangles, 4,096 vertices, 256 materials and 16,384 list entries (`sim/ref_model/indexed.hpp`). A picture
that needs more is sent as several such frames, **batches**, each for a run of the 300 tiles (`hist/2026-12-30-batches-of-tiles.md`). No tile is in
two batches, so no depth or colour goes out and in again.

What a set-up gives is called a record: `sim/ref_model/format.hpp` says what is in one, and the model's `board_setup` is
the hardware's arithmetic, bit for bit. The memory map and the registers are in the header of `rtl/tile/tile_render.sv`, the block diagram in
[README.md](README.md).

## Decisions

1. **One clock, 83.33 MHz, for the renderer and the SDRAM** (500 MHz / 6; CAS latency 2): 1,388,889 clocks in a 60th of a second.
   Without the renderer the design met 100 MHz; with it none of 16 placements did (`hist/2026-12-20-renderer-in-the-design.md`).
2. **The image is 59.52 frames a second**: the pixel clock is 25 MHz exactly, not 25.175. Monitors have accepted it.
3. **Framebuffer lines are 1,024 words apart** (`FB_STRIDE`), not 640: a tile's 32 words of a line then lie in one SDRAM row,
   and each is one run at a word a clock.
4. **The reference model is C++20**: it draws whole frames of thousands of triangles many times over, and is linked into the bench that
   compares frames. Unit tests of modules are in cocotb.
5. **Both passes decide coverage with the same edge functions on the same grid**, so a tag never names a triangle that does not cover its pixel.
6. **Two set-ups a triangle.** Pass 2A sets up edges and depth; colour and texture only for the triangles that are visible,
   about 40% of the list entries in scenes with overdraw. Neither is stored: a set-up runs again in each tile.
7. **Shading scans the tags and keeps the last 16 triangles' planes**, not by walking the visible triangles again
   (`hist/2026-12-20-colour-per-vertex.md`).
8. **The PC makes the tile lists**, each as long as it has to be, and knows before it sends whether they fit.
9. **Depth is 16 bits, linear on the screen, smaller is nearer.**
10. **The per-pixel arithmetic is vgafpga's, word for word** (`rtl/shade/`, `pixel.hpp`), held to that project's model by 10,786
    recorded cases (`scripts/pixel_vectors.py`).
11. **Wide memories get fixed sites** before the placer runs (`scripts/ram_floorplan.py`). Without that the clock is met by luck.

## What must stay exact

The picture has to be that of immediate mode: each triangle in turn, alpha test, depth test, write. `pvr_ref test` compares the two on
random tiles and on every scene. These rules look like details, and each was found by breaking it.

### The walk by blocks

A tile is 4 x 4 blocks of 8 x 8 pixels. Pass 2A leaves a block out if an edge function is negative at all four corners, or if the
triangle cannot win there against the block's word, the farthest depth still visible in it: it is not nearer, or with LEQUAL and EQUAL
farther (`hist/2026-12-21-walk-by-blocks.md`).

- A block is left out only if no pixel in it could be written. The corners used are pixels of the block, with the arithmetic of a pixel.
- A block's word is lowered only by a triangle that writes depth and covers all 64 pixels.
- **A triangle without depth test that writes depth raises the word** if it is farther there: it can put a farther depth where a nearer one was.
  If its plane wraps, to the farthest depth there is.
- **A depth plane that wraps says nothing.** A triangle thinner than a pixel has steps of any size. Its blocks are not tested by depth.
- The clear sets every word to the farthest depth.

### Cut-outs

A cut-out is a triangle with an alpha test: leaves, fences. Pass 2A decides by depth before any texel is read, so it cannot know the
holes. Cut-outs therefore go the way of translucent triangles, and the blender settles at the end what is drawn (`hist/2026-12-22-alpha-test.md`).

- A cut-out writes none of Pass 2A's depths **and does not lower a block's word**, or what is behind its holes is left out.
- After the first cut-out of a tile a pixel with the function EQUAL passes Pass 2A if it is as near **or nearer**: it may be meant for the cut-out.
  A bit goes with each pixel: whether it had won by Pass 2A's depths. Where no translucent pixel has been written, that bit is the depth test.
- ALWAYS together with depth write is not allowed for a cut-out (`fits()` refuses it): it can move a depth away, and Pass 2A could not know.

**The look before shading** (`tile_quads`) keeps the blender's depths a second time and leaves out a pixel that is farther than the one that has landed at its
place (`hist/2026-12-22-look-before-shading.md`). What it misses costs time and nothing else. What it must not do:

- Nothing is left out until a translucent pixel of the tile has landed: until then the depths of the tile before may still be there.
- After a triangle with ALWAYS and depth write nothing more of the tile is left out.
- A pixel at the same depth stays, whatever its function, and so does one with ALWAYS.
- A depth written in the clock in which it is read is not used.

### Two textures

Each pixel looks both textures up in one clock (`hist/2026-12-22-two-textures.md`).

- If each is sampled from one MIP level: one visit. If either is blended from two levels: two visits, the first texture's levels in one, the second's in the other.
  That is decided pixel by pixel, so a trilinear texture costs the second visit only where the next level has a weight.
- **The cache has two ways because of this.** Two textures at a pixel that fall on the same set would push each other out at every pixel with one way:
  19 to 23% slower than two passes in `halls`, and 1 to 3% faster with two (`hist/2026-12-22-plan-two-textures.md`).
- Set-ups are kept by the triangle's number, and forgotten at each batch, as the numbers begin anew.

## The memory's users

One SDRAM port, asked in this order (`rtl/pvr_core.sv`, `mem_arbiter`): the display, the renderer's passes, the texture cache, the flush, the start screen, the
memory self-test, the PC. That the PC comes last is why sending is slower while the board draws (`goal-10k-tri.md`, idea 38).

The start screen, the project's name, is not generated beside the display: `rtl/video/start_screen.sv` writes it once into the framebuffer after a reset
(`hist/2026-12-30-start-screen.md`).

## From vgafpga

This is the second project on this board. The first, [vgafpga](https://github.com/sigman78/fpga3d) ("the sibling" in these documents), draws triangles one
after the other straight into the SDRAM. Taken over with little change: the tooling (`scripts/`, `Makefile`), the board files, the SDRAM
controller and arbiter (`rtl/mem/`), the video chain, the host links, `rtl/common/`, and the per-pixel units in `rtl/shade/` with their tests
and proofs. Its 2D accelerator and its triangle walk are not here. How the two compare, feature by feature, is in `hist/2026-12-20-plan.md`.

## Tooling

yosys with the `slang` frontend, nextpnr-ecp5, Verilator, cocotb under pytest, SymbiYosys and openFPGALoader, all pinned and inside
the checkout (`make bootstrap`). The reference model needs the host's `g++` with C++20.
