# The blender's memories: a bypass that nobody needs

2026-12-22. The worst path after `2026-12-22-leading-zeros.md`: the blender's block RAMs to the dither and to `there_3`, 84.22 MHz with seed 1. The user: look at it
before the two-way cache.

## What was slow

5.8 ns until the RAM's word is there, 4 to 5 ns of wire, and two cells. One cell chooses between the two tiles. The other was the synthesis tool's:
for a memory read and written with one clock it adds registers, a comparison and a cell behind every output bit, so that a read of
the word being written gives the new one. `ram_sync` says in its header that such a read is not to be used; the tool was not told.
`ram_dual_clock` has had the attribute (`no_rw_check`) from the start.

The wire is long because the RAMs stand in the last row (y = 82) and their registers at y = 41 to 45: the two rows near by are full (50 to 52
of 52 sites), mostly with the frame's memories that `scripts/ram_floorplan.py` puts there. The row at y = 70 has about 21 sites free.

## First for every memory, which was wrong

`no_rw_check` went into `ram_sync` for its 14 users, and was committed (af7f763) before its placements were done. They say: 13 of 15 seeds
meet the clock, 81.45 to 93.94 MHz (16 of 16 before). The blender's path was better, but two others were worse. The bypass also puts registers in front of the RAM's write
side. Where a write comes out of registers they are a waste; in `tile_hsr` and `tile_load` it comes out of logic, and without them
that logic and the way to the RAM were one path: the worst of the hidden-surface banks' write address fell from about 170 MHz to 83.2, that of the loader's
positions from about 156 to 88.4. The miss with seed 5 is this. The one with seed 7, which `make bit` uses (83.06), is in `tile_shade`'s
multipliers, which are not slower in the middle: the luck of that placement.

## What there is now

`ram_sync` has a parameter, `BYPASS`, on unless it is turned off. It is off for the blender's two memories and for the one in `tile_quads`, whose writes
come out of registers. No clock more; 192 of 19,121 LUT4 and 131 of 25,978 registers fewer.

## Is it safe

Nothing may depend on what a read returns in the clock its word is written. In simulation it is the old word with every bit turned over. The 38 frames
were drawn twice more, with the new word (what the bypass gave) and with noise there: the bench's whole output is the same each time.
Lint and all tests pass.

## Clock

16 seeds each, worst / middle / best in MHz:

| | meet 83.33 | | `there_3` worst | dither worst |
| --- | --- | --- | --- | --- |
| before | 16 of 16 | 84.22 / 89.77 / 93.69 | 84.2 | 84.2 |
| no bypass anywhere (af7f763, 15 seeds) | 13 of 15 | 81.45 / 89.58 / 93.94 | 93.4 | 91.3 |
| no bypass in three memories (now) | 16 of 16 | 86.26 / 92.12 / 95.44 | 93.6 | 93.9 |

The worst is now in the hidden-surface unit (`p3_valid`, 86.3).

Learned: no commit of a change made for the clock before its placements are read.
