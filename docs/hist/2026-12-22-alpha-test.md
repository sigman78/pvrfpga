# The alpha test

2026-12-21 and 22. The user: "lets do alpha test too - prepare a plan", then "agree, start spec and model" and
"go ahead". The plan, with what must stay exact and why, is `2026-12-21-plan-alpha-test.md`; this is what was built. In the
model, in the RTL and run on the board.

## How

| Module | What it does now |
|---|---|
| `tile_load` | keeps material word 7: the reference for Pass 2B, "there is one" for Pass 2A |
| `tile_hsr` | a triangle with an alpha test changes no depth and no block's word; after one, EQUAL lets nearer pixels through; `qd_won` says which pixels had won |
| `tile_quads`, `tile_shade` | carry that bit; the reference, depth function and write switch are in the shading record (field 20) |
| `tile_blend` | the tests: alpha against the reference, depth against the last one written there by a translucent pixel, or `won` if there is none |

Other than planned, the pixel pipeline was not touched. Nothing overtakes in it, so what the tests need waits in
a queue beside it, from when a pixel is sent until it is blended. No stage was added. `ID` reads format 4.

## Checks

- The bench holds the RTL to the model's image, and now also to its number of translucent pixels shaded and of
  those not drawn: pixels sent for nothing show in no image. `leaves` seeds 1 to 4 (4 with three quarters of
  the memory's time taken), `forest` 0, 1, 2, 5, 10, 20: all as the model.
- 27 frames of old scenes: the same line for line, clocks and all.
- The blender's own test: ten tiles with tests that fail, every alpha against every reference, every function around
  the depth that is there; worked out in Python by the specification.
- Deliberate faults in the RTL: 31 of 31 stopped, after one was missed at first. No frame had an *opaque* triangle whose
  material has a reference, which must mean nothing; the bench now gives `leaves` some. Two more were
  not stopped and are not counted: LEQUAL also letting nearer pixels through changes nothing, as they win there anyway;
  every depth sent to the blender one higher keeps their order, but for a pixel at 65,535, which no test has. In the model 15 of 15.
- All tests pass (44), lint is clean; no proof reads what has changed.

## Place and route

32,544 LUTs (32,329 before), 25,124 flip-flops (24,601), 143 block RAMs of 208 (141), 91 multipliers as before.
83.33 MHz over seeds 1 to 8: 8 of 8, 86.25 to 92.88 MHz (before: 86.54 to 93.59). The slowest paths are old ones:
in `tile_attr` (`first` to `sum`) in three seeds, in `tile_hsr` in five, of which three end in the block test's `p3_valid`,
as deep as it was.

## Time

`forest`, bilinear, nearest first:

| Leaves | clocks | a second | shaded | of those not drawn |
|---|---|---|---|---|
| 400 of 96 x 60 pixels | 2,072,259 | 40.2 | 1,569,546 | 88% |
| 100 of 144 x 90 | 1,253,312 | 66.5 | 853,540 | 81% |
| 900 of 38 x 24 | 1,120,812 | 74.4 | 596,582 | 75% |

The order changes next to nothing (2,070,495 to 2,080,513 for the first). Trilinear takes 3,539,347.

## On the board

The placement of seed 6 (92.88 MHz), into SRAM. Link test, memory self-test and memory test pass; `ID` reads
0x50560004. Each scene drawn three times and the last frame read back: the model's image at every pixel, with
its quads and shading set-ups. First frame of each:

| scene | clocks | a second |
|---|---|---|
| `leaves`, seed 1 | 1,629,971 | 51.1 |
| `leaves`, seed 2 | 1,664,209 | 50.1 |
| `leaves`, seed 3 | 1,648,134 | 50.6 |
| `forest` 0: 400 leaves | 2,117,355 | 39.4 |
| `forest` 10: 100 | 1,297,303 | 64.2 |
| `forest` 20: 900 | 1,169,461 | 71.3 |
| `sprites` | 1,336,779 | 62.3 |
| `glass` | 951,026 | 87.6 |
| `decals` | 650,583 | 128.1 |
| `town` | 738,494 | 112.8 |
| `switches` | 776,004 | 107.4 |
| `large` | 662,401 | 125.8 |

`demo`, 600 frames there and back: 59.5 a second with the display, 7.0 ms of drawing a frame, no frame with other
counts than the model's, first and last frame the model's image. The numbers of pixels shaded and not drawn are
held to the model in simulation only: no register counts them.

## Left

- Looking at the depths before shading (`2026-12-21-plan-alpha-test.md`, step 4): most of the last column.
