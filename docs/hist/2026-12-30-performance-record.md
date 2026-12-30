# Goal: 10,000 triangles a frame

> Archived 2026-12-30, with its log up to that day. What holds now, with the same numbers for the ideas: `../goal-10k-tri.md`.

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
| 3 | Shading records fetched ahead: a scanner over the tags runs in front of the shading point | hides the stall of 40 words plus a row change per miss | a scanner, a deeper record cache | built 2026-12-21 with 7: the tags are read 64 pixels ahead, 16 keys and 32 places for records |
| 3b | Mode word first in the shading record; S, T, Q skipped for untextured triangles | fewer words for flat and Gouraud triangles | format change, model first | proposed |
| 4 | Pass 2A of the next tile overlaps Pass 2B of this one | a tile costs the longer of the two passes, not the sum | a second set of depth and tag memories (8 small block RAMs); pays only once 2A is off the SDRAM | built 2026-12-21: two sets of depth and tag memories, and Pass 2B's own copy of positions and triangles (24 block RAMs more; both needless since 28 and 32) |
| 5 | Prefetch pipelines and a record cache for the scattered reads (user) | hides stalls | **removes no words**: a record is fetched only about 1.4 times a frame, so a cache recovers little | useful with 3, not sufficient alone |
| 6 | Vertices in block RAM, triangle set-up on the board | geometry off the SDRAM at 10k: 3 vertices of x, y, depth are about 132 bits, 10k in about 74 block RAMs; also more than halves what the serial line carries | set-up logic (edges: subtractions and two multiplies; the depth plane: one reciprocal), fed ahead of the walk; its arithmetic defined in the reference model first. The plan's open item "vertices sent and set up in the FPGA" | proposed, the big one |
| 7 | Shading records from vertex attributes, set up on the board | about 21 words instead of 40 | shares 6's reciprocal; 12 more multiplies | built 2026-12-21 (`tile_attr`): no shading words in the SDRAM at all, the attributes are in block RAM; 24 multipliers and a reciprocal of its own |
| 8 | Triangles sorted by tile on the PC before submission | a tile's shading records mostly contiguous: the scattered row changes largely go | PC side only; order matters only for triangles with the depth test off | proposed |
| 9 | Tags of 14 bits | more than 4,095 triangles at all | tag memories, lists, record cache keys, `TRIANGLES` | required for 10k |
| 10 | A walk that skips empty quads (a row's first and last quad from the edges; 8x8 blocks rejected whole) | the model says 29 to 49% of today's quads | Pass 2A logic | proposed, for overdraw; already in `2026-12-20-plan.md` |
| 11 | A second tile processor (user) | tiles are independent; helps where per-tile compute dominates (large triangles, deep overdraw) | logic is affordable; timing closure at 83 MHz, sharing the texture cache and shading fetches. **Adds contention on the one SDRAM, no bandwidth** | not first: after 6 to 9 and 4, and only if overdraw-heavy scenes are the target |
| 12 | Compressed framebuffer, fixed rate (user): a 2x2 block of pixels in 2 words, luma per pixel and chroma shared (4:2:0), in YCoCg, 8 bits a pixel instead of 16. Candidate split: 4 x 5 bits Y, 6 bits Co, 6 bits Cg | halves both framebuffer streams and the flush's row changes: about 700,000 slots a frame down to about 350,000 (estimate), a quarter of a frame's slots. The only idea that lowers the framebuffer floor | lossy: chroma at half resolution (colour fringes on sharp coloured edges), green loses a bit against RGB565; Pass 2C encodes (adds and shifts), the display decodes, one block row fetched per two display lines; dithering to the new depths; render targets stay RGB565; the model must define the encoding since frames are compared word for word | proposed; quality to be measured in the model first |
| 13 | Tile signatures: a checksum of a tile's colours, kept per framebuffer; a tile whose checksum is unchanged is not written | no flush traffic for tiles that did not change; lossless, nothing changes for the display | a checksum in Pass 2C, 2 x 300 signatures; saves nothing where everything moves | proposed, cheap, independent of 12 |
| 14 | A second memory on the GPIO header (user). Realistic: a HyperRAM PMOD (64 Mbit, 3.3 V, 100 MHz DDR, 8-bit bus, two PMOD connectors) holding the framebuffers | the framebuffer streams leave the SDRAM altogether: about 700,000 of its slots a frame freed (estimate); a frame needs about 74 MB/s of the HyperRAM's 200 MB/s at best | a HyperRAM controller (DDR pins, latency, bursts cut short by the chip's refresh); one bus, so display reads and flush writes take turns; speed over the header unproven; the design then needs an add-on board. Not realistic: QSPI PSRAM (about 50 MB/s, too slow for the framebuffer), async SRAM or a second SDRAM (about 40 pins, no ready-made module, a board of our own), DDR memory (3.3 V banks) | proposed; alternative or companion to 12 |
| 15 | Vertex attributes left in the SDRAM behind a cache keyed by vertex number, lines of 8 vertices (48 words, one run), the PC ordering vertices by tile (user) | attributes cost about 3 block RAMs instead of 22 and no longer bound the vertex count; they drop out of the copy at the frame's start (half of it); only visible triangles' vertices are ever read. Unlike the record cache (5) this one should hit: a vertex is shared by about six triangles | SDRAM slots for the misses (guess: 50,000 to 100,000 a frame against 250,000 uncached), stalls in shading set-up unless fetched ahead, a cache like `rast_cache`. At 4,095 block RAM is not short, so it is not needed there; it is the way to a higher cap: at 10,000, positions, triangles and lists are about 74 block RAMs | proposed; *counted* 2026-12-30: 512 places fetch at most 4,141 vertices in frames of up to 8,620 triangles, in a game's frames less than the copy at the frame's start; 159 block RAMs for 8,192 triangles and 12,288 vertices (`hist/2026-12-30-eight-thousand-triangles.md`). Not needed with 24 |
| 16 | Geometry set-up faster than a triangle every 46 clocks: a unit that takes a new triangle every few clocks, or two units, or the edges and plane kept for a triangle that is in the next tile too | Pass 2A no longer waits for set-up where triangles are small: about 320,000 clocks a frame in `mesh` (7,026 entries), over a quarter of it | multipliers no longer shared between the unit's steps (87 of 156 are in use with everything else), or a small memory of set-up triangles keyed by number | seen 2026-12-21 when step 2 ran; its share in the other scenes not measured |
| 17 | Shading set-up that takes a new triangle before the one before is done. The unit is one triangle at a time, 44 clocks without a texture and 70 with the MIP word. Cheapest first: the MIP word's 23 clocks overlapped with the next triangle's start; then the read and the wait for the reciprocal (28 clocks) overlapped as well | pixels wait for a set-up for 67,000 clocks a frame in `town` (6%), 183,000 in `mesh` (20%), 317,000 in `fine` (33%): measured by the bench | the stages are there already (six planes go through one line); what a triangle holds for its whole set-up (vertices, differences, material) must be kept once per stage group | seen 2026-12-21 when step 3 ran; not worth it for `town`, where the texture cache and the pixels themselves are Pass 2B's time |
| 18 | Depth test per 8x8 block (hierarchical Z; the user's, 2026-12-21): each of a tile's 16 blocks keeps the farthest depth still visible in it; a triangle whose nearest depth in the block is not nearer is not walked there. Shares the block step of 10 (edges at the block's corners; the depth plane at the same corners) | only Pass 2A's quads, and only those of hidden triangles: `large` visits each quad of the screen 21.9 times and `random` 11.3 (empty quads included; about 6 triangles deep at a pixel in `large`, estimate), `town` 3.3 and is not limited by Pass 2A. Estimate, not counted: most of `large`'s hidden quads if nearer triangles come first | 16 depths a set, a block step in the walk; the farthest depth is cheap to keep only when one triangle covers a whole block (then it is that triangle's farthest corner), exact needs a mask of 64 bits a block. Triangles without depth test are never rejected, those without depth write never lower it. Gains most if the PC gives a tile's opaque triangles nearest first | proposed with 10 as step 5; to be counted in the model first |
| 19 | A second MIP level is looked up only if it counts (Codex's review, 2026-12-22): trilinear asks for two levels for every pixel, also where the second has weight 0: nearer than level 0, at the last level, or exactly on a level. That is about half of the trilinear pixels of `halls` | **14.2% of a trilinear frame of `halls` with light maps, 18.9% without; `town` 15.4%, `demo` 24.5%, `street` 11 to 15%, `sprites` 9 to 10%**; bilinear 0.2% more clocks. Measured in simulation on b8d6586, all 45 frames the model's image | 155 LUT4, 78 registers fewer: the level is worked out before the queue in `tile_shade` and no longer in `rast_persp` | **done** 2026-12-22 (`hist/2026-12-22-second-level.md`) |
| 20 | No MIP word for a texture without levels: `tile_attr` works it out for a first texture all the same, 23 of the 70 clocks (Codex, from the code and its runs) | about 5,000 to 6,000 clocks a frame with light maps as a second pass, with 19 in (Codex). Nothing where set-up is hidden behind shading | none if the PC sets fixed level 0 for such materials; else a condition in `tile_attr` | **built** with frame format 7 (`hist/2026-12-22-mipmapping-one-bit.md`): `leaves` 3%, `sprites` 2%, `halls` 0.7% fewer clocks |
| 21 | A second level with a weight of 1/16 or 15/16 taken as 0 or 1 | fewer second lookups on top of 19; not counted | changes the image a little, model first | idea only |
| 22 | Two lookups in one clock from the texture cache there is, by the port that only writes now (Fable's review, 2026-12-22): both MIP levels at once, later two textures | trilinear `halls` without light maps from 725,524 to about 459,000 (estimate; with 19 alone about 587,000) | about 3,500 LUT4, no block RAM (estimate); a second set of tag comparisons, a miss over eight words, notes of the way used last with two writes a clock | **built**: both MIP levels (`hist/2026-12-22-two-levels-a-clock.md`), then two textures (`hist/2026-12-22-two-textures.md`): with the display's load `halls` with light maps 24% (bilinear) and 12% (trilinear) fewer clocks than with a second pass |
| 23 | 32 shading set-ups kept, not 16 (Fable's review) | the fine corridor 7.5% (measured), `town` 0.6%, `halls` 0.4%: where triangles are small and many | 26 block RAMs as tried: too many beside other plans | tried in a copy |
| 24 | A frame in batches of tiles (user's question, 2026-12-29): each batch is a frame of its own with its vertices, triangles, materials and lists, for a run of the 300 tiles in their order. The PC closes a batch when the next tile would not fit. No depth or colour goes out and in again, as no tile is in two batches | no limit on the triangles or vertices of a frame, only of a batch. 8,000 triangles are 13 to 18 ms in simulation (*measured* there, the PC's answers between batches not in it) | a register and a bit of `CTRL` in `tile_render`: no block RAM, no multiplier, no more LUTs to speak of (44,666 and 44,668 before). What is sent twice: 4 to 8% of the vertices with the tiles by columns (*counted*) | **built 2026-12-30**, in gateware, model and `gl.py` (`hist/2026-12-30-batches-of-tiles.md`), on the board the same day: 12.8 to 17.8 ms for 7,600 to 8,600 triangles |
| 25 | A queue of draw commands on the board, 4 to 8 deep: address, run of tiles, framebuffer, "show it when done" (CTL-5) | the board goes on by itself: no answer to wait for between batches or frames (about 1 ms each), and the first batch is drawn while the second is still sent | LUT RAM, some 300 LUTs (*estimate*), no block RAM | idea; worth less since 37: the link is what is waited for |
| 26 | The next batch copied into block RAM while this one is drawn: the frame's memories in two halves of 2,048 vertices | hides the load, about 1.1 ms of a full frame (*estimate*) | no block RAM: a bit more of address, materials and offsets have the room. *Counted*: batches of 2,048 need 9 to 14% more vertices, three where two do. Two whole sets instead would be 85 block RAMs, and 60 are free. With 28 both ports are in use while a frame is drawn: then the load has to take turns with Pass 2A, which reads 4 words in 41 clocks | idea, after 24 and only if the load counts |
| 27 | Triangles that are in no tile's list left out by the PC (they touch no pixel's centre), and their vertices | *counted*: 57 to 110 vertices and 77 to 156 triangles of the fullest frames, up to 576 vertices with the whole level in view | some lines in `gl.py`; `pvr_ref draw` compares the lists | idea, PC only |
| 28 | One copy of positions and triangles for both passes: the port that fills them during the load reads for Pass 2A afterwards, the other for Pass 2B (trick 17, `ram_write_or_read`) | 16 block RAMs fewer (triangles 20 to 10; positions with the exponent 18 to 12), the picture and the format unchanged; *counted* with yosys on the memories alone | a choice of address and, without the bypass, a register before the write in `tile_load` (that path fell from 156 to 88 MHz once without: `hist/2026-12-22-blender-memory.md`); new places in `ram_floorplan.py`, as the RAMs stand between two passes. In the way of 26 | **built** (`hist/2026-12-29-one-copy.md`): 16 fewer, 8 of 8 seeds, on the board 2026-12-30 |
| 29 | A smaller vertex. **a, 10 words, nothing lost:** the second pair of coordinates or colour and alpha in the same 40 bits, as the material says. **b, 8 words, rounded:** q of 16 bits; u and v themselves in sixteenths of a texel (the second pair in 1/64, so within +-512), 16 bits each, and the board makes s = u q in the shading set-up | attributes of 4,096 vertices in 26 block RAMs (a) or 20 (b, with the exponent), not 34 (*counted*, yosys). In 750 views of Quake no vertex has both a second pair and a colour | a vertex that has both (`lagoon`, `fades`) takes two places: half as many, and more reads in `tile_attr`. b: up to 12 products a triangle, one or two multipliers (*estimate*), and every scene's picture changes: in 18 views of Quake, one filter, *measured* on the model, 2.9% of the pixels on average and 6.0 at most, by more than 8 of 255 0.4% and 0.9 at most, 48 dB at worst | idea; a first, b a choice of its own |
| 30 | Indices as bytes: how far below the next new vertex, 0: the next new one, vertices numbered by first use; the material once for a run of triangles. `tile_load` makes today's words of them | 3 bytes a triangle and 3 a run, not 6 a triangle; *counted*: no index in those views is 255 or more away | a counter and a subtraction in `tile_load`, some 100 LUTs (*estimate*); on the PC a running maximum | idea; with 29, one new format |
| 31 | A tile's list as steps from one entry to the next, 8 bits and the translucent bit, on the link and in block RAM; its first entry in two | lists 8 block RAMs, not 13 (yosys), and an entry no longer grows with the number of triangles; a third fewer bytes | an adder where Pass 2A reads the list. The room is in steps, 20% more than entries over all views: 16,384 hold about 13,600 entries | idea; with 29 |
| 32 | Pass 2A's two sets of depth and tag memories in one block RAM a bank, the set as the top bit of the address: one set is only written, the other only read by Pass 2B (what Pass 2A read back of its own set nobody used) | 4 block RAMs fewer (8 to 4), picture and format unchanged | they are 256 words of 28 bits in RAMs of 512 by 36: the room is there | **built** with 28: 4 fewer |
| 33 | The tiles' lists left in the SDRAM: Pass 2A reads each once from front to back, so a small queue filled ahead is enough | 12 block RAMs at 16,384 entries, and no limit on the entries | a reader on the memory's arbiter; a new row for each tile, about 14,000 clocks a frame at 12,000 entries (*estimate*); the first entries of a tile must be there in time | idea; with 15 |
| 34 | Materials that no triangle of the frame names left out of it, on the PC | 125 to 384 become 111 to 249 in the frames of 2026-12-30 (*counted*); 256 are enough again | a few lines in `gl.py`; cutting into batches (24) does it anyway | built with 24, for frames that are cut; a frame that fits is sent with all of them, as before |
| 35 | Long and short vertices in one frame: today one vertex with a second texture or an alpha makes all of them 9 words and not 6 | 35 to 50% of the vertices would do with 6 words: 10 to 32 kB of such a frame (*counted*); no block RAM, as the memory for the long ones is there anyway | the short ones first, and how many they are in the header: frame format, `tile_load`. With 24 without a new format for a batch that has no long ones | idea; for the link. Built with 24: a batch that has no long ones has 6 words each |
| 36 | A material that is not multiplied by the light maps: the light map page in the triangle's 4 free bits, or textures and states in tables of their own | `demo3` with all in the picture: 118 materials and not 249 (*counted*: 90 textures with a light map, 21 without, 6 pages, number 0). In bytes little: 249 materials are 4 kB of about 330 | frame format, one look-up more in `tile_attr`; 15 pages at most | idea; when the format changes for another reason. The user, 2026-12-30: 256 a frame are plenty for now |
| 37 | Making, sending and drawing at the same time: a thread on the PC has the link, a third place for frames in the SDRAM, and a picture is begun as late as nothing is lost by it | a frame takes as long as the longest of the three and not as making and sending together. *Measured* on the board: the fullest view 48.5 a second and not 23.7, all of a level 30 to 32 and not 17 to 18 | nothing on the FPGA; 131,072 words of SDRAM | **built** (`hist/2026-12-30-sending-thread.md`), on the board 2026-12-30 |
| 38 | A better place at the memory for the PC while the board draws: a turn now and then, or before the renderer's passes as long as those have work in hand | sending 165 kB takes 18.5 ms beside a drawing and 11.2 without (*measured*). At the full rate the fullest view would be at some 60 a second, all of a level at 40 (*estimate*) | a change in `mem_arbiter`, no block RAM; the drawing gets longer, by how much is to be simulated: at those rates it would have about 1 ms to spare in the fullest view, and 9 with a whole level. The display stays first | idea; the first to try, since the link is the limit |

With 6, 7, 8 and 9 the SDRAM would carry about 1.1 million slots a frame (700,000
framebuffer traffic, 90,000 for one sequential vertex stream, 300,000 shading): 60 frames a
second with roughly 20% to spare. What stays is the framebuffer write and the display read,
about 44% of the memory's time, which a faster clock moves, or a compressed framebuffer (12):
with it the total would be about 0.75 million slots (estimate).

Estimates for `small` (3,286 triangles, 1.37 million clocks now) if 1 to 3 were built: about
0.75 million clocks; with 4, under 0.5 million.

## A cap of 4,096 triangles and a fast link (2026-12-21)

A narrower question, asked with three premises: the link is 20 to 30 times today's (100,000
to 150,000 bytes a frame), the SDRAM is as it is, a frame has at most 4,096 triangles. Under
these the proposed split is below. All figures are estimates; nothing is counted in the model
or built.

The link decides the first point. The fields the passes read are 124 bytes a triangle,
508,000 bytes a frame at the cap: four to five times what the link carries. So records
cannot be streamed, and plane and edge set-up must be on the board. Indexed vertices fit:
a vertex of 18 bytes (x, y in 14 bits, depth 16; colour 24, S, T, Q 24 each), a triangle of
8 bytes (three 12-bit indices, a material number, the MIP word): about 90,000 to 105,000
bytes at 0.75 to 1 vertex a triangle. Unindexed (254,000) does not fit.

| Function | Where | Why |
|---|---|---|
| Transform, lighting, clipping, division by w, snapping, culling, winding | PC | floating point, divisions, a variable number of triangles out; free there |
| MIP word of a triangle | board, with the S, T, Q planes: leading zeros and a table of 16 for the logarithm, larger-plus-half-smaller for the length | (user) it is a binary logarithm and a small table; it also depends on the shift of Q, which is the board's. A triangle is then 6 bytes |
| Material: modes, texture address and size | PC, a table of up to 256; a triangle names one | state, not arithmetic |
| Binning, and the order within a tile | PC: packed lists, about 13,000 bytes a frame | Pass 1 goes; exact triangle-tile tests instead of bounding boxes; no fixed 512, no drops. On the board (counting binner, idea 2) if the link is at the 20x end |
| Q scaled to 2^31 at the nearest vertex | board, as a shift by the leading zeros of the largest | it is per triangle, and vertices are shared |
| Edge functions, bounding box in the tile | board, per triangle and tile, in tile coordinates | whole numbers, 6 small multiplies; replaces today's 4 set-up clocks |
| Depth plane | board, per triangle and tile | the area normalised and its reciprocal taken as `rast_recip` does for perspective (17 bits), then multiplies; no divider. Worst error about a depth unit or two across a triangle that spans the whole depth range |
| Colour, S, T, Q planes | board, per visible triangle and tile, the depth plane's unit used six times | only visible triangles pay; a miss costs about 20 clocks of block RAM and arithmetic, not 40 SDRAM words and a row change |

Set-up is repeated for each tile a triangle touches (about 1.6 times) rather than done once
and stored: stored geometry records are 77 block RAMs, stored shading records 146, and a
store has to be filled before the first tile, which a slow set-up unit (the sibling's 148
clocks) would take 44% of a frame to do. Run ahead of the walk, per-tile set-up costs no
more clocks than today's 22-word fetch.

| Data | Memory | Size |
|---|---|---|
| Vertex positions | block RAM | 10 |
| Vertex attributes | block RAM | 22 |
| Triangles: indices, material, MIP word | block RAM | 14 |
| Tile lists and their offsets | block RAM | 6 |
| Materials | block RAM | 1 |
| Framebuffers, textures | SDRAM | as now |
| The frame as it arrives from the link | SDRAM, sequential; copied to the block RAM at the frame's start, about 56,000 words (4% of a frame) | keeps the memory window and `play` as they are. Two sets of block RAM instead (106 of the 157 free) would save the copy |

The SDRAM then carries about 850,000 slots a frame of 1,389,000 (framebuffer 700,000, the
copy and the link's writes about 120,000, textures), and Pass 2A does not touch it, so the
flush of the tile before no longer competes with anything. A tile is about 1,600 clocks of
Pass 2A and 1,400 of Pass 2B at 1.5x depth complexity: about 0.95 million clocks a frame with
the copy, 0.55 million with the passes overlapped (4).

What it changes for the model: a plane's start is worked out from the rounded steps and a
vertex (so every tile gets the same plane), the reciprocal and the shift of Q are the
board's, and the frame's format is vertices, triangles, materials and lists.

### Order under the cap (2026-12-21)

Replaces "Proposed order" below while the cap of 4,095 triangles (12-bit tags, `0xFFF` is
"none") stands. Model first, each RTL step held to it frame for frame as now.

1. Reference model: the frame as vertices, triangles, materials and packed lists; set-up in
   whole numbers with the reciprocal, per tile, the start anchored at a vertex; Q's shift;
   the MIP word from leading zeros and a table; the exact binner on the PC side; two cull
   bits in the material (the board has the area's sign anyway; the PC still culls). Measure
   against today's images, and count entries, set-ups and clocks: the estimates above become
   numbers here.
2. RTL, geometry side: the copy from the SDRAM into block RAM, lists in block RAM, the
   binner removed, Pass 2A set up from vertices. The model keeps a switch for today's
   shading records until step 3.
   Done 2026-12-21, in simulation and on the board
   (`hist/2026-12-21-geometry-set-up-on-the-board.md`).
3. RTL, shading side: planes and MIP word set up per visible triangle, fetched ahead (3).
   Done 2026-12-21, in simulation and on the board
   (`hist/2026-12-21-shading-set-up-on-the-board.md`).
4. Pass 2A and 2B overlapped (4).
   Done 2026-12-21 (`hist/2026-12-21-passes-overlapped.md`).
5. Then the walk (10, 18): with the SDRAM out of Pass 2A, quads are what is left of its
   time. Planned in `2026-12-21-plan-walk-by-blocks.md`.
   Done 2026-12-21, in simulation and on the board: blocks of 8 x 8 left out by edges and by a depth word
   (`hist/2026-12-21-walk-by-blocks.md`).

Not needed at this size: 14-bit tags (9), the compressed framebuffer (12), a second memory
(14), a second tile core (11). The fast link itself is still a premise without a design.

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
- How 10,000 triangles a frame reach the board at all (`2026-12-20-plan.md`, "Open").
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
- 2026-12-21: User: with a link 20 to 30 times faster, the memory as it is and frames capped
  at 4,096 triangles, what belongs on the PC and what on the board, and in which memory?
  Answer: the section "A cap of 4,096 triangles and a fast link". Per-vertex work, binning,
  materials and the MIP word on the PC; edges and all planes on the board, per tile, from
  indexed vertices in block RAM; the SDRAM keeps framebuffers and textures. Nothing built.
- 2026-12-21: User: is an exact division needed for the planes, or will a reciprocal and a
  multiply do; can the MIP word be a binary logarithm and a small table; why binning on the
  PC, and what does it do to submission? Answer: a reciprocal will do: a 17-bit reciprocal of
  the normalised area bounds the error at about 2^-15 of a plane's range across the
  triangle, the per-pixel perspective division already works that way, and what matters is
  that the start is anchored at a vertex with the rounded steps. The MIP word moves to the
  board (table above corrected). Binning on the PC is a moderate gain, not a decisive one:
  it removes Pass 1 and the two-pass counting binner, gives exact lists, and makes the
  translucent list free; it costs about 10% of the link and a check of every entry on the
  board. A frame becomes one block in the SDRAM (header, vertices, triangles, 301 tile
  offsets, list entries) behind one register, `FRAME_BASE`; the byte commands do not change.
- 2026-12-21: User: variable lists are fine if they cost no time (they do not: two offsets
  and a run of block RAM reads); is there culling by winding? Answer: none on the board or
  in the format; `setup()` swaps a triangle of negative area and draws it, the scenes cull
  before submitting. With set-up on the board: two cull bits in the material, and the PC
  goes on culling. "Order under the cap" added.
- 2026-12-21: User: 4,095 triangles is the test target for now; 10,000 is slightly out of
  reach without a memory upgrade or a lower resolution. On dropping the binner: is it
  progress? Answer: progress, small, and not a commitment: the board's list format (offsets
  and packed entries in block RAM) is the same whether the PC fills it or a counting binner
  on the board does later. Against that binner the PC's lists save about 50,000 clocks a
  frame and the logic, and cost link bytes and about twice the list words in SDRAM slots.
  Correction to the section above: `town` has 2.7 list entries a triangle, not 1.6, so at
  the cap count on about 11,000 entries (22,000 bytes, 16,000 packed to 12 bits), and a
  pool of 16,384 entries (11 block RAMs, not 6). The total is the new limit, where today
  it is 512 a tile and 153,600 in all; the PC knows the count before it sends and decides
  what to leave out. The board checks every entry and offset and counts what it rejects.
- 2026-12-21: User: a real vertex and index buffer will not fit the memory bandwidth.
  Answer: true in the SDRAM (three scattered vertex reads per triangle and tile: about
  610,000 slots a frame on top of the framebuffer's 700,000, worse than today's records),
  which is why the indexed tables are in block RAM and the SDRAM only carries them once,
  in order (about 100,000 slots with the copy). What that is: a frame's transformed
  vertices, at most 4,096, sent anew each frame; not a kept buffer of model vertices, which
  would need transform and clipping on the board.
- 2026-12-21: User: positions, indices and lists in block RAM, attributes behind a cache?
  Answer: it works, and better than the record cache did, because vertices are shared (15).
  Not needed at 4,095, where block RAM is not short and attributes in block RAM have no
  stalls; build that first, have the model count what a vertex cache would hit, and take
  the cache when the cap is to rise.
- 2026-12-21: Step 1 of "Order under the cap" is in the reference model (`indexed.hpp`,
  `pvr_ref indexed SCENE`); numbers in `hist/2026-12-21-indexed-frame-in-the-model.md`.
  Against the estimates above: lists by the edge functions save more than guessed (7 to 55%
  of the entries); the vertex cache (15) saves less (half at best, of 31,500 words a frame
  in `town`, and lines of several vertices do not pay); reciprocal planes are within 2 depth
  units; and the test scenes have 1.4 to 3 vertices a triangle, so 4,096 vertices are used
  up long before 4,095 triangles. Open: what to do about vertices, and Q's scale.
- 2026-12-21: User: one number a vertex stays (no separate numbers for position and
  attributes); Q's scale by shifts is fine, "images could drift under control". So the
  format stands as it is in `indexed.hpp`, 4,096 vertices remain the limit that binds
  first, and `pvr_ref test` now holds the drift: against the image from records at most
  0.2% of the pixels without textures, 12% with, 3% by more than a step of a channel
  (measured: 168 pixels, 8.7%, 2.0%).
- 2026-12-21: Step 2 is in the hardware (simulation and place and route; the board not yet).
  `town` 1,099,980 clocks where it took 1,222,467 (75.8 frames a second for 68.2); `mesh`,
  4,050 triangles on 2,116 vertices, 1,133,977 (73.5). The load is 24,000 to 27,000 clocks
  at the cap, 107,000 to 118,000 with a second reader on the memory. 88 block RAMs of 208.
  Timing took seven rounds of registers and the set-up unit went from 35 to 41 clocks;
  88.28 MHz on seed 1, 3 of 8 seeds meet 83.33. New idea 16: the set-up unit runs once per
  list entry, about 46 clocks with the entry's fetch, one triangle ahead of the walk. A
  walk shorter than that waits for it, which is every walk in `mesh` (7,026 entries, about
  320,000 clocks, over a quarter of the frame). Ways: a unit that takes a new triangle
  every few clocks (the steps are already separate, it needs the multipliers not shared
  between steps); two units; or keeping the edges and plane of a triangle that is in the
  next tile too (2.3 to 2.7 entries a triangle in `town`, 1.7 in `mesh`). Not measured yet
  which part of Pass 2A's time this is in the other scenes.
- 2026-12-21: Step 2 on the board: every scene the model's image; with the display on the
  memory `town` 1,193,380 clocks (69.8 frames a second), `mesh` 1,348,436 (61.8).
- 2026-12-21: Step 3 is in the hardware, in simulation and on the board: the shading is set
  up from the vertices for the triangles that are visible (7), and the tags are read 64
  pixels ahead so that a set-up is under way before its pixels come (3). After the load the
  passes read nothing of the SDRAM but textures. On the board `mesh` 943,220 clocks (88.3
  frames a second, 30% fewer), `town` 1,136,204 (73.3, 5% fewer), `small` 607,418 (17%
  fewer). Costs: the load is twice as long (the attributes: 49,000 clocks in simulation,
  65,000 on the board for 4,096 vertices), 114 block RAMs of 208 and 87 multipliers of 156,
  4 of 8 seeds meet 83.33 MHz (seed 8, 85.86). What the bench now counts: in `town` Pass
  2A is 414,000 clocks and Pass 2B 635,000, of which 67,000 wait for a set-up, so step 4
  (the passes at the same time) is `town`'s next gain; a set-up unit that overlaps
  triangles (17) is worth 20% in `mesh` and a third in `fine`, 6% in `town`. For step 4:
  positions and triangles are read by one pass at a time now, and the passes will need a
  copy each (22 block RAMs) or turns.
- 2026-12-21: Step 4 is in the hardware, in simulation and on the board: Pass 2A a tile
  ahead of Pass 2B (4), with a second set of depth and tag memories and Pass 2B's own copy
  of positions and triangles (the user: a second memory for now, not turns). On the board
  with the display on: `town` 777,201 clocks (107.2 frames a second; 73.3 before), `mesh`
  592,130 (140.7; 88.3), `fine` 840,484 (99.1). What limits a frame now: Pass 2B in most
  scenes (2A waits for it for 270,000 clocks in `town`); Pass 2A's quads in `random` and
  `large` (2B waits; step 5); and under all of it the flush, 1,280 clocks a tile: a frame
  without a triangle is 383,860 clocks alone and 484,753 with the display. So at this
  resolution 217 frames a second is the ceiling whatever the triangles, and the next gains
  are in Pass 2B: the set-up unit (17: 183,000 clocks of `mesh`, 317,000 of `fine`) and
  the texture cache's waits in `town`. Cost: 138 block RAMs of 208, and timing without
  margin: 1 of 8 seeds meets 83.33 MHz (84.92), every slow path a wide frame memory's
  word on its way to the first register. To try: what the vgafpga session measured for
  such memories ([vgafpga's `docs/timing-notes.md`](https://github.com/sigman78/fpga3d/blob/main/docs/timing-notes.md)), or narrower copies.
- 2026-12-21: User asked for a fill by the hardware as the sibling has one. Here it is a
  frame without triangles (305 words, `BACKGROUND` the colour): 4.6 ms, no unit of its own.
  `hostlink.py` uses it for its marker colour and for `fb fill`.
- 2026-12-21: The timing margin is back, by placement alone: `scripts/ram_floorplan.py`
  gives the frame memories' 76 block RAMs sites in the two upper RAM rows (the placer had
  left the attributes 50 tiles from the logic that reads them). 8 of 8 seeds meet 83.33
  MHz, 88.1 to 94.1, where 1 of 8 did (`hist/2026-12-21-block-rams-placed.md`). So a
  wide memory in block RAM costs sites, not the clock, as long as its RAMs are placed:
  that holds for the ideas above that add such memories.
- 2026-12-21: User: a depth test per 8x8 block against overdraw (18). It belongs in step 5
  beside the block rejection of 10: same block step, a second test. It can only save quads
  of Pass 2A, so it is for `large` and `random`; shading is already once a pixel. To count
  in the model before RTL: quads today, with 10 alone, with 18 kept by whole-block cover,
  with 18 exact, and each with the tile's triangles given nearest first.
- 2026-12-21: Step 5 has a planning document, `2026-12-21-plan-walk-by-blocks.md` (the user asked for one):
  blocks of 8 x 8 rejected by the edges (10) and by depth (18), six variants to count in
  the model before RTL, and three decisions left to the user: nearest-first order from the
  PC, the cheap or the exact form of a block's depth, and whether `large` at 60 is a goal.
- 2026-12-21: Step 5, the model's count (`2026-12-21-plan-walk-by-blocks.md`, "Counted"). Quads of `large`
  as a share of today's: blocks rejected by the edges 67%, with a depth word per block
  19% (cheap form, order as given), 8% nearest first; exact form 18% and 7%. `random` 60%,
  47%, 38%. Small-triangle scenes gain nothing by blocks (87% in `mesh`) and would pay
  for the block steps unless those cost no clock. Found: a sliver's depth plane wraps, so
  a block is tested by depth only where the plane is in range at its nearest and farthest
  corner (a few more bits of the depth at the tile's origin). Recommendation: 10's blocks
  and 18's cheap form together; order, exact form and rows later.
- 2026-12-21: step 5 built (10's blocks and 18's cheap form), model then RTL, the bench
  holds `QUADS` and the image to the model. Clocks a frame in the bench: `large` 1,813,815
  to 655,843 (46 to 127 frames a second), `random` 1,038,241 to 626,509 (80 to 133),
  `town` 737,917 to 728,897, `switches` 749,211 to 735,604; the scenes of small triangles
  pay 28 to 87 clocks a frame (one clock a triangle), not a clock a block: the blocks are
  looked at ahead of the quads. `large` is still limited by Pass 2A (Pass 2B waits 88% of
  its time), so nearest-first order would show there and nowhere else. The wrap is found
  in the pixels' own 32 bits (nearest corner plus the way to the farthest must not carry
  out); no wider depth in the record. 8 of 8 seeds, 86.01 to 94.15 MHz.
  On the board: ten scenes the model's image, `large` 662,401 clocks (125.8 a second),
  `random` 647,943, `town` 747,428 (777,201 at step 4), `mesh` 595,724, `fine` 855,083.
- 2026-12-21: the fast link has a plan (`ft232h-link.md`): an Adafruit FT232H breakout in
  synchronous FIFO mode on J1, 14 wires and a 60 MHz clock; datasheet rate up to 40 MB/s
  against the 5 to 6 MB/s that 60 frames of 4,050 triangles need and the 0.23 MB/s of the
  UART. Nothing built or measured; whether `host_bridge` and the SDRAM take a byte every
  14 clocks is to be measured first.
- 2026-12-21: the fast link's gateware is built and simulated (not on the board yet): up to a
  byte a clock from the PC on the bus (60 MB/s, so USB is the limit), a byte in two clocks
  to it. `sw/host/ft245_test.py` measures the rate, also PC to FPGA alone, which is the one
  that frames need. `host_bridge`'s rate is still to be measured.
- 2026-12-21: materials are 8 words (4 before) and have depth functions, a depth bias and
  wrap modes (`hist/2026-12-21-material-modes.md`; run on the board). Clocks a frame are
  as before but for the longer load: 4 clocks a material. The clock's margin has become thin:
  8 of 8 seeds, but the worst at 84.00 MHz, 0.67 above what is needed. The two paths to cut
  before the design grows again: the MIP word's sums (`tile_attr`, `first` to `sum`) and the
  bounding box (`tile_setup`, `y` to `yhi`).
- 2026-12-21: Translucent triangles (`hist/2026-12-21-translucent-triangles.md`; run
  on the board). What they cost: a clock for each pixel that passes the depth test, beside
  Pass 2A's usual work for a triangle. Pass 2A begins the next tile only when its second walk
  is over, so in a tile that has any the two passes overlap less. The budget of 5,600 clocks a
  tile leaves about four layers over a whole tile after its own 1,024 pixels. Frames without
  any are up to 0.4% slower, for the way through the blender once a tile.
- 2026-12-21: The clock's margin is back: 8 of 8 seeds at 87.67 to 93.46 MHz with the blending
  in (84.00 at worst before). `first` to `sum` in `tile_attr` still ends three of the eight
  worst paths, through the reset of `sum`; that is the next one to cut.
- 2026-12-21: Textures with alpha (`hist/2026-12-21-texture-alpha.md`; run on the board) cost no clock: no stage was added. 8 of 8
  seeds, 86.54 to 93.59 MHz, after the SDRAM controller got a copy of the reset for itself. `first` to
  `sum` is the slowest path of three seeds again.
- 2026-12-21: Alpha test planned (`2026-12-21-plan-alpha-test.md`; nothing built). Tested at the end it shades every
  leaf in front of the ground, whatever the order: 400 leaves of 96 x 60 pixels take 2.07 million clocks
  (bilinear) in today's RTL as translucent triangles. Looking at the landed depths before shading would
  about halve that, nearest first (estimate). Trilinear pixels take two clocks each.
- 2026-12-22: Alpha test in the RTL (`hist/2026-12-22-alpha-test.md`; run on the board). Frames without one cost what
  they did, clock for clock. `forest`: 400 leaves 2.07 million clocks, 100 larger ones 1.25, 900 small ones 1.12 (bilinear,
  nearest first); in the first 88% of the pixels shaded are thrown away at the end. 8 of 8 seeds, 86.25 to 92.88 MHz.
- 2026-12-22: Hidden pixels are left out before shading (`hist/2026-12-22-look-before-shading.md`; on the board 69 a second for 40). 400 leaves, bilinear,
  nearest first: 2.07 to 1.18 million clocks (70 a second), at random 1.39; farthest first nothing. The estimate was 1.04. More than 96% of what could
  be left out is, so what is left is the holes, the ground and Pass 2A's walk.
  16 of 16 seeds, 86.45 to 93.41 MHz, after a shorter path in `tile_attr` and a place for its multipliers.
- 2026-12-22: Two textures on a pixel, first look (nothing decided or built). A light map can be drawn today as a second set of
  triangles, multiplied, with EQUAL. A corridor over the whole screen, 258 triangles, four textures of 128 x 128, one light map
  of 256 x 256, no triangle behind another; today's RTL in simulation, no fog:

  | | clocks | a second |
  |---|---|---|
  | walls, bilinear | 542,813 | 153.5 |
  | and the light map | 910,922 | 91.5 |
  | walls, trilinear | 853,489 | 97.6 |
  | and the light map | 1,246,242 | 66.9 |
  | and a trilinear detail texture | 1,907,868 | 43.7 |

  So the second texture is about a clock a pixel already, and with 8 bits a channel (OUT-15). What it costs is triangles and
  tile list entries, twice as many, and vertices (191 to 707, as the light map's parts are not shared).
  Blocks fetched a frame, counted in the model, the middle of eight places of the light map in the memory and the worst:

  | | bilinear walls | trilinear walls | and detail |
  |---|---|---|---|
  | one texture after the other, tile by tile (as today), 512 blocks | 2,530 (2,542) | 2,972 (3,011) | 3,430 (3,530) |
  | both at each pixel, 512 blocks shared | 4,620 (5,831) | 5,854 (9,578) | 65,195 (78,798) |
  | both at each pixel, split 256 + 256 (the sibling's way, with our cache's size) | 6,232 | 9,961 | 74,454 |
  | both at each pixel, 512 blocks in two ways | 2,342 (2,526) | 2,526 (2,869) | 3,794 (5,486) |

  A block costs about 80 clocks. One made-up scene.
- 2026-12-22: Two textures in one pass, and a two-way cache (`2026-12-22-plan-two-textures.md`; nothing built). Against the second pass of today,
  estimates: going over the tile again for the second texture saves 0 to 9% of a frame's clocks, both textures at each pixel 1 to
  14%, as a triangle is then set up for shading once (best case, and only with a two-way cache). Either way half the triangles and entries, and 13 to 37%
  fewer words. Two ways in the texture cache save 13 to 32% of the blocks fetched when there are 12 wall textures in view, and nothing in
  the scenes that exist.
- 2026-12-22: Both textures at each pixel, measured in a prototype (simulation, on the branch `multitexture`; every image the model's; table in
  `2026-12-22-plan-two-textures.md`). Against today's second pass, two-way cache included: large walls 4% fewer clocks, the fine corridor 10 to 12%, the
  town 7 to 14%. The estimates were 1 to 14%. A trilinear detail texture on trilinear walls saves nothing, and at a bad place in the memory the
  one pass is slower (3% on the corridor). What is saved is set-ups and Pass 2A, not pixels: each texture is a clock a pixel either way.
  The two-way cache alone is placed: 16 of 16 seeds, 86.04 to 92.73 MHz, 4 block RAMs more.
  The whole prototype is placed: 13 of 16 seeds, 79.15 to 92.43 MHz, middle 89.40, after one path in `tile_shade` (0 of 8 before).
- 2026-12-22: The two-way texture cache is built (`hist/2026-12-22-two-way-cache.md`). The town with 12 wall textures (`street`): 4 to 9% fewer
  clocks, 17 to 32% fewer blocks; nothing in the scenes there were before. On the board 3 to 11% fewer clocks. 15 of 16 seeds; the cache's tag comparison is now the slow path.
- 2026-12-22: User: a realistic level with light maps, to see what the cache does for multitexture. Scene `halls`, made as Quake's levels are (table in `2026-12-22-plan-two-textures.md`;
  simulation of the prototype). Two ways take 4 to 6% off a light map as a second pass. Both at each pixel, 19 to 23% slower than that with one way, is 1 to 3% faster with two:
  with few hundred triangles there are few set-ups to save.
  On the board two ways take 6 to 8% off the second pass, 6 to 11% without light maps.
  Both at each pixel on the board (the prototype): with one way 25 to 28% slower than the second pass, with two 1 to 3% faster.
- 2026-12-22: User: note the MIP defects and what could be faster. From Codex's review of dual texturing: 19 to 21 above, and the fixed level with perspective (TEX-13 of `gpu-spec.md`).
  19 is the largest saving known for trilinear frames, with or without a second texture. Fable's review, the same day, found 19 as well, and 22 and 23.
- 2026-12-22: Idea 19 is built (`hist/2026-12-22-second-level.md`): the second MIP level only where it counts. Trilinear `halls` 14 to 19% fewer clocks, `demo` 25%, `town` 15%.
- 2026-12-22: A fixed MIP level was two levels too small in every indexed frame; put right (`hist/2026-12-22-fixed-level.md`). `live` samples the right levels now, in the same time.
- 2026-12-22: The texture cache with two lookups in every clock, alone (first part of 22): no block RAM, 1,150 LUT4, 14 of 16 seeds, one of them not routed: congestion at its block RAMs. Not in the design.
- 2026-12-22: The texture cache's block RAMs have fixed places, and two more groups of multipliers a region (`hist/2026-12-22-cache-floorplan.md`). The design as it is: 16 of 16 seeds, 86.34 MHz the worst. With two lookups a clock: 16 of 16, 84.88. That clears the clock for 22 up to its second filter.
- 2026-12-22: Both MIP levels in one clock (22, first part): trilinear costs no clock more. `halls` without light maps 586,844 to 458,015 clocks in simulation (-22%), with them 916,470 to 775,808 (-15%); on the board 131 to 154 and 88 to 104 frames a second. 2,579 LUT4, 2 block RAMs, no multiplier (`hist/2026-12-22-two-levels-a-clock.md`).
- 2026-12-22: Judge speed-ups of shading with the display's load (`tb_render -load 1`): without it `halls` trilinear gained 22%, with it 12.5%, on the board 14.9%. With one texture a pixel `halls` is now limited by the memory (tiles written out beside the display), at about 590,000 clocks with the load.
- 2026-12-22: No LOD is worked out for a texture without a mip chain (20): `leaves` 3%, `sprites` 2%, `halls` with light maps 0.7% fewer clocks; others the same. It came with frame format 7, in which one bit says whether mipmapping is enabled.
- 2026-12-22: Two textures a pixel in one clock, two where either is blended from two MIP levels (22, second part; frame format 8). With the display's load `halls` with light maps: bilinear 823,807 to 623,553 clocks, trilinear 840,756 to 738,385. A bilinear light map costs 5% of the frame.
  On the board (medians of 15 frames): bilinear 782,118 to 569,843 clocks (106.5 to 146.2 frames a second), trilinear 799,139 to 682,386 (104.3 to 122.1).
  Two passes stay possible, for more than two textures (`hist/2026-12-22-two-textures.md`).
- 2026-12-22: Vertex alpha and colour combine modes (frame format 9) cost next to nothing: 0.05% more clocks on average in 53 old frames, 0.22% at most; `halls` on the board within 0.3%. A triangle whose vertices have an alpha takes a clock more to set up for shading, none if a LOD is worked out.
- 2026-12-22: Vertex colour and alpha in perspective (frame format 10) cost no clock in 58 old frames. Where it is switched on, a triangle without a texture takes one clock more to set up for shading, a textured one none: 2, 109 and 32 clocks a frame in `corners` and the two `tilts` (simulation, against the same frames with the switch held off), at most 0.02%.
- 2026-12-22: How far board timings can be trusted: medians of 16 frames of `halls` differ by up to 3% between loads of one and the same bitstream (3 views, 4 loads). The gains above of 5% and more stand; a "within 0.3%" from one load
  each, as for frame format 9, says only that nothing larger than that spread was seen. For less: both bitstreams in turn, several loads, or the simulation.
- 2026-12-23: Scene `lagoon`, a benchmark with the new features together (`hist/2026-12-23-lagoon.md`): 1,014 triangles a frame, 14.2 ms on average and 15.8 at most on the board, at the display's 59.5 frames a second. Left out one at a time in
  three frames: what is translucent 2.1 to 3.5 ms, leaves 1.9 to 2.9, second textures 1.5 to 1.9, trilinear 0.8 to 1.7, colour in perspective and fog nothing that can be measured.
- 2026-12-23: The link's answers, not its bandwidth, held frames of 14 ms at 36.5 a second with two framebuffers (about 3 ms of round trips a frame). A third framebuffer hides them; a swap by the device (CTL-5) would do the same with two.
- 2026-12-29: The fast link is in the main design and the lagoon can be drawn live over it (`graphics-api.md`; on the board 59.5 frames a second, the upload 6.7 ms on average and 10.1 at most). A frame of 1,015 triangles is 48.5 KB: 2.0 ms on
  the PC, and on the link 8 to 12 ms while the board draws the frame before (simulation), 4.3 when it does not: the PC is the last at the memory. It costs the drawing 0.6% at most. So the link's 11 to 13 MB/s
  are not there while the renderer is busy: beside `lagoon` 25,000 to 35,000 words get in a frame, some 1,100 to 1,500 triangles of this kind. For the format's 4,095 at 60 a second the PC would need a better place at the memory.
- 2026-12-29: What a game asks for: 1,812 views of three levels of Quake 2 (`hist/2026-12-29-quake-level-on-the-model.md`), light maps as the second texture. Triangles 286 in the middle, 1,167 at 95%, 1,969 at most;
  vertices up to 3,334 of 4,096, as only 0.1% of them are shared; 19, 67 and 106 kB a frame. So for such levels the vertices and the link come first, not the triangles. Smaller vertices would help both (idea: a wall lit by a
  light map needs no vertex colour and no alpha, 4 bytes of 24).
- 2026-12-29: On the board such levels are drawn in 9 ms in the middle and 15.2 at most (`hist/2026-12-29-quake-level-by-keyboard.md`). The vertices come before everything else: 4,371 found in one place without monsters, up to about 7,000 with them. Faces of one flat
  surface could share corners, 24 to 26% fewer, on the PC alone (`2026-12-29-quake2-list.md`). Then an index of 13 bits.
- 2026-12-29: One MIP level for a pixel in place of two (bilinear, nearest level: what the game does) takes 1.2 ms off a frame of such a level in the middle and 2.3 off the longest, on the board (8.1 to 6.9 and 11.7 to 9.4; `2026-12-29-texture-sharpness.md`), and is
  sharper than trilinear filtering as we have it.
- 2026-12-29: Shared corners are done, on the PC alone: 16 to 17% fewer vertices, 24 to 27% if light maps that do not agree are joined as well. The most found in a level is 3,508, from 4,371 (`hist/2026-12-29-shared-corners.md`). On the board: 15% fewer bytes in the fuller frames, no more frames a second.
- 2026-12-29: Water and lights that move, on the PC alone (`hist/2026-12-29-water-and-lights.md`): the most vertices found in a level go from 3,508 to 3,742, the PC takes 0.13 ms a frame more on average, and in about one frame of 14 up to 9.5 kB of light maps
  are written and the texture cache forgets everything (TEX-21). On the board: overlapped as fast as before, 59.5 a second; one at a time 50 and not 51.7, and 41.4 and not 45.8 where the most lights change. A second copy of the light maps, so that they need not wait for the frame before, would gain nothing.
- 2026-12-29: With monsters, things and the gun, counted with the game's models (`hist/2026-12-29-monsters-counted.md`): 95% of the views have up to 3,371 vertices and 2,726 triangles, 0.5 to 1.2% are beyond 4,096 vertices, 6,361 at most on foot. Without the models behind walls 4,873, and 4,002 triangles. 58 to 64% of the models sent are behind walls;
  a line from the eye finds them, about 1 ms on the PC. The most to aim at is 6,144 vertices, not 8,192 (idea; about 30 block RAMs of 40 free; as many triangles as well would be 43 and do not fit as they are laid out).
- 2026-12-29: Monsters, things and the gun drawn, on the PC and the model (`hist/2026-12-29-monsters-drawn.md`). Models behind walls left out, and the farthest if a frame is still too large: that happens in 8 of 89,824 frames, so 6,144 vertices are not worth a bitstream while nobody moves.
  The PC takes 4.5 to 4.9 ms a frame in the middle and not 2.5, and 7.8 to 9.2 at 95% and not about 4.
  On the board: overlapped 59.4 to 59.7 frames a second as without them; one at a time 49 and not 54 in `demo1`, 53 and not 54 in `demo3`; the board draws 9.7 ms at 95% and not 8.5. A crosshair for the gun saves 137 vertices and 136 triangles, and no time that shows.
- 2026-12-29: User: what does twice the triangles a frame cost, could a frame be drawn from more than one batch, and how would submission and drawing overlap? Answer (24 to 27; nothing built). What is *counted* there: `gl.py`'s real frames without its limits, on hard with the crosshair, their tiles gathered in order until the next would not fit; views from two known full places in `demo1`, every 5 degrees round and 10 up or down, and two from outside the level with everything in view:
  8,192 vertices and 8,191 triangles in block RAM are 95 more, and 40 are free: vertices 52, triangles 28 with indices of 13 bits, lists 15, as the fullest view has 8,193 entries today and twice that is beyond 16,384. With the attributes behind a cache (15) it is about 30 more, 198 of 208: on paper it fits, but their reads are back in the SDRAM and the clock is not known. In batches of tiles it costs none. (All *estimates*, from the block RAMs of each memory in today's bitstream.)
  Drawing, whichever way (*estimate*): 16,400 entries are 9 ms of geometry set-up at 46 clocks each (16), which overlaps with the shading; so a frame of 9 to 15 ms, near the 16.8 of a refresh. Measured: `mesh`, 4,050 small triangles, 7.1 ms, of which 5.8 are there with nothing drawn.
  In batches by draw order each tile's depth would have to go out and in again, and its colour in: three times the framebuffer's write, up to 14 ms (*estimate*).
  Then the link is the limit: the fullest view of these (124 550 0, yaw 135, pitch -10: 4,970 vertices, 4,068 triangles; the search before had found 5,026 there) is 163 kB, by *estimate* 12.6 ms at 12.9 MB/s and about 19 beside a drawing (99 kB took 11.4, measured). 8,192 vertices would be about 280 kB, 30 to 45 frames a second (*estimate*), and more than one of the two places for frames holds. So smaller vertices come next to it.
  Overlapped submission is there already: two places for frames in the SDRAM and three framebuffers, no block RAM. What it lacks is the pace (lag 49 ms) and the queue (25).
  To mind when 24 and 25 are built: `tile_shade` keeps set-ups by triangle number and has to forget them at each batch, not only at `CTRL`; the next load waits until Pass 2B is through with the last tile; `CLOCKS` and `OVER` are then of a batch.
- 2026-12-29: User: a smaller triangle in memory, what uses the block RAMs, and a smaller format on the link? Answer (28 to 31; nothing built). **168 block RAMs today:** vertices 52, texture cache 40, triangles 20, lists 13, Pass 2A's depths and tags 12, the pixel queue 7, the translucent quads 7, the blender 6, materials and offsets 5, links and display 6.
  Half of it is the frame's copy, and 18 of that are second copies for Pass 2B, which one more port makes needless. The triangle's word itself has nothing to give: 44 bits of the 45 that five columns of 9 bits have. By yosys on the memories alone, block RAMs of 208 for the whole design with 28, 30, 31 and 32:

  | vertices and triangles | vertex as now | 10 words (29a) | 8 words (29b) |
  | --- | --- | --- | --- |
  | 4,096 (168 today) | 141 | 135 | 127 |
  | 6,144 | 175 | 166 | 154 |
  | 8,192 | 207 | 195 | 179 |
  | bytes on the link, 750 random views | -12% | -23% | -33% |
  | bytes, the fullest view (163 kB today) | 142 kB | 123 kB | 104 kB |

  So half as much again fits in fewer block RAMs than today without a changed pixel, and twice as much fits on paper: no place and route yet. This corrects the answer before, which had only today's layout. The bytes are *counted*, 27 and 30 in them.
  Beside a drawing, by *estimate*, the fullest view then takes 16, 14 or 12 ms on the link and not 19. The PC makes a frame (4.5 to 9 ms) before it sends it, one after the other, so such a view stays below 60 a second until sending has a thread of its own.
  The depth out of 1/w would save one more word a vertex (it is a straight line of it: 12 depths of 4,041 off by 1, the same picture), but only 2 block RAMs, it ties the format to one projection, and what has a `glDepthRange` of its own is not on the line: not now.
- 2026-12-29: User: what do the new format (28 to 31), and the rounded vertex and batches after it, mean for size and for what comes later? Answer (nothing built). Indices as distances and lists as steps hold no absolute number, so the stream does not change with the limits: 6,144 or 8,192 is then a matter of the bitstream. To be put in from the start, as each would be another format later:
  a number for the vertex's layout in the header (exact, rounded, one with both a second pair and a colour), the run of tiles and "another batch follows" (24), and the limits in a register for the PC to read. The rounded vertex can then come for the link alone, made whole in `tile_load`: 36% and not 24% fewer bytes in the fullest view, the exact one stays; in block RAM too it saves 12 more at 6,144, and the exact one is gone.
  What it costs: a frame of 9 words a vertex today (`town`) gets 10; a vertex with both takes two places, *counted* 26% of `lagoon`'s, 25% of `fades`, 40% of `combines`, none in Quake. The same second place is the way for what a vertex may need later (SHD-7, a specular colour).
- 2026-12-29: 28 and 32 built, asked for as "whatever makes more sense to do first": 148 block RAMs and not 168, the same pictures and clock counts, 8 of 8 seeds at 84.92 to 91.95 MHz (`hist/2026-12-29-one-copy.md`). Next would be the new format (29a, 30, 31, with the three things to be put in from the start): the user's to decide.
- 2026-12-30: 28 and 32 on the board: the model's pictures, and the clocks of the bitstream before (`hist/2026-12-29-one-copy.md`).
- 2026-12-30: User: does one copy bring back what the second copy was for, and do the 20 block RAMs help towards 8,000 to 10,000 triangles? Answer: no, the second copy (4) was there so that both passes can read in the same clocks, and they still do, through the two ports of one memory; what is given up is 26. And yes, needed but not enough: the second copies would have grown with the frame,
  31 block RAMs at 6,144, 40 at 8,192, 49 at 10,240 (*worked out* from the memories' widths; the same sum gives all nine *counted* figures of the table above). With today's frame format 6,144 would be about 180 of 208 and 8,192 about 209 (*estimate*, 16,384 list entries): the smaller vertex is needed for 8,192. 10,240 would be 224 with the exact vertex and 204 with the rounded one (*estimate*): not in block RAM, but in batches (24).
- 2026-12-30: User: the block RAM work is only a step to 8,000 triangles a frame; is there a better way, a cache in front of the SDRAM or a split? 30 to 40 frames a second would do for now, the link comes later. Answer, *counted* (`hist/2026-12-30-eight-thousand-triangles.md`; nothing built): batches of tiles (24), 13 to 17 ms a frame with today's memories and format, in simulation. The PC's part comes to about 20 frames a second as it is (*estimate*: 19 ms to make the frame, then 29 to send).
  The split is attributes in the SDRAM (15) and lists too (33), positions and triangles in block RAM: 147 to 159 block RAMs, for later if the loads count. **Corrected:** such frames have about 10,500 vertices, not 8,192; so the new format (29 to 31) alone does not get there: 225 block RAMs with exact vertices. It is not needed for this goal.
  The same on the SIMT processor of `pccfpga`: 10 to 24 times slower (*estimate*).
- 2026-12-30: User: do batches not need triangles twice where they cross a border, and a clever split on the PC? Answer, *counted* (the same entry): yes, twice, 5 to 16% of the vertices with the tiles by rows and 4 to 8% by columns; the times above have it in them. No clever split: the tiles in order until the next does not fit, 2 to 3 ms in numpy; the best cuts there are save little. So tiles by columns, when 24 is built. The counts of 2% and 0% before were too low: triangles that touch no pixel hid it.
- 2026-12-30: User asks how a frame is laid out: is it all long vertices for one with a second texture, why are modes such as the depth test in the material, was the binner a limit? Yes, for all of a frame (35, new). *Corrected:* 239 to 384 materials were the PC's table, the triangles need 145 to 249 (34, new).
- 2026-12-30: User: the materials are a product of textures and light maps, each with all its states again; there is a better way to share that out between triangle and table (36, new), but 256 a frame are plenty for now, as each frame has its own table.
- 2026-12-30: 24 built, at the user's word ("start on batches"), with the tiles by columns: seven large frames of up to 8,620 triangles, cut by `gl.py`, are the model's picture in every pixel on the simulated gateware, 12.7 to 18.1 ms each. By columns the clocks are as by rows (1.002 times on average over 62 scenes, 0.918 to 1.096), and the lists stay in the order they have: *corrected*, I had said that the PC would have to reorder them.
  The first version met 83.33 MHz in 10 of 16 placements only, mostly by a comparison in Pass 2A that had become a level longer without a change in it; what it is combined with is now worked out a clock earlier, with the same clock counts: 16 of 16, 84.93 to 93.60 MHz. Next: the board, then sending in a thread of its own, or 25.
- 2026-12-30: 24 on the board, at the user's word: seven large frames and three cut small on purpose are the model's picture in every pixel, and the board draws them as fast as in simulation. **A whole level of Quake 2 in view, 7,700 to 8,050 triangles, is 17 to 18 frames a second** (*measured*; the *estimate* was about 20): the board 13 to 15 ms, the PC 23 to 25 to choose and make the frame and then 24 to 27 to send it. Of the goal of 30 to 40 the gateware's part is there.
  What is left is the PC and the link: sending in a thread of its own first, for some 30 to 35 (*estimate*); then fewer bytes (29 to 31, 35) and less work in `gl.py`, as one alone would leave the other in the way. A queue on the board (25) saves the answers between batches, about 1 ms each, and is worth less than either.
- 2026-12-30: User: are these rates with the fast link, and why so few frames already at 4,000 triangles? Yes, FT232H. The fullest view of `demo1` (4,017 triangles, 161 kB) takes 39.4 ms, one thing after the other: 8.1 to choose what to draw, 8.0 in `gl.py`, 15.3 to send, 8.0 of waiting (*measured*, the last as what is left); the board draws 12.3 of it, beside the rest.
  The waiting is most likely for the first batch, about 4,000 of the 4,930 vertices: the second is sent long before the first is drawn, and there are only two places for frames; and for the display (not measured apart). Two threads would want a third place or a queue (25) for it.
  The link gives 10.5 to 13 MB/s here, of 14.8 at its best: a byte every four clocks of 60 MHz, as faster the wires of the breakout lose bytes or the chip hangs (`hist/2026-12-28-ft245-link-on-the-board.md`); USB alone does about 43. A triangle is 38 to 41 bytes in the game's frames, 19 in the hills, which share their corners.
  With sending in a thread of its own this view would be at some 40 to 55 a second (*estimate*).
- 2026-12-30: User: the demo should say what keeps it from its frame rate, and overlap by default. Done in `quake.py` (`hist/2026-12-30-walking-and-doors.md`): the PC, the link or the FPGA, measured frame by frame, with bars for all three; the target is the screen's 59.5 or `--target 40`. `LiveBoard.timings` now tells the waiting for the drawing from that for the screen, so what the 8.0 ms above are can be measured. On the board, the same view turning: 42.3 ms = PC 16.5 + link 14.7 + 10.0 of waiting for the FPGA + 1.0 for the screen. So it is the drawing, most likely of the first batch, that a third place for frames (or a queue, 25) and a thread for the sending would hide.
  Walking costs the PC 0.3 to 0.5 ms a frame, *measured*; doors no vertices and no draw calls.
- 2026-12-30: User: go on with the sending thread. Built (`hist/2026-12-30-sending-thread.md`), not on the board yet: making, sending and drawing at the same time, with a third place for frames. On a stand-in as slow as the board was measured, which is right within 3% for one at a time, *simulated*: the fullest view 50 pictures a second and not 23.7, all of a level (about 8,000 triangles) 30 to 31 and not 17 to 18. The goal of 30 to 40 is then just met, and the link is the limit: 32 to 33 ms, the PC 22, the FPGA 13 to 15. So fewer bytes (29 to 31, 35) are next for more, up to the PC's 45 a second.
  The queue on the board (25) is worth less now: a batch begins 0 to 3 ms late, when the piece of 32 kB that is being sent is through, but it is the link that is waited for in the end.
- 2026-12-30: User: test it on the board. Done (`hist/2026-12-30-sending-thread.md`): the fullest view 48.5 pictures a second (23.7 before), all of a level in view, 7,700 to 8,100 triangles, 30.5 to 32.5 (17 to 18 before), the model's in every pixel that was compared. The goal of 30 to 40 is just met.
  The link is the limit, and slower than it need be: 14.7 MB/s into an idle board, about 9 beside a drawing. *Measured*: not Python's threads, nor the size of the pieces. So 38 (a better place at the memory) comes before fewer bytes (29 to 31, 35).
