# What came from the sibling project, and what it is really like

Audit of `../vgafpga` (the Voodoo-class rasteriser, at commit `b7e98a7`) on 2026-12-20, against
what `handoff.md` section 2 expects to find there. "Sibling says" marks figures taken from its
worklog and documents; everything else was run or read in this repository.

## Taken over

| Block | Files | Changed here |
| --- | --- | --- |
| Tooling | `scripts/bootstrap.sh`, `env.sh`, `log.sh`, `fetch_docs.sh`, `seed_table.py`, `sdram_scan.py`, `Makefile`, `pyproject.toml`, `sim/cocotb/conftest.py` | Diagram target dropped. Same pins: OSS CAD Suite 2026-12-18, uv 0.14.0. `.tools/` here is a copy-on-write copy of the sibling's (btrfs), so it cost no download and no disk; `make bootstrap` on a fresh clone fetches the same |
| Board | `boards/ulx3s/` (PLL, SDRAM pads, GPDI output, pin file), `docs/board/` | Core's name only |
| SDRAM | `rtl/mem/sdram_ctrl.sv`, `mem_arbiter.sv`, `mem_same_row.sv`, `mem_regs.sv`, `mem_bist.sv`, `sim/models/sdram_model.sv` | Nothing |
| Video | `rtl/video/` (timing, test pattern, TMDS, serialiser, framebuffer scan-out) | Scan-out shows the framebuffer 1:1 instead of pixel-doubled, with a stride (below) |
| Host link | `rtl/host/`, `rtl/uart/`, `sw/host/hostlink.py` | ID is `0x5056_0001` ("PV"); `fb` commands follow the stride |
| Common | `rtl/common/`: `fifo_sync`, `pipe_reg`, `promise`, `delay_line`, `cdc_event`, `ram_dual_clock`, `sync_ff`, `reset_sync` | Nothing |
| Checks | 17 cocotb test files (25 tests), 10 proof files, the Verilator video simulator | Tests of the scan-out and of the whole core rewritten for 640x480 |

`rtl/pvr_core.sv` is the sibling's core without the 2D accelerator and the rasteriser: host
port, register bus, three memory users (display, self-test, PC), SDRAM controller, video.

Left behind: `rtl/blit/`, `rtl/rast/`, their models and libraries (`gfx.py`, `raster.py`), the
Mermaid diagrams, `div_serial`. Worth fetching later rather than rewriting: `rast_recip.sv`
(reciprocal by table, proven), `rast_persp.sv` (perspective division per pixel, MIP level
choice), `rast_cache.sv` + `rast_queue.sv` (texture cache with a replay queue instead of a
reorder buffer), `rast_fog.sv`, `rast_setup.sv` + `div_serial.sv` (edges from corners in the
FPGA, 148 clocks a triangle, sibling says).

## Where the handoff's picture of the sibling is off

**There is no 133 MHz SDRAM controller, and no 1:2 clock pair.** The controller runs on the
system clock, which is 83.33 MHz on the board (500 MHz / 6), CAS latency 2, read data sampled 6
clocks after the READ; the SDRAM clock pin gets the same clock delayed by 255 degrees, a value
measured on this board with `scripts/sdram_scan.py`. The sibling ran at 100 MHz until timing
got tight, and its full design places at 88.8 to 96.4 MHz over eight seeds (sibling says). The
one PLL makes every clock as 500 MHz / n so that the video clocks are exact: 66.5 and 133 MHz
are not among them (62.5 = 500/8 and 125 = 500/4 are the nearest pair). A 125 or 133 MHz
controller would be a new controller at CAS latency 3 with its pin timing measured again.

**No bursts, and none needed.** The chip stays in burst-length-1 mode; the controller leaves a
row (512 words) open and takes a request for the open row at once, so a run of addresses within
a row moves one word per clock, reads and writes mixed, any length. A tile's line of 32 pixels
is such a run. Another row costs about 8 clocks (sibling says, at 100 MHz); going from reading
to writing costs READ_DELAY + 2 clocks. The self-test moves 80 million words a second over all
32 MB (sibling says): 160 MB/s is what one word per clock at 83.33 MHz comes to, 166.7 MB/s
before refreshes and row changes.

**The scan-out was 320x240, pixel-doubled.** It fetched 320 words every two display lines.
Changed here to 640 words every display line: line n+1 is fetched while line n is shown, so it
has 32 us, 2,666 system clocks, for about 700 clocks of work.

**The host link is a 3 Mbaud UART: about 300 kB/s, 150,000 memory words a second** (sibling
says, measured on the board). A triangle of 64 bytes takes 0.2 ms to send: 78 triangles in a
60th of a second, 0.87 s for a frame of 4,096. Fine for loading a scene and textures once and
for everything in Phases 1 and 2; not a way to animate 4,096 triangles at 60 frames a second.
There is no SPI or ESP32 path. See the open questions in `plan.md`.

**SDRAM size.** 32 MB (16 M words, 24 address bits) on this board, 64 MB on some batches.

## What the frame costs by itself

Placed and routed alone (`make bit`, seed 7): 2,526 LUTs, 1,407 flip-flops, 4 block RAMs, no
multipliers; system clock 110.1 MHz against the 83.33 asked for, serialiser 201 MHz against
125. Since then the default is 100 MHz (`plan.md`, decision 1): eight seeds give 109 to 119
MHz, and on the board link test, self-test and memory test pass.
