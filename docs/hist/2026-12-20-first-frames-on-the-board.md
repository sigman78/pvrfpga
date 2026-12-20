# The first frames on the board (2026-12-20)

Phase 3 begun. The tile renderer draws on the ULX3S at 83.33 MHz, and every one of the
eight scenes comes back from the board's framebuffer equal to the reference model's
picture in all 307,200 pixels, with the model's counts of quads and second records and no
list entry dropped. Among them `town`: textures in perspective, filtered, from two MIP
levels, fog, dithering: the Voodoo-class project's rasteriser features, all of them.

How: `build/ref/pvr_ref export SCENE -o FILE` writes the scene as the board takes it,
`sw/host/hostlink.py render FILE` loads it (1 to 2 s), draws, reads the counters and the
framebuffer (2.4 s) and compares. Before it the link test and the self-test of all 32 MB
passed at the new clock (SDRAM phase 255). The board was asked for and given back as
agreed with the vgafpga session; SRAM only.

| scene | triangles | clocks on the board | frames a second | in simulation, display off |
|---|---|---|---|---|
| plain | 2 | 1,024,822 | 81.3 | 947,045 |
| sheet | 1,536 | 1,478,565 | 56.4 | 1,207,551 |
| boxes | 2,053 | 1,589,971 | 52.4 | 1,347,725 |
| small | 3,286 | 1,718,315 | 48.5 | 1,406,358 |
| town | 2,053 | 1,834,034 | 45.4 | 1,579,306 |
| layers | 2,616 | 2,259,520 | 36.9 | 1,893,200 |
| random | 1,577 | 2,599,760 | 32.1 | 2,218,898 |
| large | 443 | 6,177,081 | 13.5 | 5,723,331 |

The display's reads of the same memory cost 8 to 22%: the first measurement of that. Town
drawn 200 times after each other: the same picture, 46.4 frames a second, no display line
late, no byte lost.

What this is not yet: the picture is drawn into the frame that is shown (question 2, two
framebuffers), triangles come as records made on the PC, and only `plain` keeps to 60
frames a second. Frame time is the next work: the 3,400 clocks every tile costs before any
triangle, and Pass 2A's walk of whole boxes (question 8).
