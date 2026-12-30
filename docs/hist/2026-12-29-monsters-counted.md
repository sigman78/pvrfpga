# Monsters, things and the gun, counted before they are drawn (2026-12-29)

Are 4,096 vertices a frame enough for a level of Quake 2 with what stands in it? `2026-12-29-quake2-list.md` had an estimate. This is the count, with the game's own models, on the PC: no code of the demo, the format or the gateware is changed.

**In short.** For nearly every view yes, for the fullest places no: 0.5 to 1.2% of the views are beyond, and the fullest frame found for a player on foot has 6,361 vertices (6,522 for the demo's flyer). About 60% of the monsters and things that would be sent are behind walls.
If the PC leaves those out, one of the 10,941 random views is beyond, and the fullest places still are: 4,873 on foot. In a fight it is one view in 20 to 50, by an estimate. **6,144 vertices would do for all of that but a fight at the very fullest place; 8,192 do not fit on the chip as it is.**

(Later, 2026-12-30: in `demo2` and `demo3` walls were drawn, and counted here, that are only there in the games of many. Without them views there have up to 318 vertices less, *counted*; what is said of `demo1` stands. `2026-12-30-walking-and-doors.md`.)

## What was counted

Real frames of `gl.py`: the level as the demo draws it (`AnimatedLevel`, joined within 4), and each model's triangles by the same draw calls, with a colour at each vertex and each skin a texture.

- **Where things stand** is from the level's file and the game's source: monsters and things of the chosen skill, on the floor, turned as the file says, in the pose they stand in. Two to seven monsters a level wait for a trigger and are not in it, nor are the ships. Things that lie about have their own models, not one in the middle as in the estimate.
- **What is sent** is what the game sends: all that touches a cluster that can be seen from within 8 units of the eye. Nothing else hides a model there.
- Triangles turned away are left out by the PC (the game has `glCullFace` for it).
- The gun is the blaster, which the player starts with: 151 vertices. The largest, the machine gun's, has 210 in the middle.
- **Medium is the game's default, hard has more monsters**: 0x200 in a thing's flags is "not on medium". The estimate had medium only.

## The count

Views from where things stand, any direction, level: 3,791 in `demo1`, 3,693 in `demo2`, 3,457 in `demo3`. Each cell has the least and the most of the three levels.

| | in the middle | 95% | beyond the limit |
| --- | --- | --- | --- |
| vertices, the level alone | 448 | 1,784 to 1,892 | none |
| **vertices, all of it, medium** | 813 to 921 | 2,675 to 3,166 | **0.5 to 1.0%** |
| **vertices, all of it, hard** | 856 to 973 | 3,122 to 3,371 | **0.9 to 1.2%** |
| hard, turned-away triangles drawn too | 1,002 to 1,146 | 3,922 to 4,260 | 4.1 to 5.7% |
| hard, without what is behind walls | 691 to 749 | 2,387 to 2,573 | one view, in `demo1` |
| triangles, hard | 697 to 785 | 2,552 to 2,726 | 0.0 to 0.2% |
| materials, hard | 94 to 100 | 122 to 159 | none (185 at most) |
| list entries, hard | 2,514 to 2,815 | 5,818 to 6,170 | none (8,432 at most) |
| kB, hard | 32 to 36 | 105 to 112 | |

**The fullest frames**, by going uphill from the fullest of many random views. The random views are at about a standing eye's height. *On foot*: the eye is 20 to 60 above the floor. *Flying*: anywhere, as in the demo; in `demo1` that is 128 to 191 above the floor. There may be a little more still.

| vertices, triangles; on hard | on foot | on foot, without what is behind walls | flying | flying, without what is behind walls |
| --- | --- | --- | --- | --- |
| `demo1` | **6,361**, 5,146 | **4,873**, 4,002 | 6,522, 5,243 | 5,253, 4,256 |
| `demo2` | 6,117, 4,548 | 4,436, 3,389 | 6,268, 4,651 | 4,551 |
| `demo3` | 5,818, 4,566 | 4,443, 3,485 | 5,831, 4,562 | 4,422 |
| on medium, the three | 5,910, 5,725, 5,834 | | 6,137, 5,775, 5,833 | |

On hard five or six searches a level flying, within 3% of each other, and four on foot: two of them for all that is sent, two for what a line reaches. In flight the 6,522 are 3,631 of the level, 1,720 of monsters, 1,020 of things and 151 of the gun.

- They are where the level is fullest anyway, and the random views beyond the limit are mostly full ones too: the level alone has 2,361 to 2,616 vertices in the middle of those, as many as in the fullest 1% of all views.
- Where the level alone is at its most, it and the gun leave 203 vertices in `demo1`, less than one soldier, and about 500 in the others, two soldiers. At 95% of the level's own there is room for nine.
- **The triangles are beyond their 4,095 as well** if all is sent. On foot and without what is behind walls they are not, by a little: 4,002.
- A frame has 186 to 207 kB at the fullest places, 14 ms on the link at its 14.8 MB/s.

**What one costs**, in the middle of many poses and directions, turned-away triangles left out:

| | vertices, triangles at 200 units | at 800 |
| --- | --- | --- |
| soldier | 223, 206 | 200, 170 |
| infantry | 229, 216 | 203, 182 |
| flyer | 176, 135 | 157, 110 |
| parasite | 289, 230 | 232, 170 |
| gunner | 310, 284 | 278, 235 |
| berserk | 323, 289 | 296, 241 |
| tank | 413, 325 | 389, 300 |
| a dead body that lies there from the start | 222, 180 | |
| an explosion: its model and 256 particles | 879, 376 | |

A dead monster stays, and costs as much as a living one. Being far away saves little.

## Behind walls

The level's table says what can be seen from *anywhere* in a cluster, so it lets much through: **36 to 42% of the models drawn have a corner that a straight line from the eye reaches**, and the others are drawn for nothing. The line goes through the level's tree of planes, and ends in rock; doors do not count as rock.

- Against pictures of the model, with and without the thing: 288 things, and none that changed a pixel was without a line. (15 had a line and showed nothing.)
- All lines of a view in one call: 0.8 ms in the middle, 1.9 at most, with 12 a thing. Those 12 miss 1% of the things that 60 find, so some more are needed, or better places for them.
- The game does not do it. It leaves out what is behind a door that is shut, by areas: at the place in `demo3` 1,317 of the things' 2,193 vertices, in `demo1` 294 of 2,697, in `demo2` none. The demo does not have that yet.

The models cost the PC about 0.9 ms a frame to turn and choose and 0.6 for the longer frame, in the middle, as the counting script does it.

## A fight: an estimate

Not played through. Three soldiers near by and one explosion, added to every view:

| beyond | 4,096 | 6,144 |
| --- | --- | --- |
| all that is sent, medium | 6.5 to 11.6% | 0.1 to 0.3% |
| all that is sent, hard | 11.1 to 13.4% | 0.3 to 0.4% |
| without what is behind walls, medium | 1.9 to 4.7% | none |
| without what is behind walls, hard | 3.6 to 5.1% | none (5,799 at most) |

These are the random views. The same fight at the fullest place of `demo1`, on foot, would be about 6,400 vertices and 5,000 triangles: beyond 6,144 as well, and beyond the triangles.

## What it means for the board

*Counted* in the bitstream of today: the vertices take 52 of the 168 block RAMs in use (positions 10 and a second copy 8, attributes 22 and 12), the triangles 20, the lists 13. 40 of 208 are free. With more vertices than 4,096 an index has 13 bits and a triangle 47, not 44: one more column of block RAM in both copies of the triangles.

| | More block RAMs, *estimate* | |
| --- | --- | --- |
| 8,192 vertices | 52 + 4 | do not fit |
| **6,144 vertices** | 26 + 4 | 198 of 208 |
| 6,144 vertices and triangles | 26 + 16 + 1 (a wider list entry) | 43: do not fit as they are laid out now |

**The vertices come first**: in the random views the triangles are beyond in 0.0 to 0.2%. The words of the frame have room: a triangle has 4 bits left over, and 3 are needed. Whether so full a chip still meets its clock is not known.

## How the counting was checked

- **Each of the 104 models alone**, whole in view, from three sides: exactly the triangles that cover a pixel's centre, worked out anew, and their vertices. (One model has one vertex less: two corners in the same place.)
- **Which way round**: all 104 are closed clockwise, by their volume and by the directions their vertices have.
- **Adding up**: level, gun and each thing counted by itself, against the whole frame, in 5,348 views: vertices, triangles and list entries the same in every one. So any choice of things can be added up later.
- **Pictures** on the model: monsters stand on the floor, with the right skins. They are of the game's data and are not kept here.

**What was wrong in the estimate**: 1.7 to 5.4% of the views beyond, and 7,079 vertices at most. It asked only whether a model's origin is ahead and then took all its corners, in view or not, and the level before its faces shared corners; the monsters that only hard has were not in it.
