# The passes overlapped, and a fill by the renderer

2026-12-21. Step 4 of "Order under the cap" in `2026-12-30-performance-record.md`: Pass 2A works on the tile
after the one Pass 2B shades, so a tile costs the longer of the two passes and not their
sum. And the PC fills the screen with a frame without triangles, not word by word.

## What is there

- `rtl/tile/tile_hsr.sv`: two sets of the four depth and tag memories. The pass fills the
  set it is told (`set`); Pass 2B reads the other one, at any time. Each set's comparison
  is with its own registers, and which set it is only says whose write counts, so nothing
  was added in front of the comparison.
- `rtl/tile/tile_load.sv`: Pass 2B's own copies, written with the same words: the triangles
  (44 bits x 4,096) and a vertex's place and exponent (32 bits x 4,096) read beside its
  attributes. Pass 2A's positions lost the exponent, which only the shading uses.
- `rtl/tile/tile_render.sv`: two sequencers where one was. Pass 2A's: the tile's list, the
  pass, then the wait until Pass 2B takes the tile. Pass 2B's: the wait for a tile, the
  pass, the colours to Pass 2C. A tile changes hands when 2A has it ready and 2B is done
  with the one before; the two sets of memories change roles in the same clock. An
  assertion says no pass is at work then. `TILE_CLOCKS` and `OVER` now count from one
  tile's leaving Pass 2B to the next one's.
- `sw/host/hostlink.py`, `pvr_fill`: a frame of 305 words without a triangle and the colour
  as `BACKGROUND`. `render` uses it for the colour that marks pixels never written (and
  reads three lines back, in case nothing was written at all); `fb fill` uses it when the
  bitstream has the renderer. The registers and the 305 words of memory are put back.
- Model and bench: scene `empty` (no triangle), and scene `looks`: 48 overlapping textured
  squares with a material each (see the faults). The bench prints how long each pass
  waited for the other.

## Numbers

Simulation, clocks a frame, the memory otherwise idle; "before" is step 3.

| Scene | Clocks | Before | Frames a second at 83.33 MHz | 2A at work | 2A waiting for 2B | 2B at work | 2B waiting for 2A |
| --- | --- | --- | --- | --- | --- | --- | --- |
| empty | 383,860 | - | 217 | 78,000 | 301,778 | 325,500 | 564 |
| plain | 384,920 | 494,181 | 217 | 164,430 | 215,960 | 325,589 | 1,087 |
| small | 429,294 | 567,561 | 194 | 169,126 | 211,437 | 350,073 | 774 |
| mesh | 552,154 | 938,838 | 151 | 387,162 | 121,510 | 508,568 | 1,985 |
| demo (100) | 554,552 | 731,457 | 150 | 191,830 | 356,761 | 535,452 | 594 |
| looks | 663,382 | - | 126 | 264,925 | 389,803 | 656,422 | 1,087 |
| town | 737,917 | 1,100,803 | 113 | 413,908 | 270,141 | 634,776 | 44,450 |
| switches | 749,211 | 1,199,408 | 111 | 510,421 | 184,062 | 635,966 | 53,652 |
| fine | 771,508 | 972,697 | 108 | 289,668 | 440,901 | 642,451 | 40,003 |
| random | 1,038,241 | 1,411,501 | 80 | 984,368 | 300 | 373,911 | 612,587 |
| large | 1,813,815 | 2,152,620 | 46 | 1,794,443 | 300 | 339,379 | 1,457,124 |

- `town` is a third faster, `mesh` 41%. In all scenes but `random` and `large` Pass 2B is
  now what a frame takes, and Pass 2A waits for it.
- `random` and `large` are Pass 2A's quads (step 5, the walk): 2B waits for most of the
  frame.
- The floor is the flush: a frame without a triangle takes 383,860 clocks, 1,280 a tile,
  which is 1,024 words at the rate the memory takes them. Pass 2B's 1,085 clocks a tile are
  below that already.
- With three quarters of the memory's time taken by another reader nothing is gained
  (`town` 1,955,226 for 2,008,541): there the flush and the texture reads are the frame.

Place and route: 138 block RAMs of 208 (66%; 114 before), 87 multipliers, 27,200 LUTs
(32%). **1 of 8 seeds meets 83.33 MHz** (seed 5, 84.92 MHz; 73.8 to 84.9, middle 80.8),
where 4 of 8 did after step 3. Seed 5 is the Makefile's now. In every placement the slow
paths are the same kind: a word out of one of the wide frame memories (attributes,
positions, triangles: 12 to 24 block RAMs each, 6.2 ns from the clock to the output) to the
first register behind it, about 6 ns of wire. Nothing in step 4's logic is on the list; it
is the 24 block RAMs more, spread over the same rows as the multipliers. This is the open
end of this step: a seed that passes is not a margin.

## Faults put in on purpose

Eighteen, one at a time, against `fine`, `odd`, `town`, `live`, `switches` and `looks`:
six in the sets of memories (which set is read, cleared, written, whose depth is kept
without depth write, the read addresses), six in the sequence (the sets never change
hands, 2A does not wait, the flush or the shading at 2A's tile, the count of pixels not
started anew, a tile taken before its flush began), six in the copies and the materials.

Two passed at first:

- Vertices 1 and 2 exchanged in the shading's copy of the triangles. This one cannot show:
  the set-up exchanges them by the area's sign and gives the same planes. With vertices 0
  and 1 exchanged 7,497 of 7,501 records differ.
- **The upper four bits of a triangle's material lost.** No scene had more than 11
  materials, so nothing above 15 was ever looked up: a hole from step 2 on. The scene
  `looks` has 48, different in MIP bias, fog, depth test and depth write by their number.
  With it this fault is stopped in the shading's copy and in Pass 2A's, and so is a lost
  address bit in the load of materials.

All eighteen are stopped now but the one that cannot show.

## On the board

15:00, both vgafpga sessions' "ok, free" (one said "wait" for its own check first); SRAM
load, seed 5, the flash not written, released after. `test` and `memtest` pass. `render`
of `empty`, `plain`, `town`, `live`, `mesh`, `switches`, `small`, `fine`, `looks`: the
framebuffer read back is the model's image in every pixel, counters the model's, each
after the renderer's own fill with the marker colour. `fb fill`: 0.02 s, all 307,200
pixels read back right. `play` of 600 demo frames there and back: 59.5 a second (the
display's rate), a frame drawn in 7.0 ms on average where it was 9.2.

Clocks a frame with the display reading the same memory (step 3 on the board in brackets):

| Scene | Clocks | Frames a second |
| --- | --- | --- |
| empty | 484,753 | 171.9 |
| plain | 485,628 (536,052) | 171.6 |
| small | 520,091 (607,418) | 160.2 |
| mesh | 592,130 (943,220) | 140.7 (88.3) |
| live | 621,904 (800,993) | 134.0 |
| looks | 668,498 | 124.7 |
| town | 777,201 (1,136,204) | 107.2 (73.3) |
| switches | 788,535 (1,228,618) | 105.7 |
| fine | 840,484 (1,069,640) | 99.1 |

With the display on, the floor is 485,000 clocks: the flush shares the memory with it.

## Not done

(The timing margin was fixed the same day by placing the block RAMs:
`2026-12-21-block-rams-placed.md`.)

- Timing has no margin (above). The vgafpga session has written down what worked there for
  memories of many block RAMs ([vgafpga's `docs/timing-notes.md`](https://github.com/sigman78/fpga3d/blob/main/docs/timing-notes.md): the choice among RAMs
  before the first register, and the RAMs of a memory placed next to each other); not
  tried here yet.
- Pass 2B takes a tile only when the one before is wholly out of it; the tags of the next
  could be read while the last pixels are still in the pixel pipeline.
- The walk (step 5), and the set-up unit that overlaps triangles (17).
