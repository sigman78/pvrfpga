# Mipmapping disabled: the fixed level is the one that is sampled

2026-12-22. TEX-13 of `../gpu-spec.md`, seen in Codex's review of dual texturing. The user: proceed.

A material has mipmapping enabled or disabled. **Enabled**, for a texture with a mip chain, the MIP level or levels are selected automatically from the pixel's LOD, which the LOD bias offsets. **Disabled**, every pixel is sampled from a
**fixed level**, by default the topmost (0). In the material word: `MIP` = 0 is disabled with level 0, `MIP` and `FIXED_LEVEL` = 1 is disabled with the level in the LOD word. This is about the second.

## The fault, and it was larger than noted

A pixel's LOD is the triangle LOD plus a term from 1/w (twice the log2 of 1/Q). With a fixed level the triangle LOD holds the level, and the 1/w term was added to it all the same. With perspective, a surface
with fixed level 0 was sampled from levels 1, 2, 3 towards its far end.

The note said that it was right without perspective. **It was not.** That needs Q = 2^31, which the shading records had that the PC once made. The indexed frame scales Q to 2^30 where all vertices have the same
w, and there each fixed level came out **two levels too small**. The scene `live` renders a texture's MIP chain, each level sampled from the one before with a fixed level: each was made from one two further down. 7,617
pixels of its frame 30 change now, by up to 33 of 255. It has been so since the indexed frame (2026-12-21), on the board too.

**Why nothing showed it.** The model did the same, and the hardware is held to the model. The comparison of the two ways to make a record lets 12% of a textured image's pixels differ, and `live` stayed below.

## Now

Bit 29 of a shading record's mode word says that the MIP level is fixed, and the 1/w term is left out (`rast_level.sv`, `shade_colour` in the model). The material's word 1 had
the bit already (MAT-1), so the frame's format is as it was: form 6.

## Checks

- `pvr_ref test`: 672 pixels at four values of w, seven fixed levels, bilinear and trilinear: each sampled from the right level, which has a colour of its own. It fails on the model before.
- Scene `levels` has two rows more, fixed levels 0 to 5 on surfaces in perspective. With the fault its two ways differ in 45,505 pixels, which stops the model's own checks.
- 46 frames the model's image. The clocks are the same but for `levels` and `live`, which draw something else now.
- The proof covers the fixed level, and a fifth of the pixels in `test_rast_level.py` have one.
- 8 of 8 deliberate faults stopped by frames, those in `rast_level.sv` by proof and unit test too.

## Clock

16 of 16 seeds, 85.07 / 92.02 / 95.45 MHz (worst / middle / best; before: 87.14 / 90.65 / 94.82). 5 LUT4 and 6 registers more. The worst is a path in the hidden-surface unit that this does not touch
(`qd_valid`). Placed from exactly the source that was committed. Not on the board.

Learned: a model that is right by assumption needs one test that says what the picture *means*, not only that two ways make the same one.
