# A flexible render buffer: proposal and format

**State: a proposal, 2026-12-30. Nothing of it is built.** The format below was tried with a packer and a decoder in Python on 22 scenes; there is no RTL, and the model does not know it.
It came out of the performance discussion (`goal-10k-tri.md`, ideas 29a, 30, 31 and 40). *Counted* is by a program, an *estimate* is arithmetic.

## In short

Today the board copies a whole frame, or a batch of one, into block RAM and then draws it. Instead, the block RAM becomes a **store** of 2,048 vertices, 2,048 triangles and 256 materials that is filled
again and again *while* the frame is drawn. The frame is one run of words in the order of the tiles: before each tile comes what is new in it. **The PC picks the place of each thing in the store**, as it
alone knows which tile needs it last. The board only does what it is told: it writes, it waits when it is told to, and it draws.

| | Now (format 10) | Proposed |
| --- | --- | --- |
| A frame's limit | none, but in batches of 4,096 vertices, 4,095 triangles, 256 materials | none, in one piece |
| A tile's limit | what a batch holds | 2,048 vertices (1,024 with two textures *and* a colour), 2,048 triangles, 255 materials |
| Sent twice | what lies across a cut: 4 to 8% of the vertices in large game frames, up to 71% in awkward scenes | nothing, unless the store is full |
| Bytes on the link | | **a quarter fewer** (12 to 39%, *counted*) |
| Block RAMs for vertices, triangles and lists (yosys on the memories alone) | 67 | 26, and 1 for a queue. The design then has about 105 of 208 and not 148 (*estimate*) |
| Loading | the drawing waits: 0.6 to 0.8 ms a batch | beside the drawing: 0.3 to 1.7 ms less a large frame (*estimate*) |

What it does not do: it makes no triangle's set-up faster (idea 16), and the link stays the limit of large frames. All of `demo1` in view would take 23 ms on the link and not 32 (*estimate*).

## What it has to keep to

By the user:

- A tile is drawn at most once. So what one tile uses has to be in the store at one time, and that is the one hard limit.
- The target is general 3D: any reasonable scene is drawn right, and an awkward one only takes longer. The sizes are not made for one game's frames.
- One number names a vertex, for its position and its attributes alike.

## The format

This would be frame format 11. Words are of 16 bits, lowest address first; of two bytes in a word the lower one comes first.

A frame is one run of words from `FRAME_BASE`: for each tile that is drawn a word `TILE` and what belongs to it, then `END`. An empty tile is the word `TILE` alone.

**The tiles come in the order in which the board walks them**, as nothing else says which one it is: with `CTRL` bit 2 the run in `TILES`, by columns or by rows as its bit 31 says; without it all 300, row after row; into a texture
(`TARGET`) those it covers, row after row from the first. The PC should always send the screen by columns.

**The words have to stay in the SDRAM until the frame is done.** Today they may be written over once the load is over.

| Word | Name | What it says | What follows |
| --- | --- | --- | --- |
| `0x0000` | END | the frame is over | |
| `0x100n` | TILE | the next tile begins. **n, the lead,** 0 to 15: what follows may be taken once all tiles but the last `n` before this one are finished. Finished is a tile when Pass 2B and the blender are done with it; its way to the framebuffer does not count | |
| `0x2...` | VERTICES | `[11:9]` the layout, `[8:0]` how many, 1 to 511 | a word: the first one's place. Then the vertices, one place after the other |
| `0x30mm` | MATERIAL | for place `mm`, 1 to 255 | its 8 words, as in format 10 |
| `0x4ppp` | OLD | the triangle at place `ppp`, which is there already, is in this tile | |
| `0x5nnn` | OLDS | so are `nnn` of them | a step for each, from the last triangle named |
| `0x6000` | TRANSLUCENT | all triangles named from here to the tile's end are translucent | |
| `0x7...` | | not used | |
| `10nnnnnn mmmmmmmm` | NEW | `n + 1` new triangles of material `m`, in the places after the last new one's, be that in this tile or an earlier one. They are in this tile | three steps for each: its corners |
| `11nnnnnn mmmmmmmm` | NEW AT | the same | a word: the first one's place. Then as NEW |

**The tile's list is the order of these words.** NEW, OLD and OLDS name the tile's triangles in the order in which they are drawn: opaque ones first, then the translucent ones, as now. A new triangle needs no entry
of its own. VERTICES and MATERIAL may stand anywhere in their tile, as a tile is drawn only when all of it is there.

**A step** is a byte, signed: how far from the last place to this one, -127 to 127. `0x80` says that it is farther: the place itself follows in two bytes. Corners count from the last corner, triangles from the last
triangle named, new or old. Both begin at 0 with the frame and go on from tile to tile. Steps that end in the middle of a word are filled up with a byte 0.

### Vertices

A tile may mix layouts. Nothing is rounded: each has the bits of format 10, and leaves out what is plain.

| Layout | Words | Holds | Left out | Places |
| --- | --- | --- | --- | --- |
| 0 | 9 | position (3), q, s, t, red, green, blue (6) | no second pair, alpha 255 | 1 |
| 1 | 10 | position (3), then 112 bits: q `[23:0]`, s `[47:24]`, t `[71:48]`, s2 `[91:72]`, t2 `[111:92]` | colour white, alpha 255 | 1 |
| 2 | 10 | as 0, then alpha `[7:0]` in a word of its own | no second pair | 1 |
| 3 | 12 | everything, as the long vertex of format 10 | | 2, one after the other |
| 4 to 7 | | not used: for a rounded vertex of 8 words (idea 29b), or one without a texture | | |

Layout 0 and 3 are the short and the long vertex of format 10 with position and attributes put together. A vertex of layout 3 is named by the first of its two places.

### Materials

The 8 words are those of format 10. The second material's number is a place too; it has to be in the store as long as the first one is used. Place 0 is never filled: as a second material it says that there is none.

### An example

Two triangles that share an edge, in the first two tiles of three:

```
1008                         TILE, lead 8
3001 ........                MATERIAL to place 1, 8 words
2004 0000 ........           VERTICES, layout 0, 4 of them from place 0 on, 36 words
C101 0000 0100 FE01 0102     NEW AT: 2 triangles of material 1 from place 0 on; steps 0 1 1, -2 2 1: corners 0 1 2, 0 2 3
1008                         TILE
5002 01FF                    OLDS: 2, steps -1 1: triangles 0 and 1
1008                         TILE, with nothing in it
0000                         END
```

## What the PC has to see to

1. When a tile's words are over, all that the tile uses is in the store: its triangles, their vertices and materials, and those materials' second ones.
2. **A place is written again only when no tile that uses what was there can still be in work.** With lead `n` for tile `i`, tiles up to `i - n - 1` are finished; what an earlier tile has waited for counts as well, since words are taken in order.
3. A triangle that stays in the store keeps its vertices and its material there.
4. No tile has more than the limits. Else the frame is refused before anything is sent, with the tile named (`FrameTooLarge`, as now).

The board cannot check 1 to 3. A mistake is a wrong picture and no error, so the model has to: a strict reader that knows which tile uses which place, and stops at the first word that breaks a rule.

### How it picks

For each triangle, vertex and material: the first and the last tile that need it. Then tile after tile:

- What is still needed later, or was used in the last 8 tiles, stays. All other places are free, and the lead is 8.
- If that is too much for the store, the lead is made smaller, down to 0: the board then waits, and nothing is sent twice.
- If it is still too much, what is needed again latest goes, and is sent again.
- New things go into the shortest run of free places that holds them all, or else into the longest ones. A vertex of layout 3 needs two free places side by side.

What fills the store is large triangles, which live through many tiles, and crowded tiles; not the number of triangles in the frame. Tiles are taken column after column, as with batches: fewer things live from one column to the next.

## What the board does

| Part | |
| --- | --- |
| Reading | one run of reads from `FRAME_BASE` to `END`, into a queue of one block RAM. What is on its way is counted, so nothing has to wait (`tricks.md`, 6). Up to a queue's length is read beyond `END` and dropped |
| Taking apart | a word a clock for vertices and materials, a byte a clock for steps: a triangle takes 3 clocks or a little more, as now |
| Waiting | at `TILE`, until the count of finished tiles says so: one comparison. Also when 16 tiles are ready, or the list memory is full |
| Lists | a ring of 2,048 entries, filled in the order of the words and emptied by Pass 2A |
| Positions, triangles | one memory for both passes, as now. The port that writes is Pass 2A's as well, and it now has to be shared *while* drawing: Pass 2A goes first. Of a set-up's 41 clocks it needs the positions' port in three and the triangles' in one, and what is to be written comes every 3 clocks at most |
| Attributes | 113 bits a place: q, s and t, 40 bits for the second pair *or* colour and alpha, and a bit that says which. A vertex of layout 3 is read twice |
| Kept shading records | Pass 2B keeps the last 16 by the triangle's number, over tiles. **A record is dropped when its triangle's place is written again**, or a new triangle would get an old one's planes |
| A word that is not used | taking apart stops, the tiles that are left are empty, and a counter says so |

Registers: `ID` reads 11. A new one, `LIMITS` (`0x54`, read only), says how many places there are for vertices and for triangles, the largest lead, and which layouts the board knows; the PC packs for what it reads there, so a larger
store is a matter of the bitstream alone (places have 12 bits in the format). `TRIANGLES` counts the new ones. `LOAD_CLOCKS` becomes the clocks in which Pass 2A waited for its tile. `PASSED` counts words that are not used.
`TILES`, `TARGET` and `CTRL` stay as they are; batches are no longer needed, but a run of tiles is still a frame.

**Size.** By yosys on the memories alone: 26 block RAMs for vertices, triangles and lists with 2,048 places, 50 with 4,096; 67 today. The queue is one more, the table of offsets one less, and the materials' 4 stay.

## What was tried

The packer and the decoder are apart; the decoder has a store that knows only what the words say, and catches a place that is written too early. Every tile of all 22 scenes comes back with its own triangles in their order, with the same words
for each vertex and material. One bit changed at random is noticed in 872 of 880 trials. In 1,500 more, on five of the scenes, all that went unnoticed were bits that say nothing, or the lead.

| Scene, kB a frame | Now | Proposed | | Of it vertices |
| --- | --- | --- | --- | --- |
| Quake 2, the fullest view of `demo1` | 161 | 122 | -25% | 75% |
| all of `demo1` / `demo2` / `demo3` in view | 297 / 299 / 315 | 217 / 216 / 227 | -27 / -28 / -28% | 80% |
| land, 21,000 triangles | 384 | 290 | -24% | 73% |
| 40 models of 500 triangles | 357 | 272 | -24% | 65% |
| land, 20 models and smoke | 438 | 296 | -33% | 70% |
| 400 small models, flat shaded: no vertex shared | 992 | 756 | -24% | 88% |
| 2,000 leaves or smoke, up to 256 pixels | 415 | 269 | -35% | 58% |
| 3,000 loose triangles, up to 500 pixels | 382 | 279 | -27% | 59% |
| 8,000 loose triangles of 1,000 materials in no order | 953 | 584 | -39% | 72% |
| 400 models, two textures and a colour at each vertex | 457 | 401 | -12%, the least | 74% |
| all 22, the middle | | | -24% | |

Twenty of the 22 send nothing twice. The two that fill the store are the 500-pixel triangles (some things again in 55 tiles) and the 1,000 materials (in 274). They leave the loader little room to run ahead and will be drawn more slowly; by how much is not counted.
The fullest tile of all: 1,370 triangles, a model of 10,000 in 50 pixels.

The scripts are in `build/eight/ring/` (`stream.py`), which is not in the repository: the only packer and decoder there are. The counts before it, and what was corrected on the way: `hist/2026-12-30-flexible-render-buffer-counted.md`.

## What would change

| | |
| --- | --- |
| `sim/ref_model/` | the format in `indexed.hpp`, a packer, the strict reader; every golden image has to stay the same to the bit |
| `sw/host/gl.py`, `sw/pvr/` | picking and packing in place of cutting. **In C++, called from both:** in numpy the picking alone takes 4 to 9 ms a large frame, where cutting takes 3 to 4, and the PC is then as slow as the link. A plain ring's numbering took 0.1 ms in C++ |
| `rtl/tile/tile_load.sv` | new. Smaller changes in `tile_render`, `tile_attr` (layouts), `tile_shade` (dropping records) |
| `sim/verilator/tb_render.cpp` | matches set-ups by the triangle's number, which now comes more than once a frame |
| `docs/` | `submission.md`; in `gpu-spec.md` the rows LIM-5, 7, 8 and 9, FRM-2, 3 and 9, CTL-3, 10 and 11 |
| Proof | the loader never writes before the tiles it has to wait for are finished, and loses no word when Pass 2A has the port |

In this order: the model and its strict reader; the PC's side, checked against it; the loader with every lead taken as 0, one tile after the other, which has to give the same pictures; then the leads as sent; then the places on the chip and 16 seeds; then the board.

## To be decided

By the user:

1. Is it to be built, and before or after idea 38 (a better place at the memory for the PC), which helps the present limit without a new format?
2. The store's size to begin with. I would take 2,048 and leave 4,096 to `LIMITS`.
3. Picking in C++, although the demo is otherwise plain Python.

Not known yet:

- **The loader's place at the memory.** First, as now, it slows the textures and the flush. In simulation another reader before all others, of 140,000 to 210,000 words a frame, makes the drawing 6 to 18% longer; the large frames counted here would have 60,000 to 116,000. Perhaps last among the renderer's users, unless its queue runs low. To be simulated.
- What the PC does when places are free but no two lie side by side for a vertex of layout 3: a smaller lead, or sending again, as when the store is full. The packer that was tried stops there; in the two scenes that have such vertices it did not happen.
- The logic for taking the words apart, and what the shared port does to the clock.

Later, and possible without another format: the board begins with a frame while its last tiles are still on the link, since the words come in the order in which they are needed (idea 42).

## The ways that were compared

All on 2026-12-30, by counting: on five large frames (four views of Quake 2, one landscape), later on 17 made scenes as well.

| Way | Result |
| --- | --- |
| **Batches of 4,096** (built) | no limit a frame already. Things across a cut are sent again: 34 to 80% more words in awkward scenes. With the smaller format 22% fewer bytes at the middle |
| **A gather unit** (the user's idea, 39): all in the SDRAM, each tile's things fetched from there | a vertex is in 1.6 to 2.7 tiles, so it is read that often, and each jump to another row costs 8 clocks: 3.2 to 4.7 ms of the memory a frame for positions and triangles as they come, 0.8 to 1.5 sorted, 0.4 to 0.7 for all once in order. Sorting needs a table of its own |
| **Two halves**, one loaded while the other is drawn | the format stays, but 4 to 13% more words than today over the link |
| **A plain ring**: numbers in the order of sending, the oldest is written over | needs 3,072 places to run ahead, 14 block RAMs more than the store. Mostly within 2% of the store's bytes, but 78% more with 500-pixel triangles |
| **The PC picks the places** | this proposal |
| A tile in parts, if it is too full | not to be done: a tile is drawn at most once |
