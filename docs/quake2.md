# The Quake 2 walk demo

One walks through the levels of Quake 2's free demo, drawn by the board: `sw/host/quake.py`, on a small part of OpenGL in Python (`sw/host/gl.py`). It is
the test for the real goal, a graphics card that a real game can use. This page is its state: how to run it, what it does, what is missing.

The game's files are not in this repository, and neither may be a picture made from them: their licence does not allow that.

## Running it

```sh
python sw/host/quake.py PAK                          # PAK: the game's pak0.pak, the free demo's will do; --map demo2, demo3
python sw/host/quake.py PAK --compare                # one picture, on the board and on the model
python sw/host/quake.py PAK --bench 40               # what frames take at 40 places
python sw/host/quake.py PAK --model --out build/view.png        # no board: on the reference model
```

It needs the FT232H link (`ft232h-link.md`). The picture is on the board's screen; a window on the PC has the keys, the mouse and a sign for what limits the frame rate.
Keys, gamepad and all options are at the top of `quake.py` and in `--help`. It ends by itself after five minutes (`--minutes`).

## How fast it is

*Measured* on the board, 2026-12-30, monsters of `hard`, the view turning (`hist/2026-12-30-sending-thread.md`):

| | Triangles | Frames a second | Keys to screen |
| --- | --- | --- | --- |
| the start of `demo1` | 942 in the first view | 59.4, the screen's rate | 33 ms |
| the fullest view of `demo1` | 4,017 | 48.5 | 66 ms |
| all of `demo1`, `demo2`, `demo3` in view | 8,082, 7,735, 7,945 | 31.0, 32.5, 30.5 | 83 to 89 ms |
| the demo for five minutes, `medium`, the view nearly still | 1,379 in the middle | 59.5 | 28 ms |

In large views the link is the limit, then the PC, then the board (`goal-10k-tri.md`).

## What it does

| In the game | Here |
| --- | --- |
| Walls with light maps, sky, glass | yes; faces of one flat surface share their corners (`hist/2026-12-29-shared-corners.md`) |
| Water that ripples, lights that flicker and flash by themselves | yes (`hist/2026-12-29-water-and-lights.md`) |
| Monsters, things, the gun | as they stand at the start; those behind walls are left out (`hist/2026-12-29-monsters-drawn.md`) |
| Walking, jumping, swimming, ladders; doors and buttons | yes (`hist/2026-12-30-walking-and-doors.md`) |
| A view that is too much for one frame | sent in batches of tiles (`hist/2026-12-30-batches-of-tiles.md`) |

## What is missing

**No drawing function that the game uses by default is missing in the gateware**, compared with the source of its own renderer (`ref_gl`) call by call. Missing is, on the PC:

| | |
| --- | --- |
| Lifts, trains, doors that swing | they stand still, as at the level's start |
| Monsters that walk, shoot and die; flashes of shots; lamps that a door switches | the game's logic. The way to change a part of a light map is there (`tex_sub_image_2d`) |
| Particles | as triangles, with their alpha at the vertices |
| Numbers, sprites, pictures with holes | the board has textures with alpha and the alpha test; `gl.py` does not yet take a texture with alpha |
| What is behind closed doors left out | drawn too |
| Sky in front of what is behind it | a sky face hides nothing |

Skins are made smaller to powers of two, as the game does itself. What the full comparison found, with limits and counts, is in `hist/2026-12-29-quake2-list.md`.

## Texture filters

Key F, or `--filter`. With each the board draws the model's picture, every pixel.

| | | Draws, ms: middle, most |
| --- | --- | --- |
| `game` | bilinear, nearest MIP level: the game's own default, and the one here | 6.9, 9.4 |
| `sharper` | trilinear with a LOD bias of -7/16, which is OpenGL's level | 8.0, 14.0 |
| `trilinear` | without the bias: 0.41 of a level too smooth | 8.1, 11.7 |
| `squares` | nearest texel and level | 6.8, 9.2 |

**The board's LOD is 0.41 of a level above OpenGL's.** It has the half in it that rounds to the nearest level; trilinear filtering blends two levels and has nothing to round. So a trilinear material
wants a LOD bias of -7/16. The scenes do not have it yet (`open.md`). Most of the softness is the game's: 82 to 86% of the pixels show a texture enlarged. How this was measured:
`hist/2026-12-29-texture-sharpness.md`.
