# Looking before shading

2026-12-22. The user: "commit, but its still incomplete before we implement check before shading, wdyt?", then "go ahead,
model first then rtl". Step 4 of `../alpha-test.md`. In the model and the RTL; **not run on the board**.

## How

`tile_quads` stands between Pass 2A and the shading. It keeps the depths that the blender writes a second time, in
four memories, and looks at a quad's four places at once. A pixel farther than the depth at its place cannot be
drawn any more and is left out; a quad with none left takes its one clock and no more. The blender
still settles what is drawn: what the look misses costs time and nothing else.

Never left out: anything before a translucent pixel of the tile has landed; anything after a triangle with ALWAYS and depth
write; a pixel with ALWAYS; a pixel at the same depth; a pixel whose depth is written in the clock in which it is read.

`SKIPPED` (register `4C`) counts them. The frame's format is as before.

## Time

`forest`, in simulation, clocks:

| Leaves | order | before | now | a second | pixels left out |
|---|---|---|---|---|---|
| 400 of 96 x 60 pixels | nearest first | 2,072,259 | 1,184,398 | 70.4 | 1,151,458 of 1,569,546 |
| | at random | 2,070,495 | 1,390,082 | 59.9 | 798,166 |
| | farthest first | 2,080,513 | 2,080,685 | 40.1 | 0 |
| | nearest first, trilinear | 3,539,347 | 1,499,780 | 55.6 | 1,147,923 |
| 100 of 144 x 90 | nearest first | 1,253,312 | 853,864 | 97.6 | 495,765 of 853,540 |
| 900 of 38 x 24 | nearest first | 1,120,812 | 859,260 | 97.0 | 289,049 of 596,582 |

Of the pixels that could be left out if every depth landed at once, 96% and more are. `leaves`, everything mixed:
1.39 million clocks where it was 1.61.

## Checks

- The model does it with any delay (none, 40 pixels, 150, another for each pixel) on the 12,000 random tiles: immediate
  mode's image each time. 7 of 7 deliberate faults stopped.
- Which pixels the RTL leaves out is a matter of clocks. So the bench writes them down and the model goes through the
  frame again without them: then every count has to be the RTL's (pixels, those not drawn, set-ups for shading), none of them
  may be one that would have been drawn, and in `leaves` and `forest` nine tenths of what is possible have to be left out.
- `test_tile_quads.py`, new: the module by itself, 90 tiles at random and one where all is hidden: a quad a clock.
- **Block RAM read while it is written.** The look cannot avoid it, and in the FPGA what comes out then may be anything. In
  simulation it was the old depth, which does no harm. `ram_sync` now gives a wrong one there, for all its users: without
  the comparison of the two places the frames fail, with it all tests pass.
- Deliberate faults in the RTL: 21, of which 20 are stopped, by frames or by the new test. The other changes nothing
  (a bit taken from the quad behind: quads of two triangles never follow each other directly, which `tile_hsr` now asserts).
- 27 frames of old scenes: images and counts as before. The 24 without translucent triangles are the same to the clock, the three
  of `glass` differ by 0.04% at most: its quads go through the look too.
- All tests pass (45), lint is clean.
- On the board fewer triangles may be set up for shading than the model has, so scene files (now version 6) say how many
  pixels can be left out, and `hostlink.py` compares the set-ups only if none has been.

## Place and route

33,026 LUTs (32,544 before), 25,885 flip-flops (25,124), 147 block RAMs of 208 (143), 91 multipliers as before.
83.33 MHz needed:

| | worst | best | meet it |
|---|---|---|---|
| before (the alpha test) | 86.25 | 92.88 | 8 of 8 |
| with the look | 79.59 | 88.98 | 7 of 8 |
| and a shorter path in `tile_attr` | 63.16 | 90.98 | 6 of 8 |
| and its multipliers kept in the left half | 86.45 | 93.41 | 16 of 16 |

Nothing of the look is the slowest path in any of them. What was too slow stood in `tile_attr`, the shading's set-up, which it does not touch:

- The four bits below a number's first 1, for the MIP word: a shift of 72 bits by up to 67 in one clock. The quarter that
  has the first 1 is known a clock before, so that part of the shift is done then. The same result (2 million numbers at
  random, and all tests), no clock more.
- Its 24 multipliers. The placer has them at the left in two rows, of which one is nearly full (48 used), and now and then puts one at the
  other end of the chip: columns 105 and 114 in the two placements that failed, 11 of 16 ns on the wire. The
  placements before had such strays too (up to column 96), on paths that could bear it. `scripts/ram_floorplan.py` now keeps the 24
  in the left half of those rows.

## Left

- The board.
- A leaf's own holes are shaded: their alpha is known only then.
