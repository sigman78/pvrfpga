# Submitting graphics: architecture, command stream, Python API

How a frame gets from a program on the PC to the tile renderer. In one sentence: the PC does
transform, clipping and triangle set-up, writes the result into the SDRAM as a parameter
buffer, sets a handful of registers and starts the frame; the board does everything from
binning on.

The design and its state are in `plan.md`; the record formats in `sim/ref_model/format.hpp`;
the register tables at the top of the RTL files named below.

## Architecture

The renderer is retained-mode: it never sees a triangle arrive. It reads a whole frame's
triangles from memory when it is told to draw. Submission is therefore two separate things,
*putting data into the SDRAM* and *starting a frame*, and both go through one narrow door, a
register bus that the PC drives over the serial line.

| Layer | What it is | Where |
| --- | --- | --- |
| Transport | USB serial, 3 Mbaud, 8N1 | `rtl/uart/`, `rtl/host/host_uart.sv` |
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
| Geometry records: bounding box, three edge functions, depth plane | 32 words a triangle, at `GEOM_BASE + 32 n` | `GEOM_BASE` | PC |
| Shading records: colour, S, T, Q planes, modes, texture | 64 words a triangle, at `SHADE_BASE + 64 n` | `SHADE_BASE` | PC |
| Textures: RGB565 texels in Morton order, MIP levels behind level 0 | at a multiple of 64 words; the address is in each shading record | - | PC, or the renderer (render to texture) |
| Tile lists: triangle numbers for each of the 300 tiles | 512 entries a tile, 153,600 words | `LIST_BASE` | the renderer, Pass 1 |
| Framebuffer: 640x480 RGB565, lines 1,024 words apart | 491,520 words | `FB_BASE` | the renderer, Pass 2C |

The two record tables together are the parameter buffer. Triangles are drawn in the order of
their numbers, which matters only for those with the depth test or the depth write off. There
is no vertex buffer and no index buffer: a record is a triangle already set up (vertices in
sixteenths of a pixel turned into edge functions and attribute planes), so the board needs no
divider and no clipper for it. What set-up has to produce, bit by bit, is the header of
`format.hpp`; `sim/ref_model/setup.cpp` is the code that produces it.

Limits: 4,095 triangles a frame; 512 list entries a tile (a triangle that finds a tile's
list full is left out of that tile and counted in `DROPPED`); textures up to 256 texels a
side.

### The renderer's registers

Offsets from `0x0400`; all 32 bits wide.

| Offset | Name | Meaning |
| --- | --- | --- |
| `00` | `CTRL` | write bit 0: draw a frame; bit 1: flush the texture cache (texels have changed in the SDRAM). Read bit 0: busy |
| `04` | `TRIANGLES` | how many records, 0 to 4,095 |
| `08`, `0C`, `10`, `14` | `GEOM_BASE`, `SHADE_BASE`, `LIST_BASE`, `FB_BASE` | where the frame's data is |
| `18` | `BACKGROUND` | the colour where no triangle is |
| `1C`, `20` | `FOG_COLOR`, `FOG_TABLE` | the fog's colour; a write to `FOG_TABLE` sets one of 64 entries: `[13:8]` which, `[7:0]` the amount at depth 1,024 x entry |
| `24` to `30` | `CLOCKS`, `BIN_CLOCKS`, `TILE_CLOCKS`, `DROPPED` | of the last frame: clocks it took, of them Pass 1, the longest tile, list entries dropped |
| `34` to `3C` | `QUADS`, `RECORDS`, `TEX_BLOCKS` | since reset: quads visited, shading records fetched, texture blocks fetched |
| `40` | `OVER` | of the last frame: tiles that took more than a 60th of a second's share |
| `44` | `TARGET` | bit 8: render to texture, `2^[3:0]` wide and `2^[7:4]` high, at `FB_BASE`, written in Morton order |

### A frame, step by step

1. Textures into the SDRAM, once (or whenever they change; then the next frame starts with
   `CTRL` bit 1 as well).
2. Fog table, fog colour, background, `LIST_BASE`: once, they hold until changed.
3. The frame's geometry and shading records into the SDRAM.
4. `TRIANGLES`, `GEOM_BASE`, `SHADE_BASE`, `FB_BASE`, then `CTRL` = 1.
5. Read `CTRL` until bit 0 is 0. Do not change the renderer's registers or the frame's
   records before that.
6. Point the display at the frame: `FB_BASE` of the framebuffer target (`0x0304`). It takes
   effect at the display's next frame.

Double buffering is steps 4 to 6 with two framebuffer addresses in turn: draw into the one
that is not shown, then show it. The PC does the swap; the hardware has no second buffer of
its own.

Render to texture is a frame of its own before the one that uses the texture: `TARGET` with
bit 8 and the texture's size, `FB_BASE` at the texture's (or one MIP level's) address, its
own records and count, `CTRL` = 3. Only the tiles the texture covers are drawn. Each MIP
level is one more such pass, two triangles textured with the level before. Afterwards
`TARGET` = 0.

### Bandwidth

The serial line is what limits submission. At 3 Mbaud a 60th of a second carries 5,000
bytes: 78 geometry records, or 26 triangles with both records. So a moving scene is not
streamed. All its frames' records are loaded once, each frame at its own address, and a frame
is then five register writes (step 4, 35 bytes). That is how the demo runs at the display's
59.5 frames a second (`hostlink.py play`). Ways to lift the limit are in `plan.md` under
"Open".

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
words a command. A triangle's two records are 192 bytes on the wire.

A frame as bytes, with the records already in memory at `0x200000` and `0x300000`:

```
57 04 04  15 00 00 00      W TRIANGLES  = 21
57 08 04  00 00 20 00      W GEOM_BASE  = 0x200000
57 0C 04  00 00 30 00      W SHADE_BASE = 0x300000
57 14 04  00 00 08 00      W FB_BASE    = 0x080000
57 00 04  01 00 00 00      W CTRL       = 1: draw
52 00 04                   R CTRL       -> 01 00 00 00 while busy
```

Two rules keep the two ends in step:

- **No flow control.** The board cannot tell the PC to wait; what it has not taken yet sits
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
memory words, and two readers for files of ready-made records. It does no triangle set-up;
records come from the reference model (`pvr_ref export`, `pvr_ref frames`), which has the
set-up and clipping code.

### `HostLink`

```python
from hostlink import *

with HostLink() as link:                 # /dev/ttyUSB0 at 3 Mbaud; syncs with the bridge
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
`PVR_TRIANGLES`, `PVR_GEOM_BASE`, ..., `FB_BASE`, `MEM_ADDR`. Failures raise `HostLinkError`.

### Files of records

| Class | File | Holds |
| --- | --- | --- |
| `SceneFile(path)` | `pvr_ref export SCENE -o FILE` | one frame: `textures`, `geometry`, `shading` (lists of words), `triangles`, `background`, `fog_colour`, `fog`, the render-to-texture `passes`, and the reference model's `image` and counters to compare with |
| `FramesFile(path)` | `pvr_ref frames SCENE FIRST COUNT -o FILE` | a moving scene: `textures`, and `frames` as (triangles, quads, records, geometry words, shading words) |

The byte layouts are in the comments above `export_scene` and `export_frames` in
`sim/ref_model/main.cpp`.

### A frame from Python

```python
from hostlink import *

FB, LISTS, GEOM, SHADE = 0x080000, 0x100000, 0x200000, 0x300000   # the layout `render` uses

scene = SceneFile("build/town.scene")
with HostLink() as link:
    link.mem_write(0, scene.textures)
    link.mem_write(GEOM, scene.geometry)
    link.mem_write(SHADE, scene.shading)
    link.write_many([(PVR_LIST_BASE, LISTS), (PVR_BACKGROUND, scene.background),
                     (PVR_FOG_COLOR, scene.fog_colour)]
                    + [(PVR_FOG_TABLE, i << 8 | v) for i, v in enumerate(scene.fog)])
    link.write_many([(PVR_TRIANGLES, scene.triangles), (PVR_GEOM_BASE, GEOM),
                     (PVR_SHADE_BASE, SHADE), (PVR_FB_BASE, FB), (PVR_TARGET, 0),
                     (PVR_CTRL, 3)])                 # draw, and flush the texture cache
    while link.read(PVR_CTRL) & 1:
        pass
    link.fb_show(FB)
    print(link.read(PVR_CLOCKS), "clocks,", link.read(PVR_DROPPED), "list entries dropped")
```

This leaves out the scene's render-to-texture passes; `cmd_render` in `hostlink.py` has them.

### Command line

```bash
build/ref/pvr_ref export town -o build/town.scene        # make ref builds pvr_ref
python sw/host/hostlink.py render build/town.scene       # draw it, read it back, compare every pixel
build/ref/pvr_ref frames demo 0 600 -o build/demo600.pvrm
python sw/host/hostlink.py play build/demo600.pvrm       # double buffered, from the board's memory
```

`render` and `play` are the two submission paths written out in full, and the place to copy
from: `render` loads one frame and checks image and counters against the model, `play` loads
all frames once and then draws each with five register writes. The other commands (`info`,
`test`, `memtest`, `bist`, `fb`) are for the link, the memory and the display.
