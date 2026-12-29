# Why textures look soft, and what to do

The user asked on 2026-12-29 why textures look smooth and not sharper. Measured on the reference model with levels of Quake 2 (`sw/host/quake.py`). Measured on the board too. **The Quake demo is drawn as `game` now; nothing else is changed.**

## The answer

1. **Most of it is the game's.** Its textures are small, 64 x 64 mostly. In a typical view 82 to 86% of the pixels show one enlarged: a texel covers more than a pixel, and the filter blends between texels.
   No choice of MIP level changes a pixel of those.
2. **Of the rest, more than half of the detail is lost by a mistake of ours.** With trilinear filtering the MIP level is 0.41 too high. The material's LOD bias puts it right, without a new bitstream.

## The mistake

The logarithm of the texels that a pixel's step crosses gets 0.5 added (less 0.086 for the logarithm's table): `MIP_CONSTANT` in `indexed.cpp`, and the RTL. The half rounds to the nearest level. Trilinear filtering blends two levels and has nothing to round. OpenGL adds it for the nearest level only,
**and so does the sibling**, whose write-up of trilinear filtering warns of just this. Measured with a green for each level: the sibling's level is 0.12 below the logarithm, ours 0.41 above. (These notes said before that its pictures show it too. That was wrong.)

It is so in every scene here with trilinear filtering, `lagoon` too.

## What the settings are worth

For each view a picture as it should be: the full texture, 64 times in each pixel. Then for each setting, by what differs between neighbouring pixels: how much of the true detail is **kept**, how much **false** detail there is beside it (both as parts of the true one), and how much **shimmers**
when the picture moves by half a pixel (of 255). Edges of surfaces left out, no dither. Eight views of `demo1`, by the pixels in each.

| | Blocks | Level 0 to 1: kept | false | shimmers | Beyond 1: kept | false | shimmers |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `trilinear`, as it was | 1 | **0.42** | 0.54 | 1.63 | 0.21 | 0.43 | 1.42 |
| `sharper`: trilinear, bias -7/16 | 1.27 | **0.74** | 0.50 | 1.55 | 0.43 | 0.49 | 1.54 |
| `game`: bilinear, nearest level | 0.88 | 0.73 | 0.66 | 1.89 | 0.42 | 0.59 | 1.75 |
| no mipmapping | 1.31 | 1.30 | 0.51 | 1.82 | 1.34 | 0.76 | 2.68 |
| `squares`: nearest texel and level | 0.76 | 0.94 | 1.24 | 3.94 | 0.54 | 1.00 | 3.20 |

- **`sharper` keeps nearly twice the detail and shimmers no more.** It costs a quarter more texture blocks.
- **`game`** is as sharp for fewer blocks than `trilinear`, and has a third more false detail: lines on floors where the level changes. It is what the game does by default (`gl_texturemode`, `GL_LINEAR_MIPMAP_NEAREST`), and there the half is right.
- Enlarged texels are the same in all of these but `squares`, which is another look and not a repair: the texels are to be seen, and their edges crawl.
- On a floor of noise made for it the method finds what it should: without mipmapping, 2.7 times as much false detail as true.

Tried for the enlarged ones and not worth it: textures of twice the size with each texel four times. 2.6 times the blocks and 2.5 times the memory, for a difference that has to be searched for.

## On the board

With each setting the board draws the model's picture, every pixel. `--bench 40`, 240 frames, one at a time:

| | draws, ms: median | 95% | most | frames a second | keys to screen, ms: median |
| --- | --- | --- | --- | --- | --- |
| `trilinear` | 8.1 | 10.9 | 11.7 | 51.7 | 22.7 |
| `sharper` | 8.0 | 11.8 | 14.0 | 50.4 | 23.5 |
| `game` | **6.9** | 8.7 | **9.4** | **55.1** | **16.2** |
| `squares` | 6.8 | 8.1 | 9.2 | 53.4 | 16.2 |

Overlapped all four make 59.5 to 59.6. So the quarter more blocks of `sharper` cost nothing in the middle and 2.3 ms in the heaviest view; one level for two saves more than a millisecond everywhere, and that is
what lets most frames be done before the display takes the next picture.

## By eye

The user flew with all four, 1,000 to 1,500 frames each (key F), and said: when the picture was sharper, the frame rate was higher too. Which setting that was they did not say; it fits `game`, and `squares`.

**Both have one cause there.** These two read one MIP level for a pixel, and trilinear filtering reads two: less to read, so the board is done sooner. And with one level the half in the LOD is right, so the level is not too smooth.
`sharper` is as sharp as `game` but reads two levels, and by `--bench` it is no faster than `trilinear`.

In that flight, with 2.8 ms on the PC and 3.1 on the link in the middle, `trilinear` drew for 11.6 ms: 17.5 together, more than a refresh of 16.8, so pictures are shown twice again and again. `game` drew for 8.3: 14.2, and it fits. (Medians added up, and not the same views.)

A higher frame rate may help the eye as well while the view moves: a picture that is shown twice is smeared further. Not measured, and not needed to explain what the user saw.

**So the demo is drawn as `game`.**

## Open


- The mistake is still in every scene with trilinear filtering. To put it right: in the material, by whoever makes the frame (`gpu.cpp`, the scenes); or no half in `tile_attr` where the material is trilinear, so that the bias means what it does in OpenGL. That changes
  the golden image of every scene with trilinear filtering, and needs a bitstream.
- Squares for enlarged texels and smooth ones for the others: needs a filter each (TEX-9), so gateware.
- Finer grain on what is near, as later games had it: a detail texture. It would be a third texture on a pixel, so a second pass.
- Floors at a low angle are blurred across as well, since the level goes by the direction that is squeezed most. Anisotropic filtering (TEX-18) costs lookups, which shading waits for already. At most it can win the quarter that `sharper` still loses, on a sixth of the pixels.
