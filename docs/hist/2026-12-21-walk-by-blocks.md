# Pass 2A walks by blocks

2026-12-21. Step 5 of "Order under the cap" in `2026-12-30-performance-record.md`, planned in
`2026-12-21-plan-walk-by-blocks.md`: Pass 2A no longer visits every quad of a triangle's bounding box. The
tile is 4 x 4 blocks of 8 x 8 pixels, and a block is left out if the triangle has no pixel
in it or cannot win one.

## What is there

- Model first. A study beside the model's walk (`sim/ref_model/walk.hpp`, printed by
  `pvr_ref indexed`) counted five forms of the walk in every scene, in the order given and
  nearest first. Then the chosen form became the definition: `Hsr::triangle` in
  `sim/ref_model/pipeline.cpp`. The old walk stays behind a switch, and `pvr_ref test`
  holds the new image to the old one for every scene.
- The rule. A block is outside if one edge function is negative at the corner pixel where
  it is largest. It is hidden if the triangle's depth at its nearest corner pixel is not
  nearer than the block's word, a depth none of the block's 64 pixels is beyond. The word
  starts at "farthest" and goes down only when a triangle that writes depth covers the
  whole block (to the triangle's depth at its farthest corner). A triangle without depth
  test is never left out by depth, and where it writes it raises the word.
- The wrap. A triangle thinner than a pixel has depth steps of any size, and its plane
  wraps within 32 bits; the corners then say nothing about the pixels between. The test:
  nearest corner plus the way to the farthest (seven steps across and down, without their
  signs) must not carry out of 32 bits. If it does, the block is not tested by depth, and
  a triangle without depth test sets its word to "farthest".
- `rtl/tile/tile_hsr.sv`: the blocks the box touches are looked at a clock each, in four
  stages ahead of the quads: the block's first pixel, its corners, the depth word, the
  word's write. A block that is taken waits in the third stage until the walk is at the
  last quad of the block before, so it costs no clock of its own. 16 words in registers,
  one set (only Pass 2A reads them; cleared with the tile).
- Scene `blocks`, for the faults below.

## Numbers

Quads in the model (443 triangles in `large`; the bench draws 318 of them):

| scene | box | by blocks | |
|---|---|---|---|
| `large` | 2,283,919 | 435,956 | 19% |
| `random` | 899,252 | 418,897 | 47% |
| `layers` | 669,050 | 366,782 | 55% |
| `town` | 253,577 | 178,179 | 70% |
| `mesh` | 194,360 | 168,450 | 87% |
| `fine` | 21,256 | 20,707 | 97% |

Clocks a frame in the bench at 83.33 MHz, step 4 and now:

| scene | step 4 | now |
|---|---|---|
| `large` | 1,813,815 (46 a second) | 655,843 (127) |
| `random` (seed 2) | 1,038,241 (80) | 626,509 (133) |
| `town` | 737,917 | 728,897 |
| `switches` | 749,211 | 735,604 |
| `mesh` | 552,154 | 552,182 |
| `fine` | 771,508 | 771,543 |
| `small` | 429,294 | 429,347 |
| `demo` | 554,552 | 554,639 |
| `empty` | 383,860 | 383,860 |

The scenes of small triangles pay one clock a triangle and tile (28 to 87 clocks a
frame). `large` is still limited by Pass 2A: 636,375 clocks, and Pass 2B waits 298,535 of
its 339,379.

Place and route: 30,275 LUTs (36%; 27,200 at step 4), 87 multipliers and 138 block RAMs as
before. I had estimated a few hundred LUTs; it is about 3,000. Eight seeds with the
floorplan: 8 of 8 meet 83.33 MHz, 86.01 to 94.15, middle 88.97 (before: 88.10 to 94.06,
middle 90.21). The first build read the word, compared and wrote it in one clock and was
the slowest path in 7 of 8 seeds (84.08 to 91.02); the word as the stage before read it is
now kept in a register, which is right because nothing else writes that block's word in
between.

`make check` passes: 20 frames the model's image in the bench (quads, set-up records and
counters as the model has them), the model's tests, cocotb, the proofs.

## Deliberate faults

19, each in `tile_hsr.sv`, each run through the bench. 18 are stopped. Four passed at
first and showed what the scenes lacked; scene `blocks` stops them.

| fault | stopped by |
|---|---|
| largest corner taken where the edge is smallest | image, quads |
| every block taken as covered | image, quads |
| a wrapped depth plane trusted | image, quads |
| a triangle without depth test left out by depth | image, quads |
| equal depth not left out | quads (only with `blocks`) |
| a triangle without depth write lowers the word | image, quads |
| no depth test: the word not raised | image (only with `blocks`) |
| no depth test and a wrapped plane: word not set to farthest | image (only with `blocks`) |
| the span without its sign | image, quads |
| nearest corner: the sign of the step across turned | image, quads |
| the box's first column not reached (edges) | image, set-ups |
| the box's first row not reached (depth) | image, set-ups |
| the last block walked to its end | quads |
| the words not cleared with the tile | image, quads |
| a quad's address: block row and column exchanged | image, set-ups |
| the blocks do not wait for the walk | image, quads |
| the word gets the nearest depth | image, quads |
| a block's step down taken from the step across | image, quads |
| "covered" taken for "not wrapped" | passes: cannot show |

The last one cannot show: a block that the triangle covers has all four corners inside
it, so its depths there are real depths, and those do not wrap.

## On the board

Seed 7, 92.42 MHz, loaded into the SRAM (the user gave the board for this run; one vgafpga
session had answered "wait"). Link test and memory test pass. Ten scenes drawn and read
back, each the model's image at every pixel, with the model's count of quads and shading
set-ups:

| scene | clocks | a second | quads |
|---|---|---|---|
| `large` | 662,401 | 125.8 | 376,882 |
| `random` | 647,943 | 128.6 | 402,434 |
| `town` | 747,428 (777,201 at step 4) | 111.5 | 178,179 |
| `switches` | 772,325 | 107.9 | 256,113 |
| `blocks` | 480,931 | 173.3 | 231,042 |
| `mesh` | 595,724 (592,130) | 139.9 | 168,450 |
| `fine` | 855,083 (840,484) | 97.5 | 20,707 |
| `looks` | 667,689 | 124.8 | 112,063 |
| `small` | 545,531 | 152.8 | 46,449 |
| `empty` | 485,218 (484,753) | 171.7 | 0 |

(The display reads the memory as well on the board, which is why these are above the
bench's and move by a percent or two from run to run.) The demo's 600 frames played: 7.0
ms a frame on average, 7.1 the longest, no frame with a count of quads other than the
model's, frames 0 and 599 read back as the model's image.

## Left open

Nearest-first order from the PC, the exact farthest depth of a block, first and last quad
of a row: counted in `2026-12-21-plan-walk-by-blocks.md`, none built. Only `large` would gain.
