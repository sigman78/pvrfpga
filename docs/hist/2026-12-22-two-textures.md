# Two textures a pixel, looked up in one clock (frame format 8)

2026-12-22, branch `dual-texturing`. A material can name a second one, whose texture goes over the first at each pixel: the design of `2026-12-22-plan-two-textures.md`, with the cache's
two lookups a clock from the step before. What it means is in `../gpu-spec.md` (MAT-5, TEX-27), the bits in `sim/ref_model/indexed.hpp`.

**The rule of a pixel's lookups**, first in the model (`Shade`, `pipeline.cpp`), as clocks and cache blocks depend on it:

- Each texture is sampled from one MIP level at that pixel: one visit, both looked up together.
- Either is blended from two levels: two visits, the first texture's levels in one and the second's in the other. Decided pixel by pixel, so a trilinear texture costs
  the second visit only where the next level has a weight.

**The RTL**

- `tile_load`: vertices of 9 or 12 words by a bit in the header; the second pair in a memory of its own, 40 bits, 10 block RAMs. Frames without it are as short as before.
- `tile_attr`: reads the second material, two planes more through the same stages, and for a second LOD the eight products once more.
- `tile_shade`: eight planes (8 multipliers more), a second `rast_level`. Whether a pixel goes twice is written into the queue beside its level, so it comes out of a register. A new stage O behind
  the queue lays out the two lookups for the pipe, in a pair of registers (`pipe_reg`), so that the pipe's ready does not reach the queue in the same clock.
- `rast_persp`: a second pair divided by the same Q: 2 multipliers, one reciprocal.
- `shade_pipe`: both lookups have everything of their own but Q (before, the second was "the next level" of the first). `rast_over.sv`, new: the second colour over the first, 4 clocks, 4 multipliers. On two
  visits the first's colour is kept for the second, which comes right behind it.

**Speed**, `halls` with a light map on every surface, mean of eight views, clocks, with the display's load (`tb_render -load 1`):

| | light maps as a second pass | as the second texture | |
| --- | --- | --- | --- |
| bilinear | 823,807 | 623,553 | -24.3% (23.3 to 25.2) |
| trilinear | 840,756 | 738,385 | -12.2% (5.9 to 16.1) |

Without light maps the same views take 592,531 (bilinear) and 603,299 (trilinear): the bilinear light map now costs 5%. The old frames take up to 0.3% more clocks: the pipe is 4 stages longer and there is stage O.

**Checks**

- The model: `pairs`, a new scene of 72 squares with every combination of filter, MIP, wrap, format, blend function, factor and pair of coordinates, is the same in one pass and in two at every pixel; `halls` differs in at most
  23, where two surfaces have the same depth and the second pass lights both.
- 46 old frames the model's images; `pairs` 1 to 12, `halls` 41 to 48 and 61 to 68 too, with blocks, set-ups and shading records.
- `test_shade_pipe`: a pixel with two textures against each texture by itself, combined in Python, for the six functions, in one visit and in two. `test_rast_persp`: the second pair.
- 31 deliberate faults, 30 stopped. The one that passed writes something other than 0 for a second pair of coordinates that is not there, which no frame reads.

**Clock.** 16 of 16 seeds meet it: 84.31 / 88.87 / 92.06 MHz (worst / middle / best; before 85.09 / 90.62 / 92.53), the default seed 6 89.58. 164 block RAMs (153), 105 multipliers (91), 25,488 LUT4 (22,001), 32,282 registers (27,682).
It took three rounds after the first, which met it with 12 of 16:

| round | meet it | middle | what was slow, and what was done after it |
| --- | --- | --- | --- |
| 1 | 12 of 16 | 86.00 | The new attribute RAMs took free sites, and the RAMs without a fixed place (the tile lists, the display's line buffer) went to the far end: the lists have fixed sites now. `px_ready` through stage O into the queue: a pair of registers. `busy` from `tile_attr`'s step: was said by `su_run` already |
| 2 | 9 of 16 | 84.14 | The display's counters waited for the arbiter's answer in the same clock (5 of the 7 misses): the answer goes into registers first. Multipliers of Pass 2A's set-up a row away: a region |
| 3 | 7 of 8 | 87.22 | Multipliers of the shading's set-up in row 58, their logic at 8 to 31: the region has rows 10 and 34 now, not 34 and 58 |
| 4 | 16 of 16 | 88.87 | |

Slowest now: `tile_hsr`'s `wstate` in most seeds, and in 3 of 16 the chip's reset, one register for all of it, on its way to the host's bus.

**On the board** (seed 6, 83.33 MHz): 63 of 63 scenes the model's image at every pixel, and no display line late in any of them. `halls` with light maps, the median of 15 frames after the first, then the mean of 8 views:

| | second pass | one pass | |
| --- | --- | --- | --- |
| bilinear | 782,118 clocks, 106.5 frames a second | 569,843, 146.2 | -27.1% (-25.7 to -28.7) |
| trilinear | 799,139, 104.3 | 682,386, 122.1 | -14.6% (-7.1 to -18.7) |

The simulation with the display's load said -24.3% and -12.2%.
From frame to frame the same scene varies: by about 2% with the second pass, 6 to 8% (bilinear) and 3 to 5% (trilinear) in one pass, up to 9% in `live`. So a single frame says little, and medians are compared here.
Scenes with one texture take what they took before (against the design of commit a08cf79, format 6): `street` 1 706,802 clocks against 700,280, `live` 30 486,396 against 486,630, medians of ten runs.

**Deliberate faults of the display's fetch**, after its answers went into registers: 5, 4 stopped by `test_fb_scanout`. The one that passes takes an answer when the unit is not busy, which does not happen: it is busy until the last answer it asked for.
