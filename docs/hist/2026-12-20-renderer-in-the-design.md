# The renderer in the design, and the clock it runs at (2026-12-20)

Phase 2. `tile_render` is in `pvr_core` (bus target 0x04; two ports of the memory
arbiter: the passes, the texture cache), the design builds for the board, and its system
clock is 83.33 MHz from here on, not 100.

## The clock

With the renderer in, the first place and route gave 51 MHz. Nineteen rounds of cuts
later the design places at 84 to 98 MHz over 16 seeds (middle 94), and none of the 16
meets 100. One state on the way met it with 3 seeds of 8 (100.2, 104.6, 105.1 MHz); a
small clean-up after that moved it back. What is slow now is no longer one path: the
slowest of a placement is as often in the frame taken over (the serial link's divider to
the register bus, 83% of it wire) as in the renderer, with five or six logic elements and
8 to 9 ns of wire. That is the placer's spread, and what helps there is floorplanning or
many more seeds, which is past "do not go overboard" (decision 1 in `2026-12-20-plan.md`, which
names this fall-back). At 83.33 MHz every one of the 16 placements would pass; the build's
own reaches 91.6 MHz.

The cuts, all checked by the frame bench (every pixel and counter equal to the model's):

| what was slow | what was done |
|---|---|
| "wait" from the pixel pipeline back through every stage of the shading feeder to Pass 2A's block RAM enables (51, then 59 MHz) | Two short queues with credit counts: before the stage that decides (pixels with tag and depth) and before the pipeline (finished pixels). Between them nothing waits. `room` flags in registers |
| block RAM words into logic (counts, lists, depth and tag) | A register after each; the read for Pass 2B is two clocks |
| 16 keys compared, a miss decided, the stall made, in one clock | Stage U compares, stage W decides. When a fetched record replaces a key, the pixel in U has its one changed match bit put right |
| multiplication and addition in one clock: plane values, depth set-up, fog, trilinear blend, bilinear filter | A stage each. The pipeline is 42 stages for the sibling's 38 |
| the arbiter's "ready" and "whose answer" into the passes' state machines | Requests and answers through register stages |
| register bus decode into the cache and the arbiter | `go`, `forget`, fog table writes a clock late |
| 20 x row in the binner, colour + 1 before a multiplier, row and frame end in Pass 2A's walk | Shifts; a stage earlier; flags a clock ahead |

Cost in clocks: a frame of the plain scene 947,045 (937,077 before), town 1,579,306
(1,568,058). At 83.33 MHz: plain 88 frames a second, boxes 62, small 59, town 53,
layers 44, random 38, large 15. The fixed 3,140 clocks a tile (clear, 1,024 pixels
shaded, 1,024 words flushed with 32 row changes) is two thirds of a simple frame: that,
and Pass 2A's walk of whole boxes, is where frame time is to be had, more than in the
clock.

Size: 14,038 LUT4 (16%), 12,997 registers, 51 block RAMs of 208, 43 multipliers of 156.

## Faults put in on purpose

Ten in the new logic. Seven stopped by the frame bench. Three not:

- "U takes a pixel in the clock a key changes" and the old open one, "a record written
  while R reads the cache": both cannot happen (a fetch is 40 words; everything behind
  has come to a stand after ten clocks). The guards are gone, the argument is an
  assertion that every bench run checks.
- "bank register frozen in Pass 2A": a left-over condition; removed with the two enables
  that were always high.
- "flush done before its last word has left": equivalent, the sequencer's own next steps
  cover it. Kept, with an assertion that nothing is on its way when the frame is done.

## Next

The PC's side (records and textures into memory, the renderer's registers), then the
board: the vgafpga session is asked first, as agreed. The SDRAM pin timing for 83.33 MHz
(phase 255) is the sibling's measurement on this board; `scripts/sdram_scan.py` and the
self-test confirm it before the first frame.
