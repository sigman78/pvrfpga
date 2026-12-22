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

## What there is now

`no_rw_check` in `ram_sync`, for its 14 users. No clock more; 949 of 19,121 LUT4 and 576 of 25,978 registers fewer.

## Is it safe

Nothing may depend on what a read returns in the clock its word is written. In simulation it is the old word with every bit turned over. The 38 frames
were drawn twice more, with the new word (what the bypass gave) and with noise there: the bench's whole output is the same each time.
Lint and all tests pass.

## Clock

The 16 placements are still running; to follow.
