# Two blend functions for a second texture

2026-12-22. The user: "its better to design and compare - go ahead, start with the two blend functions". Step 1 of
`2026-12-22-plan-two-textures.md`. In the model and in the RTL; not run on the board.

## What there is

| Function | | For |
|---|---|---|
| 4, modulate 2x | min(255, d (s + 1) >> 7) | light maps that also brighten |
| 5, add signed | d + s - 128, within 0..255 | detail that lightens and darkens |

Blend word [2:0], for translucent triangles (OUT-19). With EQUAL they put a second texture on a surface as a second pass. The
frame is form 6: an older bitstream would draw them as "replace". (5 was the prototype's.)

## How

Both fit the sum that the blender has, base + (x * by >> 8), with its multipliers and in its six clocks:

- Modulate 2x: x is 2 d. The prototype shifted by 7 in place of 8 behind the multiplier, on a path with little to spare; here nothing is there.
- Add signed: x is s - 128, by is 256. It is the first function whose sum can be below 0, so the sum is now cut off there too.
- In fog both fade to the grey 128. That is one bit more in what the fog's colour is chosen from.

## Checks

- Every s over every d, against the formulas: in the model with eight alphas, and through the RTL's blender.
- New scene `overlays`, seeds 1 to 3, one with three quarters of the memory's time taken: walls with light maps and detail textures over them, with
  and without fog; ramps; heaps of small triangles with all six functions. Its opaque materials name a blend function too, which must do nothing.
- 27 old frames: the same to the clock, the model's images.
- 17 deliberate faults in the RTL, 17 stopped by `overlays`; `glass`, the old scene, stops two of them.
- No block RAM and no multiplier more.

## Clock

15 of 16 seeds, 78.25 to 93.11 MHz, middle 89.57 (before: 16 of 16, 86.45 to 93.41, middle 89.94). The one that misses does so in the perspective
division (`u_persp.q` to `n_1`), which nothing here touches. The prototype missed there once too.
