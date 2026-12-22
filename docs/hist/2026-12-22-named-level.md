# A named MIP level is the one that is drawn

2026-12-22. TEX-13 of `../gpu-spec.md`, seen in Codex's review of dual texturing. The user: proceed.

## The fault, and it was larger than noted

A material can name its MIP level in place of one by the size on the screen. The level of a pixel is the triangle's word plus a part that goes by the distance (twice the log2 of 1/Q). That part was added to a named
level too. With perspective a strip that names level 0 was drawn from level 1, 2, 3 towards its far end.

The note said that it was right without perspective. **It was not.** That needs Q = 2^31, which the records had that the PC once made. The indexed frame scales Q to 2^30 where all vertices are at one
distance, and there each named level came out **two levels too small**. The scene `live` makes a texture's MIP levels by drawing each from the one before, by name: each was made from one two further down. 7,617
pixels of its frame 30 change now, by up to 33 of 255. It has been so since the indexed frame (2026-12-21), on the board too.

**Why nothing showed it.** The model did the same, and the hardware is held to the model. The comparison of the two ways to make a record lets 12% of a textured image's pixels differ, and `live` stayed below.

## Now

Bit 29 of a shading record's mode word says that the level is named, and the part by the distance is left out (`rast_level.sv`, `shade_colour` in the model). The material's word 1 had
the bit already (MAT-1), so the frame's format is as it was: form 6.

## Checks

- `pvr_ref test`: 672 pixels at four slants, seven levels, trilinear or not: each from a level with a colour of its own. It fails on the model before.
- Scene `levels` has two rows more, levels 0 to 5 named on strips that go away from the eye. With the fault its two ways differ in 45,505 pixels, which stops the model's own checks.
- 46 frames the model's image. The clocks are the same but for `levels` and `live`, which draw something else now.
- The proof has the named level in it, and `test_rast_level.py` names a fifth of its pixels'.
- 8 of 8 deliberate faults stopped by frames, those in `rast_level.sv` by proof and unit test too.

## Clock

16 of 16 seeds, 85.07 / 92.02 / 95.45 MHz (worst / middle / best; before: 87.14 / 90.65 / 94.82). 5 LUT4 and 6 registers more. The worst is a path in the hidden-surface unit that this does not touch
(`qd_valid`). Placed from exactly the source that is committed. Not on the board.

Learned: a model that is right by assumption needs one test that says what the picture *means*, not only that two ways make the same one.
