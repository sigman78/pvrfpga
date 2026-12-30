# pvrfpga

A 3D graphics card on an FPGA: a tile-based deferred renderer in the manner of PowerVR, in SystemVerilog, for the
[ULX3S](https://github.com/emard/ulx3s) board (Lattice ECP5-85F), built with open-source tools only. It draws textured, shaded and blended triangles
at 640x480 to the board's DVI output, and is fast enough to walk through levels of Quake 2.

![Scene lagoon: a shore with palms, a temple and water that mirrors them](docs/pictures/lagoon-shore.png)

| | | |
| --- | --- | --- |
| ![Lagoon: a golden ring in the temple](docs/pictures/lagoon-ring.png) | ![Lagoon: the temple and its banners](docs/pictures/lagoon-temple.png) | ![Halls: a room with pillars, lit by light maps](docs/pictures/halls-pillars.png) |
| ![Halls: a corridor](docs/pictures/halls-corridor.png) | ![Demo: a crate and a ball over a tiled floor, in fog](docs/pictures/demo.png) | ![The start screen: the project's name](docs/pictures/start-screen.png) |

The project's own scenes: `lagoon` (palms, water that mirrors, leaves with holes, glow), `halls` (a light map on every surface), `demo`, and what the screen
shows after power-up. All but the last are the output of the simulated gateware, the same in every pixel as the reference model's.

## How it works

The PC transforms, clips and sorts the triangles into 32x32 tiles. The board does the rest, tile by tile: it sets the triangles up, removes hidden surfaces in block RAM at
four pixels a clock, and then shades only the pixels that are visible. Three tiles are under way at a time.
[docs/design.md](docs/design.md) has it in one page, with a [block diagram](docs/README.md#architecture).

What is right is defined by a C++ reference model. The hardware is held to it in every pixel, in simulation and on the board.

## What it can do

- **Geometry:** indexed triangles, set up and culled on the board; 4,095 triangles and 4,096 vertices a batch, any number of batches a picture
- **Depth:** 16 bits, four depth functions, depth bias; hidden blocks of 8x8 pixels are skipped whole
- **Textures:** in perspective, up to 256x256, RGB565, ARGB1555 or ARGB4444; bilinear and trilinear filtering, MIP levels with LOD bias; repeat, clamp, mirror
- **Two textures a pixel in one pass,** for light maps, detail and decals, with six ways to combine them
- **Shading:** Gouraud colour and alpha at the vertices, linear or in perspective; fog from a table; dithering
- **Translucency:** six blend functions at 8 bits a channel; alpha test, with hidden leaves left out before they are shaded
- **Render to texture,** up to 256x256
- **Links to the PC:** USB serial, and an FT232H breakout at up to 14.7 MB/s
- **To draw with:** a C++ API ([docs/graphics-api.md](docs/graphics-api.md)) and a small part of OpenGL 1.1 in Python (`sw/host/gl.py`)

The full list, with what is missing and what is left out on purpose, is [docs/gpu-spec.md](docs/gpu-spec.md).

## How fast it is

Measured on the board at 83.3 MHz, with new frames sent from the PC over the FT232H. The screen shows 59.5 frames a second, so that is the most there can be.

| Scene | Triangles | Frames a second | The board alone draws it in |
| --- | --- | --- | --- |
| `lagoon`, 3,600 frames drawn | 1,015 on average | 59.5 | 14.2 ms |
| Quake 2, start of the first level, turning round | 942 in the first view | 59.4 | 11.5 ms |
| Quake 2, the fullest view of that level | 4,017 | 48.5 | 14.8 ms |
| Quake 2, a whole level in view | 7,735 to 8,082 | 30.5 to 32.5 | 12.8 to 14.5 ms |

Where it is below the screen's rate, the link is the limit and not the renderer. Drawing alone, in simulation with the display on:

| Scene | Triangles | Frames a second |
| --- | --- | --- |
| `mesh`: small triangles, no texture | 4,050 | 137 |
| `large`: triangles as large as the screen, many deep | 318 | 126 |
| `town`: textured, in fog | 2,053 | 123 |
| `halls`: light maps, trilinear | 340 to 616 | 92 to 102 |

It fills about half of the chip: 53% of the logic, 71% of the block RAM, 77% of the multipliers. Where the time goes and what comes next is in
[docs/goal-10k-tri.md](docs/goal-10k-tri.md).

## Quick start

The host needs `curl`, `g++` and `make`. Everything else is downloaded into the repository.

```bash
make bootstrap   # pinned OSS CAD Suite + uv + Python env into .tools/ and .venv/ (~2.5 GB)
make check       # lint, Verilator sim, reference model, cocotb tests, formal proofs
make bit         # build/top_ulx3s.bit
make prog        # load it into the board (volatile); `make flash` writes the SPI flash
```

`make help` lists all targets. To call the tools directly, `source scripts/env.sh`.

The screen now shows the project's name, so the memory and the display work. Then, from the PC:

```bash
python sw/host/hostlink.py test                      # exercise the link
python sw/host/hostlink.py bist                      # self-test of all 32 MB

make ref                                             # the reference model
build/ref/pvr_ref list                               # its scenes
build/ref/pvr_ref export town -o build/town.scene
python sw/host/hostlink.py render build/town.scene   # drawn by the board, compared with the model

make live                                            # with an FT232H breakout (docs/ft232h-link.md):
python sw/host/hostlink.py --link ft245 live         #   the lagoon, each frame made as it is shown
python sw/host/quake.py PAK                          #   a walk through Quake 2; PAK: pak0.pak of the free demo
```

## Layout

```text
rtl/              board-independent SystemVerilog; rtl/pvr_core.sv is the system
boards/ulx3s/     top-level wrapper, PLL, pads and pin constraints for the ULX3S
sim/ref_model/    the C++ reference model of the renderer
sim/verilator/    C++ testbenches
sim/cocotb/       Python testbenches, run by pytest
sim/models/       simulation models of the SDRAM, the FT232H and the start screen
formal/           SymbiYosys proofs
sw/host/          PC-side Python: the link, OpenGL calls, the Quake 2 demo
sw/pvr/           the graphics API (C++) and the lagoon drawn through it
scripts/          bootstrap, placement, timing scans, worklog helper
docs/             start with docs/README.md
```

It began from [vgafpga](https://github.com/sigman78/fpga3d), an immediate-mode rasteriser for the same board; the links, the memory controller, the video chain and the per-pixel
arithmetic come from there.

## Licence

MIT, see [LICENSE](LICENSE). The files in `docs/board/` and the pin constraints `boards/ulx3s/ulx3s_v20.lpf` come from
[emard/ulx3s](https://github.com/emard/ulx3s) and keep their own licence, `docs/board/LICENSE-ulx3s.md`. Quake 2 is id Software's; nothing of the game is in this repository.
