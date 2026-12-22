# Textures with alpha: ARGB1555 and ARGB4444

2026-12-21. The user: "proceed with texture formats". The second part of alpha, after the
translucent triangles. In the model and in the RTL; **not run on the board**.

## What there is

| | spec | how |
|---|---|---|
| texels of 1 + 15 and of 4 + 12 bits, beside RGB565 | TEX-2 | material word 4, [5:4]: 0, 1, 2 |
| the texel's alpha times the material's | OUT-16 | used where a translucent triangle is added or blended |
| `ID` reads format 3 | CTL-10 | a device of format 2 would draw such texels as RGB565 |

## How

The cache keeps words of 16 bits and does not know what they are. Behind it, in front of the
filter, each of the four texels is widened to 8 bits a channel by the format that came along
with the pixel. The alpha then goes through everything the colours go through, as a fourth
channel: filter, blend of two levels, times the pixel's own. RGB565 has alpha 255, and
255 x (a + 1) >> 8 is a: so nothing had to be switched, and what was drawn before cannot change.
No stage was added.

## Decisions

- **The two alphas are multiplied**, not one in the other's place: a texture can be faded out as a
  whole, and no mode bit is needed.
- **Opaque triangles take no notice of the alpha.** No alpha test: which triangle is seen
  is settled before any texel is read. A leaf drawn blended has the right outline, but writes
  its depth where it is transparent too (or nowhere, by its material).
- **A colour is not weighted by its alpha in the filter**: as in the hardware of the time. The host
  gives transparent texels the colour of their neighbours. For the MIP levels the model's
  `add_texture` does weight them, as there it costs nothing.

## Checks

- The old scenes: 76 images from the model as before; 27 frames in the bench the same line for
  line, clocks and all.
- New scene `sprites`: each format, filter and way to blend with two alphas; the same words read as
  each format; a fence in perspective and fog; bushes in each other; 420 triangles at random. Four
  seeds, two of them also with three quarters of the memory's time taken.
- The recorded cases of the sibling have no alpha, so new tests stand beside them: all 65,536 words in
  each format against the specification's; and texels whose alpha is their red, where alpha
  and red have to come out alike, in the model and in the pixel pipeline.
- 23 deliberate faults, all stopped by the frames or the model's tests; the pixel pipeline's own test saw 10
  of its 11, and all 11 since pixels of other formats stand between those it looks at.
- No proof reads what has changed: `make formal` passes, with nothing run again.

## Place and route

32,329 LUTs of 83,640 (31,725 before), 91 multipliers of 156 (90), 141 block RAMs of 208 as before.`sprites`, seed 1: 1,316,629 clocks (63.3 a second), 78 of 300 tiles over the budget of 5,600; it draws over most
of the screen several times.

The clock, 83.33 MHz needed, over seeds 1 to 8:

| | worst | best | meet it |
|---|---|---|---|
| before (translucent triangles) | 87.67 | 93.46 | 8 of 8 |
| with texture alpha | 81.71 | 92.60 | 6 of 8 |
| and a reset of its own for the SDRAM controller | 86.54 | 93.59 | 8 of 8 |

What was too slow was not new: the system's reset is one register with 994 users all over the chip,
and in four of the eight placements its way to the SDRAM's address registers, 8 ns of it a single
wire, was the slowest path. The controller now has a copy of it, a clock later (`rtl/pvr_core.sv`). A review by
a second agent found that safe, with 7,300 short and bouncing presses of the button in simulation, but
for one thing: the copy started low, so the controller's first clock after configuration was not one of
reset. It starts high now. No test of ours would have shown that: `test_core` resets once, at the start.
The new format selection in front of the filter is not among the slow paths.

## Left

- The run on the board; until then the specification's rows are `PLAN`.
- The alpha test, so that a leaf's holes write no depth; alpha at the vertices.
