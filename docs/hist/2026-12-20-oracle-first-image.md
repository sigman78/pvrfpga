# The oracle's first image, and what the quad walk really costs

2026-12-20. Steps 1 to 3 of Phase 1 in one go: the triangle record, the host's set-up, the
binner, Pass 2A in 2x2 quads, and a colour from the tag. `sim/ref_model/`, about 1,000 lines
of C++20; `make ref` builds it and runs its checks, and `make check` includes that.

![220 boxes on a floor](2026-12-20-oracle-boxes.png)

`build/ref/pvr_ref run boxes -o boxes.ppm`: 2,053 triangles through binner and Pass 2A.

## What is laid down

`sim/ref_model/format.hpp` is the one place that says it; in short:

- Vertices in sixteenths of a pixel, 0 to 1023 15/16; the host clips to the screen.
- Which pixels: centre inside, a centre on an edge counts for a left or a top edge. In the
  record that is three edge functions with the rule folded in as "minus 1": a pixel is
  covered when none of three sign bits is set. No rounding anywhere.
- Depth: 16 bits, linear on the screen, smaller is nearer, vertices 1 to 65534. A plane in
  16.16 kept modulo 2^32.
- The record is 64 bytes, of which Pass 2A reads 44 and the binner 8.

Two things came out of writing it down.

**The plane's value at pixel (0, 0) need not fit.** Every tile wants a triangle's depth at
its own origin, and the cheapest common starting point is the screen's origin. But a steep
triangle at the right edge of the screen has a plane that is millions at the left edge. It
does not matter: additions modulo 2^32 give the right low 32 bits wherever the true value
is back in range, and at a covered pixel it is, since a covered centre lies inside the
triangle and so between the vertices' depths. That is also why the vertices keep clear of 0
and 65535 by one: rounding may move a value by a fraction, and a fraction below 0 would
come out as 65535. The edge functions cannot use the trick, since their sign is asked at
pixels outside the triangle too; they are bounded instead (30 bits and a sign for vertices
within 1024 pixels).

**64 bytes are not enough for a triangle.** Bounding box, three edges and depth take 44
bytes. Colour at three vertices as planes is 36 more, texture coordinates and 1/w another 36. The
handoff's 64 bytes a triangle hold either what Pass 2A needs or what Pass 2B needs, not
both. This fits the machine, though: Pass 2A reads every triangle of every tile's list and
Pass 2B only those that are visible, so with two records kept apart the big one is read for
fewer: about 40% of the list entries in the scenes with overdraw (table below),
nine in ten where nothing hides anything. Question 7 in the plan.

## The checks

`pvr_ref test`, under a second:

1. Coverage of 40,000 triangles' records over 29 million pixels against the plain statement
   worked out differently: the sample point moved off the centre by next to nothing to the
   right and by far less down, in 128-bit whole numbers. A third of the triangles have
   vertices on half pixels and a third on whole ones, so edges run through centres.
2. Depth of 15 million covered pixels within 0.501 of the plane through the vertices.
3. Five sheets of jittered triangles: every pixel of the screen in exactly one triangle.
4. 400 triangles hanging over the screen: no pixel twice, at most 75 pixels of each differ
   from the uncut triangle (1,714 in 27.6 million), depth within a unit and a slope.
5. Six scenes, three seeds each: the passes give the image that a plain depth buffer over
   the whole screen gives from the same records.

22 deliberate faults in all; the checks as they now are stop 20. Four got through when
they were tried:

- A depth step wrong by 4/65536: inside the tolerance the rule allows (a step wrong by 400
  is stopped). Not a gap.
- The bounding box one pixel short on the right when the rightmost vertex is exactly on a
  centre: no fault, such a pixel is on a right edge and is never drawn. The box could be
  that much tighter.
- The clip at the screen's lower side left out: nothing looked at clipping at all. Check 4
  was written for it, and stops a missing clip at each of the four sides.
- Depth not clipped along with a vertex: check 4 first used one depth for all vertices. Closed.

The first run of the sheet test failed with pixels in three triangles. The model was right
and the scene wrong: vertices moved by up to 0.4 of a square can fold a square over its own
diagonal. A quarter is the limit; the scene uses 0.2.

## What it measured

Seed 1 of each scene. Clocks of Pass 2A are counted as 256 to clear, 26 a triangle (22
memory words and 4 to move it to the tile), and one a quad visited; the walk visits every
quad of the bounding box's part in the tile.

| Scene | Triangles | Tiles a triangle | Depth complexity (times a pixel is covered) | Triangles a tile, mean / 99% | With a visible pixel | Pass 2A clocks a tile, mean / 99% | Quads visited with a pixel inside | Pixels inside a quad visited |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| boxes | 2,053 | 2.70 | 1.43 | 18.5 / 112 | 7.2 / 44 | 1,702 / 6,107 | 45% | 1.52 |
| random | 1,620 | 6.16 | 4.22 | 33.3 / 51 | 12.6 / 21 | 4,894 / 7,585 | 32% | 1.14 |
| small | 3,322 | 1.70 | 0.45 | 18.8 / 31 | 16.1 / 27 | 1,193 / 1,873 | 38% | 1.02 |
| large | 446 | 47.60 | 16.10 | 70.8 / 105 | 4.1 / 10 | 16,921 / 24,367 | 29% | 1.11 |
| sheet | 1,536 | 2.52 | 1.00 | 12.9 / 18 | 11.7 / 17 | 1,228 / 1,497 | 49% | 1.61 |
| layers | 2,616 | 3.56 | 4.00 | 31.1 / 41 | 12.9 / 23 | 3,464 / 3,924 | 48% | 1.71 |

A tile has 4,666 clocks in all at 83.33 MHz, and Pass 2B wants more than 1,024 of them.

**Four pixels a clock is the width, not the speed.** The handoff budgets Pass 2A at 1,125
clocks a tile for three layers: 256 to clear and the rest at four pixels a clock. Walking
the bounding box, a quad visited has 1.0 to 1.7 pixels inside. Half the quads or more are
empty, because a triangle fills half its box at best, and the full ones are cut by edges.
Four layers ("layers") cost 3,464 clocks a tile, three times the budget's rate.

**Small triangles cost by the triangle.** In "boxes" and "small" the 26 clocks to fetch and
place a triangle are a third to a half of the pass. A triangle is fetched again for every
tile it touches.

**The worst tile is far from the mean.** "boxes" has 18.5 triangles a tile on average and
123 in the worst (the horizon, where the far boxes pile up), 6,462 clocks. So lists of a
fixed length are out unless they are long, and a frame's time has to be a sum over tiles,
not 300 times a tile's budget.

What to try in the model before any hardware, in the order of what the numbers say:

1. A walk that skips empty quads: a row's first and last quad from the edge functions, or
   8x8 blocks rejected whole by their vertices. The table's "with a pixel inside" column is
   what a perfect one would visit: 29 to 49% of today's.
2. Fewer memory words a triangle and tile: the record's 44 bytes hold 10-bit box limits in
   16-bit fields and 32-bit depth steps; or keep the last few records in a small cache,
   since neighbouring tiles share triangles.
3. Tiles in an order that helps such a cache.

## Angles for a write-up

- Arithmetic modulo 2^32 as a way to extrapolate a plane to where it does not fit.
- "4 pixels a clock" against pixels inside a quad visited: a budget that counted the width.
- The top-left rule as a sample point moved by an infinitesimal, used as an independent
  check.
- A test scene that folded over itself, found by the test it was written for.
