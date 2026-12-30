# Two textures on a pixel

> Archived 2026-12-30, built as frame format 8 (`2026-12-22-two-textures.md`). What holds now: `../design.md`, "Two textures".

**Built 2026-12-22 on branch `dual-texturing`, frame format 8: `hist/2026-12-22-two-textures.md`.** The vertex alpha and the "white" bit came with frame format 9, otherwise than planned below: the vertex alpha is one factor more and does not replace the material's, and "white" is one of six colour combine modes (`hist/2026-12-22-vertex-alpha.md`; `gpu-spec.md`, MAT-6 to MAT-8, OUT-18, is what holds). With the display's load `halls` with light maps takes 24% (bilinear) and 12% (trilinear)
fewer clocks than with a second pass; on the board 27% (106.5 to 146.2 frames a second) and 15% (104.3 to 122.1). What follows is the planning document from before that. A prototype of the two-way cache and of both textures at each pixel is on
the branch `multitexture`. It gave the frame times below in simulation and meets the clock in 13 of 16 placements; "The prototype" says what it is and is not.
Closes TEX-27, FRM-3 and SHD-6 in part, and with the alpha at the vertex OUT-18 of `gpu-spec.md`. Numbers called estimates are
estimates; the rest is counted in the model or measured in simulation of today's RTL. The scenes are made up: a corridor
that fills the screen, and the town with a coarser floor, each with a light map on everything, no fog.

## Why

Light maps, detail textures, decals and one ground turning into another all put a second texture on a
surface. This can be done today: the surface is given again as translucent triangles with the depth
function EQUAL, and multiplied (or added, or blended) over itself.

In a renderer that draws at once, the second pass costs a second walk, a second depth test and a
second trip to the framebuffer for every pixel. Here the visible triangle is found once, and
blending happens in the tile's own memory: a second pass costs about a clock a pixel, which one
texture unit needs for a second texture anyway. What it does cost:

- **The frame's limits.** Twice the triangles and list entries, and a second set of vertices. The
  town, 1,132 triangles, does not fit in two passes: the 4,096 vertices are used up at 2,084 of its 2,264 triangles.
- **The link.** Words a frame, two passes against one with two pairs of coordinates (counted from the scenes' numbers):
  town 54,000 and 34,000; corridor of 1,710 triangles 57,000 and 50,000; of 258 10,300 and 8,300.
- **A second set-up** for shading, and Pass 2A's time.

One pass does not halve the vertices. A vertex is shared only where both pairs of coordinates agree, and
light maps are cut into a piece for each surface: the corridor of 258 triangles has 191 vertices without
a light map, 707 in two passes and would have 516 in one.

## Three ways

| | today: a second pass | layers | both at each pixel |
| --- | --- | --- | --- |
| How | the triangle is given twice | Pass 2B goes over the tile again for the next texture | a pixel visits the texture unit once for each texture (the sibling's way) |
| Triangles, entries | twice | once | once |
| Set-ups for shading | two | two | one, a little longer |
| Texture cache | as it is | as it is | must become two-way |
| Textures | any number | up to 4 | 2; more by a second pass |
| Translucent surfaces | in two passes, not exactly | no | yes |
| Fog | too dark under a multiplied texture | the same | right |
| New logic | two blend functions | sweeps, a memory of the next layers, keys by triangle and layer | two planes more a record, the second visit and the combining in `shade_pipe`, the cache |

Clocks a frame, all measured in simulation, every frame the model's image at every pixel:

| scene | one texture, today | second pass, today | second pass, two-way cache | both at each pixel, two-way cache | against today |
| --- | --- | --- | --- | --- | --- |
| corridor, 258 triangles, bilinear | 542,813 | 910,873 | 889,000 | 874,167 | -4.0% |
| the same, trilinear walls | 853,489 | 1,252,386 | 1,206,700 | 1,197,120 | -4.4% |
| corridor, 1,710, bilinear | 757,280 | 1,214,973 | 1,199,392 | 1,072,117 | -11.8% |
| the same, trilinear walls | 1,056,468 | 1,526,802 | 1,486,500 | 1,377,436 | -9.8% |
| town, 1,132, bilinear | 487,834 | 790,729 | 787,500 | 680,271 | -14.0% |
| town, trilinear | 673,142 | 983,959 | 980,500 | 905,115 | -8.0% |
| the same, 12 wall textures of 64 x 64 | 791,654 | 1,104,259 | 1,063,591 | 1,030,721 | -6.7% |
| the same, of 128 x 128 | 878,556 | 1,181,654 | 1,108,864 | 1,079,101 | -8.7% |

- **Equal work.** In two passes the town and the fine corridor do not fit (4,096 vertices): 2,084 of 2,264 and 3,243 of 3,420 triangles are drawn. In
  the last column the same surfaces go without the light map. With the light map on all of it: 700,928 and 930,905 for the town, 1,075,020
  and 1,380,493 for the fine corridor.
- The corridor of 258 is at the middle of 512 places of the light map in the memory (`PAD`); the others at one place.
- Rounded numbers in the fourth column: measured with 12-word vertices and a pipeline three stages longer, less what these cost in frames that
  were measured both ways.
- **Most of what is saved is set-ups and Pass 2A**, so it grows with the number of triangles. With large surfaces there is little: the two
  visits to the texture unit are most of the frame either way (614,400 of 874,167 clocks), and a second pass here has no hidden pixels
  and no framebuffer to read, which is what one pass saves elsewhere.
- **A detail texture with MIP levels on trilinear walls**, on the walls' own coordinates, saves nothing: 1,437,854 to 1,463,413 at seven places of the
  textures, 1,451,292 to 1,458,795 as a second pass (both two-way), and 1,580,513 at the eighth (below).
- Layers were only estimated: 911,000 for the first row, 725,000 and 937,000 for the town.
- Frames without a second texture: 27 scenes the model's images, up to 3% longer: nearly all of it the 12-word vertices, which
  the header's bit (below) spares them, the rest three stages more in the pipeline.

### The cache for both at each pixel

Blocks fetched a frame, 512 blocks, corridor of 258 triangles; the middle of eight places of the light map in the memory, and
the worst. A block costs about 80 clocks.

| | bilinear | trilinear walls |
| --- | --- | --- |
| second pass or layers, cache as today | 2,530 (2,542) | 2,972 (3,011) |
| both at each pixel, cache as today | 4,620 (5,831) | 5,854 (9,578) |
| the same, split 256 + 256 (the sibling's way, with our size) | 6,232 | 9,961 |
| the same, two ways | 2,342 (2,526) | 2,526 (2,869) |
| the same, two ways, all 512 places | 2,311 (2,531) | 2,512 (3,526) |
| the same, four ways of 128, all 512 places | 2,172 (2,220) | 2,221 (2,265) |

**Two ways have a bad tail.** Two MIP levels and the second texture are three streams for two ways. At the worst place the trilinear corridor
took 1,290,289 clocks, 3% more than today's second pass there (1,250,640); at the 90th percentile 1,223,836, 2% less. The
PC chooses where textures lie, so it can move one; four ways would have no tail, but are four comparisons on a tight path, and not tried.

## The texture cache in two ways

It helps with one texture too. Town with 12 different wall textures, seeds 1 to 4:

| Blocks fetched | one way (today) | two ways | 1,024 blocks, one way |
| --- | --- | --- | --- |
| 64 x 64, no light map | 1,765 to 2,161 | 1,372 to 1,521 | 768 to 868 |
| 64 x 64, light map as a second pass | 2,425 to 2,791 | 1,937 to 2,131 | 1,248 to 1,374 |
| 64 x 64, light map at each pixel | 3,134 to 5,112 | 2,013 to 2,208 | 1,423 to 1,999 |
| 128 x 128, no light map | 2,882 to 3,146 | 2,006 to 2,313 | 2,674 to 2,921 |
| 128 x 128, light map as a second pass | 3,436 to 3,744 | 2,565 to 2,896 | 3,063 to 3,276 |
| 128 x 128, light map at each pixel | 3,925 to 6,381 | 2,658 to 3,034 | 3,138 to 5,328 |

- Without a second texture at the pixel, two ways save 13 to 32% of the fetches; measured, 36,000 to 88,000 clocks a frame (seeds 1 and 2).
- With one, they are what makes it possible: no more fetches than a second pass has today, but for the tail above.
- The scenes that exist (`town`, `demo`, `leaves`, `sprites`, `live`) gain nothing: their textures fit.
- 1,024 blocks take about 32 block RAMs more, and do less where textures are large.
- What two ways need: a second comparison, a note a set of which was used last, and a choice between two words behind the
  memories; 4 block RAMs more (151 of 208), no clock more. **Placed: 16 of 16 seeds, 86.04 to 92.73 MHz, middle 91.05**
  (without it 86.45 to 93.41, middle 89.94).
- Replacing "not the last filled" in place of "not the last used" fetches 1 to 4% more and needs no note at a hit.

## A level with light maps

(Measured before the second MIP level was left out where it does not count. With that, trilinear frames of the design as it is, a light map as a second pass, take 14% fewer clocks
and without light maps 19%: `hist/2026-12-22-second-level.md`. The prototype was not measured again.)

The scenes above have one light map with made-up places. `halls` (`sim/ref_model/halls.cpp`) is made as Quake's levels are: corridors and a hall at a texel to a unit,
25 textures, a light map for each surface with a texel every 16 units and shadows, those of the whole level packed by GLQuake's rule into pages of 128 x 128, and what can be
seen from eight places, 95 to 308 triangles before the light maps. Measured in simulation of the prototype (12-word vertices in every column) with the cache of
`112dab6` (one way) and of `0d3fb08` (two ways); every frame the model's image. The mean of the eight views, clocks (blocks fetched):

| | cache | no light map | light map as a second pass | both at each pixel |
| --- | --- | --- | --- | --- |
| trilinear | one way | 788,323 (1,431) | 1,138,935 (1,763) | 1,401,607 (4,781) |
| | two ways | 725,524 (734) | 1,071,320 (1,003) | 1,057,076 (1,034) |
| bilinear | one way | 478,308 (985) | 798,748 (1,277) | 953,860 (3,220) |
| | two ways | 449,912 (640) | 766,055 (883) | 740,110 (892) |

- **The cache is most of the gain:** 5.9% (trilinear) and 4.1% (bilinear) off the second pass, 0.5 to 12.1% a view; 6 to 8% without light maps.
- **Both at each pixel needs it:** with one way it is 23% and 19% slower than the second pass, at the worst view 80% and 87%.
- **With it, both at each pixel gains little more here:** 1.3% trilinear, 3.4% bilinear. There are few triangles, so few set-ups to save; the rest is a
  clock a pixel for each texture either way. What speaks for it is still the limits, the link and the fog.
- **No bad tail here:** with the light maps at nine places in the memory, trilinear, both at each pixel is 0.1 to 2.4% faster than the second pass in all 72 pairs.

On the board (2026-12-22; `112dab6` seed 2 and `0d3fb08` seed 6, the design with 9-word vertices, so no column for both at each pixel): 32 frames with each cache, all the model's image,
blocks as in simulation. Clocks of the fifth frame, the mean of the eight views; the display reads the memory too, and one frame varies by a few percent:

| | one way | two ways | |
| --- | --- | --- | --- |
| trilinear, light map as a second pass | 1,194,179 | 1,097,989 | -8.1% |
| bilinear, light map as a second pass | 828,702 | 777,118 | -6.2% |
| trilinear, no light map | 820,723 | 730,711 | -11.0% |
| bilinear, no light map | 564,462 | 532,192 | -5.7% |

The prototype on the board, the same day, with either cache (one way seed 8, 91.32 MHz; two ways seed 7, 91.44; vertices of 12 words in all columns): 16 frames in each of
four ways, all 64 the model's image, blocks as in simulation. Clocks of the fifth frame, the mean of the eight views:

| | cache | light map as a second pass | both at each pixel | |
| --- | --- | --- | --- | --- |
| trilinear | one way | 1,196,406 | 1,534,120 | +28.2% |
| | two ways | 1,099,727 | 1,083,934 | -1.4% |
| bilinear | one way | 832,474 | 1,040,016 | +24.9% |
| | two ways | 782,793 | 760,488 | -2.8% |

With two ways both at each pixel is faster in all 16 frames, by 0.4 to 5.0%; with one way slower in 15 of 16, more than twice the clocks at the worst.

## A review of its speed

Two reviews, 2026-12-22, by Codex (gpt-6.3-astra) and by Claude Fable, independent of each other, on the prototype with the two-way cache. **Their measurements are simulation; only what says so was checked again.** The tables are Codex's
unless they say otherwise. Nothing here is decided.

**Where the clocks go.** `halls`, both at each pixel, mean of eight views:

| | trilinear | bilinear |
| --- | --- | --- |
| first lookup, second texture, second MIP level | 307,200 + 307,200 + 307,200 | 307,200 + 307,200 + 0 |
| cache: fetching, and starting again after a miss (7 clocks each) | 95,035 | 82,582 |
| filling and draining the pipeline, 71 clocks a tile | 21,300 | 21,300 |
| load, hand-over, bubbles, flush | 19,143 | 21,828 |
| all | 1,057,077 | 740,110 |

83 to 87% are lookups that one texture unit has to make, and a second pass makes as many. So neither way is much faster than the other as long as there is one unit.

**Suspected defects**

- **A second pass can light a pixel twice.** Where two surfaces meet at equal depth, EQUAL lets the light maps of both through, and both multiply. 0 to 99 pixels a view of `halls` (Codex; not checked). It is what
  EQUAL says, so a limit of the second pass and not a fault of the hardware; both at each pixel does not have it.
- A material's fixed MIP level was not kept (TEX-13 of `gpu-spec.md`). Put right in the design as it is (`hist/2026-12-22-fixed-level.md`), not in the prototype. Light maps have no levels, so they were not touched.
- The prototype and the design work out a MIP word for a first texture without levels (idea 20 of `goal-10k-tri.md`).

**What could be faster**

| | saving, trilinear / bilinear, clocks | cost | state |
| --- | --- | --- | --- |
| The second MIP level only if it counts (idea 19 of `goal-10k-tri.md`) | 154,263 / -1,539 for both at each pixel. The second pass gains as much (checked: 14.2% / -0.2%) | 162 LUT4, 384 registers | **built** for the design as it is (`hist/2026-12-22-second-level.md`); the prototype does not have it |
| The light maps put where they collide least with the walls (20 blocks further in `halls`) | 4,704 / 2,082 | none; the PC looks for the place | tried; for one level |
| **A second sampler for the light map alone**, bilinear, with a cache of 128 blocks in two ways, at work in the same clock | about 290,000 to 300,000 / 270,000 to 280,000 (estimate) | 3,000 to 5,000 LUT4, 16 to 22 block RAMs, 19 to 22 multipliers (estimate); coordinates, misses and results of two paths to be kept together | estimate only; high risk |
| A cache of 1,024 blocks in two ways | 22,155 / 13,855 | 36 block RAMs: 10 would be left with the prototype's 162 | tried |
| Records read 256 pixels ahead, not 64 | 44 / 121 | 2 block RAMs | tried; not worth it |

With the first two in both, dual beats the best second pass tried by 1.1% (trilinear) and 1.8% (bilinear). Only the second sampler would change that.

**Fable's review.** The same clock budget and the same first step: the second MIP level only where it counts, measured as 14.7% of a trilinear dual frame and 14.3% of the second pass. It found no fault in the dual path
(by reading and with the bench's checks) and does not mention the fixed level. Beyond that it goes another way, through the cache there is and not a second one:

| Fable's | clocks, `halls` | cost | state |
| --- | --- | --- | --- |
| **Two lookups in one clock from the cache there is.** Words are written only while nothing is read, so the port that writes can read as well. First for both MIP levels | trilinear about 753,000 dual, about 459,000 without light maps (estimate) | no block RAM, about 3,500 LUT4, no multiplier (estimate); a second set of tag comparisons, a miss over eight words, and the notes of the way used last take one write a clock | estimate; the word memory and a filter tried in synthesis, tags and notes not |
| Then both textures in one clock | bilinear about 473,000, trilinear about 637,000 (estimate) | 10 multipliers more | estimate; needs the one above |
| 32 set-ups kept in `tile_shade`, not 16 | fine corridor -7.5%, town -0.6%, `halls` -0.4% (measured) | 26 block RAMs as tried | tried |
| A cache of four ways | about -20,000 (its own trace simulation) | four comparisons on the tag path | estimate |
| The next tile starts while the last one drains | up to 21,000 (estimate) | hand-over logic | estimate |

**Where they agree:** the work is the lookups; the second MIP level first; dual is then still only 1 to 2% faster than a second pass; more than one lookup a clock is the one thing that would change that.
**Where they differ:** how. Codex, a sampler and a cache of their own for the light map: 16 to 22 block RAMs, the cache there is not touched. Fable, the free port of the cache there is: no block RAM, and trilinear without light maps gains too, but the tag path
was the slow one until b8d6586. Neither is placed. To be tried first by the tags and notes alone, placed, before any of the rest.

**Tried first, as agreed: the cache with two lookups in every clock, alone** (2026-12-22; a prototype outside the repository, on 0107e4e). The second lookup has its own address path and its words end in
registers, but no pixel uses it yet: the placement carries the cache and the addresses, not the second filter.

| | now | with two lookups |
| --- | --- | --- |
| block RAMs, multipliers | 151, 91 | **151, 91** |
| LUT4, registers | 19,416, 26,000 | 20,566, 27,192 |
| 16 seeds: meet 83.33 MHz | 16 | **14** (one at 83.15, one not routed after 55 minutes) |
| worst / middle / best in MHz, of those routed | 85.07 / 92.02 / 95.45 | 83.15 / 91.39 / 94.65 |
| routing time of a seed | 4 to 10 minutes | 10 to 37 minutes, and the one that was stopped |

- **It takes no block RAM, and meets the clock once its RAMs have fixed places**: 16 of 16 seeds, 84.88 / 91.46 / 94.45 MHz, routing 2 to 5 minutes (`hist/2026-12-22-cache-floorplan.md`; one more seed hung in the placer). The table is from before that. The tag comparison is not the trouble. The routing is: 32 block RAMs give twice the words, and the placer spreads them. The slow registers are the block RAMs'
  output registers (`block_q`, slow in 15 of 15, 84.4 MHz the worst) and the second address path (`sv1_25b`, 83.2). The sibling had the same signs (slow and uneven routing) and cured them by giving its texture RAMs
  fixed places ([vgafpga's `docs/timing-notes.md`](https://github.com/sigman78/fpga3d/blob/main/docs/timing-notes.md)). It took that here too, and the multipliers beside them held.
- **A first round of 16 placements was wrong.** It met the clock with every seed (85.95 the worst), but synthesis had removed the second word path, since nobody used the words. It showed only that the doubled tags are no trouble.
- **The replacement rule is simpler.** Of a set's two blocks the one goes that was not *filled* last, one bit a set, in place of the one not *used* last. 2 to 3% more blocks in `halls` and `street`,
  none in the other scenes; 0.24% more clocks in `halls`. The old rule with two lookups was not placed.
- Checks: 46 frames and 8 of `halls` the model's images and blocks (with the second lookup idle); proof; the unit test with eight words, also at the design's size; 11 of 11 deliberate faults stopped, one only after the test ran at that size.
- **Not shown:** a second filter (Fable's estimate for all of the first step was 3,500 LUT4, of which 1,150 are here), and any gain in clocks.

**Built for the two MIP levels** (branch `dual-texturing`, `hist/2026-12-22-two-levels-a-clock.md`): a trilinear pixel takes one clock. In simulation `halls` without light maps takes 458,015 clocks, as estimated; with light maps as a second pass 775,808
(-15.3%). On the board 15% less in both. Below is what was expected before it was built. The second bilinear filter that this added is what the second texture would use as well.

What there would be to gain, `halls`, clocks. "Now" is measured on 338bfa1, the rest is Fable's estimate, made before the cache had two lookups:

| | now | both MIP levels in one clock | both textures in one clock as well |
| --- | --- | --- | --- |
| trilinear, no light maps | 586,844 | about 459,000 (-22%) | the same |
| trilinear, light maps | 916,470, second pass | about 753,000 (-18%), both at each pixel | about 637,000 (-30%) |
| bilinear, light maps | 764,056, second pass | the same | about 473,000 (-38%) |

## What is proposed

Both textures at each pixel, with the two-way cache first: the cache meets the clock. For the limits, the link and the fog
more than for speed. If the second visit does not meet the clock, layers are left, or the second pass as it is. What the programmer sees is the same for both, so nothing is lost by the order.

## What the programmer sees

**Material.** A material may name another one, whose texture comes on top. No word more; all in bits that are reserved now:

| Where | Bits | |
| --- | --- | --- |
| alpha test word | [15:8] | the second material's number; 0: none |
| blend word | [2:0] | the blend function, one bit more: 4 modulate 2x, 5 add signed. In a second material: how it goes over the first |
| blend word | [3] | alpha: 0 the material's, 1 the vertex's |
| sampler word | [6] | texture coordinates: 0 the first pair, 1 the second |
| sampler word | [8:7] | these times 1, 2, 4 or 8: a detail texture needs no pair of its own |
| sampler word | [9] | white in place of the vertex's colour |

Of a second material only texture, sampler, LOD and blend count. Its own second material is ignored.

**The two new functions,** per channel, d the colour there and s the new one:

    4  modulate 2x      min(255, d (s + 1) >> 7)        light maps brighter than the texture; Quake III's detail
    5  add signed       d + s - 128, within 0..255      detail that lightens and darkens

They hold for translucent triangles too, so they are of use with two passes at once. With the four there are now: light map (3 or 4),
detail (4 or 5), glow and reflection (1), decal and ground into ground (2). Left out: subtract, and Glide's blend by
distance (a detail texture whose smaller MIP levels turn grey does it by itself).

**Vertex.** A second pair of texture coordinates, 20 bits each, and an alpha of 8 bits: 48 bits, three words, which
fill the attributes' memory to 144 bits exactly. The pair is the upper 20 of the 24 bits that the first has: the same range, about +-2,048 texels at the
nearest vertex, and right to 1/16 of a sixteenth of a texel. A bit in the frame's header says whether vertices have 12
words or the 9 of today; with 9 the second pair is 0 and alpha 255, so other frames get no longer.

**Alpha at the vertex** is a seventh plane, in place of the material's alpha and times the texel's as today. Smoke and soft edges need
it on translucent triangles; one ground turning into another needs it in a second material.

**Fog** is a thing of single textures, and nothing is built for it here. Both at each pixel gets it right by itself, as fog comes after.
In two passes it is as OUT-17 says; for functions 4 and 5 fog moves the new colour towards the middle grey 128, which
changes nothing (within a step).

## What changes in the hardware

| Where | What |
| --- | --- |
| `tile_blend` | the two functions, with the multipliers there are |
| `rast_cache` | two ways |
| `tile_load` | vertices of 9 or 12 words; 144 bits an entry: 8 to 10 block RAMs more (estimate; 147 of 208 used) |
| `tile_attr` | the second pair and its factor, white, the second material; three planes more (alpha, S2, T2): a clock each. A second MIP word: 23 clocks, if the second texture has levels |
| `tile_shade` | the alpha's plane: 4 multipliers (91 of 156 used). S2 and T2 take a pixel's second turn through the multipliers of S and T. A record grows by 288 bits and the second texture's words |
| `shade_pipe` | the second visit, the first's colour kept, the combining: 3 multipliers. As in the sibling, where it is on the board |
| `tile_hsr`, `tile_quads` | nothing |

**Clock.** The worst of 16 seeds had 2.9 MHz to spare after step 1 and the blender's memories (86.26 MHz; the middle 92.12). After step 2 one of 16 misses (80.74, the middle
88.95), in the cache's tag comparison; with the cells packed a little differently it was two, in the hidden-surface unit (`qd_valid`) and the blender (`stuck`). With the comparison
in two clocks' work (`hist/2026-12-22-tag-comparison.md`) all 16 meet it again: 86.40 the worst, the middle 91.02, 3.1 MHz to spare. The sibling lost about 2 MHz to its second visit. So place and route
comes right after each of the steps 2, 4 and 5.

## The prototype

In the RTL, the model and the scenes on the branch `multitexture`, to measure with; not the design above:

- Vertices always have 12 words (the frame is form 5), and the second pair has 24 bits, not 20. No alpha at the vertex, no "white" bit.
- The functions 4 and 5 hold for the second texture only; the blender has the first four, and `fits()` refuses them on translucent triangles.
- `corridor` (seeds 1 to 6) and the lit town are set by the environment: `ONE=1` one pass, `FINE=1`, `PAD=n`, `CUT=n`, `FUNC=n`, `LIT=1` or `2`, `MANY=6` or `7`.
- 162 of 208 block RAMs (147 before), 94 multipliers (91). The attributes no longer fit in their row of the floorplan.
- **Clock: 13 of 16 seeds, 79.15 to 92.43 MHz, middle 89.40** (the design before: 16 of 16, 86.45 to 93.41, middle 89.94). The three that miss
  (79.15, 79.28, 82.00) do so on three different paths, each fast in most other placements: the perspective division's `n_1`, the multipliers of
  `tile_shade` and those of `tile_attr`. At first it was 0 of 8, 72.07 to 76.13: `tile_shade` worked out whether a pixel goes a second time in the clock
  that moves the queue in front; now a register says it. No frame's clocks changed.
- On the board once, 2026-12-22, for the table under "A level with light maps", with placements that meet the clock. The PC's tool must be this branch's (form 5).

## Steps

1. **The two blend functions.** Spec, model, RTL, a scene. **Built** (`hist/2026-12-22-blend-functions.md`), on the board with step 2. After it the
   count of leading zeros in the perspective division, a slow path of long standing (`hist/2026-12-22-leading-zeros.md`), and the blender's
   memories (`hist/2026-12-22-blender-memory.md`): 16 of 16 seeds.
2. **The cache in two ways.** The model's count, RTL, its proof and tests, the town with 12 textures as a scene (`street`), 16 seeds. **Built**
   (`hist/2026-12-22-two-way-cache.md`): 4 to 9% fewer clocks in `street`, the other scenes as before; 3 to 11% on the board; 15 of 16 seeds, 80.74 to 94.98 MHz, the
   miss in the cache's tag comparison, since made faster (`hist/2026-12-22-tag-comparison.md`): 16 of 16. **Here it is decided** whether both at each pixel goes on.
3. **Specification and model** of the rest: vertices, the second material, vertex alpha. The corridor in one pass, held to the
   corridor in two (without fog the images must be equal).
4. **RTL: vertices and vertex alpha.** Old scenes the same.
5. **RTL: the second texture.** Checks, deliberate faults, 16 seeds, the board.

## Decided

The user, 2026-12-22: no effort for fog with several textures; multitexture is mostly for opaque triangles; vertex alpha comes along if
it is a minor part; the two-way cache is measured first; layers only if they do not complicate the logic much for no gain.

Later the same day, with the frame times and the prototype's clock known: both textures at each pixel, built properly from `main` in the order of
the steps, and compared with the prototype. The prototype stays on the branch `multitexture`; the design is on `two-textures`.
