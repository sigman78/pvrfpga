# Plan

A tile-based deferred renderer in the manner of PowerVR for the ULX3S (ECP5-85F): 640x480 at
60 Hz, RGB565, triangles sorted into 32x32 tiles, hidden surfaces removed in block RAM four
pixels a clock, and only the pixels that show are shaded. `handoff.md` is the specification
this started from; this file is the working plan and says where it has been departed from.
Progress is logged in `worklog.md`, the longer stories in `hist/`.

It is the second project on this board. The first, `../vgafpga`, drew triangles one after the
other straight into the SDRAM; `reuse-audit.md` says what was taken from it and `lessons.md`
what it taught.

## The goal

Set by the user, 2026-12-20: **reasonable parity in rasterisation with the Voodoo-class
project**, that is, what `../vgafpga` draws: depth, a colour per corner, textures in
perspective with filtering and MIP levels from a cache in front of the SDRAM, fog, dithering.
How the triangles get to the board fast enough is set aside: they will be fed in batches or
the like, later (question 1).

## The machine in one page

| Pass | What it does | Speed | Where the data is |
| --- | --- | --- | --- |
| 1, binner | for each triangle of the parameter buffer, appends its number to the list of every tile its bounding box touches; two lists a tile, opaque and translucent | per triangle | parameter buffer and lists in SDRAM |
| 2A, hidden surfaces | for one tile: clears depth and tag, walks the opaque list in 2x2 quads, keeps for each pixel the nearest depth and whose it is | 4 pixels a clock, adders only | depth and tag in block RAM, four memories by {x[0], y[0]} |
| 2B, shading | colours each of the 1,024 pixels from the triangle its tag names: perspective, texture, Gouraud; then draws the translucent list over it in order | 1 pixel a clock | colour in block RAM; textures through a cache from SDRAM |
| 2C, flush | writes the finished tile to the framebuffer, 32 runs of 32 words, while the next tile is in 2A | 1 word a clock | SDRAM |

300 tiles a frame. The host does transform, clipping and triangle set-up and writes 64 bytes a
triangle, up to 4,096 triangles, into the parameter buffer.

## Decisions so far

Mine unless it says otherwise; each can be undone.

1. **One clock, 100 MHz, for the renderer and the SDRAM** (handoff: 66.5 MHz with a 133 MHz
   controller, which does not exist: `reuse-audit.md`). The user, 2026-12-20: push for a
   higher clock, but for a proof of concept do not go overboard. 100 MHz is the next step
   the PLL gives after 83.33 (500 MHz / 5), the sibling ran its SDRAM there and measured the
   pin timing for it, and the frame places at 109 to 119 MHz over eight seeds. On the board
   the self-test passes over all 32 MB at 93.7 million words a second. It gives 1,680,000
   clocks a frame, 5,600 a tile, and 200 MB/s of memory at a word a clock. Not overboard
   means: when a pass does not fit 10 ns after the cheap cuts, `SYS_DIV=6` brings 83.33 MHz
   back (4,666 clocks a tile; proven and simulated there as well), and the work goes on.
   125 MHz would want CAS latency 3 and new pin timing: not now.
   **Since the renderer is in the design: 83.33 MHz.** It places at 84 to 98 MHz over 16
   seeds after nineteen rounds of cuts, none at 100; what is left is the placer's spread
   (`hist/2026-12-20-renderer-in-the-design.md`). 4,666 clocks a tile, 1,388,889 a frame.
2. **The picture is 59.52 frames a second**: the pixel clock is 25 MHz exactly, not 25.175.
   Taken over; monitors have accepted it.
3. **Framebuffer lines are 1,024 words apart** (`FB_STRIDE`), not 640. A tile's 32 words of a
   line then lie in one SDRAM row whenever the base is a multiple of 32, so each is one run
   at a word a clock. A frame is 491,520 words, 3% of the memory. Every line of a tile is
   still in a different SDRAM row from the one above (a row is 512 words): 32 row changes a
   tile, about 77,000 clocks a frame, 5.5%. A framebuffer kept tile by tile would save those
   and cost the display as many; not done.
4. **The reference model is C++20** (handoff), not Python as in the sibling: it has to draw
   whole frames of thousands of triangles many times over for the studies, and be linked into
   the Verilator bench that compares frames. Unit tests of modules stay in cocotb.
5. **Both passes decide coverage with the same edge functions on the same grid**, so a tag
   never names a triangle that does not cover its pixel. (From the sibling's rule: which
   pixels is exact.)

## Open questions

| # | Question | Needed by | Notes |
| --- | --- | --- | --- |
| 1 | How do 4,096 triangles a frame reach the board? | Phase 3 demos that move | The UART carries 78 triangles of 64 bytes in a 60th of a second. Ways out: send corners and set up in the FPGA (sibling's `rast_setup`, 148 clocks a triangle, would be 43% of a frame for 4,096: needs a faster one); the ESP32 over SPI; a soft processor; or still scenes with a moving camera done by none of these. Phases 1 and 2 do not depend on it |
| 2 | Two framebuffers and two sets of lists, swapped at vsync? | Phase 2, top level | Tiles finish out of step with the display, so drawing into the shown frame tears. Memory is no obstacle (two frames are 6%) |
| 3 | Tile lists: a fixed number of places a tile, or chunks handed out as needed? | Phase 1 measures | Peak triangles a tile decides. First numbers: 18.5 on average and 123 at most in one scene, so chunks, or long fixed lists |
| 4 | Shading by walking the visible triangles again (A) or by scanning the tags with a cache of triangle records (B)? | B, with 16 places | Counted in the model (`hist/2026-12-20-colour-per-corner.md`): B takes 1,100 to 1,314 clocks a tile where A takes 1,730 to 7,382; 16 places fetch each triangle once a tile, 64 buy nothing more |
| 5 | Texture blocks of 16 words (handoff) or 64 (sibling), cache of 32 or 64 KiB? | Phase 1 measures | The sibling's study found size and placement decide, two ways do not help |
| 6 | Depth: 16 bits of what? | answered | Linear on the screen, smaller is nearer, as in the sibling (`sim/ref_model/format.hpp`). Translucent order is the host's |
| 7 | One record a triangle or two? | two, for now (user: take the best, revisit later) | Counted in the model: with records of 64, 32 or 16 words the SDRAM changes row 3 to 34% less often while Pass 2A fetches (most scenes around 10%), a clock or so a triangle. So memory hardly decides; what does: Pass 2B's record can then be as big as shading needs without Pass 2A's getting bigger, and Pass 2A's can get smaller later. Before: | 64 bytes hold what Pass 2A needs (44) or what Pass 2B needs (72 for colour and texture planes), not both. Two records kept apart suit the passes: 2B reads only triangles that show: about 40% of the list entries in scenes with things behind things, nine in ten where nothing hides anything |
| 8 | How does Pass 2A walk a triangle? | Phase 1, before step 4 | Over the bounding box a quad visited holds 1.0 to 1.7 pixels of the triangle, not 4, and four layers cost 3,464 clocks a tile of the 5,600 there are. Try: first and last quad of a row from the edges; 8x8 blocks rejected whole. And fewer words fetched a triangle and tile (26 clocks now, a third to a half of the pass for small triangles) |

## Roadmap

Each step ends with `make check` passing, a line in `worklog.md` and an entry in `hist/`.

| # | Phase | Done when |
| - | ----- | --------- |
| 0 | Frame taken from the sibling | Done: `make check` passes; on the board at 100 MHz the link test, the self-test of all 32 MB, the word-by-word memory test and a 640x480 picture from the PC (the picture itself not yet confirmed by eye) |
| 1 | The oracle, `sim/ref_model/` | A scene file in, a picture and the numbers out: triangles a tile, clocks a tile by pass, SDRAM words by kind, cache misses; questions 3 to 6 answered from them |
| 2 | Hardware, pass by pass | Each pass a module with valid/ready on both sides, its rules as promises, proofs of the control; a Verilator bench that gives the same scene to hardware and oracle and compares framebuffer, tags and lists |
| 3 | On the board | Scenes sent from the PC drawn at 640x480; counters read back equal the oracle's; then question 1 |
| 4 | More than one tile core, other boards | Handoff section 5 |

### Phase 1 in steps

1. Done: the triangle record (`sim/ref_model/format.hpp`), set-up from three corners and
   cutting to the screen (`setup.cpp`), the fill rule written down and checked against its
   plain statement. Scenes are made in the program (`scenes.cpp`), no scene file yet.
2. Done: binner and lists (`pipeline.cpp`); triangles a tile for six scenes.
3. Done: Pass 2A in quads with depth and tag in four memories; a colour a triangle from the
   tag; the same picture as a plain depth buffer. Figures and what they say:
   `hist/2026-12-20-oracle-first-picture.md`.
3a. Next: question 8, the walk and the fetch, measured in the model.
4. Done: Pass 2B. The second record (128 bytes: colour, S, T, Q, modes, texture), ways A
   and B counted (B with a store of 16 records: 1,100-1,314 clocks a tile; A 1,730-7,382),
   and the sibling's per-pixel arithmetic word for word (`pixel.hpp`): perspective, MIP
   levels and their mix, filter, fog, dither; held to the sibling's model by 10,786
   recorded cases.
5. Texture cache. Done: counted for blocks of 64 and 16 words. To do: a scene with large
   textures to decide question 5, and the SDRAM's clocks for the fetches.
6. Translucent lists.
7. Clocks and memory words a tile, added up against 5,600 clocks and 200 MB/s.

### Phase 2 in steps (to be refined after Phase 1)

Flush (2C) first, with a test pattern in the colour memory: it is the smallest pass and puts
the first tile-shaped thing on the screen. Then 2A, the binner, 2B without textures, the
texture unit, the translucent pass, and the sequencer that runs tiles through them.

## Against the Voodoo-class project's rasteriser (the goal of 2026-12-20)

"Reasonable rasterisation parity", triangle submission set aside (batches from the board's
memory instead). Feature by feature, as its README and mode word list them:

| the sibling's | here | checked |
|---|---|---|
| depth buffer, nearer wins | Pass 2A, 16 bits | every scene, bench and board |
| depth test off, depth write off (mode bits 0, 1) | record bits 30, 29; a pixel keeps the depth that shows beside the depth that is tested | scene `switches` |
| one colour, or a colour a corner (bit 2) | colour planes in the second record | all scenes |
| dither (bit 3) | the same arithmetic | `town`, `demo` |
| texture, sides any powers of two to 256 (bit 4) | the same order of texels, the same cache | `town` (64, 32, 128x16), `demo` |
| filter (bit 5) | the sibling's stages | `town`, `demo`, 10,786 recorded pixels |
| perspective, or not (bit 6) | S, T, Q planes; not: Q the same at all corners | `town`, `demo`; `live`'s copies without |
| MIP levels (bit 7), a mix of two (bit 10), bias, a named level | the same level arithmetic | `town`, `demo`, `live` |
| fog, table of 64 (bit 9) | the same | `town`, `demo` |
| drawing into a texture, its copies drawn from it (bit 8) | register TARGET, passes | `live` |
| its demo: 320x240, 59.5 frames a second | 640x480, 59.5 frames a second | on the board, 3,600 frames |
| corners or values worked out in the FPGA (bits 11, 12) | not here: records come from the PC, a frame's worth at a time | set aside by the user |
| 2D fills, outlines, copies (`rtl/blit/`) | not here: not the rasteriser | - |

Not the sibling's and still open here: translucent triangles (drawn as opaque), two
framebuffers swapped by the hardware (the PC swaps), 100 MHz.

## Tooling

As the sibling: yosys with the `slang` frontend, nextpnr-ecp5, Verilator, cocotb under pytest,
SymbiYosys, openFPGALoader, all pinned and inside the checkout (`make bootstrap`). The oracle
needs the host's `g++` with C++20.

## The board is shared

The ULX3S is also used by the session working in `../vgafpga`. Agreed with it on
2026-12-20: nobody programs the board or opens `/dev/ttyUSB0` without a message to the other
session and an "ok, free" back (silence is no yes); the borrower says when done; nobody
writes the SPI flash; nobody runs `make prog` in the other's checkout.
