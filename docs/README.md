# Docs

How it is now:

| File | What it is |
| --- | --- |
| [design.md](design.md) | How the renderer is built and why: the passes, the decisions, the rules that must stay exact |
| [gpu-spec.md](gpu-spec.md) | The specification: every capability in a graphics API's terms (limits, vertices, depth, shading, texturing, blending, frames), and whether it is done, a gap, or deliberately not there |
| [submission.md](submission.md) | How a frame gets to the renderer: its parts in the memory, the registers, the command stream, the Python API |
| [graphics-api.md](graphics-api.md) | How a program draws: the C++ API (`sw/pvr/gpu.hpp`), and live frames over the FT232H |
| [quake2.md](quake2.md) | The Quake 2 walk demo: how to run it, how fast it is, what is missing |
| [ft232h-link.md](ft232h-link.md) | The fast link: wiring, set-up, test, timing |
| [goal-10k-tri.md](goal-10k-tri.md) | Performance: the target, where the time goes, the ideas by number |
| [flexible-render-buf.md](flexible-render-buf.md) | A proposal, not built: block RAM filled while the frame is drawn, and the frame format for it |
| [open.md](open.md) | What is open, in one list |
| [tricks.md](tricks.md) | What worked surprisingly well, in the design and in how it is checked, and where it could be used next |

How it came to be:

| | |
| --- | --- |
| [hist/](hist/README.md) | One entry per change or decision, by topic; the finished plans too |
| [worklog.md](worklog.md) | Append-only, one line per completed step (`scripts/log.sh "..."`) |

Beside them: `diagrams/` (Mermaid sources with their SVG, `make diagrams`), `pictures/` (what the README shows), `board/` (ULX3S files from
[emard/ulx3s](https://github.com/emard/ulx3s), licence in `board/LICENSE-ulx3s.md`), `vendor/` (vendor PDFs, not in git: `make docs` fetches them).

"The sibling" in these documents is [vgafpga](https://github.com/sigman78/fpga3d), an immediate-mode rasteriser on the same board, from which this project started. Its
[docs/README.md](https://github.com/sigman78/fpga3d/blob/main/docs/README.md) has the table of which vendor document answers what, and the board's quick facts; they hold here unchanged.

## Architecture

![Architecture](diagrams/architecture.svg)

Blue is the 83.3 MHz system clock, violet the tile renderer on it, green the 25 MHz pixel clock,
amber the 125 MHz serialiser clock, teal is on both the system and the pixel clock, grey is
board-specific code, white is outside the FPGA.
