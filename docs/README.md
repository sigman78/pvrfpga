# Docs

| File | What it is |
| --- | --- |
| `plan.md` | The machine in one page, decisions, the feature table against the sibling, what is open |
| `gpu-spec.md` | The specification: every capability in a graphics API's terms (limits, vertices, depth, shading, texturing, blending, frames) and whether it is done, planned, a gap, or deliberately not supported |
| `submission.md` | How graphics gets to the renderer: what a frame consists of in the SDRAM, the renderer's registers, the command stream, and the Python API in `sw/host/hostlink.py` |
| `graphics-api.md` | How a program draws: the C++ API in `sw/pvr/gpu.hpp` (textures once, then pipelines and indexed batches each frame), and live frames over the FT232H |
| `hist/2026-12-29-quake-level-on-the-model.md` | A level of Quake 2 through a small part of OpenGL in Python (`sw/host/gl.py`, `quake.py`): step 1 of a demo to walk through; what its frames take |
| `hist/2026-12-29-water-and-lights.md` | What moves in that level by itself: water, flickering lights, lamps on timers (`sw/host/animated.py`); what it takes, and how light maps are written anew |
| `texture-sharpness.md` | Why textures look soft: what is the game's, what is a mistake of ours in the MIP level, and what each setting is worth, measured |
| `hist/2026-12-29-monsters-counted.md` | How many vertices a frame has with monsters, things and the gun; what one monster costs; what is behind walls; how many vertices the board should have |
| `hist/2026-12-30-gamepad.md` | The Quake demo flown with a gamepad (`sw/host/pad.py`, the sibling's): the layout, what was checked |
| `hist/2026-12-30-walking-and-doors.md` | Walking and jumping in the Quake demo (`player.py`), doors that open and are drawn moving, a sign for what limits the frame rate; walls for the games of many are gone |
| `hist/2026-12-30-start-screen.md` | What the screen shows after the bitstream's start: the project's name, written into the framebuffer by the board itself (`rtl/video/start_screen.sv`) |
| `hist/2026-12-30-sending-thread.md` | Making, sending and drawing at the same time in the Quake demo: a thread for the link, a third place for frames, and when to begin a picture; on the board, 48.5 a second in the fullest view, 30 to 32 with 8,000 triangles |
| `hist/2026-12-30-batches-of-tiles.md` | Pictures that are too much for one frame, 8,000 triangles and more, drawn in batches of tiles: how, what it takes, what it did to the clock |
| `hist/2026-12-29-monsters-drawn.md` | Monsters, things and the gun in the demo (`sw/host/things.py`, `md2.py`): how often a frame is too large for them, which are drawn, what it takes on the PC |
| `quake2-list.md` | What Quake 2 needs from this board: what is slow, what is missing, which limits are too low. For deciding what comes next |
| `goal-10k-tri.md` | Running record of the performance discussion towards 10,000 triangles a frame: where the time goes, the ideas, the proposed order, what is open |
| `step5-walk.md` | Step 5, built: a hidden-surface walk that skips 8x8 blocks by the edges and by depth; what was counted in the model, what was built, and the decisions still open |
| `multitexture.md` | Plan, and a prototype, measured and placed: two textures on a pixel for light maps, detail and decals, three ways compared; alpha at the vertex; the texture cache in two ways, measured |
| `alpha-test.md` | The alpha test, built: tested at the end, in the blender; what must stay exact, what it costs |
| `tricks.md` | What worked surprisingly well, in the design and in how it is checked: what it gave, when it applies, where to use it next, here and in the sibling |
| `ft232h-link.md` | Instructions and plan for a fast host link: the Adafruit FT232H breakout in synchronous FIFO mode (switch, wiring, EEPROM, tests, timing, gateware and software changes). Its test design has run on the board; so has the main design with the link in it |
| `diagrams/` | Block diagrams as Mermaid sources with their rendered SVG (`make diagrams`): `architecture` is the whole design, blocks by clock and a frame's way through the tile renderer |
| `worklog.md` | Append-only log, one line per completed step (`scripts/log.sh "..."`) |
| `hist/` | One longer entry per change or decision: what was built, what was found on the way, and why. Named `YYYY-MM-DD-topic.md`. The early ones name the documents the project started from (`handoff.md`, `reuse-audit.md`, `lessons.md`) and the numbered questions and phases of the plan as it then was; those are in the git history |
| `board/` | ULX3S files from [emard/ulx3s](https://github.com/emard/ulx3s), licence in `board/LICENSE-ulx3s.md` |
| `vendor/` | Vendor PDFs, gitignored. Run `make docs` after a fresh clone |

The sibling is [fpga3d](https://github.com/sigman78/fpga3d), `../vgafpga` in these documents.
Its `docs/README.md` has the table of which vendor document answers what, and the board's
quick facts; they hold here unchanged.

## Architecture

![Architecture](diagrams/architecture.svg)

Blue is the 83.3 MHz system clock, violet the tile renderer on it, green the 25 MHz pixel clock,
amber the 125 MHz serialiser clock, teal is on both the system and the pixel clock, grey is
board-specific code, white is outside the FPGA.
