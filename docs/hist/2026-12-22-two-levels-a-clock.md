# Both MIP levels of a trilinear pixel in one clock

2026-12-22, branch `dual-texturing`. The user: proceed with dual texturing, in the order proposed: first the second bilinear filter, for trilinear alone, then two textures. This is the first.

## What it is

A pixel of two MIP levels went through the texture pipe twice. Now it goes once. The division is shared: the next level's u and v are this level's shifted right by one more, exactly, since both are rounded down. From
there each level has its own way: place, addresses, four texels, bilinear filter (`rast_bilinear.sv`, used twice). The cache takes eight words a lookup (the prototype of `2026-12-22-plan-two-textures.md`): its write port reads while nothing is
written. The two colours are blended in the two stages where the first used to wait for the second. The pipe is as long as before.

**The cache's rule changed**: of a set's two blocks the one goes that was not *filled* last (before: not *used* last). 2 to 3% more blocks in `halls` and `street`, elsewhere none.
**A lookup can push out a block of its own**, when a block of the one level and one of the other are of the same set. It then fetches it again, and ends, since each level has at most one block in a set. The model does the same. It did not
happen in any of the frames counted, so the unit tests bring it about.

## What it gives

`halls`, mean of eight views. Simulation, clocks:

| | before (0107e4e's design) | now |
| --- | --- | --- |
| trilinear, no light maps | 586,844 | **458,015 (-22.0%)** |
| trilinear, light maps as a second pass | 916,470 | **775,808 (-15.3%)** |
| bilinear, light maps | 764,056 | 765,733 (+0.2%) |

The estimate for the first (Fable's) was 459,000. Others: `looks` -39%, `wraps` -17%, `street` -10 to -13%, `town` -10%, `switches` -8%, `live` -8%, `demo` -4%; none slower by more than 0.3%.

On the board (39 frames, all the model's image), the third frame after loading:

| | before | now | frames a second |
| --- | --- | --- | --- |
| trilinear, no light maps | 634,647 | 540,204 (-14.9%) | 131.3 to 154.3 |
| trilinear, light maps | 941,243 | 803,984 (-14.6%) | 88.5 to 103.7 |
| bilinear, light maps | 780,512 | 788,052 (+1.0%) | 106.8 to 105.7 |
| bilinear, no light maps | 527,243 | 532,919 (+1.1%) | 158.1 to 156.4 |

**Why the board gains less without light maps: the display.** It reads a line of 640 words every 2,667 clocks from the memory that the finished tiles are written to. The table above is without it. With `-load 1`, which is a reader like it:

| | before | now |
| --- | --- | --- |
| trilinear, no light maps | 689,678 | 603,299 (-12.5%) |
| trilinear, light maps | 986,214 | 840,756 (-14.7%) |
| bilinear, light maps | 820,924 | 823,807 (+0.4%) |
| bilinear, no light maps | 591,287 | 592,531 (+0.2%) |

The board takes 4 to 11% less than that (the bench's reader has no pause between the pictures, the display has). Without light maps trilinear is now within 2% of bilinear: what is left is the memory, not the texture pipe. **What is to be faster is judged with `-load 1`
from here on.** A single frame on the board varies by about 5% from one run to the next.

## Cost and clock

21,995 LUT4 (+2,579), 27,688 registers (+1,688), 153 block RAMs (+2, the pipe's queue), 91 multipliers (as before).

16 of 16 seeds meet the system clock: 87.15 / 91.96 / 94.83 MHz (worst / middle / best). **Seed 8 misses the video serialiser's clock** (120.71 of 125 MHz), so 15 of 16 can be used. That clock had 132 MHz and more in the 64 placements before that were looked at. `seed_table.py`
looked at the system clock alone; it names the others now, and seeds without a result. Seed 6, the default: 92.63, and 128.4 for the serialiser.

## The placer's hang, explained

The first round had seeds 3 and 6 hang where seed 13 had before (`2026-12-22-cache-floorplan.md`), and seed 11 did not get its last 5 wires routed in 20 minutes. nextpnr's source (`placer1.cc` of our version, b6726e72) says why for the hang: a swap in the refinement
asks for the region of the cell it moves, not of the one that has to make room, so a cell can end outside its region. For its next move the placer goes to the nearest point of the region and tries sites a few tiles around it until one fits. The
regions ended at y = 24 and 60, between the rows of multipliers (10, 34, 58): with none in reach it tries for ever. The script now moves each side in to the outermost row or column of multipliers. Then there is always one. All 16 seeds placed.
That it was this loop follows from the source, from the multipliers found outside their region (3 of 2,530) and from the hangs being gone; the hung process itself could not be looked into.

## Checks

- 46 frames and 32 of `halls` the model's image; proof of the cache; all unit tests, lint, the model's own tests.
- **New in the bench:** the blocks each lookup asks for, added up over the frame, against the model's. Before, it replayed what the RTL asked for, and a fault that asked for the next level's blocks for every pixel passed all frames.
- New unit test: a pixel of two levels is its two levels weighted, for all wrap modes, both filters, all formats, long and narrow textures.
- 21 deliberate faults: 19 stopped by the unit test of the pipe (2 of them only by the new test), 2 by the frames (asking for blocks nobody needs; the wrong quarter with nearest filtering, by `glass` alone).
