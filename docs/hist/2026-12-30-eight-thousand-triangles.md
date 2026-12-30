# 8,000 triangles a frame: where the data can go, counted (2026-12-30)

The user: 8,000 triangles is what the block RAM work is for; is there a better way to fit them in, a cache in front of the SDRAM, or a split into what is needed at once and the rest? 30 to 40 frames a second would do for now, and the link is not the question. And how would the same be on a SIMT processor (`../pccfpga`)?

Counted on the PC and in simulation. No gateware, format or program is changed, and nothing was on the board.

**In short.** Batches of tiles (idea 24) do it with the memories of today: 13 to 17 ms a frame, in simulation of today's gateware. The split is right as well, and it is the attributes that can go into the SDRAM; but it is much more work and not needed for this goal. The new frame format is not needed for it either.

## The frames

`gl.py` with its limits taken off, on hard. *All* has the whole level and all that stands in it in the picture, as if nothing were known about what can be seen from where. *Hills* is one smooth surface, nearly all of it to be seen; in *all* most triangles are hidden behind others.

| | triangles | vertices | materials | list entries | attributes looked up, fetched with 512 places |
| --- | --- | --- | --- | --- | --- |
| the fullest view of `demo1` | 4,065 | 4,965 | 125 | 8,196 | 11,637, 3,015 |
| all, `demo1` (104 1344 -90, yaw 196) | 7,929 | 10,542 | 239 | 11,111 | 8,919, 2,092 |
| all, `demo2` (-96 -160 22, yaw 278) | 7,634 | 10,258 | 364 | 11,891 | 417, 70 |
| all, `demo3` (744 -1228 -658, yaw 40) | 7,856 | 10,642 | 384 | 11,682 | 1,518, 253 |
| hills | 6,825 | 3,621 | 1 | 8,685 | 28,701, 3,265 |
| finer hills | 8,620 | 4,567 | 1 | 10,589 | 35,553, 4,141 |

**8,000 triangles of a game are about 10,500 vertices.** The materials are those `gl.py` puts into the table, one for each state of a draw call, also of calls of which nothing is left on the screen. **The triangles sent need fewer: 111, 145, 167 and 249** (corrected the same day; the first version said that 256 are too few). So 256 are enough here, for `demo3` just so, if the PC leaves the others out, which it does not do yet. Nearly all of them are pairs of a texture and a light map, 106 to 240; apart from the textures there are 4 or 5 different states.

The table of 2026-12-29 in `goal-10k-tri.md` had as many vertices as triangles, which is too few.

## Where the data can go

Block RAMs of 208, worked out from the memories' widths, for 8,192 triangles:

| | 10,240 vertices | 12,288 vertices | |
| --- | --- | --- | --- |
| all in block RAM, as it is laid out now | 232 | 255 | does not fit |
| all in block RAM, new format, exact vertices | 206 | 225 | does not fit |
| the same, rounded vertices | 186 | 201 | on paper only |
| attributes in the SDRAM behind a cache of 512 | 153 | 159 | |
| and the tiles' lists read from the SDRAM | 141 | 147 | |
| everything in the SDRAM behind caches | 97 | 97 | Pass 2A waits for most of its triangles |
| **batches of tiles, nothing else changed** | **148** | **148** | any number of triangles, vertices and materials in a frame |

- **Attributes** are read for visible triangles only. A cache of 512 vertices fetches at most 4,141 in these frames: 60,000 clocks of the SDRAM at most (*estimate*: 6 or 9 words and 8 clocks for a new row each). In the game's frames that is less than copying them all takes now, 95,000 words for 10,542 vertices; in the hills it is twice as much, 58,000 for 27,000. How long the set-ups would wait for it is not estimated.
- **Lists**: Pass 2A reads each once, from front to back. A small queue in front of the SDRAM would do, no cache.
- **Positions and triangles** should stay: every list entry needs them. With 256 places each, 71 to 88% of the entries of the first four large frames fetch their triangle anew and 17 to 41% of the positions looked up are fetched: a triangle is in 1.5 tiles, so there is little to find again.

## Batches of tiles

Each frame cut into batches of at most 4,096 vertices, 4,095 triangles and 255 materials, for runs of the 300 tiles. Each batch was drawn by today's RTL as a frame of its own (`tb_render`, with the display's reads); of its clocks those of the tiles it does not have are taken off, 1,706 each. **All 16 batches the model's picture in every pixel, and joined they are the picture of the whole frame.**

| | batches | vertices sent twice | ms a frame | of it loading |
| --- | --- | --- | --- | --- |
| the fullest view of `demo1` | 2 | 4.5% | 12.9 | 1.4 |
| all, `demo1` | 3 | 15.7% | 15.0 | 2.7 |
| all, `demo2` | 3 | 13.1% | 13.3 | 2.6 |
| all, `demo3` | 3 | 9.8% | 13.8 | 2.7 |
| hills | 2 | 5.9% | 14.8 | 1.1 |
| finer hills, 8,620 triangles | 3 | 9.0% | **17.3** | 1.4 |

**What is sent twice** (the user's question, the same day; the first version of this table had it too low, as it was held against all vertices, also those of triangles that are in no tile's list: 1,091 to 1,398 of the triangles of the three levels, which leaves 6,469 to 6,765). A triangle that is in tiles of two batches is in both, and so are its vertices. It is not drawn twice: each batch draws only its own tiles.
Nor is it set up more often, as that is done for each tile anyway. It costs bytes, 5 to 40 kB a frame here, and loading, and both are in the times above. A triangle over the whole screen is in every batch.

No clever cutting is needed: the lists are made for each tile already, and a batch takes tiles in their order until the next would not fit. In numpy that is 2 to 3 ms (`split.py`, a trial, not in the repository). **The order of the tiles matters more than where it is cut:**

| vertices sent twice | tiles by rows, filled | by rows, the best cuts there are | by columns, filled | by columns, the best cuts |
| --- | --- | --- | --- | --- |
| the fullest view of `demo1` | 4.5% | 2.5% | 3.7% | 3.0% |
| all, `demo1` | 15.7% | 15.4% | **4.8%** | 3.7% |
| all, `demo2` | 13.1% | 12.6% | **7.5%** | 6.0% |
| all, `demo3` | 9.8% | 5.1% | **7.5%** | 6.6% |
| hills | 5.9% | 4.8% | 4.0% | 1.4% |
| finer hills | 9.0% | 5.8% | 4.8% | 4.4% |

Most of a level is in a band about the horizon. A cut by rows goes along that band, one by columns across it. By columns is another count of the tiles in `tile_render` and another order of the lists on the PC; its times are not measured.

Not in it: the PC's answer between two batches, about 1 ms each, and the link's writes meanwhile. What it takes: the first and the last tile in registers, in `tile_render`; on the PC the cutting.
`tile_shade` forgets its kept set-ups when a frame starts, so also at each batch, if each is started by `CTRL`.

**What comes next in the way**: Pass 2A's 46 clocks of set-up an entry (up to 8.5 ms of these frames), and in *hills* the shading set-ups (7.3 and 9.3 ms with a pixel waiting).
And the PC: 19 ms to choose and make such a frame of a level in Python, 13 of them to make it. Then 332 kB to send, 22 ms at the link's best and about 29 with a drawing meanwhile: one after the other **about 20 frames a second** (*estimate*), until sending has a thread of its own. Then it is the link's, about 35.

## The same on a SIMT processor

*Estimate.* `../pccfpga` has two cores of 4 lanes, 80 MHz on its board; reckoned here at 85. Its own kernel `mesh` draws textured triangles in tiles of 16 x 16. Its cost model was run at five sizes (at the usual size it says 534,002 clocks where 534,509 were measured) and fitted within 3.2%, for one core: **1,181 clocks for a triangle in a tile, 40 a pixel, and 1,500 a tile, which was set and not fitted**. Two cores are 1.88 times one.
Against its board, 320 x 240, the fit with guessed counts is 13% too fast.

| | this renderer, simulation | SIMT, two cores at 85 MHz | |
| --- | --- | --- | --- |
| the fullest view of `demo1` | 12.9 ms | 250 ms, 4 frames a second | 20 times |
| all, the three levels | 13.3 to 15.0 | 280 to 310, 3 to 4 | 19 to 24 times |
| hills, both | 14.8 and 17.3 | 145 and 164, 6 to 7 | 10 times |

- In favour of the SIMT side: `mesh` has one texture without MIP levels, here there are two and a level; and hidden pixels that are drawn first are not counted.
- Against it: `mesh` tests all 256 pixels of a tile for each triangle. With a better walk, 350 clocks an entry (a guess), it would be about 7 frames a second.
- **Its ceiling**: 109 instructions a pixel behind the edge test, 2 clocks for 8 threads: 14 clocks a pixel for both cores, 20 frames a second at 640 x 480 with one texture and no time for triangles. That is still 3 to 4 times slower than whole frames here.
- It takes 83% of the LUTs, this renderer with everything around it 32%.
- What it has for it: any shading, and transform and lighting on the board. Triangles and texture filtering are what it needs hardware for.
