# Material modes: depth functions, depth bias, clamp and mirror

2026-12-21. The user asked which functions are missing, in order of importance, and chose
from the small ones while the FT232H is being wired: the depth functions, a depth bias in
Glide's manner, clamped and mirrored textures, and a register that names the frame's format.
Alpha is left for a block of its own. In the model, in the RTL and run on the board.

## What there is

| | spec | how |
|---|---|---|
| material of 8 words (was 4) | FRM-7 | word 4 the wrap modes, word 5 the bias, 6 and 7 free: room for alpha, so that the format changes once |
| LEQUAL, EQUAL | DEP-5 | mode bit 12 beside bit 6 |
| depth bias | RAS-13 | signed 16 bits, added to each vertex's depth in Pass 2A's set-up, kept within 1 .. 65534 |
| clamp, mirror, for each direction | TEX-16 | for each of the four texels, in the level's own size |
| register `ID` at `48` | CTL-10 | `hostlink.py` reads it in place of trying out how registers behave |

## Decisions

- **No version in the frame** (FRM-8). The user asked what a version field in a material
  would be for; nothing. A mismatch of tool and bitstream is caught by the register, an old
  file by the version the files have had all along (now 5 and 4).
- **The bias at the vertices, not at the pixels.** One adder, no clock more, and the limits
  need no care behind it: the plane goes through three depths that are in range. Triangles
  that share a vertex still share it with the bias on. Glide's has no part that goes with
  the slope and neither has this one; the spec says where it would go.
- **EQUAL and the walk by blocks.** Two places where a mistake shows no error, only a wrong
  picture. As near as the block's word is enough to win with LEQUAL and EQUAL, so the block
  is left out only if the triangle is farther. And a triangle with EQUAL must not lower the
  word: where it loses, a farther depth stays. The model is held to the walk without blocks,
  so that a mistake made in both the model and the RTL would show.
- **Clamp and mirror need the coordinate's upper bits.** The divider gave 12 bits, enough
  for a texture that repeats; it now gives all 18, signed. Which texel is seen is settled
  before the queue; the neighbour for the filter is one up, one down or the same one, two
  bits a direction in the queue. The cache needed no change: two of the four being the same
  texel happened already, in levels one texel wide.

## Checked

- The 32 frames of the scenes there were (16 scenes, 2 seeds): images and counters as before,
  in the model; in the bench quads, set-ups and images as before. The load is longer by the
  materials' 4 words more each: 212 clocks a frame in `looks` (48 materials), 0 to 52 in the others.
- New scenes `decals` and `wraps`, two and one seeds in the bench: the model's images.
- The model's wrap modes against OpenGL's definitions (fold, then stay half a texel
  inside) at 336,768 places; the RTL's by the same definitions at 2,500 pairs of pixels,
  without the model. 3,000 triangles with a bias against the same with moved vertices.
- Every mode is needed for its scene's image: with it off, another image.
- 25 deliberate faults (15 in the depth functions, the bias, the loader and the register, 10 in the
  wrap modes; 5 of them in the model): all stopped. One of them, a place more than 512 texels
  outside taken for one inside, only by the test of the pixel pipeline and not by a frame.

## Place and route

30,546 LUTs (30,275 before), 139 block RAMs of 208 (138), 87 multipliers as before. Eight seeds
with the floorplan, each part placed by itself:

| | meet 83.33 MHz | worst | middle | best |
|---|---|---|---|---|
| before (`hist/2026-12-21-walk-by-blocks.md`) | 8 of 8 | 86.01 | 88.97 | 94.15 |
| depth functions, bias, register, material | 8 of 8 | 85.50 | 89.29 | 93.14 |
| and clamp and mirror | 8 of 8 | 84.00 | 89.44 | 92.41 |

The worst seed has lost 2 MHz of a margin that is now 0.67 MHz. The slowest paths are none of
the new logic: the MIP word's sums in `tile_attr`, the bounding box in `tile_setup`. They are
what to cut before the next feature that makes the design larger.

## On the board

The placement of seed 7 (92.41 MHz), into SRAM. Link test and one pass of the memory self-test
pass; `ID` reads 0x50560001. Each scene's framebuffer read back: the model's image at every pixel, with
the model's quads and shading set-ups.

| scene | clocks | a second |
|---|---|---|
| `decals` | 651,599 | 127.9 |
| `wraps` | 542,672 | 153.6 |
| `town` | 767,126 | 108.6 |
| `looks` | 668,316 | 124.7 |
| `switches` | 773,362 | 107.8 |
| `large` | 663,419 | 125.6 |

`demo`, 600 frames there and back: 59.5 a second with the display, 7.0 ms of drawing a frame, no
frame with other counts than the model's, first and last frame the model's image.

Scene files of the versions before (4 and 3) are refused and have to be written again
(`pvr_ref export`, `pvr_ref frames`).
