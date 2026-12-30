# The second MIP level only where it counts

2026-12-22. Idea 19 of `../goal-10k-tri.md`, found by both reviews of dual texturing (`2026-12-22-plan-two-textures.md`). The user: proceed.

## What was wasted

Trilinear is a blend of two MIP levels, and a pixel goes to the texture unit once for each. The second level's weight is 0 where the pixel is nearer than level 0, at the
last level, or exactly on a level: about half of the trilinear pixels of `halls`. They went twice all the same.

## What there is now

The pipeline has to know before it takes a pixel whether it comes twice. The level was worked out inside, beside the division. Now `rtl/shade/rast_level.sv` does it
in front, in the four clocks after `tile_shade`'s last stage: the level, the sixteenths to the next, and whether the next one counts. The pixel carries those 9 bits in place of the 16 of
the triangle's number, and the arithmetic is gone from `rast_persp`, not there twice.

The pixel does not wait for them in registers. It goes into the queue in front of the pipeline at once, and its level into the same word four clocks later
(`rtl/common/fifo_late.sv`). There was room: `on_the_way` counts pixels from much earlier on.

The first form had a second queue beside the first. Each had to see whether the other had a word, and that became the slowest path of the design
(`u_levels.out_valid` to `u_queue.out_valid`, 83.66 MHz, among the slowest in 14 of 16 placements).

155 LUT4 more (19,411), 78 registers fewer (25,994), block RAMs and multipliers as before (151, 91).

## Time

Simulation, clocks a frame. `halls` is the mean of eight places:

| | before | now | |
| --- | --- | --- | --- |
| `halls` trilinear, light maps | 1,067,910 | 916,470 | -14.2% |
| `halls` trilinear, no light maps | 723,576 | 586,844 | -18.9% |
| `halls` bilinear, light maps | 762,574 | 764,056 | +0.2% |
| `halls` bilinear, no light maps | 448,611 | 448,866 | +0.1% |

`demo` -24.5%, `live` -23.1%, `town` -15.4%, `switches` -14.1%, `street` -11 to -15%, `sprites` -9 to -10%, `glass` -4%, `looks`, `leaves` -2%. Frames without trilinear take up to
0.2% more: a pixel is there four clocks later. Under a loaded memory the gain is mostly gone where the memory is what the frame waits for (`town` 0, `street` -0.3%). Blocks fetched: three or so fewer a frame.

## Checks

- The images are the model's in 46 frames and 32 of `halls`. The model leaves the second level out as well, so the blocks it counts are still the RTL's.
- `formal/rast_level.sby`: for every Q, base and last level the module gives what its definition says. `formal/fifo_late.sby`: both parts of a word belong together, in order, and hold still.
- `test_rast_level.py`, new, holds the level to the Python model. `test_rast_persp.py` and `test_shade_pipe.py` now get the level given.
- **A gap, found by faults.** Two expressions (which is the last level; is it trilinear at all) went from the pipeline, where 4,000 recorded pixels test them, to `tile_shade`, where only frames do. A
  fault in either could get through: no frame had a texture without levels under a material with MIP on. The new scene `levels` has every combination, and `odd` has
  the switches for a texture on materials without one.
- 25 deliberate faults, 22 stopped. Two of the other three change nothing: a check for the texture that `tile_attr` makes already, and "below level 0" where "beyond the last"
  is true as well. The third is a missing reset of `l_valid`; it would matter only for a reset in the middle of a tile, which no test does.

## Clock

16 seeds each, worst / middle / best in MHz:

| | meet 83.33 | |
| --- | --- | --- |
| before (b8d6586) | 16 of 16 | 86.40 / 91.02 / 94.90 |
| two queues side by side | 15 of 16 | 81.54 / 90.40 / 94.41 |
| one queue with a late part (now) | 16 of 16 | 87.14 / 90.65 / 94.82 |

The miss of the second line was in the hidden-surface unit's set-up, not in what was new; the queues were at 83.66. Now no register of the level, the queue or the division
is among the slow ones. Placed from exactly the source that is committed. Not on the board.
