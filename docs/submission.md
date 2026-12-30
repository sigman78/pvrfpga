# Submitting graphics: architecture, command stream, Python API

How a frame gets from a program on the PC to the tile renderer. In one sentence: the PC does
transform, clipping and the sorting into tiles, writes vertices, triangles and tile lists
into the SDRAM, sets a handful of registers and starts the frame; the board does everything
from triangle set-up on.

The design is in `design.md`; the frame's format in `sim/ref_model/indexed.hpp`;
the register tables at the top of the RTL files named below.

## Architecture

The renderer is retained-mode: it never sees a triangle arrive. It reads a whole frame's
triangles from memory when it is told to draw. Submission is therefore two separate things,
*putting data into the SDRAM* and *starting a frame*, and both go through one narrow door, a
register bus that the PC drives over the serial line or the FT232H.

A program that draws does not have to know the rest of this page: `graphics-api.md`.

| Layer | What it is | Where |
| --- | --- | --- |
| Transport | USB serial, 3 Mbaud, 8N1; or the FT232H, some 45 times as fast (`ft232h-link.md`). Both work at the same time | `rtl/uart/`, `rtl/host/host_uart.sv`; `rtl/host/host_ft245.sv` |
| Whose turn it is | between two accesses the bus may go to the other link, never within one | `rtl/host/host_arbiter.sv` |
| Command stream | four byte commands that read and write registers | `rtl/host/host_bridge.sv` |
| Register bus | 16-bit address, 32-bit data; the high address byte selects a target | `rtl/pvr_core.sv` |
| Memory window | two registers through which the PC reads and writes SDRAM words | `rtl/mem/mem_regs.sv` |
| Renderer | registers that say where a frame's data is, and start it | `rtl/tile/tile_render.sv` |

Targets on the register bus:

| Address | Target | Used for |
| --- | --- | --- |
| `0x00xx` | system | ID, scratch, LEDs, buttons, the display's frame counter, link status |
| `0x01xx` | memory window | `MEM_ADDR`, `MEM_DATA`: everything that goes into the SDRAM |
| `0x02xx` | memory self-test | bring-up |
| `0x03xx` | framebuffer display | which address is shown, late-line flag, size and stride |
| `0x04xx` | tile renderer | a frame's parameters, start, counters |

The SDRAM is shared by the PC's window, the display and the renderer's passes through an
arbiter; the PC may write while a frame is drawn or shown.

### What a frame consists of

All of it lies in the SDRAM, at word addresses (a word is 16 bits, the SDRAM has 2^24) that
the PC chooses and tells the renderer by register:

| Data | Size | Register | Written by |
| --- | --- | --- | --- |
| The frame: vertices, triangles, materials and the tiles' lists (below) | 9 or 12 words a vertex, 3 a triangle, 8 a material, 1 a list entry, 305 fixed | `FRAME_BASE` | PC |
| Textures: texels of 16 bits (RGB565, or with an alpha ARGB1555 or ARGB4444, as the material says) in Morton order, MIP levels behind level 0 | at a multiple of 64 words; the address is in the material | - | PC, or the renderer (render to texture) |
| Framebuffer: 640x480 RGB565, lines 1,024 words apart | 491,520 words | `FB_BASE` | the renderer, Pass 2C |

The frame is vertices and triangles that name them, not triangles already set up. Its
words, in this order from `FRAME_BASE` (the fields bit by bit are in the header of
`sim/ref_model/indexed.hpp`; `indexed.cpp` is the code that produces them):

| Part | Words | Holds |
| --- | --- | --- |
| Header | 4 | how many vertices, triangles, materials, list entries |
| Positions | 3 a vertex | x and y in sixteenths of a pixel, depth, the exponent of 1/w |
| Attributes | 6 or 9 a vertex | 1/w, u/w, v/w and the colour; 9 with a second pair of texture coordinates and an alpha (one bit in the header, for all vertices) |
| Triangles | 3 a triangle | three vertex numbers and a material number |
| Materials | 8 a material | the switches (texture, filter, MIP, fog, depth function and write, culling), the MIP offset, the texture's address and size, what is seen beyond its sides, whether its texels have an alpha (RGB565, ARGB1555 or ARGB4444), the depth bias, how a translucent triangle goes over what is there and its alpha, how texture, vertex colour and a second texture are combined, the reference of its alpha test |
| Offsets | 301 | where each of the 300 tiles' lists begins among the entries, and where the last ends |
| Entries | 1 an entry | a triangle number; bit 15 says it is translucent. In each tile the opaque ones first |

The PC transforms, lights, clips and snaps the vertices, shares them between triangles, and
says which triangles each tile has to look at (by the triangles' edges, not only their
bounding boxes). The board does all of a triangle's set-up, with a reciprocal and no
divider. For every list entry (`tile_setup`): the sign of its area and with it the culling,
the bounding box, the three edge functions and the depth plane. For every triangle that
turns out to have a visible pixel (`tile_attr`): the planes of red, green, blue, S, T and Q
from its vertices' attributes, with Q, S and T brought to one scale by the vertices'
exponents, and the MIP word from the planes' steps.

When `CTRL` is written the board copies the whole frame from the SDRAM into block RAM
(40,000 to 50,000 clocks for a full frame, 3 to 4% of a 60th of a second), and the passes work from there. The SDRAM's copy is not read again in that
frame; of the SDRAM the passes read only textures.

Triangles are drawn in the order of a tile's list. For opaque ones that matters only with the
depth test or the depth write off. Translucent ones come after all opaque ones of the tile,
and each goes over what the ones before it have left: the PC sends them farthest first. They
are usually given a material without depth write.

A texture's alpha counts only for translucent triangles that are added or blended, and is
multiplied by the material's and the vertices'. For a fence or a leaf (ARGB1555): translucent, blended, alpha 255.
Where a texel's alpha is 0 the triangle still writes its depth, unless it has an alpha test
(a reference above 0: what is below it is not there; `gpu-spec.md`, DEP-10, 14, 15) or the material says
otherwise. Give transparent texels the colour of their neighbours: the filter mixes it in.

Which settings for what (`gpu-spec.md`, MAT-6 to MAT-8, OUT-18; the scene `fades` has all of them):

| | |
| --- | --- |
| Smoke, trails | translucent, blended, no depth write; the vertex alpha 0 at the rim. The material's alpha fades the whole |
| One ground turning into another | opaque; the second material blended with the texel's alpha left out: the vertex alpha says how much of it. Vertex colour last, so that the light falls on both |
| Light brighter than the texture | modulate 2x: a vertex colour of 127 changes nothing |
| Highlight, flash | add |
| Logo on paint | decal: the vertex colour is the paint. On a translucent triangle leave the texel's alpha out, or the paint is not there |
| A glow over a lit surface | the second material added, vertex colour not last |

**Vertex colours on large triangles seen at an angle:** the material's bit "in perspective" (`gpu-spec.md`, SHD-3; the scene `corners`). Without it a floor lit at its corners shows
the seam between its two triangles, and an alpha between two grounds slides over them as the viewer moves. It costs no clock a pixel. The vertices' q and e have to be
there, without a texture too. Leave it off for what faces the viewer (all at one distance): nothing changes there.

Limits: 4,095 triangles, 4,096 vertices, 256 materials and 16,384 list entries a frame, or a batch of one (below);
textures up to 256 texels a side. A list entry that names a triangle the frame does not
have, or an opaque one behind a translucent one, is passed over and counted in `PASSED`.

### More than one frame holds: batches of tiles

A picture that is beyond a limit is sent as several frame descriptions, one for each run of its 300 tiles. Each has the lists of its own tiles (those of the others are empty), and only the
triangles, vertices and materials these name, numbered from 0 again. Material 0 stays in every batch, as a second material of 0 says that there is none. For each batch write its address into
`FRAME_BASE` and its run into `TILES`, then 5 into `CTRL` (bits 0 and 2), and wait until it is no longer busy; show the picture after the last. All batches of a picture have the same `FB_BASE` and `BACKGROUND`.

A triangle that lies in tiles of two batches is in both, and so are its vertices. **Take the tiles column after column** (bit 31): fewer triangles cross from one batch to the next, as a screen is wider than high.
The lists are found by the tile's number in any case, so their order in the frame does not change. Fill a batch until the next tile would be too much; `cuts` in `sw/host/gl.py` does it for whole arrays,
`cut` in `sim/ref_model/indexed.cpp` one tile at a time. (`hist/2026-12-30-batches-of-tiles.md`)

### The renderer's registers

Offsets from `0x0400`; all 32 bits wide.

| Offset | Name | Meaning |
| --- | --- | --- |
| `00` | `CTRL` | write bit 0: draw a frame; bit 1: flush the texture cache (texels have changed in the SDRAM); bit 2, with bit 0: only the tiles of `TILES`. Read bit 0: busy |
| `04` | `TRIANGLES` | read only: the triangles of the frame last loaded |
| `08`, `14` | `FRAME_BASE`, `FB_BASE` | where the frame is, and where its image goes |
| `18` | `BACKGROUND` | the colour where no triangle is |
| `1C`, `20` | `FOG_COLOR`, `FOG_TABLE` | the fog's colour; a write to `FOG_TABLE` sets one of 64 entries: `[13:8]` which, `[7:0]` the amount at depth 1,024 x entry |
| `24` to `2C` | `CLOCKS`, `LOAD_CLOCKS`, `TILE_CLOCKS` | of the last frame: clocks it took, of them the copy into block RAM, the longest tile |
| `30` | `PASSED` | since reset: list entries that named no triangle, or stood out of order |
| `34` to `3C` | `QUADS`, `RECORDS`, `TEX_BLOCKS` | since reset: quads visited, triangles set up for shading, texture blocks fetched |
| `40` | `OVER` | of the last frame: tiles that took more than a 60th of a second's share |
| `44` | `TARGET` | bit 8: render to texture, `2^[3:0]` wide and `2^[7:4]` high, at `FB_BASE`, written in Morton order |
| `48` | `ID` | read only: `0x5056` in the upper half, in the lower which form of the frame the bitstream reads. The PC looks at it before it sends a frame |
| `4C` | `SKIPPED` | since reset: translucent pixels left out before shading, as they were hidden by then |
| `50` | `TILES` | a run of tiles: the first's column `[4:0]` and row `[11:8]`, the last's column `[20:16]` and row `[27:24]`; bit 31: column after column, else row after row. Reads back what was written, and 0 where the bitstream does not have it |

### A frame, step by step

1. Textures into the SDRAM, once (or whenever they change; then the next frame starts with
   `CTRL` bit 1 as well).
2. Fog table, fog colour, background: once, they hold until changed.
3. The frame's words into the SDRAM.
4. `FRAME_BASE`, `FB_BASE`, then `CTRL` = 1.
5. Read `CTRL` until bit 0 is 0. Do not change the renderer's registers before that. (The
   frame's words may be overwritten once `LOAD_CLOCKS` have passed; the tool does not.)
6. Point the display at the frame: `FB_BASE` of the framebuffer target (`0x0304`). It takes
   effect at the display's next frame.

Double buffering is steps 4 to 6 with two framebuffer addresses in turn: draw into the one
that is not shown, then show it. The PC does the swap; the hardware has no second buffer of
its own.

Render to texture is a frame of its own before the one that uses the texture: `TARGET` with
bit 8 and the texture's size, `FB_BASE` at the texture's (or one MIP level's) address, its
own frame, `CTRL` = 3. Only the tiles the texture covers are drawn. Each MIP
level is one more such pass, two triangles textured with the level before. Afterwards
`TARGET` = 0.

### Bandwidth

Over the FT232H (14.7 MB/s into the SDRAM, measured) a 60th of a second carries about 245,000 bytes, as long as nothing is drawn. Beside a drawing it is less, as the
PC is the last at the memory: about 9 MB/s, 150,000 bytes, beside the Quake demo's largest frames (measured), 53,000 to 70,000 beside a frame of `lagoon` (simulation). That is enough for every one of its frames to be a new one (`hostlink.py live`, `graphics-api.md`).

Over the serial line it is the link that limits submission. At 3 Mbaud a 60th of a second carries 5,000
bytes. The demo's frame of 24 triangles is 1,350 words (662 of them the fixed part and the
lists): 2,700 bytes, where the old format's two records a triangle were 4,600. A frame of
4,050 triangles that share their vertices is 77,000 bytes; in records it was 777,600. So
the demo's frame would now fit a 60th of a second with half of it to spare, and a frame of
thousands of triangles still does not: a moving scene's frames are loaded once, each at its
own address, and a frame is then three register writes (step 4, 21 bytes). That is how the demo runs at the display's 59.5 frames a second
(`hostlink.py play`). Larger moving pictures need the FT232H; what would make
that faster is in `goal-10k-tri.md`.

## Command stream

Bytes from the PC, as `rtl/host/host_bridge.sv` takes them. Multi-byte fields are
little-endian.

| Command | Bytes | Reply | Meaning |
| --- | --- | --- | --- |
| `W` `0x57` | address[2], data[4] | none | write a register |
| `R` `0x52` | address[2] | data[4] | read a register |
| `w` `0x77` | address[2], n[2], then n+1 values of 2 bytes | none | write n+1 values to the same register |
| `r` `0x72` | address[2], n[2] | n+1 values of 2 bytes | read the same register n+1 times |

Any other byte where a command should start is ignored.

The block commands exist for `MEM_DATA` (`0x0104`): every access to it reads or writes the
SDRAM word at `MEM_ADDR` (`0x0100`) and adds 1 to `MEM_ADDR`. So a run of memory words is
one `W` to `MEM_ADDR` and one `w` to `MEM_DATA`, 2 bytes a word instead of 7, up to 65,536
words a command.

A frame as bytes, with its words already in memory at `0x200000`:

```
57 08 04  00 00 20 00      W FRAME_BASE = 0x200000
57 14 04  00 00 08 00      W FB_BASE    = 0x080000
57 00 04  01 00 00 00      W CTRL       = 1: draw
52 00 04                   R CTRL       -> 01 00 00 00 while busy
```

Two rules keep the two ends in step:

- **No flow control on the serial line.** (Over the FT232H there is: a write waits until there is room.) The board cannot tell the PC to wait; what it has not taken yet sits
  in a FIFO of 4,096 bytes, and a byte that finds it full is lost (`STATUS` bit 0 says so).
  A reply proves that everything sent before it has been taken. So the sender never has more
  than about 4,000 bytes out without a reply, and asks for one (a read of `ID`) when it
  would. A single long block write may go out whole: memory words are taken as fast as they
  come.
- **Timeout.** A command that stops arriving half way is abandoned after 100 ms of silence.
  A sender that begins by staying quiet for that long, and throws away what arrives
  meanwhile, always finds the bridge waiting for a command.

## Python API

`sw/host/hostlink.py` is both a library and a command line. It is a thin layer: registers,
memory words, and two readers for files of ready-made frames. It builds no frame itself;
frames come from the reference model (`pvr_ref export`, `pvr_ref frames`), which has the
clipping and the sorting into tiles.

### `HostLink`

```python
from hostlink import *

with HostLink() as link:                 # /dev/ttyUSB0 at 3 Mbaud; syncs with the bridge. HostLink(link="ft245"): the FT232H
    assert link.read(ID) == ID_VALUE
```

| Method | Does |
| --- | --- |
| `read(addr)`, `write(addr, value)` | one register |
| `read_many(addrs)`, `write_many(pairs)` | many registers, sent together; the flow-control rule is kept for you |
| `read_block(addr, count)`, `write_block(addr, values)` | the block commands: 16-bit values on one register |
| `mem_read(addr, count)`, `mem_write(addr, words)` | SDRAM words from a word address |
| `fb_size()`, `fb_stride()` | the display's size and line spacing |
| `fb_load(image, base)`, `fb_show(base, on)` | a Pillow image into the SDRAM; which address the display shows |
| `bist(words, seed)` | the in-FPGA memory self-test |
| `sync()` | get in step with the bridge again; called by itself after an interrupted command |

Register addresses are module constants named as in the tables above: `PVR_CTRL`,
`PVR_TRIANGLES`, `PVR_FRAME_BASE`, ..., `FB_BASE`, `MEM_ADDR`. Failures raise `HostLinkError`.

### Files of frames

| Class | File | Holds |
| --- | --- | --- |
| `SceneFile(path)` | `pvr_ref export SCENE -o FILE` | one frame: `textures`, `frame` (lists of words), `triangles`, `background`, `fog_colour`, `fog`, the render-to-texture `passes`, and the reference model's `image` and counters to compare with (`behind`: how many pixels may be left out before shading; if any are, fewer triangles may be set up for it) |
| `FramesFile(path)` | `pvr_ref frames SCENE FIRST COUNT -o FILE` | a moving scene: `textures`, and `frames` as (triangles, quads, set-ups for shading, the frame's words) |

The byte layouts are in the comments above `export_scene` and `export_frames` in
`sim/ref_model/main.cpp`.

### A frame from Python

```python
from hostlink import *

FB, FRAME = 0x080000, 0x200000           # the layout `render` uses

scene = SceneFile("build/town.scene")
with HostLink() as link:
    link.mem_write(0, scene.textures)
    link.mem_write(FRAME, scene.frame)
    link.write_many([(PVR_BACKGROUND, scene.background), (PVR_FOG_COLOR, scene.fog_colour)]
                    + [(PVR_FOG_TABLE, i << 8 | v) for i, v in enumerate(scene.fog)])
    link.write_many([(PVR_FRAME_BASE, FRAME), (PVR_FB_BASE, FB),
                     (PVR_TARGET, 0), (PVR_CTRL, 3)])    # draw, and flush the texture cache
    while link.read(PVR_CTRL) & 1:
        pass
    link.fb_show(FB)
    print(link.read(PVR_CLOCKS), "clocks,", link.read(PVR_TRIANGLES), "triangles loaded")
```

This leaves out the scene's render-to-texture passes; `cmd_render` in `hostlink.py` has them.

### Command line

```bash
build/ref/pvr_ref export town -o build/town.scene        # make ref builds pvr_ref
python sw/host/hostlink.py render build/town.scene       # draw it, read it back, compare every pixel
build/ref/pvr_ref frames demo 0 600 -o build/demo600.pvrm
python sw/host/hostlink.py play build/demo600.pvrm       # three framebuffers, from the board's memory
build/ref/pvr_ref frames stroll 0 2292 -o build/stroll.pvrm        # a walk through the level of halls, 38 s, a closed loop
python sw/host/hostlink.py play build/stroll.pvrm --forward        # not there and back; --loops 5 for five rounds
build/ref/pvr_ref frames lagoon 0 600 -o build/lagoon.pvrm          # the showcase and benchmark, 10 s, a closed loop
python sw/host/hostlink.py play build/lagoon.pvrm --forward --loops 5 --csv build/lagoon.csv
make live && python sw/host/hostlink.py --link ft245 live           # the same, each frame made and sent as it is drawn
```

`stroll` is not for regular runs: play it to measure a level with light maps under a moving camera.

`lagoon` uses two textures, vertex alpha, colour in perspective and every combine mode in one scene. Loading takes 100 s. Seeds
from 1000, 2000 ... 7000 on are the same frames with one feature left out (the list is at the top of `sw/pvr/lagoon.cpp`).

`play` prints the drawing time of a frame (average, median, 99%, longest, from the board's `CLOCKS`), how many were longer than the
display's 16.8 ms, and whether the counts of quads and the first and last image are the model's. `--csv` writes the time of every frame.
It draws into three framebuffers in turn. With two, the next frame can start only after the swap, and the
link's answers took about 3 ms of every frame: frames of 14 ms then missed every other picture of the display.

`render` and `play` are the two submission paths written out in full, and the place to copy
from: `render` loads one frame and checks image and counters against the model, `play` loads
all frames once and then draws each with three register writes. The other commands (`info`,
`test`, `memtest`, `bist`, `fb`) are for the link, the memory and the display.
