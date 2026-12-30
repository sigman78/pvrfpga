# Geometry set-up on the board

2026-12-21. Step 2 of "Order under the cap" in `2026-12-30-performance-record.md`: the hardware takes the
frame of `sim/ref_model/indexed.hpp` (vertices, triangles, materials, tile lists) and sets
up the geometry itself. The binner is gone. Pass 2B is as it was and still reads a shading
record a triangle from the SDRAM; that is step 3.

## What is there

- `rtl/tile/tile_load.sv`: when a frame starts, reads the frame's header and then its
  parts from the SDRAM in order, a word a clock, into block RAM: positions (44 bits x
  4,096), triangles (44 x 4,096: three vertex numbers and the material), the materials'
  four switches that Pass 2A needs (culling, depth test, depth write), 301 offsets, and
  the entries (13 bits x 16,384). The attributes are stepped over. Counts beyond the
  limits are cut to them; the parts' addresses follow the counts the header claims.
- `rtl/tile/tile_setup.sv`: one triangle in 41 clocks from its number: three positions and
  the material's switches out of block RAM, the area's sign, culling or the exchange of
  two vertices, bounding box, edge functions with the tie rule, and the depth plane by the
  reciprocal of the area's top 16 bits (`rast_recip`, 16 of the 41 clocks) and a shift.
  The same arithmetic as `board_setup` in the model, bit for bit. Its output is the old
  geometry record, so the walk in `tile_hsr` did not change.
- `rtl/tile/tile_hsr.sv`: the fetch of a record from the SDRAM is replaced by a list entry
  from block RAM and a run of the set-up unit, one triangle ahead of the walk. Translucent
  entries are skipped; an entry that names no triangle is skipped and counted.
- `rtl/tile/tile_render.sv`: the load before the first tile; a tile's list is the entries
  between its offset and the next. Registers: `04` the loader's count of triangles (read
  only), `08` the frame's address, `28` the load's clocks, `30` entries passed over.
  `10` (the lists' address) is gone. `tile_binner.sv` is removed.
- Model: `fitting` cuts a scene to the leading triangles that fit the frame's limits;
  `board_records` gives the records as the board sets them up, and `render` takes the
  lists as given, so the image the hardware is held to is the model's from the same frame.
  A scene `mesh`: 4,050 triangles on 2,116 shared vertices.
- Bench (`tb_render.cpp`): loads the frame's words, and besides image and counters compares
  every record the set-up unit puts out with the model's, word for word. A frame `odd`:
  the mesh with two fifths of its triangles culled (one fifth by each sign), every seventh
  entry translucent, and three entries that name no triangle.
- PC: `pvr_ref export` and `frames` write the frame and the shading records (scene file
  version 3, frames file version 2); `hostlink.py render` and `play` send them and refuse a
  bitstream of the old kind. `test_core.py` draws its rectangles as two triangles each.
- Documents: `submission.md` (format, registers, steps, bandwidth), `2026-12-20-plan.md`, README, the
  architecture diagram.

## Numbers

Simulation, clocks a frame, the memory otherwise idle:

| Scene | Triangles | Vertices | Entries | Clocks | Of them the load | Frames a second at 83.33 MHz |
| --- | --- | --- | --- | --- | --- | --- |
| plain | 2 | 4 | 330 | 493,862 | 754 | 168.7 |
| demo (100) | 21 | 38 | 527 | 731,263 | 1,148 | 114.0 |
| small | 1,396 of 3,286 | 4,096 | 2,268 | 622,215 | 19,684 | 133.9 |
| town | 2,053 | 4,051 | 4,707 | 1,099,980 | 24,100 | 75.8 |
| switches | 2,056 of 2,157 | 4,096 | 5,119 | 1,198,788 | 24,667 | 69.5 |
| random | 1,512 of 1,591 | 4,094 | 6,680 | 1,492,498 | 24,570 | 55.8 |
| mesh | 4,050 | 2,116 | 7,026 | 1,133,977 | 26,650 | 73.5 |
| large | 318 of 443 | 704 | 7,310 | 2,166,389 | 11,081 | 38.5 |

`town` took 1,222,467 clocks with the binner and records (Pass 1 was 94,413 of them): 10%
fewer now. With a second reader on the memory (load 2) `town` takes 2,450,911 and its load
106,672; `mesh` 3,584,235.

Place and route: 88 block RAMs of 208 (42%), 63 multipliers of 156, 17,704 LUTs (21%).
The first placement gave 50 MHz. In order: the loader's multiplications of the counts (to
shifts and adds, in a register before use); the set-up unit's rounding shift (two clocks);
the offset out of its memory (a register); the positions out of theirs (a register); the
leading zeros (a register before the shift); the edge sum (two clocks); and last a
register behind each large memory, since a block RAM's word is 6 ns late and the 11
memories of a table are spread out. Each added clocks to the 35 the unit began with. Then
3 of 8 seeds meet 83.33 MHz (76.0 to 88.3); seed 1 is the Makefile's now, 88.28 MHz. The
slowest paths left are older ones (`u_shade.ty`'s reset, the host bridge).

## Faults put in on purpose

Thirteen at first, one at a time, against `odd`, `switches`, `town`, `small`, `live`.
Eleven were stopped by image or counters. Two were not: the rounding half left out of the
plane's steps, and a tie rule changed for an edge whose B is exactly one sixteenth. The
first changes depth by less than a unit and no pixel of these scenes; so the bench now
compares the set-up records themselves, and stops it (2,452 of 4,727 records differ), as
it does a fourteenth, a reciprocal with one bit less (1,220). The second was a fault no
scene can show (no edge is a sixteenth of a pixel long); a fifteenth, the tie rule reversed
outright, is stopped (152 records in `odd`, every one in `plain`).

## On the board

Run at 11:05 the same day, after the user gave this session the board (SRAM load, seed 1,
88.28 MHz; the flash not written). `hostlink.py test` and `memtest` pass. `render` of
`plain`, `town`, `live`, `mesh`, `switches` and `small`: the framebuffer read back is the
model's image in every pixel, and quads, shading records fetched and triangles loaded are
the model's; `live`'s 15 passes leave every texture word the model's. `play` of 600 demo
frames, there and back: 1,200 frames at 59.5 a second, no frame with a wrong count of
quads, frames 0 and 599 read back right.

Clocks a frame with the display reading the same memory (simulation without it in
brackets): `town` 1,193,380, 69.8 frames a second (1,099,980); `mesh` 1,348,436, 61.8
(1,133,977); `switches` 1,285,919; `small` 731,713; `live` 798,490; `plain` 525,365. The
frame's copy into block RAM is 31,260 clocks in `town` and 35,146 in `mesh`. `town` drawn
20 times stays between 1,175,170 and 1,193,380.

## Not done

- The set-up unit is sequential, 41 clocks, and runs once for every list entry, so a
  triangle in three tiles is set up three times. Where triangles are small (`mesh`) that
  is the time of Pass 2A. See `goal-10k-tri.md`, idea 16.
- The attributes cross the link and are not read: until step 3 a frame carries its shading
  twice.
