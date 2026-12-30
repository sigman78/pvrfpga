# A frame in batches of tiles (2026-12-30)

Idea 24 of `goal-10k-tri.md`, built: a picture that is too much for one frame description is sent as several, each for a run of the 300 tiles. **8,000 triangles are 13 to 18 ms a frame in simulation, with the block RAMs and the frame format of before, and the board draws them in the same time. All pictures there are the model's too.** With the PC's part it is 17 to 18 frames a second for a whole level of Quake 2 in view, as making and sending a frame take turns.

## What it is

A batch is an ordinary frame description (format 10, unchanged) with the lists of its own tiles and only the triangles, vertices and materials these name. All batches of a picture are drawn into the same colour buffer, one after the other. No depth or colour goes out and in again, since no tile is in two batches.

- **Gateware** (`tile_render`): a register, `TILES`, has the first and the last tile and whether the tiles are taken by rows or by columns; `CTRL` bit 2 says that only these are drawn. Without the bit everything is as before. A run that ends before it begins goes on to the last tile, so that no value makes the renderer hang. Not for render targets.
- **PC** (`gl.py`): takes the tiles in order until the next would be beyond 4,096 vertices, 4,095 triangles, 256 materials or 16,384 entries, and begins the next batch there. A frame that fits is sent as before, in one piece. `liveboard.py` draws a batch while it sends the next, into two places by turns, and shows the picture after the last. A bitstream without the register is noticed (it reads 0), and a frame that is too large is refused there as before.
- **What one tile needs has to fit into one batch.** The fullest tile counted has 323 vertices.

**By columns the PC need not order anything anew**: the lists are found by the tile's number, whatever order the tiles are drawn in. (I had said that it must.)

## The large frames

The frames of `2026-12-30-eight-thousand-triangles.md`, now cut by `gl.py` itself, by columns, and drawn by the simulated gateware in one go, with the display's reads. By rows: the cutter of the trial. (`large.py` and `pctime.py`, which make these frames and take the times, are in `build/eight/`, not in the repository, as their frames have the game's textures in them.) **All are the model's picture in every pixel, and both ways of cutting give the same picture.**

| | triangles | batches | vertices sent, columns and rows | ms, columns | of it loading | ms, rows |
| --- | --- | --- | --- | --- | --- | --- |
| the fullest view of `demo1` | 4,065 | 2 | 5,040 and 5,079 | 12.7 | 1.4 | 12.8 |
| the same, models behind walls sent too | 5,044 | 2 | 6,044 and 6,074 | 13.2 | 1.6 | 13.3 |
| all, `demo1` | 7,929 | 3 | 9,824 and 10,846 | 14.8 | 2.5 | 15.0 |
| all, `demo2` | 7,634 | 3 | 9,773 and 10,284 | 13.2 | 2.5 | 13.3 |
| all, `demo3` | 7,856 | 3 | 10,338 and 10,560 | 13.5 | 2.7 | 13.6 |
| hills | 6,825 | 2 | 3,758 and 3,829 | 15.5 | 1.1 | 14.8 |
| finer hills | 8,620 | 3 | 4,772 and 4,961 | **18.1** | 1.3 | 17.3 |

Columns are a little quicker in the game's frames and 5% slower in the hills. These times are the gateware's alone: the PC's answer between two batches is not in them.

## Checks

In simulation or on the PC; the board has a section of its own.

- **Nothing changes without the bit**: 63 scenes, every log with its counts equal to the version before.
- **Cut small on purpose**, at 700 vertices a batch: 62 scenes by columns (200 batches) and by rows (245), each the uncut picture in every pixel, with the next batch written while one is drawn. `odd` is not among them: its lists are broken on purpose, so it cannot be cut. The clocks are 1.019 and 1.030 times those of the whole frames. `make sim-render` has eleven of the scenes both ways.
- **Whole frames by columns** instead of rows: the clocks 1.002 times on average, 0.918 to 1.096 in one scene; 1.10 times the texture blocks.
- **Through the PC's port** (`test_core.py`, with the display on): a run from the middle of one column to the middle of the next, drawn over a picture with another background; the tiles in front, behind and beside keep what they showed.
- **Eight values of `TILES` that make no sense**: each ends, and the frame after it is whole.
- **Ten faults put in on purpose, all found**, and the versions without a fault pass: in the gateware the run's end ignored, a run that never ends, a run for a render target, a wrong list for the first tile, the bit taken as always set; in `gl.py` the second material not renumbered, a limit taken as one less, the materials not counted, a batch written over the one being drawn; in the model's cutter the second material not renumbered.
- **Five more in Pass 2A's rewritten stage**, with the assertion on it taken out: four are seen by two to eight of eight scenes. The fifth, tags and depths written in the second pass too, changes nothing: by then the set has changed hands, and what is written is cleared before the next tile.

## The clock

83.33 MHz in **16 of 16 placements, 84.93 to 93.60 MHz**, middle 88.67 (one copy, the same seeds: 16 of 16, 84.75 to 91.95). 148 block RAMs and 121 multipliers as before, 44,666 LUTs and carries (44,668 before).

The first version met it in only 10 of 16, 79.35 to 90.07. The new registers were not in the slow paths. Five of the six that failed did so on the way from the depth comparison of Pass 2A to the write enables of its memories, in a file that had not been changed (the sixth in the shading set-up). It was no bad luck: synthesis had arranged it anew, and the longest way there had 9.3 levels of logic and not 8, 10.3 and not 9 to `qd_valid`.
So the comparison got less behind it: whether the pixel is inside, which pass it is and what makes it win are combined in the clock before, in one bit for each pixel of the quad and each use, and the comparison's result is only gated by them. 7.3 and 7 levels, and the path is no longer among the slow ones. No clock more: all 63 scenes have the logs of the version before, to the last count.

## What the PC takes

Middle of 35 frames, `gl.py` alone:

| | to make the frame | of it cutting |
| --- | --- | --- |
| the fullest view of `demo1` | 8.3 ms | 2.3 ms |
| all, `demo1` | 16.3 | 3.3 |
| all, `demo3` | 17.3 | 3.5 |
| finer hills | 17.4 | 2.5 |

What to draw (which faces are seen, where the monsters are) is not in it, nor is the sending: 160 to 325 kB for these four.

## On the board

2026-12-30, `build/batches2/top_ulx3s.bit` (seed 3, 88.60 MHz, all four clocks met; SRAM only). `build/batches/` is the slow first version, never loaded.

**What there was before is as it was.** The 30 steps of `2026-12-29-one-copy.md`, all right: both links, `memtest`, 17 scenes of 100 frames, five views of Quake. `--bench 50`, overlapped: 59.4 and 59.5 frames a second (59.5 and 59.3 with one copy), the board draws 6.9 and 6.6 ms in the middle (6.9 and 6.6). 400 frames of each of ten scenes: the middle within 0.2%.

**The large frames**, 60 pictures each way, the view turning by half a degree and all that moves moving; the last one read back: **the model's in every pixel, in each of the ten lines.** With the last batch left out on purpose 64,082 pixels differ.

| | batches | kB | the board draws | sending | `gl.py` | frames a second, one at a time | overlapped |
| --- | --- | --- | --- | --- | --- | --- | --- |
| the fullest view of `demo1` | 2 | 161 | 12.3 ms | 15.3 ms | 8.0 ms | 23.4 | 25.4 |
| the same, models behind walls sent too | 2 | 190 | 12.9 | 17.6 | 9.8 | 24.9 | 27.9 |
| all, `demo1` | 3 | 309 | 14.5 | 27.4 | 16.7 | 17.4 | 17.3 |
| all, `demo2` | 3 | 311 | 12.8 | 24.2 | 18.3 | 16.8 | 17.9 |
| all, `demo3` | 3 | 332 | 13.3 | 25.4 | 16.9 | 16.5 | 18.3 |
| hills | 2 | 128 | 15.2 | 10.7 | 10.0 | 26.4 | 36.2 |
| finer hills | 3 | 161 | 17.8 | 13.4 | 19.7 | 18.7 | 21.3 |
| the fullest view, at most 700 vertices a batch | 10 | 216 | 13.1 | 20.8 | 8.6 | 20.8 | 22.0 |
| `demo3`, 1984 912 -442, at most 700 | 4 | 86 | 8.9 | 10.7 | 4.9 | 37.5 | 42.7 |
| `demo2`, -96 -160 22, at most 500 | 1 | 19 | 6.1 | 3.6 | 1.5 | 55.6 | 59.5 |

(Middle of each; the times are of the overlapped ones. The views turn, so they are not quite those of the table above.)

- **The board draws as fast as in simulation**, and 8,000 triangles in 13 to 18 ms are 55 to 77 a second for it alone.
- **The PC is what is slow.** Of the 55 to 58 ms of a whole level it chooses what to draw for 7 (*measured* without the board), makes the frame for 17 to 18 and sends it for 24 to 27, one after the other; the rest goes for the end of the drawing and the wait for the display.
- I had said about 20 frames a second for it as it is (*estimate*): it is 17 to 18.
- The fullest view of `demo1` had to leave out the farthest models before. Now all are there, at 25 a second.

## Open

- **Sending in a thread of its own** on the PC, while the next frame is made: 23 to 25 ms of the PC and 24 to 27 of the link would lie beside each other, some 30 to 35 frames a second (*estimate*, a little less than the 35 said before). For more than that fewer bytes (ideas 29 to 31 and 35) and less work in `gl.py`, both. A queue on the board (idea 25) would take the PC's answer between batches out.
- The C++ API (`sw/pvr/gpu.hpp`) does not cut; it refuses a frame that is too large, as before.
