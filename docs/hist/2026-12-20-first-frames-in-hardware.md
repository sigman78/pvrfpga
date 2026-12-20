# The first frames from the hardware (2026-12-20)

Phase 2. The tile renderer exists as hardware and draws, in simulation on the board's
memory chain (arbiter, SDRAM controller, pin registers, the strict SDRAM model), the same
picture as the reference model, every pixel, for every scene there is: also the one with
textures in perspective, filtered, from two MIP levels, with fog and dithering.

## What was built

- `rtl/shade/shade_pipe.sv`: the pixel pipeline. The Voodoo-class project's engine from the
  perspective division to the 16-bit colour, with its units as they are (`rast_persp`,
  `rast_recip`, `rast_fog`, `rast_queue`, `rast_cache`, `rast_texram`, taken with their
  tests and proofs). One change of substance: modes and texture travel with the pixel.
  There they are registers, because one triangle is drawn at a time; here neighbouring
  pixels are of different triangles.
- `rtl/tile/tile_binner.sv`: Pass 1. Four words of each record, a list entry per tile
  touched; fixed lists of 512 places, counts in a small memory.
- `rtl/tile/tile_hsr.sv`: Pass 2A. The list read in one run, records fetched ahead of the
  walk, three clocks of set-up, then a quad a clock: four pixels tested against three edge
  functions and compared with four depth memories at once.
- `rtl/tile/tile_shade.sv`: Pass 2B's first half. Tag by tag through the tile's pixels,
  the last 16 second records kept, a pixel's six plane values as start + dx * x + dy * y
  with the screen's x and y (no moving of the start to the tile: modulo 2^32 it is the
  same number, and a multiplier of 32 x 10 bits costs the same blocks as 32 x 5).
- `rtl/tile/tile_render.sv`: registers, the order of the passes, the tile's colours and
  Pass 2C, which writes them to the framebuffer.
- `sim/verilator/tb_render.cpp`: the reference model linked into the simulation. It makes
  the scene, puts records and textures into the simulated SDRAM, lets the hardware draw,
  and compares framebuffer and counters. `make sim` runs five frames of it.

## Numbers

A frame at 100 MHz on the simulated SDRAM, without the display's reads:

| scene  | triangles | clocks    | frames/s | a tile | longest tile | tiles over 5,600 |
|--------|-----------|-----------|----------|--------|--------------|------------------|
| sheet  | 1,536     | 1,185,376 | 84.4     | 3,738  | 4,251        | 0                |
| boxes  | 2,053     | 1,320,181 | 75.7     | 4,106  | 10,071       | 39               |
| small  | 3,286     | 1,364,591 | 73.3     | 4,162  | 5,861        | 1                |
| town   | 2,053     | 1,568,058 | 63.8     | 4,932  | 10,922       | 63               |
| layers | 2,616     | 1,858,389 | 53.8     | 5,759  | 6,770        | 202              |
| random | 1,591     | 2,190,674 | 45.6     | 6,928  | 10,101       | 280              |
| large  | 443       | 5,693,209 | 17.6     | 18,355 | 25,760       | 300              |

Pass 1 is 64,000 to 187,000 clocks of a frame. Quads visited and second records fetched
are the model's numbers exactly (289,780 and 1,749 for town); the texture cache fetched
127 blocks for town, the model's count.

So: scenes of the kind the Voodoo-class project shows fit 60 frames a second on average
already, without any of the savings still open; a single tile may take twice its share,
which a frame's total absorbs. Deep overdraw with large triangles (`large`, 15 layers of
screen-sized triangles) does not fit, as the model said it would not: Pass 2A's walk over
whole bounding boxes is the cost (question 8).

## Faults found on the way

1. A triangle's number was handed to the walk with the *next* record's (the fetch runs
   ahead; the number was kept in one register, the record in two). Wrong colours for whole
   triangles, 13% of the pixels. Found by asking the model which triangles cover the first
   wrong pixel: one, with another number.
2. The feeder's stages passed pixels on by each other's "go" one stage off, and lost a
   pixel when the pipeline behind was full. Without textures the pipeline never is, so
   three scenes passed; the textured one stopped with 53 of a tile's 1,024 pixels missing.

## Deliberate faults

Pixel pipeline: 8, 7 stopped, 1 gap closed (every recorded case had the same texture
address). Tile hardware: 12, 8 stopped at once by the frame comparison. Of the other 4:

- the store of records never moves on to the next place: same picture, 7 to 12 times the
  fetches. Now the model counts fetches as the hardware does and the numbers must agree.
- the records kept are not forgotten at a new frame: needs two frames whose triangles
  have the same numbers and other colours. Scene `plain`, drawn twice, is that.
- the background takes its dither bit from whatever record is there: no fault, a colour
  the memory has is not changed by dithering.
- a record's place is written while a pixel behind still has to read it: not reached by
  any scene (it takes the pipeline standing still for the length of a fetch, with the
  oldest of 16 records in use). Open; a stress for it is owed.

## For a write-up

- Linking the model into the simulator turned "does the hardware work" into one line a
  scene. Both real faults showed in the first minute of the first run, and the model said
  where to look.
- The counters are compared too, not only the picture: a hardware that draws right and
  fetches ten times too much is a fault a picture cannot show.
- "Modes travel with the pixel" is the one structural difference between an immediate
  renderer's pixel pipeline and a deferred one's.
