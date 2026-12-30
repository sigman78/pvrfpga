# Vertex colour and alpha in perspective (frame format 10)

2026-12-22, branch `perspective-colour`. The user: start it on a branch. The sibling had it on its board the same day (ATT-07; [vgafpga's `docs/perspective-colour.md`](https://github.com/sigman78/fpga3d/blob/main/docs/perspective-colour.md)), and the arithmetic is its own.
The specification is `../gpu-spec.md`, SHD-3.

**What was wrong.** Texture coordinates were divided at each pixel, vertex colour and vertex alpha were not: halfway across the screen is not halfway across a floor. A floor of two triangles with
four colours at its corners showed the seam. The scene `corners` has both side by side.

**How.** Colour goes the way the texture coordinates go: times 1 / w at the vertices, linear on the screen, divided again at the pixel. The reciprocal of Q is there for each pixel already; a
channel needs a shift and a multiplier of its own.

**Choices**

- A bit of the material (word 0 bit 9), off in all older frames. The sibling has it for all triangles at once, as an option because it costs set-up clocks there. Here it costs next to none, and a bit in the material lets a
  frame mix both.
- Without a texture too. The vertices have q and e anyway; the triangle gets Q's plane, one clock.
- The alpha by itself: at three times 255, the most usual, it stays the constant it was, and no plane is worked out.
- Linear colour goes the same way, divided by 1 (shifted by 7, times 65536), as in the sibling. So the choice is made in front, in registers, and what was drawn before is the same to the bit. The
  difference: whether a pixel is in perspective travels with it, for neighbours are of different triangles; and a linear channel is clamped here too.

**The RTL**

- `rast_persp_color` (new, after the sibling's): 22 clocks, 4 multipliers. The colour comes out in the clock in which the pixel goes into the queue, so no stage more.
- The products of the materials' alphas with the vertices' moved behind the queue, where there is time.
- `tile_attr`: 12 products of 8 by 32 bits, three in a clock, worked out just ahead of the planes' stages that take them: no clock and no memory for them. The start value at vertex 0 comes
  out of a delay line, no longer through a second choice among all values.
- `rast_fog`: a register between its product and its sum, the slowest path of most of the slow seeds; the depth is taken from the stage before, so nothing is longer.
- `tile_shade`: 4 times 32 bits go to the pipeline, before 4 times 10.

**How exact.** `pvr_ref test` holds 6,000 channels to the sibling's model, and whole triangles to the plain statement, by the PC's set-up and by the board's: off by 0.53 of a step at most where 1 / w
differs up to 16 times within a triangle, 0.88 at 100 times, 2.42 at 1,000 (rounding alone is 0.5; 0.003% of the channels are off by more than 0.6). What is above the rounding is the last bits of the steps of C and Q, which
count where both are small. Linear colour is up to 239 off on the same triangles. One colour at all three vertices is that colour at every pixel.

**Checks**

- 87 images of the scenes there were: the model's before and after are the same.
- 58 old frames in the RTL: the same images and the same clocks.
- New scenes: `corners`; `tilts`, triangles at every angle with everything there is to combine, a quarter of them linear.
- `test_shade_pipe` gives a third of its colours and of its alphas in perspective, some beyond 0 and 255.
- 21 deliberate faults, all stopped; that a channel is not stopped at 0 or at 255 shows in `test_shade_pipe` alone. (One of the first 20 dropped the top bit of the product with Q, which is always 0; the bit below it counts.)

**What it costs where it is on.** The same RTL with the switch held off, against it as it is: 2 clocks more in `corners`, 109 and 32 in `tilts`, of 477,379 to 617,252. (On the board the new scenes were compared by image, not timed.)

**Clock.** First placement: 15 of 16 seeds, 81.36 to 94.16 MHz. The miss was no path of this step but the fog's product and sum in one clock, the slowest path in 5 of the 16. With a register between them: 16 of 16 at
83.33 MHz, 86.01 to 94.49, middle 89.24; seed 6 86.96. Same images and same clocks in all 61 frames. 166 block RAMs as before, 121 multipliers of 156 (10 more), 26,804 LUT4 (about 700 more), 34,825 registers.

**On the board** (seed 6, 83.33 MHz): 75 of 75 scenes the model's image at every pixel, the 70 of before and 5 of the new ones, and no display line late in any of them. No slower than frame format 9: `halls`, medians of 16
frames, within 0.2% in 9 of 12 views; the other three were +2.4%, +2.2% and -1.7%. Drawn again, both bitstreams loaded three times more in turn, the medians of one and the same bitstream are up to 3% apart from load to load, and those of
the two overlap in all three views. So a single median of 16 frames does not show a difference of less than about 3% in these.
