# The alpha test

> Archived 2026-12-30, built. What holds now: `../design.md`, "Cut-outs".

Planning document, 2026-12-21. **Decided (the user, 2026-12-21); built and run on
the board: `hist/2026-12-22-alpha-test.md`, and step 4 `hist/2026-12-22-look-before-shading.md`.** Closes DEP-10 of `gpu-spec.md`. Numbers called estimates are estimates; the rest is counted or measured.

## Why

A leaf or a fence is a rectangle with holes in its texture. Drawn as a translucent triangle
its holes change no colour, but they write depth: what is behind them and given later is
missing. Without depth write the leaves have to be sorted. With an alpha test a pixel whose
alpha is too low writes nothing, neither colour nor depth, and leaves may come in any order.

It is harder here than in a renderer that shades at once: Pass 2A decides by depth which
triangle is seen, before any texel is read.

## What is proposed

A triangle with an alpha test (below: a cut-out) goes the way of the translucent ones, which
are shaded one by one already, and is tested **at the end**, in the blender.

1. Pass 2A tests a cut-out's pixels against the depths it has, but does not write theirs: it
   does not know the holes. Everything that may be seen is sent on.
2. The blender gets a depth memory for the tile being drawn. There, where pixels arrive in
   order and with their alpha, comes the real test: alpha at least the reference, and depth
   by the triangle's own function against the last depth written at that pixel. A pixel that
   fails writes neither colour nor depth.
3. Later (step 4 below): the same memory is looked at **before shading** too. What is already hidden
   behind a leaf that has landed is not shaded.

### Other ways, not proposed

| Way | Why not |
| --- | --- |
| Pass 2A waits for each cut-out's alphas before it goes on | the pipeline is emptied for every triangle in every tile; estimated slower than the test at the end where leaves are small |
| Layer by layer, the tile walked again for each layer of holes | 5 to 7 passes a tile in the scenes below, 1.7 to 2.3 times the clocks (estimate) |
| Those depths fed back to Pass 2A | saves less than looking before shading: the walk is up to 500 quads ahead of the pixels |

## What the programmer sees

- Material word 7 (reserved today), bits 7:0: the **reference**. A pixel is drawn if its alpha
  is at least that. 0, what old frames have, is no test.
- The alpha is the one blending uses (OUT-16): the filtered texel's times the material's.
  Without an alpha in the texture it is the material's. With it, all four blend functions
  work; `replace` gives solid leaves with hard edges, `blend` leaves with soft ones.
- One function, "at least". Glide and OpenGL have eight; the others are hardly used.
- Cut-outs stand in the lists **among the translucent triangles**, after all opaque ones, in
  the order in which they are to be drawn. A solid triangle given after a leaf is fine as
  long as it writes depth and its depth function is LESS or LEQUAL.
- **Not allowed:** a cut-out with depth function ALWAYS that writes depth (`fits()` refuses
  it). It can move a depth away from the eye, and Pass 2A could not know whether it did.
- **Groups** (the user's question, 2026-12-21: other tile renderers ask for opaque, then alpha
  tested, then blended). Good advice here too. The first half is no advice: the lists have the
  opaque triangles first, and the device goes by that. Nor is there a stall to avoid, as nothing
  here waits for an alpha. What the host gains by giving cut-outs before blended triangles, and
  nearest first, is that step 4 can drop what is behind a leaf, glass too. Only advice:
  solid leaves give the same image in any order. Blended triangles have to come after what they
  cover, as ever.
- MIP levels: averaged alphas make thin leaves disappear in the distance. That is so in
  every API; the PC can raise the alphas of the smaller levels.
- `FRAME_FORMAT` 4.

## What must stay exact

The image has to be that of the plain order: each triangle in turn, alpha test, depth test,
write. Tried on one pixel with 3 million random lists of up to 7 triangles, all depth
functions, with and without depth write, comparing every pixel drawn and not only the last:

| Rule | Lists that go wrong |
| --- | --- |
| **the proposal, steps 1 and 2** | **0** |
| **with the look before shading** | **0** |
| EQUAL not let through Pass 2A after a cut-out | 18,289 |
| ALWAYS with depth write allowed for a cut-out | 39,436 |
| the look before shading without its guard | 14,227 |
| the look before shading, EQUAL dropped when not equal yet | 1,878 |

So these are requirements:

- After the first cut-out of a tile, a pixel with function EQUAL passes Pass 2A if it is as
  near **or nearer**: it may be meant for a leaf (a second texture on it). The test at the
  end decides. A bit goes with each pixel: whether it had passed strictly.
- Where nothing has been written since the opaque triangles, that bit is the depth test. A
  valid bit a pixel says so; the pixel's one opaque write clears it.
- A cut-out never writes Pass 2A's depths **nor lowers a block's farthest depth**
  (`tile_hsr.sv`, `word`), or the blocks behind its holes are left out. The one-pixel trial
  does not cover this; the model's test has to.
- As built: a pixel is left out if it is farther than the depth that has landed at its place, whatever its
  function, but for ALWAYS. One comparison does for all; LESS would lose at the same depth too, and is shaded for nothing there.
- Nothing is left out until a translucent pixel of the tile has landed: before that the depths of the tile before
  may still be there, as the look reads ahead of the tile's own opaque pixels.
- The look before shading needs a guard: once a triangle with ALWAYS and depth write has been sent in a tile,
  nothing more of that tile is dropped before shading.

## What it costs in time

Leaves (64 x 32 texels, ARGB1555) all over the lower half of the screen, over an opaque
ground. The first two columns are **today's RTL in simulation**, with the leaves as translucent
triangles without depth write: the same pixels are shaded as with the test at the end. The
last two were an **estimate** by a count clock by clock (what came of it: below); for the first two columns that count comes
out 2 to 17% below the RTL. 60 frames a second is 1.389 million clocks.

| Leaves | Test at the end, bilinear | Trilinear | With the look before shading, nearest first: bilinear | Trilinear |
| --- | --- | --- | --- | --- |
| 100 of 144 x 90 pixels | 1.25 M (66 a second) | 2.08 M (40) | 0.81 M | 1.16 M |
| 400 of 96 x 60 | 2.07 M (40) | 3.54 M (24) | 1.04 M | 1.45 M |
| 900 of 38 x 24 | 1.12 M (74) | 1.62 M (51) | 0.70 M | 1.01 M |

- **The test at the end alone gains nothing from order:** every leaf in front of the ground is
  shaded. 400 large leaves miss 60 frames a second.
- The look before shading leaves about a half to a quarter of the pixels to shade if leaves come nearest first, 49 to
  71% in random order, and saves nothing farthest first.
- A trilinear pixel takes two clocks. Leaves should be bilinear.
- **As built**, in simulation: 1.18, 0.85 and 0.86 M bilinear, 1.50, 1.16 and 1.08 M trilinear, for 400, 100 and 900 leaves nearest first.
- Frames without cut-outs must cost the same clocks as now; the old scenes check that. (With step 4: to the clock
  without translucent triangles, within 0.04% with them.)

## What it costs in hardware (estimates, but for what is said to be built)

| Part | Now | Added |
| --- | --- | --- |
| Quad queue, `tile_quads.sv` | 88 bits wide, 3 block RAMs hold 108 | 4 bits for "passed strictly": fits |
| Pixel pipeline | carries 16 bits of depth as far as the fog | nothing, as built: what the tests need waits in a queue beside it |
| Blender, `tile_blend.sv` | a queue of 46 bits x 64 | that queue: 28 bits x 64, 1 block RAM |
| Depth at the end | - | 1,024 x 17 bits: 1 block RAM |
| The look before shading | - | the same depths again in 4 banks, a quad a clock: 4 block RAMs |

141 of 208 block RAMs were used before, 143 are with the test at the end. The blender's rule that a pixel waits while one at the same
place is on its way covers the depth too: read with the colour, compared in stages 3 and 4,
written in stage 6. No stage should be needed.

**Clock:** 83.33 MHz has 3 MHz to spare in the worst of 8 seeds. The two comparisons in the
blender and the wider queue are the risk, so place and route comes before the long tests.

## Steps

1. **Specification and model (done).** Spec rows, material word, `fits()`. The model draws in plain
   order and, beside it, by the hardware's rule; `make ref` compares both on random tiles,
   blocks included (the trials above are throw-away programs so far). Scene `leaves`, with
   its counters.
2. **RTL, the test at the end (done).** `tile_load`, `tile_attr`, `tile_hsr` (no write, EQUAL),
   `tile_quads`, `tile_shade`, `tile_blend`. **Then 8 seeds at once**, before going on.
3. **Checks (done).** Old scenes the same image and the same clocks; `leaves` against the model;
   deliberate faults, one for each line under "What must stay exact"; all tests; the board.
4. **Looking before shading (done).** With its own measurement: it is
   what makes many leaves affordable, but changes no image. In `tile_quads`, a quad a clock: `hist/2026-12-22-look-before-shading.md`.

## Decided

The user, 2026-12-21: step 4 on its own, after 3 is on the board; "at least" is the only function.

## Step 1, done: the model

- `Hsr::triangle` and `Shade::tile` (`sim/ref_model/pipeline.cpp`) do it by the rules above;
  `immediate()`, which takes each triangle in turn, is what they are held to. 12,000 random tiles
  (whole blocks covered, equal depths, every function, with and without depth write) and
  scenes agree at every pixel; also through the board's format, packed and unpacked.
- 15 of 15 deliberate faults stopped by `make ref`, among them each line under "What must stay
  exact" that belongs to the test at the end. One that the image cannot show: Pass 2A going on letting EQUAL
  through in the next tile. It costs pixels only, so the RTL has to be held to the count.
- Scenes: `leaves`, everything mixed; `forest`, leaves only, for timing (`pvr_ref run forest -s 0`,
  `10`, `20`; ones digit 0 nearest first, 1 at random, 2 farthest first, 5 to 7 trilinear).
- 60 board files and 60 images of the old scenes are the same to the byte.
- `FRAME_FORMAT` went to 4 with the RTL: the bench holds the two together.
