# Shading set-up on the board

2026-12-21. Step 3 of "Order under the cap" in `2026-12-30-performance-record.md`: Pass 2B no longer reads a
shading record a triangle from the SDRAM. The board makes a triangle's colour and texture
planes and its MIP word from the vertices, for the triangles that are visible, and starts
on a triangle before its first pixel is due. The PC sends the frame and nothing else.

## What is there

- `rtl/tile/tile_load.sv`: the load now keeps everything of the frame: the attributes (96
  bits x 4,096 vertices), a vertex's exponent beside its position, and the materials whole
  (64 bits x 256). The attributes are a part of their own between positions and triangles.
- `rtl/tile/tile_attr.sv`, new: one triangle from its number to the 40 words Pass 2B used
  to fetch. Three vertices and the material out of block RAM; the area, its sign (vertices
  1 and 2 change places) and its reciprocal as in `tile_setup`; Q, S and T brought to one
  scale by the vertices' exponents; then the six planes one behind the other through one
  line of 13 stages (18 multipliers): two cross products, times the reciprocal, shifted and
  rounded, and the start worked out from the rounded steps and vertex 0. A colour goes
  through the same stages as S, T and Q, as its value times 65,536. The MIP word after
  that: eight products of 34 x 34 bits through one multiplier, the larger part or 7/8 of it
  plus half the smaller, the place of the first 1 and a table of 16. 44 clocks without a
  texture, 47 with a fixed level, 70 with the MIP word. It is the model's `board_setup`,
  bit for bit.
- `rtl/tile/tile_shade.sv`: the fetch from the SDRAM is gone. The tags are read up to 64
  pixels in front of the pixel being worked on. Which triangles count as kept is decided
  there, in the pixels' order, with 16 keys and the model's rule (the one set up first goes
  first), so the count of set-ups is the model's. The records have 32 places, taken in
  turn, and a pixel carries its record's place: a place is reused only when no pixel on its
  way can still mean what was there, which holds while at most 16 pixels that began a
  triangle are on the way; the reading of tags stops before that.
- `rtl/tile/tile_render.sv`: `SHADE_BASE` (`0C`) is gone, and with it the passes' reads of
  the SDRAM: after the load only the texture cache reads, and the flush writes.
- Bench: every shading set-up is compared with the model's record, word for word, as the
  geometry's already was; it also prints the clocks of each pass and how many of Pass 2B's
  had a pixel waiting for a set-up. A scene `fine`: the mesh on 150 x 150 pixels, triangles
  a pixel or two across.
- PC: `pvr_ref export` and `frames` write the frame alone (scene file version 4, frames
  version 3); `hostlink.py render` and `play` send it and refuse a bitstream that still
  wants shading records. A frame in `play` is three register writes.

## Numbers

Simulation, clocks a frame, the memory otherwise idle. "Before" is step 2.

| Scene | Triangles | Shading set-ups | Clocks | Before | Load | Pass 2A | Pass 2B | of it waiting for a set-up |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| plain | 2 | 2 | 494,181 | 493,862 | 790 | 164,430 | 325,889 | 89 |
| demo (100) | 21 | 12 | 731,457 | 731,263 | 1,372 | 191,830 | 535,179 | 321 |
| small | 1,396 | 1,719 | 567,561 | 622,215 | 44,986 | 169,126 | 350,373 | 24,573 |
| town | 2,053 | 1,749 | 1,100,803 | 1,099,980 | 49,111 | 413,908 | 634,722 | 67,480 |
| switches | 2,056 | 1,818 | 1,199,408 | 1,198,788 | 49,977 | 510,421 | 635,934 | 70,415 |
| random | 1,512 | 2,636 | 1,411,501 | 1,492,498 | 49,860 | 984,368 | 374,211 | 48,411 |
| mesh | 4,050 | 6,927 | 938,838 | 1,133,977 | 39,732 | 387,162 | 508,868 | 183,068 |
| fine | 4,050 | 7,501 | 972,697 | - | 37,199 | 289,668 | 642,751 | 316,951 |
| large | 318 | 561 | 2,152,620 | 2,166,389 | 15,436 | 1,794,443 | 339,679 | 13,879 |

What the table says:

- **The load doubled**, from about 24,000 to 49,000 clocks for a frame of 4,096 vertices: the
  attributes are two thirds of a vertex. That is what `town` and `switches` pay, and it is
  as much as they gain, so they stand where they were.
- **Scenes without textures gained**: `mesh` 17% (88.8 frames a second for 73.5), `small`
  9%, `random` 5%. A set-up there is 44 clocks, and most of it is over when the first
  pixel comes.
- **With textures a set-up is 70 clocks and the unit does one at a time.** A pixel still
  waits where new triangles come faster than that. It is 6% of `town`'s frame, 20% of
  `mesh`'s, a third of `fine`'s (idea 17 in `goal-10k-tri.md`).
- **Pass 2B's time in `town` is not set-up.** Of its 635,000 clocks 307,000 are the pixels
  themselves at one a clock, 67,000 wait for a set-up, and the other 260,000 must be mostly
  the pixel pipeline waiting for texture blocks (not counted by itself; `plain`, without
  textures, has 19,000 beyond its pixels). Pass 2A is 414,000. So the next step (the two passes
  at the same time) is where `town` gains, not a faster set-up.
- **With another reader on the memory the gain is large**, because the passes no longer
  share it: with three quarters of the memory's time taken, `town` 2,008,541 clocks for
  2,450,911 and `mesh` 1,869,307 for 3,584,235. With a reader like the display: `town`
  1,138,322, `mesh` 952,884.

Place and route: 114 block RAMs of 208 (55%; 88 before), 87 multipliers of 156 (63
before), 26,400 LUTs (31%; 21% before). The first placement gave 69.0 MHz. Three rounds:
which plane is in which stage counted in registers of its own, not worked out of the
clock's number (74 to 77 MHz over four seeds); the comparison of a tag with the 16 keys and
the decision taken from it in two clocks, with the one case put right in the second (the
pixel in front took a key in between), and the place of the MIP length's first 1 in two
clocks (78 to 82); the last tile's column and row in registers (4 of 8 seeds meet 83.33
MHz: 80.3 to 85.9 with one at 67.8). Seed 8 is the Makefile's now, 85.86 MHz. What is slow
in every placement is a word's way from the attributes' block RAMs to the register behind
them: 24 memories, spread out.

## Faults put in on purpose

Twenty-five at first, one at a time in a copy of the tree, against `odd`, `town`, `live`,
`demo`, `switches`, `random` and `small`: sixteen in the set-up's arithmetic (rounding, the
half unit, the exchange of vertices, exponents, the sign of S, each part of the MIP word, a
product's middle part, a mode bit), six in the looking ahead, three in the load. Twenty-four
were stopped, the arithmetic ones by image and by the record comparison both (the fewest
records caught were 6, for S shifted without its sign).

One was not: the reading of tags never stopped for want of places. No scene had more than
16 new triangles within 64 pixels. The scene `fine` has, and stops it, by the assertion
that says so. Four more went in after the
decision at the keys was split over two clocks, three in that logic and one in the search
for the first 1; all four are stopped. Twenty-nine in all, none passes now.

## On the board

Run at 14:00 the same day, with both vgafpga sessions' "ok, free" (SRAM load, seed 8, 85.86
MHz; the flash not written; released after). `hostlink.py test` and `memtest` pass.
`render` of `plain`, `town`, `live`, `mesh`, `switches`, `small` and `fine`: the framebuffer
read back is the model's image in every pixel, and quads, shading set-ups and triangles
loaded are the model's; `live`'s 15 passes leave every texture word the model's. `play` of
600 demo frames, there and back: 1,200 frames at 59.5 a second, no frame with a wrong count
of quads, frames 0 and 599 read back right.

Clocks a frame with the display reading the same memory (step 2 on the board in brackets):

| Scene | Clocks | Frames a second | The load |
| --- | --- | --- | --- |
| plain | 536,052 (525,365) | 155.5 | 791 |
| small | 607,418 (731,713) | 137.2 | 60,005 |
| live | 800,993 (798,490) | 104.0 | 2,145 |
| mesh | 943,220 (1,348,436) | 88.3 (61.8) | 43,517 |
| fine | 1,069,640 | 77.9 | 48,933 |
| town | 1,136,204 (1,193,380) | 73.3 (69.8) | 64,758 |
| switches | 1,228,618 (1,285,919) | 67.8 | 66,276 |

`mesh` is no longer at the 60 line: 30% fewer clocks than with step 2. `town` gains 5% on
the board where it gained nothing in simulation: with the display on the memory, the
shading records' fetches cost more than they did alone.

## Not done

- The set-up unit takes one triangle at a time (idea 17).
- Positions and triangles are read by Pass 2A's set-up or by Pass 2B's, whichever pass it
  is. When the passes run at the same time (step 4) they need a memory each, or turns.
- A word from the attributes' memory to its register is the path that decides the clock.
