# The oracle draws what the Voodoo-class project draws (2026-12-20)

Phase 1, step 4 finished and half of step 5. The goal is the image quality of the
sibling project (`../vgafpga`): textures in perspective, filtered, from their MIP levels
with trilinear filtering, fog, dithering. The reference model now has all of it.

![The town scene](2026-12-20-oracle-town.png)

## What was done

- **The per-pixel arithmetic is the sibling's, word for word** (`sim/ref_model/pixel.hpp`):
  perspective division by a reciprocal table, the choice of MIP level from Q's leading
  zeros, textures in Morton order with their MIP levels behind, the four-texel filter,
  texture times vertex colour, fog from a table of 64 amounts, the 4x4 dither. The reason
  is not taste: the sibling's hardware for these (`rast_recip`, `rast_persp`, `rast_fog`,
  the texture unit and its cache) is proven and has run on this board, and Pass 2B can
  take it as it is only if the model agrees with it to the bit.
- **Held to the sibling's model by recorded cases.** `scripts/pixel_vectors.py` runs the
  sibling's Python model and writes `sim/ref_model/golden/pixel_vectors.txt`: 10,786 cases
  (565 expansion, dither, fog weight, perspective, MIP levels, a texel's colour, and 4,000
  whole pixels through every mode). `pvr_ref test` reads the file; the sibling's checkout
  is only needed to make it again.
- **The shading record grew**: S, T and Q as three more planes (fields 9-17), a mode word
  with the MIP base (18), the texture's address and size (19). Pass 2B reads 40 words of
  it. The modes travel with the triangle; the fog table, fog colour and background are
  the frame's.
- **Host side**: vertices carry u, v and w; clipping to the screen interpolates u/w, v/w and
  1/w; Q is 2^31 at the nearest vertex; the MIP base as the sibling's `mip_base`.
- **Texture cache, counted only** (blocks of 64 or 16 words, 32 or 64 KiB).

## Numbers

Scene `town` (2,053 triangles, three textures of 64x64, 32x32 and 128x16 with MIP levels):

- 242,310 textured pixels of 307,200; 5.85 texel look-ups a textured pixel (filter of four,
  two levels where they differ).
- Texture words fetched a frame: 8,128 in blocks of 64 (127 blocks), 7,792 in blocks of 16
  (487 blocks). Twice the cache changes nothing. The textures are small and all of them
  fit; this scene does not decide question 5. A scene with large textures has to.
- Where the texture lands: within 2 sixteenths of a texel of the plain statement over
  1.1 M pixels; across a clip by the screen's side, within 4 sixteenths plus a quarter of
  the step a pixel.
- Pass 2B way B with a cache of 16: 1,310 clocks a tile, as before; the pixel's own
  pipeline is longer but still one pixel a clock.

## Deliberate faults

23 planted in the new code. 19 stopped at the first run. 4 got through and each showed a
missing check, now there: the texture along a clipped edge (u and v interpolated as they stand, not divided
by w), and three in how the pixel is put together (texture times colour, fog blend, blend of
two levels) which the pieces' own cases did not cover; hence the 4,000 whole pixels.

## For a write-up

- A second model in another language is cheap to keep honest if the first one can write
  its answers to a file. No shared code, no build dependency, and a planted fault in any
  line of the arithmetic is caught.
- Testing the pieces is not testing the assembly: every function matched and three faults
  in the ten lines that join them went unseen.
- In a deferred renderer the modes are per triangle, not registers: the pixel that is
  shaded was submitted long before.
