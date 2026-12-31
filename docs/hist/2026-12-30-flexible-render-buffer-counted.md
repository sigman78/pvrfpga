# What a flexible render buffer was counted by (2026-12-30)

Nothing built. The questions and answers behind `../flexible-render-buf.md`, as they stood in the log of `../goal-10k-tri.md` until the proposal was split off, with the numbers and the corrections one after the other.
The later ones correct the earlier: a plain ring of 2,048 is too small, the sizes are examples and no guarantee, 30 and 40 do go together. The bytes in the last entry are counted for a coding close to the one proposed;
those of the proposal are for the words themselves. The scripts are in `build/eight/ring/`, not in the repository.

- 2026-12-30: User: more vertices through the tile unit, with most data in the SDRAM and a unit that gathers each tile's triangles and attributes asynchronously; what speaks against it? Answer, *counted* on five large frames (`build/eight/gather.py`, `ring.py`, not in the repository): 39 and 40, new.
  A vertex is in 1.6 to 2.7 tiles, so a gather unit reads the geometry about twice, and a row change of 8 clocks for each jump makes it three times that if nothing is sorted. Sorted, and with the attributes of visible triangles only, it moves about as much as the loading does today (*estimate*: 1.5 to 1.9 ms against 1.3 to 2.5).
  It does not make the tile unit faster: there the geometry set-up is the limit, 41 clocks for each triangle in each tile, some 0.46 of the 1.23 million clocks of `demo1` all in view (16). And the link before both (38).
- 2026-12-30: User: the ring (40) against the batches, what is won and what gets harder; more work for the PC is welcome. *Counted* on the same five frames with the clocks of each tile from the simulated gateware (`build/eight/ring/`, not in the repository, to be kept; the drawing by this reckoning is 0 to 4% longer than the gateware's). **This corrects 40 as first written:** a plain ring of 2,048 is too small once the loader needs room to run ahead (up to 14% of the vertices sent twice, up to 0.9 ms of waiting); it takes 3,072 places. If the PC picks the places, 2,048 are enough: at most 1,723 vertices, 1,164 triangles and 103 materials are needed at once, with eight tiles of lead.

  | | today, batches of 4,096 | two halves of 2,048 | plain ring of 3,072 | the PC picks, 2,048 |
  |---|---|---|---|---|
  | words against today | | +4 to +13% | -2 to -3% | -2 to -6% |
  | sent twice, vertices | 3.7 to 7.5% | 8 to 22% | 0 to 4.9% | none |
  | block RAMs for vertices, triangles, lists | 67 | 67 | 40 | 29 |
  | board, `demo1` / `demo2` / `demo3` all in view, at best | 15.1 / 13.2 / 13.6 ms | 13.0 / 11.2 / 11.4 | 12.5 / 10.7 / 10.9 | 12.5 / 10.7 / 10.9 |
  | board, fullest view / finer hills, at best | 13.2 / 18.1 ms | 12.3 / 17.0 | 11.8 / 16.7 | 11.8 / 16.7 |

  "At best": 0.73 words a clock, and the drawing not slowed. It is slowed: with another reader of 384 words a display line at the first place of the memory (140,000 to 210,000 words a frame) the simulated gateware draws 6 to 18% longer. For as many words as the frames have that leaves 0.3 to 1.7 ms of the gain (*estimate*).
  The batches already have no limit a frame. The store has one for a tile and what is alive around it: 2,048 vertices and triangles (the fullest tile counted: 874 and 606); beyond that the PC sends things again.
  To count before the format is settled: distances as indices (30: 3 bytes a triangle fewer) go with a plain ring, not with places that the PC picks.
- 2026-12-30: User: the numbers of 40 come from Quake; the target is general 3D, any reasonable workload has to be handled. So the sizes counted above are examples and no guarantee. The rule: **every scene is drawn right, whatever it has; an awkward one only takes longer.** *Counted* on 14 made scenes (`build/eight/ring/general.py`: land, one model of 10,000 triangles from 460 pixels down to 50, crowds, flat shading, particles, leaves, loose triangles up to 500 pixels, 1,000 materials; up to 29,000 triangles and 88,000 vertices), a store of 2,048 filled by the PC against batches of 4,096:
  all 14 fit. 12 of them send nothing twice, for 8 to 9% fewer words at the middle (from 1% more to 25% fewer). 3,000 triangles of up to 500 pixels: 7% of the words again (batches: 53%). 1,000 materials in no order: 12% again (batches: 80%). A store of 4,096 helps only the 500-pixel triangles.
  What fills the store is large triangles, which live through many tiles, and crowded tiles, not the number of triangles in the frame. If it is full, the PC first lets the loader wait, then sends things again.
  A single tile that needs more than the store (over 2,048 triangles, or some 680 with no vertex shared) cannot be drawn; today that is so over 4,096 (`FrameTooLarge`). The fullest tile of these scenes: 1,370 triangles, 1,088 vertices.
  What limits these scenes first is the link (9 to 160 ms, 12 words a vertex); with large triangles over one another the geometry set-up is as long (21 to 25 ms, 16).
- 2026-12-30: User: a tile is drawn at most once; that rule stays. So no tile in parts, and what one tile may use is a limit of the board, set by the store's size. The PC knows it before it sends anything and refuses the frame, as today.
- 2026-12-30: User: measure it (which numbering goes with the smaller format). *Counted* on the five large frames and 17 made scenes, two of them with vertices that have two textures and a colour (`build/eight/ring/format.py`, `show.py`), all with one coding: vertices of 18 or 20 bytes (29a, 35), 24 with both, corners a byte or three (30), lists as steps in the order of drawing, a byte for a run of new triangles (31), 2 bytes for each run of places. Each frame was played back into a store: every tile finds its own triangles and vertices. The bytes are counted, not packed and unpacked.

  | bytes against today's format, the middle (best to worst) | batches of 4,096 | plain ring of 3,072 | the PC picks, 2,048 |
  |---|---|---|---|
  | vertices as now | -10% (-25 to +2) | -16% (-40 to +40) | -21% (-40 to -11) |
  | exact smaller vertex (29a) | -22% (-29 to +2) | -26% (-40 to +40) | **-26% (-40 to -15)** |
  | rounded vertex (29b) | -29% (-37 to -6) | -33% (-45 to +28) | -32% (-45 to -22) |
  | block RAMs, vertices as now | 67 | 43 | 29 |

  My recommendation: the PC picks. The ring is up to 5% smaller, mostly within 2%, and at worst 78% larger (500-pixel triangles), with 14 block RAMs more. That 30 and 40 do not go together was wrong: a distance in places does nearly as well as one in numbers.
  Most of the saving is the smaller format; the picking adds some 5% over batches at the middle, 36% with 1,000 materials. Vertices are 56 to 91% of what is left. All of `demo1`: 215 kB and not 297, 23 ms on the link as it is now and not 32 (*estimate*). Then the PC is the limit (23 ms today, and the picking takes 4 to 9 ms in numpy where cutting takes 3 to 4): that part should be C++.
  A vertex with two textures and a colour takes two places, so a tile holds 1,024 of them.
  Not counted: the logic that takes the bytes apart in `tile_load`; how much longer the two scenes with little lead are drawn (500-pixel triangles, 1,000 materials). A correction: the made scenes have 9 words a vertex in today's format, not 12, so the first 14 are 7 to 148 ms on the link, not 9 to 160.
