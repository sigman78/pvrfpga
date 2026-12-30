# The texture cache's block RAMs get their places, and more multipliers theirs

2026-12-22. The user: perhaps a RAM placement script; and could the memories stand around the core? No RTL changed: `scripts/ram_floorplan.py` only.

## Why

The texture cache with two lookups a clock (prototype, `2026-12-22-plan-two-textures.md`) met the clock with 14 of 16 seeds, and its routing took 10 to 37 minutes a seed, one not finished after 55. The placer had
its 32 texel RAMs in three rows, 24 and 48 tiles apart.

## What was tried

All with the prototype's netlist, but for the last row. MHz: worst / middle / best.

| Floorplan | Seeds that meet 83.33 MHz | MHz | Routing of a seed |
| --- | --- | --- | --- |
| as before | 14 of 16 | 83.15 / 91.39 / 94.65 | 10 to 37 minutes, one stopped |
| the cache's 40 RAMs in the rows y = 70 and 82, a way in each | **4 of 16** | 70.84 / 81.81 / 87.02 | 3 to 4 minutes |
| A: that, and the span and texture pipe multipliers held in a region | **16 of 16** | 84.88 / 91.46 / 94.45 | 2 to 5 minutes |
| B: A, and the hidden-surface multipliers held too | 8 of 8 | 85.93 / 91.69 / 95.08 | |
| A with the design as it is | **16 of 16** | 86.34 / 90.22 / 93.84 | 3 to 6 minutes (before: 4 to 6) |

The design as it is had 15 of 16 with the old floorplan (78.76 / 90.34 / 95.45), and 16 of 16 (85.07 / 92.02 / 95.45) with the same logic under other signal names. So for it the new floorplan is neither better nor worse
in the middle.

**Placed RAMs alone made it worse, by location and not by congestion.** The wires from the texel RAMs fell from 20 to 48 tiles (middle) to 2, all wire by 15%. But the texture pipe went down the chip to its cache, and took the
multipliers there; those of the spans, which had stood in the upper rows at the left, went up to 70 tiles from their registers. The slowest path of a seed was mostly two long wires with a multiplier between: 100 tiles in place of 33.

**The first column of the cache matters little**: 2, 8 and 14 differ by 1 to 3% in all wire (three seeds each, placement alone). 14 is taken.

## The memories around the core

The RAMs stand in four rows (y = 22, 46, 70, 82) and the multipliers in three (10, 34, 58), so a ring is not to be had, but a sandwich is: a way of the cache above the texture pipe's multipliers and one below, y = 46 and 70. About ten of the
frame's RAMs would have to leave row 46. Not needed now, not tried; to be tried if the second bilinear filter does not fit.

## A placement that hangs

Seed 13 of A with the prototype stopped in the placer's refinement ("at iteration #10") and used a core for 8 minutes without a line more. Stopped; seed 17 placed instead, so the 16 are 1 to 12 and 14 to 17. Why is not known; the regions may have to do
with it. It was one of 41 runs with A or B. `make seeds` stops a placement after 15 minutes now (`SEED_LIMIT`) and leaves it out; `make bit` has no limit, its seed 6 is 91.73 MHz.

Learned: placing one block moves its neighbours. After giving RAMs their places, compare where every group of multipliers stands before and after.
