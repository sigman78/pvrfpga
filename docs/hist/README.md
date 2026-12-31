# History

One entry per change or decision: what was built, what was found on the way, and why. They say what was true on their day and are not brought up to date; how it is now is in the documents one
folder up. "The sibling" is [vgafpga](https://github.com/sigman78/fpga3d). The early entries name documents that the project started from (`handoff.md`, `reuse-audit.md`, `lessons.md`): those are
in the git history.

| Topic | Entries, oldest first |
| --- | --- |
| **Beginnings** | [taken from vgafpga](2026-12-20-bootstrap.md), [the first image and the cost of the quad walk](2026-12-20-oracle-first-image.md), [100 MHz, two records](2026-12-20-100mhz-and-the-shared-board.md), [a colour per vertex](2026-12-20-colour-per-vertex.md), [first frames in hardware](2026-12-20-first-frames-in-hardware.md), [on the board](2026-12-20-first-frames-on-the-board.md), [the renderer in the design, and its clock](2026-12-20-renderer-in-the-design.md) |
| **Up to vgafpga's features** | [textures, fog, dithering](2026-12-20-textures-fog-dither.md), [the demo at every display frame](2026-12-20-the-demo-at-60.md), [depth switches, render to texture](2026-12-20-parity.md) |
| **Set-up on the board** | [the indexed frame in the model](2026-12-21-indexed-frame-in-the-model.md), [geometry](2026-12-21-geometry-set-up-on-the-board.md), [shading](2026-12-21-shading-set-up-on-the-board.md), [passes overlapped](2026-12-21-passes-overlapped.md), [the walk by blocks](2026-12-21-walk-by-blocks.md) |
| **Materials and blending** | [depth functions, bias, clamp, mirror](2026-12-21-material-modes.md), [translucent triangles](2026-12-21-translucent-triangles.md), [textures with alpha](2026-12-21-texture-alpha.md), [the alpha test](2026-12-22-alpha-test.md), [looking before shading](2026-12-22-look-before-shading.md), [blend functions for a second texture](2026-12-22-blend-functions.md), [vertex alpha and combine modes](2026-12-22-vertex-alpha.md), [colour in perspective](2026-12-22-perspective-colour.md) |
| **Textures and their cache** | [two ways](2026-12-22-two-way-cache.md), [the fixed level](2026-12-22-fixed-level.md), [the second level only where it counts](2026-12-22-second-level.md), [two levels a clock](2026-12-22-two-levels-a-clock.md), [mipmapping by one bit](2026-12-22-mipmapping-one-bit.md), [two textures a pixel](2026-12-22-two-textures.md), [why textures look soft](2026-12-29-texture-sharpness.md) |
| **Meeting the clock** | [block RAMs placed](2026-12-21-block-rams-placed.md), [the blender's memories](2026-12-22-blender-memory.md), [leading zeros](2026-12-22-leading-zeros.md), [the tag comparison](2026-12-22-tag-comparison.md), [the cache's floorplan](2026-12-22-cache-floorplan.md), [one copy for both passes](2026-12-29-one-copy.md) |
| **Scenes** | [a walk through the halls](2026-12-23-a-walk-through-the-halls.md), [lagoon](2026-12-23-lagoon.md) |
| **The fast link and the API** | [the link in simulation](2026-12-21-ft245-link-in-simulation.md), [on the board](2026-12-28-ft245-link-on-the-board.md), [in the main design, with a graphics API](2026-12-29-ft245-link-and-graphics-api.md) |
| **Quake 2** | [a level on the model](2026-12-29-quake-level-on-the-model.md), [by keyboard on the board](2026-12-29-quake-level-by-keyboard.md), [what it needs](2026-12-29-quake2-list.md), [shared corners](2026-12-29-shared-corners.md), [water and lights](2026-12-29-water-and-lights.md), [monsters counted](2026-12-29-monsters-counted.md), [and drawn](2026-12-29-monsters-drawn.md), [a gamepad](2026-12-30-gamepad.md), [walking and doors](2026-12-30-walking-and-doors.md) |
| **8,000 triangles** | [where the data can go](2026-12-30-eight-thousand-triangles.md), [batches of tiles](2026-12-30-batches-of-tiles.md), [a thread that sends](2026-12-30-sending-thread.md), [a flexible render buffer, counted](2026-12-30-flexible-render-buffer-counted.md) |
| **Around it** | [the start screen](2026-12-30-start-screen.md), [documents tidied](2026-12-30-documents-tidied.md) |

Plans and records that are finished, kept as they were:

| | What it was | What holds now |
| --- | --- | --- |
| [plan](2026-12-20-plan.md) | design and state, with the comparison against vgafpga feature by feature | `../design.md`, `../open.md` |
| [walk by blocks](2026-12-21-plan-walk-by-blocks.md) | the study and the counts behind it | `../design.md`, "The walk by blocks" |
| [alpha test](2026-12-21-plan-alpha-test.md) | the ways compared, the trials behind the rules | `../design.md`, "Cut-outs" |
| [FT232H link](2026-12-21-plan-ft232h-link.md) | instructions and order of work | `../ft232h-link.md` |
| [two textures](2026-12-22-plan-two-textures.md) | three ways compared, the prototype on branch `multitexture`, measured | `../design.md`, "Two textures" |
| [performance record](2026-12-30-performance-record.md) | every estimate, count and answer of the first ten days | `../goal-10k-tri.md` |
