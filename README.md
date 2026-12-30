# pvrfpga

A tile-based deferred renderer in the manner of PowerVR, in SystemVerilog with an open-source
toolchain, for the ULX3S (ECP5-85F): 640x480 at 60 Hz. Triangles are sorted into 32x32 tiles;
for each tile the hidden surfaces are removed in block RAM, four pixels a clock, and only the
pixels that are visible are shaded and textured.

**State:** the renderer is in the design and runs on the board at 83.3 MHz: hidden
surfaces, shading with textures in perspective (filter, MIP levels, fog, dither), flush, and
render to texture. Its frames equal the C++ reference model's in every pixel, in
simulation and on the board; the sibling's demo plays at 640x480, 59.5 frames a second.
Since 2026-12-21 a frame arrives as vertices, triangles and tile lists, and the board sets
every triangle up itself (`docs/submission.md`): geometry, checked in simulation and on the
board, and shading, both checked in simulation and on the board; the hidden-surface pass
works a tile ahead of the shading. A scene of 2,053 textured triangles draws at 112 frames
a second with the display on, one of 4,050 small ones at 140, one of 318 screen-sized
ones at 126 (Pass 2A walks by 8 x 8 blocks and leaves out those a triangle cannot win). The board
frame (host link, SDRAM, DVI) and the per-pixel arithmetic come from the sibling project
[fpga3d](https://github.com/sigman78/fpga3d), which the docs call `../vgafpga`. Not there
yet: 100 MHz.
`docs/gpu-spec.md` is the specification: what the GPU supports, what is planned, what is
missing and what is left out on purpose. `docs/graphics-api.md` is how a program draws: textures once, then pipelines and indexed batches each frame. `docs/plan.md` has the design, the feature table and what is open; `docs/submission.md` how a
frame is submitted: the parameter buffer, the command stream and the Python API.

![The reference model's image of the scene `town`](docs/hist/2026-12-20-oracle-town.png)

## Quick start

Host needs `curl`, `g++` and `make`. Everything else is downloaded into the repo.

```bash
make bootstrap   # pinned OSS CAD Suite + uv + Python env into .tools/ and .venv/ (~2.5 GB)
make docs        # vendor PDFs into docs/vendor/
make check       # lint, Verilator sim, cocotb tests, formal proofs; tests and proofs that read nothing
                 #   changed since they passed are left out (make check FRESH=1 runs all)
make view        # live window with the simulated video output (needs libsdl2-dev)
make bit         # build/top_ulx3s.bit
make prog        # load it into the board (volatile); `make flash` writes the SPI flash
```

`make help` lists all targets. To call the tools directly, `source scripts/env.sh`.

With the bitstream loaded the screen shows the project's name, from the framebuffer: so the SDRAM and the display work, without the PC. Then:

```bash
python sw/host/hostlink.py info          # show the system registers
python sw/host/hostlink.py test          # exercise the link
python sw/host/hostlink.py bist          # in-FPGA self-test of all 32 MB (it overwrites the start screen, as memtest does in places)
python sw/host/hostlink.py fb pattern    # test image in the 640x480 framebuffer
python sw/host/hostlink.py fb image cat.png
python sw/host/hostlink.py fb fill --colour 0x204080   # one colour, drawn by the renderer
python sw/host/hostlink.py fb off        # the built-in test pattern, which needs no memory
python sw/host/hostlink.py fb on --base 0xF80000       # back to the start screen

build/ref/pvr_ref export town -o build/town.scene    # a scene from the reference model (make ref)
python sw/host/hostlink.py render build/town.scene   # drawn by the board, compared with the model
```

## Layout

```text
rtl/              board-independent SystemVerilog; rtl/pvr_core.sv is the system
boards/ulx3s/     top-level wrapper, PLL, pads and pin constraints for the ULX3S
sim/ref_model/    the C++ reference model of the renderer (the oracle)
sim/verilator/    C++ testbenches
sim/cocotb/       Python testbenches, run by pytest
sim/models/       simulation model of the SDRAM
formal/           SymbiYosys jobs
sw/host/          PC-side Python tools
sw/pvr/           the graphics API (C++) and the showcase drawn through it
scripts/          bootstrap, docs fetch, worklog helper, SDRAM timing scan, seed table
docs/             design and state (plan.md), architecture diagram, worklog, history
```

## Licence

MIT, see [LICENSE](LICENSE). The files in `docs/board/` and the pin constraints
`boards/ulx3s/ulx3s_v20.lpf` come from [emard/ulx3s](https://github.com/emard/ulx3s) and keep
their own licence, `docs/board/LICENSE-ulx3s.md`.
