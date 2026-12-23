# Mipmapping enabled or disabled by one bit (frame format 7)

2026-12-22, branch `dual-texturing`. The user: mipmapping is either enabled (if the texture has a mip chain; the level or levels are selected
automatically, offset by the LOD bias) or disabled (a fixed level, by default the topmost). The mode word had two bits for it, with three settings. Done
before the second texture, which has the same settings, and on its own, so that every image could be held to the one before.

- Mode word [2] `MIPMAP`: 1 enabled, the LOD word is the LOD bias; 0 disabled, the LOD word is the fixed level times 16. Bit 9 is free.
- `tile_attr` works out no LOD where none is needed: mipmapping disabled, or a texture without a mip chain (idea 20 of `../goal-10k-tri.md`). 47 clocks, not 70.
- Files of scenes are version 7, files of frames version 5, since the words in them have changed their meaning. The register `ID` says 7.
- The sibling's pixel vectors have "MIP off" with a LOD word that counts for nothing. The test gives those the word 0.

**Clocks.** All 46 frames the model's images. `leaves` -2.8 to -3.0% (-1.0% with the memory loaded), `sprites` -1.9 and -2.4%, `halls` with light maps -0.7%; the others the same to 0.3%, none more.

**Clock.** 16 of 16 seeds meet it, the other clocks too: 85.09 / 90.62 / 92.53 MHz (worst / middle / best; before 87.15 / 91.96 / 94.83). 153 block RAMs, 91 multipliers.
Seed 6, the default: 91.97.

**Checks.** The model's tests, lint, five deliberate faults (the fixed level ignored, taken from the wrong bit, the LOD left out where it is needed, worked out where it is not), all
stopped by `live`; four of them by `levels` too.

Not on the board: the next bitstream there is to have the second texture.
