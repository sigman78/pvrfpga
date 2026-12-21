# Goal: 10,000 triangles a frame

A running record of the performance discussion: where the time goes, the ideas raised, what
was decided and what is open. Newest decisions at the bottom of "Log". Nothing here is built
yet unless the log says so.

Measured numbers are from `sim/verilator/tb_render` at 83.33 MHz and from `pvr_ref run`;
everything marked "estimate" is arithmetic on the model's per-triangle counts, not a
measurement.

## Target

10,000 triangles a frame at 640x480, 60 frames a second, on the ULX3S (one 16-bit SDRAM,
ECP5-85F). Today's limit is 4,095 triangles (12-bit tags), and scenes of 2,000 to 3,300
triangles run at 58 to 61 frames a second with the display on. It is assumed the PC can
supply that many triangles a frame; the serial line's 26 full triangles a 60th of a second is
a separate problem (see `submission.md`, "Bandwidth").

## Where the time goes now

Clocks a tile. "Compute" is an estimate: tile clear, quads walked, set-up and 1,024 shaded
pixels, with every memory fetch taken out.

| Scene | Triangles | Compute (estimate) | Measured, no display | Measured, with display | Memory share with display |
|---|---|---|---|---|---|
| `small` | 3,286 | ~1,800 | 3,081 | 4,016 | ~55% |
| `town` | 2,053 | ~2,350 | 3,762 | 4,401 | ~47% |
| `random` (4x overdraw) | 1,577 | ~5,000 | 5,668 | 6,823 | ~27% |

Resources used: 14,038 LUTs (16%), 51 of 208 block RAMs, 43 of 156 multipliers.

SDRAM traffic of a `town` frame (about 1.4 million clocks):

| Traffic | Words a frame | Pattern |
|---|---|---|
| Display read | 307,200 | sequential |
| Pass 2C framebuffer write | 307,200 | 32-word runs, 9,600 row changes |
| Pass 2A geometry records | 122,000 | 22 words per triangle per tile; a row change (about 8 clocks) on a third or more of the fetches, nearly all in `small` |
| Pass 2B shading records | 70,000 (193,000 in `small`) | 40 words; the pixel pipeline stalls for each |
| Pass 1 | 8,200 read, 5,500 written | each tile's list is one SDRAM row, so every entry written is a row change |
| Textures | 8,000 | 64-word blocks through the cache |

Findings:

- **Many small triangles: the SDRAM is the bottleneck.** The two framebuffer streams are
  fixed and sequential; the cost is the scattered per-triangle fetches, which grow with the
  triangle count.
- **Heavy overdraw: the quad walk of Pass 2A is the bottleneck**, not memory. A quad visited
  holds 1.0 to 1.7 pixels of the triangle.
- **The tile engine is moderate in logic.** There is room to spend block RAM and LUTs.

## The budget at 10,000 triangles (estimates)

Triangles that many are small: about 45 pixels each at 1.5x depth complexity, roughly 1.4
tiles a triangle, 50 list entries a tile.

Compute, one tile core, passes one after the other:

| Per tile | Clocks |
|---|---|
| Pass 2A: clear, then 50 triangles of about 4 set-up clocks and 6 quads | ~750 |
| Pass 2B: 1,024 pixels | ~1,050 |
| Total | ~1,800 |

About 540,000 clocks a frame of the 1,389,000 there are: one core has the headroom.

SDRAM word slots a frame with today's formats:

| Traffic | Slots |
|---|---|
| Display read and framebuffer write, with row changes | ~700,000 |
| Pass 1: bounding boxes read, lists written | ~150,000 |
| Geometry records: 14,000 fetches of 22 words plus a row change | ~420,000 |
| Shading records: 11,000 fetches of 40 words plus a row change | ~530,000 |
| Total | ~1,800,000 |

30% more than a frame has. **So at 10,000 triangles the wall is SDRAM words, not tile
compute.**

## Ideas

| # | Idea | What it buys | Cost | State |
|---|---|---|---|---|
| 1 | Geometry records in block RAM; Pass 1 streams them out of the SDRAM once, sequentially | Pass 2A never touches the SDRAM; a record in one or two clocks | 4,095 x 352 bits = about 80 block RAMs. **Does not scale to 10k** (3.5 Mbit of the FPGA's 3.7) | superseded by 6 for the 10k goal; still valid up to about 4k |
| 2 | Tile lists in block RAM, packed by a counting binner (count, prefix sum, fill) | no list traffic, no row change per entry in Pass 1, no fixed 512 entries a tile | about 11 block RAMs for 16,000 entries at 12 bits; more at 14 bits and 10k | proposed |
| 3 | Shading records fetched ahead: a scanner over the tags runs in front of the shading point | hides the stall of 40 words plus a row change per miss | a scanner, a deeper record cache | proposed |
| 3b | Mode word first in the shading record; S, T, Q skipped for untextured triangles | fewer words for flat and Gouraud triangles | format change, model first | proposed |
| 4 | Pass 2A of the next tile overlaps Pass 2B of this one | a tile costs the longer of the two passes, not the sum | a second set of depth and tag memories (8 small block RAMs); pays only once 2A is off the SDRAM | proposed |
| 5 | Prefetch pipelines and a record cache for the scattered reads (user) | hides stalls | **removes no words**: a record is fetched only about 1.4 times a frame, so a cache recovers little | useful with 3, not sufficient alone |
| 6 | Vertices in block RAM, triangle set-up on the board | geometry off the SDRAM at 10k: 3 vertices of x, y, depth are about 132 bits, 10k in about 74 block RAMs; also more than halves what the serial line carries | set-up logic (edges: subtractions and two multiplies; the depth plane: one reciprocal), fed ahead of the walk; its arithmetic defined in the reference model first. The plan's open item "vertices sent and set up in the FPGA" | proposed, the big one |
| 7 | Shading records from vertex attributes, set up on the board | about 21 words instead of 40 | shares 6's reciprocal; 12 more multiplies | proposed, after 6 |
| 8 | Triangles sorted by tile on the PC before submission | a tile's shading records mostly contiguous: the scattered row changes largely go | PC side only; order matters only for triangles with the depth test off | proposed |
| 9 | Tags of 14 bits | more than 4,095 triangles at all | tag memories, lists, record cache keys, `TRIANGLES` | required for 10k |
| 10 | A walk that skips empty quads (a row's first and last quad from the edges; 8x8 blocks rejected whole) | the model says 29 to 49% of today's quads | Pass 2A logic | proposed, for overdraw; already in `plan.md` |
| 11 | A second tile processor (user) | tiles are independent; helps where per-tile compute dominates (large triangles, deep overdraw) | logic is affordable; timing closure at 83 MHz, sharing the texture cache and shading fetches. **Adds contention on the one SDRAM, no bandwidth** | not first: after 6 to 9 and 4, and only if overdraw-heavy scenes are the target |
| 12 | Compressed framebuffer, fixed rate (user): a 2x2 block of pixels in 2 words, luma per pixel and chroma shared (4:2:0), in YCoCg, 8 bits a pixel instead of 16. Candidate split: 4 x 5 bits Y, 6 bits Co, 6 bits Cg | halves both framebuffer streams and the flush's row changes: about 700,000 slots a frame down to about 350,000 (estimate), a quarter of a frame's slots. The only idea that lowers the framebuffer floor | lossy: chroma at half resolution (colour fringes on sharp coloured edges), green loses a bit against RGB565; Pass 2C encodes (adds and shifts), the display decodes, one block row fetched per two display lines; dithering to the new depths; render targets stay RGB565; the model must define the encoding since frames are compared word for word | proposed; quality to be measured in the model first |
| 13 | Tile signatures: a checksum of a tile's colours, kept per framebuffer; a tile whose checksum is unchanged is not written | no flush traffic for tiles that did not change; lossless, nothing changes for the display | a checksum in Pass 2C, 2 x 300 signatures; saves nothing where everything moves | proposed, cheap, independent of 12 |
| 14 | A second memory on the GPIO header (user). Realistic: a HyperRAM PMOD (64 Mbit, 3.3 V, 100 MHz DDR, 8-bit bus, two PMOD connectors) holding the framebuffers | the framebuffer streams leave the SDRAM altogether: about 700,000 of its slots a frame freed (estimate); a frame needs about 74 MB/s of the HyperRAM's 200 MB/s at best | a HyperRAM controller (DDR pins, latency, bursts cut short by the chip's refresh); one bus, so display reads and flush writes take turns; speed over the header unproven; the design then needs an add-on board. Not realistic: QSPI PSRAM (about 50 MB/s, too slow for the framebuffer), async SRAM or a second SDRAM (about 40 pins, no ready-made module, a board of our own), DDR memory (3.3 V banks) | proposed; alternative or companion to 12 |

With 6, 7, 8 and 9 the SDRAM would carry about 1.1 million slots a frame (700,000
framebuffer traffic, 90,000 for one sequential vertex stream, 300,000 shading): 60 frames a
second with roughly 20% to spare. What stays is the framebuffer write and the display read,
about 44% of the memory's time, which a faster clock moves, or a compressed framebuffer (12):
with it the total would be about 0.75 million slots (estimate).

Estimates for `small` (3,286 triangles, 1.37 million clocks now) if 1 to 3 were built: about
0.75 million clocks; with 4, under 0.5 million.

## Proposed order

1. Tags of 14 bits (9).
2. Set-up on the board with vertices in block RAM (6), lists in block RAM (2): one change,
   both rewrite Pass 1. Counted in the reference model before any RTL.
3. Shading from vertex attributes (7), fetched ahead (3), tile-sorted submission (8).
4. Overlap of Pass 2A and Pass 2B (4).
5. Only then: a second tile core (11), or the smarter walk (10), by what the scenes need.

## Open questions

- The exact vertex format and the set-up arithmetic the board and the model must share
  (rounding of the depth plane, the reciprocal's width).
- Whether 14-bit lists and 10k vertices fit the block RAM together with a second set of tile
  memories: about 74 + 20 + 8 of the 157 free, by the estimates above.
- How 10,000 triangles a frame reach the board at all (`plan.md`, "Open").
- None of the estimates has been counted in the model yet.

## Log

- 2026-12-20: Review: the tile engine is moderate in resources, SDRAM access is the
  bottleneck. Confirmed by measurement for small-triangle scenes (47 to 55% of a tile's
  clocks), not for overdraw. Ideas 1 to 4 proposed.
- 2026-12-20: User: pipelines to hide stalls, a cache for scattered reads, strategic overlaps
  (5, 4); and the question whether 10k triangles a frame needs a second tile processor (11).
  Answer: not first. At 10k the SDRAM is 30% over-subscribed with one core and compute has
  headroom; ideas 6 to 9 follow from that. User: makes sense. Nothing built.
- 2026-12-20: User: a compressed framebuffer (chroma subsampling) to lower the traffic that
  feeds the display (12). Answer: yes, worth it, and a tile renderer is where it is easy: a
  tile is complete in block RAM before it is written, so blocks can be encoded whole, and the
  display already buffers two lines. Fixed rate, so the display keeps plain addressing.
  RGB565 at 4:2:2 saves nothing (16 bits a pixel either way); 4:2:0 at 8 bits a pixel halves
  it. Tile signatures (13) added as the lossless companion. Nothing built.
- 2026-12-20: User: can the board be extended with reasonably fast RAM (PMOD with SRAM,
  HyperRAM, DRAM)? Answer: HyperRAM on a dual PMOD is the one ready-made option fast enough,
  and the framebuffer is what to put there (sequential, fits one 8 MB chip twice over): 14.
  Availability of the modules to be checked before designing for one.
- 2026-12-20: Pin budget (board manual): 56 GPIO pins at 3.3 V on J1/J2; GP/GN 11-13 are
  shared with the ESP32 and GP/GN 14-17 with the ADC, which leaves 42 clean pins (GP/GN 0-10
  and 18-27). Short list for 14: (a) one HyperRAM dual PMOD, about 13 pins, both framebuffers
  on it; (b) two HyperRAM PMODs, one on each header, about 26 pins, front buffer on one and
  back buffer on the other so display and flush never share a bus; (c) two QSPI PSRAM PMODs
  split the same way, 16 pins, marginal: about 37 MB/s needed of about 42 a bus; (d) a board
  of our own with a 1M x 16 async SRAM, 39 pins, the best memory and the most work.
- 2026-12-20: User: can an async SRAM's raw pins be adapted to one PMOD cheaply with logic?
  Answer: possible, not worth it. Bandwidth is pins times toggle rate; 8 signals leave 4 to 6
  for data, so at best the 40 to 50 MB/s of a QSPI PSRAM, and the address sent in pieces
  costs the same latency a HyperRAM command does: the SRAM's two advantages are spent on the
  adapter. The variant that keeps some of them (16 data pins direct, the address in counters
  on the adapter, for sequential streams) needs about 21 signals, three PMOD positions, and
  a board of our own; a HyperRAM does that job in one chip on 13 pins. (d) stays the only
  SRAM option, and only if a board is made anyway.
