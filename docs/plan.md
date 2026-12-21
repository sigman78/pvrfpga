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
| 1, binner | `tile_binner` | for each triangle, appends its number to the list of every tile its bounding box touches | per triangle | records and lists in SDRAM |
| 2A, hidden surfaces | `tile_hsr` | for one tile: clears depth and tag, walks the list in 2x2 quads, keeps for each pixel the nearest depth and its triangle's tag | 4 pixels a clock, adders only | depth and tag in block RAM, four memories by {x[0], y[0]} |
| 2B, shading | `tile_shade`, `shade_pipe` | colours each of the 1,024 pixels from the triangle its tag names: perspective, texture, Gouraud, fog, dither | 1 pixel a clock | colour in block RAM; textures through a cache from SDRAM |
| 2C, flush | `tile_render` | writes the finished tile to the framebuffer, 32 runs of 32 words, while the next tile is in 2A | 1 word a clock | SDRAM |

300 tiles a frame. The PC does transform, clipping and triangle set-up and writes two records
a triangle, up to 4,095 triangles a frame: the geometry record, 64 bytes for Pass 2A (edges,
depth plane, bounding box), and the shading record, 128 bytes for Pass 2B (colour, S, T, Q,
modes, texture). `sim/ref_model/format.hpp` has the formats; the header of `rtl/tile/tile_render.sv` has the memory map and the registers.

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
6. **Two records a triangle.** Pass 2A reads only what it needs, and Pass 2B reads only the
   triangles that are visible: about 40% of the list entries in scenes with overdraw.
7. **Shading scans the tags with a small cache of shading records** (16 entries), not by
   walking the visible triangles again: 1,100 to 1,314 clocks a tile against 1,730 to 7,382,
   counted in the model (`hist/2026-12-20-colour-per-vertex.md`).
8. **Tile lists have a fixed length** (`LIST_BITS`, 512 entries); a triangle that finds a list
   full is left out of that tile and counted.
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
| MIP levels (bit 7), trilinear (bit 10), bias, a named level | the same level arithmetic | `town`, `demo`, `live` |
| fog, table of 64 (bit 9) | the same | `town`, `demo` |
| render to texture, its MIP levels drawn from it (bit 8) | register TARGET, passes | `live` |
| its demo: 320x240, 59.5 frames a second | 640x480, 59.5 frames a second | on the board, 3,600 frames |
| vertices or values worked out in the FPGA (bits 11, 12) | not here: records come from the PC, a frame's worth at a time | set aside by the user |
| 2D fills, outlines, copies (`rtl/blit/`) | not here: not the rasteriser | - |


## Open

| What | Notes |
| --- | --- |
| Translucent triangles | Drawn as opaque now. To do: a second list a tile, drawn in order over the shaded tile in block RAM |
| How 4,095 triangles a frame reach the board | The 3 Mbaud UART carries 78 triangles of 64 bytes in a 60th of a second, so moving scenes are loaded whole and played from the board's memory. Ways out: vertices sent and set up in the FPGA (the sibling's `rast_setup`, 148 clocks a triangle, wants a faster one), the ESP32 over SPI, a soft processor |
| Double buffering: front and back buffer swapped at vsync by the hardware | The PC swaps now |
| 100 MHz with the renderer in | Decision 1 |
| How Pass 2A walks a triangle | Over the bounding box a quad visited holds 1.0 to 1.7 pixels of the triangle, not 4. To try: first and last quad of a row from the edges; 8x8 blocks rejected whole; fewer words fetched a triangle and tile |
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
