# The texture cache in two ways

2026-12-22. Step 2 of `multitexture.md`. The user: commit the blender's memories, then start the two-way cache.

## What it is

Before: 512 blocks of 64 texels, each with one place. Two blocks whose numbers are 512 apart pushed each other out for as long as both were
in use. Now 256 sets of two, by the lowest 8 bits of the block's number; as many texels, no clock more for a hit.

**Which of the two goes.** The one not used last. The four texels of a pixel come from four quarters of the memory (the lowest two bits of the
address), and each quarter keeps its own note per set of the way it used last: one note for all would need four reads and four writes a clock.
On a miss the note of the first quarter that misses decides, and the filled way becomes the last used for all four. Only a hit of
all the texels asked for counts as a use. After the cache is emptied, way 0 is filled first.

The model (`TexCache` in `pipeline.hpp`) has the same rule, to the block. New: `tb_render` gives every hit to the model's cache as well and compares
the number of blocks fetched after each one, so a wrong choice shows even where the image is right.

**One rule more for the user of the cache:** `flush` must not come with a lookup on its way, which would get no answer. The proof found it. The
renderer never did it; it is now a `promise`, checked in simulation.

## Frames

A new scene, `street`: the town with 12 wall textures, 64 x 64 with odd seeds, 128 x 128 with even ones. In simulation, one way against two:

| `street` | clocks before | now | | blocks before | now |
| --- | --- | --- | --- | --- | --- |
| 1 | 831,395 | 796,714 | -4.2% | 1,710 | 1,315 |
| 2 | 946,983 | 863,704 | -8.8% | 3,146 | 2,144 |
| 3, memory three quarters taken | 2,689,358 | 2,553,470 | -5.1% | 1,775 | 1,469 |
| 4 | 928,448 | 857,145 | -7.7% | 2,888 | 2,027 |

The 38 frames there were before take the same clocks and fetch the same blocks: their textures fit. All 42 are the model's images.

## Checks

- **Proof** (`formal/rast_cache.sby`, 4 sets of blocks of 8 words, for all time): the way that is filled is not the one that the quarter that misses
  used last; every lookup is answered three clocks later; a fetch is one whole block. **Not proved: that a hit's words are the memory's.** A first
  proof that said so got to 22 clocks of the 58 it needed before it was stopped. `test_rast_cache` and the frames look at that.
- **Tests:** `test_rast_cache` has the rule a second time, in Python, and compares every miss. The model's own checks have it a third time.
- **Deliberate faults:** 18 of 18 caught by the proof or the unit test. Whole frames catch 15: `street` 2 does not see notes a clock
  late, the second way not emptied, nor which way is filled first.

## Size and clock

332 LUT4 more (19,261), 205 registers (26,052) and 4 block RAMs (151 of 208); multipliers as before (91).

16 seeds each, worst / middle / best in MHz:

| | meet 83.33 | | `tag_q` worst | `block_q` worst | `qd_valid` worst / middle |
| --- | --- | --- | --- | --- | --- |
| one way | 16 of 16 | 86.26 / 92.12 / 95.44 | 95.1 | 89.8 | 89.5 / 96.7 |
| two ways | **14 of 16** | 82.45 / 89.06 / 93.66 | 94.3 | 92.5 | 82.4 / 91.7 |

The cache's own paths are no slower. The two seeds that miss do so elsewhere, in logic this step did not change: seed 16 from the
hidden-surface unit's `b_depth` to `qd_valid` (82.45, three quarters of it wire), seed 6 from the blender's queue to `stuck` (83.05). `qd_valid` is slower in
the middle as well, by 5 MHz, and is the worst path in 8 of 16 placements, so it is not only luck: it is as many cells deep as before, but its wires are longer. That is the
path to look at before more is added.

A flatter form of the blender's `stuck` was tried and is no shallower after synthesis; dropped.

(Placed before comments, the proof and the `promise` were finished; none of these is in the hardware, but the synthesis tool then packs a few cells differently.)

