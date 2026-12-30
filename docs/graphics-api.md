# The graphics API: drawing from a program, frame after frame

2026-12-29. `sw/pvr/gpu.hpp`, C++20. A program uploads its textures once, and then for each frame sets pipelines and issues batches of
indexed polygons. The showcase `lagoon` is written on it (`sw/pvr/lagoon.cpp`). State: checked in simulation and against the
reference model, and run on the board: `lagoon` live, 3,600 frames in 60.5 s, 59.5 a second, none late.

```cpp
#include "gpu.hpp"
using namespace pvr;

gpu::Device device;                                                   // once
const Texture stone = device.create_texture(7, 7, true, texels);      //   128 x 128, with MIP levels
device.set_background(rgb565(110, 160, 150));
device.set_fog(colour, weights);
Material look;
look.texture = true, look.tex = stone, look.persp_color = true;
const gpu::Pipeline wall = device.create_pipeline({.material = look, .cull = gpu::Cull::back});

gpu::CommandList list;                                                // each frame
list.set_camera({.eye = {0, 2, -10}});
list.set_pipeline(wall);
list.draw_indexed(vertices, indices);                                 //   as many as wanted, with other pipelines, models, tints between them
const IndexedFrame frame = device.submit({&list});                    //   frame.pack(): the words for the board
```

## What is static, and what goes over with every frame

The board has no transform, and it keeps no vertices from one frame to the next: it reads a whole frame of vertices on the screen, triangles, materials and
tile lists (`submission.md`). It is a card of the Voodoo's time in that. So:

| | Where it lives | When it is sent |
| --- | --- | --- |
| Textures with their MIP levels | the board's memory | once |
| Fog table and colour, background | the renderer's registers | once |
| Pipelines | the PC; those a frame uses go into its materials | with every frame, 16 bytes each |
| Vertices, indices | the PC; what is on the screen of them goes into the frame | with every frame |

A vertex buffer on the board would save nothing while the PC does the transform. That is why there is no call for one.

## The calls

- **`create_pipeline`** takes all of the state at once: the material (textures, how they are combined, blending, depth function, write and bias, fog, alpha
  test; `setup.hpp`), culling, and whether it is translucent. A pipeline does not change afterwards.
- **`CommandList`** records. `set_pipeline`, `set_camera`, `set_model` (an object's place) and `set_tint` hold until they are set again. A list copies what it is given, and can be
  submitted more than once.
- **`draw_indexed(vertices, indices, corners = 3)`**: flat convex polygons of `corners` corners each. A quad that is clipped as a quad gives fewer triangles than two triangles that are
  clipped, hence the number. A vertex that several polygons name is transformed once and sent once.
- **`submit({&a, &b})`** draws the lists in that order. The order matters among translucent polygons only (and with the depth test or write off): each goes over what came before it. Opaque
  ones may come in any order and are drawn first in any case. `lagoon` has a list each for opaque things, leaves and blended things, fills them as it walks through the scene,
  and never sorts.
- **What does not fit is an error** (`FrameTooLarge`): 4,095 triangles, 4,096 vertices, 256 materials, 16,384 list entries. Nothing is left out in silence. (The device can draw a larger picture in batches of tiles, `submission.md`; `sw/host/gl.py` cuts it, this API does not yet.)

`submit` does what a driver does: transform, clipping, culling, vertices shared again after clipping, equal materials joined, tile lists. One thing more: where two textures are mixed by the vertex alpha
and it is 0 or 255 at all corners of a polygon, only the one that is seen is drawn, which takes the board half as long. If it is the first, no pixel changes. If it is the
second, a few may: its coordinates move to the first pair, which has four bits more (3% of the pixels of a texture of pure noise in the test, none seen straight on).

## Live, over the FT232H

```bash
make live                                                 # build/ref/pvr_live
build/ref/pvr_live time                                   # what a frame costs on this PC
python sw/host/hostlink.py --link ft245 live              # ten seconds; --count 6000 for a hundred
```

`pvr_live` makes frames and writes them to a pipe; `hostlink.py live` takes them to the board. So there is one implementation of the link, with its
wake-up, its hangs and its lease of the board. Each frame's words go over while the board draws the frame before:

| | |
| --- | --- |
| Two places for frames | the renderer copies a frame when it starts; the next one is written to the other place |
| Three framebuffers | one is shown, one waits for the display, one is drawn into (as `play`) |
| Afterwards | the bytes the board counted against the bytes sent, entries passed over, and frames 0 and 310 read back and compared with the model's image |

`lagoon`, all 600 frames:

| | |
| --- | --- |
| Given to the API | 80 draws, 2,738 vertices, 1,639 polygons a frame |
| To the board | 1,015 triangles, 48.5 KB a frame, 69.7 at most |
| Making a frame, on this PC | 2.0 ms on average, 2.9 at most |
| Sending it while a frame is drawn | 8 to 12 ms (simulation: 24,000 words beside 5 of the frames, with the display on); 4.3 ms when nothing is drawn |
| Drawing it | 14.2 ms on average, 15.8 at most (measured on 2026-12-23, from the board's own memory) |

Ctrl-C ends it after the frame that is being drawn. (Where another command is stopped in the middle of an upload, up to some 540 bytes can still be in the chip, and the board takes them
for commands when the link is opened next; `play` and `memtest` upload for seconds. Then run it again.)

All three go on at the same time, so the drawing decides, and it has 16.8 ms. The PC is the last of the memory's users, so the upload takes three times as long as it would alone and the drawing
hardly notices: 0 to 0.6% more clocks (`tb_render lagoon:530 -load 1 -upload 24000`). In frame 530, among the longest, 16.33 ms in simulation. **On the board** (one minute, 3,600 frames): the upload took 6.7 ms on average and
10.1 at most, the drawing 14.2 and 15.9; no frame took longer than the display's 16.8. Writing in bursts of 16 or 64 words was tried in that bench and changed nothing.

A frame with little in it is nearly all flush, and beside that the PC gets hardly a word in (`plain`: 496 words in 6 ms). Its upload then takes place after it. Such frames are short, so there is time.

## Checks

- `sim/ref_model/test.cpp`, `test_gpu`: shared vertices against separate ones, camera and model, one of two textures alone, culling, every error.
- The 600 frames of `lagoon`, and 30 of each of its 7 variants, are word for word those of the scene before it was moved to the API.
- The reference model's scene `lagoon` is this same program, so `pvr_ref export lagoon` and `make sim` (frames 310 and 530, with an upload beside them) go through the API.
- `sim/cocotb/test_core.py`, `frames_sent_while_others_are_drawn`: what `live` asks of the gateware, over the model of the FT232H and with simple frames.
- `sim/cocotb/test_hostlink.py`: `live` against a board that refuses a write to a frame being drawn, a register written while it draws, and a drawing into a picture that is
  shown or shown next, at two speeds and with 1 to 200 frames.
