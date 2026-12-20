# pvrfpga

A tile-based deferred renderer in the manner of PowerVR, in SystemVerilog with an open-source
toolchain, for the ULX3S (ECP5-85F): 640x480 at 60 Hz. Triangles are sorted into 32x32 tiles;
for each tile the hidden surfaces are removed in block RAM, four pixels a clock, and only the
pixels that show are shaded and textured.

**State:** the frame is up (host link, SDRAM, 640x480 framebuffer on DVI), taken from the
sibling project `vgafpga`. The renderer itself is not built yet; `docs/plan.md` has the order.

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

With the bitstream loaded:

```bash
python sw/host/hostlink.py info          # show the system registers
python sw/host/hostlink.py test          # exercise the link
python sw/host/hostlink.py bist          # in-FPGA self-test of all 32 MB
python sw/host/hostlink.py fb pattern    # test picture in the 640x480 framebuffer
python sw/host/hostlink.py fb image cat.png
python sw/host/hostlink.py fb off        # back to the built-in test pattern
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
scripts/          bootstrap, docs fetch, worklog helper, SDRAM timing scan, seed table
docs/             handoff, plan, audit of what was reused, lessons, worklog, history
```

## Licence

MIT, see [LICENSE](LICENSE). The files in `docs/board/` and the pin constraints
`boards/ulx3s/ulx3s_v20.lpf` come from [emard/ulx3s](https://github.com/emard/ulx3s) and keep
their own licence, `docs/board/LICENSE-ulx3s.md`.
