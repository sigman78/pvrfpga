# The FT232H link in the main design, a graphics API, and the lagoon drawn live

2026-12-29. The user asked for the fast link in this design, and then for the lagoon in the manner of a graphics card's API: upload
textures and what else is static, then for each frame set the pipeline and issue batched, indexed primitives. Both are built, checked in simulation, and run on the board (at the end).

## The link

Brought from vgafpga (914d76c there), where it runs on the board: `host_ft245` (the link and a second `host_bridge`), `host_arbiter` (two links, one register bus),
`LINKS`, `FT_TAKEN` and `FT_GIVEN` in `sys_regs`, `sw/host/ft232h.py`, `--link ft245` for every command of `hostlink.py`. `FT_LINK=0` builds without it.
How it works and what the PC has to look out for is in that project's `docs/hist/2026-12-28-ft245-link-in-the-main-design.md`.

**It cost the clock, at first.** Only 5 of 8 placements met 83.33 MHz (80.2 to 87.1, FAST=1), where all 16 had before. Two paths, both on the PC's side of the design:

- from the arbiter's address through the choice of the target to the memory arbiter's request. Now the access and its target come out of registers (`tgt_*`, `sel_*` in `pvr_core`);
- from the reply FIFO's "full" through the bridge back to the FIFO's pointers. Now a `pipe_reg` stands between them (`u_reply`).

An access takes a clock longer. The link needs 16 and more for the bytes of one word. After that, 8 placements with each set of tools:

| | met 83.33 MHz | lowest | highest | `ft_clk` (60 MHz) |
| --- | --- | --- | --- | --- |
| suite | 7 of 7 | 84.90 | 93.12 | 76.9 to 85.7 |
| FAST=1 | 7 of 7 | 85.50 | 90.64 | 74.1 to 89.9 |

**The eighth never finished routing**, seed 3 with the suite and seed 5 with FAST=1: 4 or 5 wires stay in conflict, for 12 minutes and longer. It is not one router's fault, then; why
was not looked into. `SEED` is 7 now (93.12, and 89.58 with FAST=1).

**Checked:** `test_core.py`, all its parts over both links, and both links at the same time; the arbiter proved; all 18 proof files again. Five faults put into
the two new stages: an access given twice, an answer a clock early, the address lost while a target waits, a reply dropped when the FIFO is full: all four stop a test. The fifth, the target chosen from the
bridge's address and not from the register, stops none and cannot matter: the bridge holds the address until it is answered.

## The API

`sw/pvr/gpu.hpp`, described in `graphics-api.md`. The decisions:

- **What is static on the board is textures, fog and background.** The board has no transform, so vertex buffers there would save nothing.
- **It stands on the reference model's code** for the last step (`setup.cpp`, `indexed.cpp`), not on a copy: the frame's format has one builder. That was taken apart for it: `build_indexed` from triangles,
  `to_screen`, `has_pixels`. Fourteen exported scenes are the same files as before.
- **Pipelines are whole and do not change.** A command list for each of opaque, leaves and blended, submitted in that order, replaces sorting.
- **One implementation of the link.** The C++ program writes frames to a pipe, Python sends them. libusb's headers are not installed here, and the wake-up and the hangs of the chip are dealt with there.

**The lagoon** was moved to `sw/pvr/lagoon.cpp` and drawn through it: textures and 34 pipelines once (and 34 for what the water mirrors), then about 80 draws a frame. The grids (ground, water, ring,
trunks, fronds, banners) name shared vertices. **All 600 frames, and 30 of each of the 7 variants, are word for word the frames of the old code.** The model's scene is the same program, so there is one lagoon.

A frame takes 2.0 ms to make on this PC, 2.9 at most, and is 48.5 KB, 69.7 at most.

**A claim that was not quite true.** The notes of 2026-12-23 say that drawing only one of two textures, where the vertex alpha hides the other, changes no pixel (15 frames compared). A new test with
noise for textures says: none where the first is left; where the second is, 2,970 of 94,547. Its coordinates move from the second pair to the first, which has four bits more. Seen straight on,
where both pairs are exact, none. So rounding is the likely cause (one exact case speaks for it, no more was tried). It stays.

## The live player

`hostlink.py live`: each frame goes over while the one before it is drawn. The words are written to a second place in the memory, and three framebuffers take turns, as in `play`. The test's board
refuses what would show as a torn picture. That board is a stand-in, so `test_core.py` has the same in the gateware: three frames, of which two arrive over the FT232H's model
(28,000 words more each, as many as a real one) while the one before is drawn with the display on, each from the other place and into another framebuffer; the lines read back are right.

**That test corrected a number.** I had calculated 3.8 ms for a frame's upload, from the link's rate. In the test the upload nearly stood still while a frame was drawn: the PC is the last of six
users of the memory, and those frames are all flush. So the bench of the renderer got an upload beside the display's reads (`tb_render -upload`), and real frames say:

| 24,000 words sent while it is drawn | clocks without | with | the upload took |
| --- | --- | --- | --- |
| lagoon 0 | 1,210,310 | 1,212,949 | 10.2 ms |
| 90 | 1,248,267 | 1,247,970 | 8.3 |
| 310 | 1,059,023 | 1,064,351 | 11.7 |
| 530 | 1,355,549 | 1,360,859 | 10.7 |
| 570 | 1,274,583 | 1,277,274 | 10.4 |
| `plain` | 512,788 | 514,650 | 496 words, then the frame was done |

It fits. With 35,000 words, the largest frame of the 600, it still does beside four of the five; beside 310, 26,550 get in and the rest follow. Bursts of 16 and 64 words in place of single ones changed
neither the clocks nor whether it fits, so the gateware stays as it is. The whole command was also run against that board with the real program behind it: 600 frames made, sent and shown in their order, and one wrong pixel planted was reported.

## On the board

The suite's bitstream, seed 7, in the SRAM. Over the FT232H `hostlink.py test` and `memtest` pass: 12.9 MB/s into the SDRAM, 8.0 back, every byte counted.

`hostlink.py --link ft245 live --count 3600`: 3,600 frames in 60.5 s, 59.5 a second, and the display showed 3,600. Textures loaded in 0.05 s. A frame's upload took 6.7 ms on average and 10.1 at most,
its drawing 14.2 and 15.9 at most (14.2 and 15.8 from the board's own memory on 2026-12-23), none longer than the display's 16.8. The program was never waited for. No byte lost; frames 0 and 310 read
back are the model's at every pixel. `play` over this link was not run.
