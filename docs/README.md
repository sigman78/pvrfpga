# Docs

| File | What it is |
| --- | --- |
| `handoff.md` | The specification the project started from, as given |
| `plan.md` | The machine in one page, decisions, open questions, roadmap and next steps |
| `diagrams/` | Block diagrams as Mermaid sources with their rendered SVG (`make diagrams`): `architecture` is the whole design, blocks by clock and a frame's way through the tile renderer |
| `reuse-audit.md` | What was taken from `../vgafpga`, what was changed, and where the handoff's picture of it was off |
| `lessons.md` | What the first project taught, and what each lesson means here |
| `worklog.md` | Append-only log, one line per completed step (`scripts/log.sh "..."`) |
| `hist/` | One longer entry per change or decision: what was built, what was found on the way, and why. Named `YYYY-MM-DD-topic.md` |
| `board/` | ULX3S files from [emard/ulx3s](https://github.com/emard/ulx3s), licence in `board/LICENSE-ulx3s.md` |
| `vendor/` | Vendor PDFs, gitignored. Run `make docs` after a fresh clone |

The sibling's `docs/README.md` has the table of which vendor document answers what, and the
board's quick facts; they hold here unchanged.

## Architecture

![Architecture](diagrams/architecture.svg)

Blue is the 83.3 MHz system clock, violet the tile renderer on it, green the 25 MHz pixel clock,
amber the 125 MHz serialiser clock, teal is on both the system and the pixel clock, grey is
board-specific code, white is outside the FPGA.
