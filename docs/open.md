# What is open

One list, so that nothing has to be looked for. Ideas for speed have their own, with numbers: `goal-10k-tri.md`. Capabilities that a card of this kind might have
and this one has not: the rows with `?` in `gpu-spec.md`, section 14.

| What | Where it stands |
| --- | --- |
| **A better place at the memory for the PC** | idea 38 of `goal-10k-tri.md`, the first to try: sending is the limit in every large frame |
| **A new frame format, and a store filled while drawing** | proposed in `flexible-render-buf.md`; whether and when is the user's to decide |
| **Is the Quake demo's picture blurred more than it has to be?** | User, 2026-12-30, to be done later: go through how the demo looks textures up (MIP level and its bias, smoothing between texels and between levels, the texel offset, how the MIP levels are made, the light maps, skins made smaller, `GAMMA`), against what the game's own renderer does, look for plain mistakes, and tune it. Begin with `hist/2026-12-29-texture-sharpness.md` and `FILTERS` in `quake.py`. *Counted* already: walls are at their own size but for one to five a level, only two of `demo2` smaller (320 x 128 to 256 x 128); every skin is resized to powers of two, none below 0.72 of a side |
| How walking looks | the frame rate and the lag are measured; whether it looks steady while one walks and turns nobody has said yet |
| Trilinear filtering is 0.41 of a level too smooth in the scenes | a bias of -7/16 in the material puts it right, or no half in `tile_attr` for trilinear materials. Either changes the golden image of every such scene |
| The Quake demo's missing parts | `quake2.md`, "What is missing" |
| The C++ API does not cut a picture into batches | `sw/pvr/gpu.hpp` refuses one that is too large; `gl.py` cuts it |
| `hostlink.py live` and `play` may leave pictures unseen | they hand over the next one as soon as `FRAMES` counts, 1.1 ms before the display takes the last (`hist/2026-12-29-quake-level-by-keyboard.md`). `liveboard.py` waits |
| A swap by the hardware when a frame is done | CTL-5. The PC swaps now |
| 100 MHz with the renderer in | the best placement has 91.6 MHz |
| One placement of 16 misses the clock | since the start screen, by a path in the blender (`hist/2026-12-30-start-screen.md`). The default seed has 91.6 MHz |
| Margin of the FT232H link | a byte in one clock of three already fails with the worst pattern; capacitors at the breakout's 3V are not there (`ft232h-link.md`) |
| Other boards, more than one tile core | tiles are independent; nothing planned |
