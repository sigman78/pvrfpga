# The count of leading zeros in the perspective division

2026-12-22. After the two blend functions one placement of 16 missed the clock, on a path they do not touch; the prototype had missed there once
too. Put right before the two-way cache (the user's go-ahead), so that a later miss is the later step's.

## What was slow

`rast_persp`, clock 1: the zeros above Q's first 1 were counted in a loop, each bit overruling the ones before it. In the design that became a chain of
ten cells. Each is quick (0.24 ns), but there are 0.4 to 1.4 ns of wire to the next, after a first wire of 2.3 to 3 ns from Q's register: 78.25 MHz with seed 6. It
was the worst path in four placements of 16.

## What there is now

`rtl/common/leading_zeros.sv`: counted for every four bits, then for pairs of neighbours, 8, 16 and 32 wide. The same result in the same clock.

An input register would have been the usual way, but it makes the pipeline a clock longer, and frames would no longer be the same to the clock.

## Checks

- Proved for all 2^32 numbers (`formal/leading_zeros.sby`): shifted left by the count, the first 1 is at the top and only zeros have gone.
- 38 frames: the bench's whole output is the same as before, clocks included.
- 10 deliberate faults, 10 stopped: the 8 in the count by the proof and by `test_rast_persp`, the 2 in its use by the test only.
- Lint, all tests, proofs and the model's checks pass.

To compare clocks, both benches have to draw the frames the same way: a frame drawn after others in one run takes a few clocks more or less (up to 181, and 4,409
with the memory loaded) than the same frame alone.

## Clock

| 16 seeds | before | after |
|---|---|---|
| meet 83.33 MHz | 15 | 16 |
| worst, middle, best | 78.25, 89.57, 93.11 | 84.22, 89.77, 93.69 |
| paths into the count's register: worst, middle | 78.2, 97.6 | 107.7, 117.1 |

30 logic cells more, no register, block RAM or multiplier.

The worst placement has 0.9 MHz to spare; before the blend functions it was 3.1. It ends in the blender, from its block RAM to the dither's register: 6.3 ns
of 11.9 are the RAM's own, two cells, the rest wire. That path is among the slowest in nearly every placement, and is the next to look at if the cache's step misses.
