# The frame's block RAMs placed by hand

2026-12-21. After step 4 one seed of eight met 83.33 MHz. Now all eight do, with no change
to the RTL: a hook tells nextpnr where the block RAMs of the frame's memories go. The idea
is the vgafpga session's ([vgafpga's `docs/timing-notes.md`](https://github.com/sigman78/fpga3d/blob/main/docs/timing-notes.md)), sent over at the user's word.

## What was measured first

A hook before routing wrote every cell's place and every net's ends for seed 5 (the one
that met the clock), and the wire was summed by net name (half the perimeter of a net's
box, in tiles):

- Block RAM read data was 13% of all wire: less than in vgafpga (36 to 44%), so the chip is
  not congested by it. But the nets of the frame's memories were 40 to 51 tiles long each,
  and each is one RAM's output going to one register.
- The attributes' 22 RAMs stood in the two lowest RAM rows at the left (y = 70 and 82, x 24
  to 62); the registers' middle was at x 81, y 36. Triangles and positions were spread over
  the whole of the top row, x 8 to 116. The second row (y = 46), in the middle of the
  logic, was nearly empty.

So the placer puts the logic first and gives the RAMs what sites are left. A RAM's output
comes 6.2 ns after the clock; 50 tiles of wire behind it do not fit in the 5.8 ns that
remain.

## What is there

`scripts/ram_floorplan.py`, given to nextpnr with `--pre-place` by `make seeds` and `make
bit` (`FLOORPLAN` in the Makefile). It gives sites to 76 block RAMs, side by side from the
right in two rows, six sites at the right end left free:

- the top row (y = 22): Pass 2A's two sets of depth and tag memories, its triangles, its
  positions;
- the second row (y = 46): Pass 2B's triangles, the attributes, Pass 2B's positions.

Every other RAM is the placer's. If a memory named in the hook has no RAMs by that name,
the run stops.

vgafpga's other half, the choice among four RAMs before the first register, has no place
here: those memories are deep, and several RAMs hold the same bit; ours are wide, and each
RAM holds other bits of the word.

## Numbers

Eight seeds, the same netlist:

| | Meet 83.33 MHz | Worst | Middle | Best |
| --- | --- | --- | --- | --- |
| placer left alone | 1 of 8 | 73.84 | 80.84 | 84.92 |
| RAMs placed | 8 of 8 | 88.10 | 90.21 | 94.06 |

Seed 7 is the Makefile's now, 94.06 MHz. With the hook (seed 7) all wire is 273,790 tiles
for 299,243, RAM read data 7% of it; an attribute net is 14.5 tiles for 50.9, a depth and
tag net 7.2 for 33.8. The slow paths are logic again: the walk's list word, the shading's
queue, the MIP word's sum; none below 88 MHz.

Still long, and not placed: the materials' two RAMs (41.7 tiles a net) and the texture
cache's tags (50.5). They are not among the slow paths.

On the board (15:20, both vgafpga sessions' "ok, free", SRAM only, released after): `test`,
`memtest`, `render` of `town`, `live`, `mesh`, `fine`, `looks` the model's image in every
pixel, `play` of 600 demo frames at 59.5 a second, frames 0 and 599 read back right.

## Not done

- 100 MHz was not tried. The worst of eight is 88 MHz, so it is not a seed away.
- The hook knows the memories by name; a rename stops the build until the names in it are
  put right.
