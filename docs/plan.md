# Plan

A tile-based deferred renderer in the manner of PowerVR for the ULX3S (ECP5-85F): 640x480 at
60 Hz, RGB565, triangles sorted into 32x32 tiles, hidden surfaces removed in block RAM four
pixels a clock, and only the pixels that show are shaded. `handoff.md` is the specification
this started from; this file is the working plan and says where it has been departed from.
Progress is logged in `worklog.md`, the longer stories in `hist/`.

It is the second project on this board. The first, `../vgafpga`, drew triangles one after the
other straight into the SDRAM; `reuse-audit.md` says what was taken from it and `lessons.md`
what it taught.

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

1. **One clock, 83.33 MHz, for the renderer and the SDRAM** (handoff: 66.5 MHz with a 133 MHz
   controller). The controller that exists and is proven and measured on the board runs at
   83.33 MHz on the system clock, and neither 66.5 nor 133 MHz comes out of the board's PLL
   arrangement (`reuse-audit.md`). One clock also means no crossing between renderer and
   memory. It gives 1,400,000 clocks a frame, 4,666 a tile, against the handoff's 3,694, and
   166.7 MB/s of memory at one word a clock against a demand the handoff puts at 119 to 134.
   If the renderer cannot make 83.33 MHz, `SYS_DIV=8` gives 62.5 MHz (3,500 clocks a tile,
   125 MB/s: memory would then be the tight part).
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
| 4 | Shading by walking the visible triangles again (A) or by scanning the tags with a cache of triangle records (B)? | Phase 1 measures | Handoff's benchmark |
| 5 | Texture blocks of 16 words (handoff) or 64 (sibling), cache of 32 or 64 KiB? | Phase 1 measures | The sibling's study found size and placement decide, two ways do not help |
| 6 | Depth: 16 bits of what? | answered | Linear on the screen, smaller is nearer, as in the sibling (`sim/ref_model/format.hpp`). Translucent order is the host's |
| 7 | One record a triangle or two? | Phase 1, step 4 | 64 bytes hold what Pass 2A needs (44) or what Pass 2B needs (72 for colour and texture planes), not both. Two records kept apart suit the passes: 2B reads only triangles that show: about 40% of the list entries in scenes with things behind things, nine in ten where nothing hides anything |
| 8 | How does Pass 2A walk a triangle? | Phase 1, before step 4 | Over the bounding box a quad visited holds 1.0 to 1.7 pixels of the triangle, not 4, and four layers cost 3,464 clocks a tile of the 4,666 there are. Try: first and last quad of a row from the edges; 8x8 blocks rejected whole. And fewer words fetched a triangle and tile (26 clocks now, a third to a half of the pass for small triangles) |

## Roadmap

Each step ends with `make check` passing, a line in `worklog.md` and an entry in `hist/`.

| # | Phase | Done when |
| - | ----- | --------- |
| 0 | Frame taken from the sibling | Done but for the board: `make check` passes, bitstream builds at 110 MHz, 640x480 framebuffer shown 1:1 in simulation. On the board: test pattern, `hostlink.py test`, `bist`, `fb pattern` |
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
4. Pass 2B: Gouraud, perspective, textures without a cache; ways A and B counted.
   Question 4.
5. Texture cache in front of a modelled SDRAM; question 5.
6. Translucent lists.
7. Clocks and memory words a tile, added up against 4,666 clocks and 166.7 MB/s.

### Phase 2 in steps (to be refined after Phase 1)

Flush (2C) first, with a test pattern in the colour memory: it is the smallest pass and puts
the first tile-shaped thing on the screen. Then 2A, the binner, 2B without textures, the
texture unit, the translucent pass, and the sequencer that runs tiles through them.

## Tooling

As the sibling: yosys with the `slang` frontend, nextpnr-ecp5, Verilator, cocotb under pytest,
SymbiYosys, openFPGALoader, all pinned and inside the checkout (`make bootstrap`). The oracle
needs the host's `g++` with C++20.
