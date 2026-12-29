# Faces that share their corners (2026-12-29)

The first thing on the list of `quake2-list.md`: the number of vertices, 4,096 a frame, was the first wall, and one view of `demo1` went beyond it. On the PC only: no change in the frame's format or the gateware.
**Not on the board yet.**

## What a corner needs to be one vertex

A vertex is its place, its coordinates in both textures and its colour. Where two faces meet, the place is the same and was all that I had looked at. The rest was not:

| | Before | Now |
| --- | --- | --- |
| Light map | a rectangle in a page for each face | one for a group of faces, that lie in it as they do on the wall (`sw/host/joined.py`) |
| Texture | `gl.py` moved the coordinates of each polygon by whole textures, to be near 0 | the group is moved once, when the level is read; `gl.py` moves only what is out of range (2,047 texels) |
| The same vertex twice | sent twice | found by comparing the finished words, whatever drew it (`same_rows` in `gl.py`) |

## The light does not always agree

Two faces share texels at their seam. The level's compiler worked out each face's light by itself: nine in ten of these texels are the same within 4 of 255, and 1 to 1.4% differ by more than 32. So the 24 to 26% that I had counted, by the place alone, are what
there is **if that is ignored**. Faces come into one group only if no two of it differ by more than a tolerance where both need the texel. Then no face shows a light further from its own than that: checked at 12 points of each lit face of the three levels. 0.00 at tolerance 0, at most 4.00 at 4.

That is the light in the game's file. The demo makes dark parts brighter (gamma 1.7) and doubles the light, so on the screen it is more: with 4, 99.9% of the points are within 8 of 255 and the worst is 23, on a white wall. With all joined 3% are off by more than 8, the
worst by 174. With 0 it stays 0.

600 random views of each level, whole frames; the last column goes uphill from the fullest ones, about 9,000 views:

| Tolerance | Vertices saved (`demo1`, `demo2`, `demo3`) | Materials, most (before: 141, 169, 202) | kB at 95% (before: 65, 73, 63) | Vertices, most found (`demo1`, `demo2`, `demo3`) |
| --- | --- | --- | --- | --- |
| nothing joined | 0.4, 0.6, 0.3% | 141, 169, 202 | 65, 73, 63 | 4,289 (the search before: 4,371), -, - |
| 0 | 10.7, 9.7, 9.4% | 142, 166, 202 | 59, 67, 59 | |
| **4** (default) | **17.1, 15.6, 16.2%** | 131, 158, 178 | 56, 64, 56 | **3,508, 3,455, 3,328** |
| 255: all | 26.8, 23.8, 25.4% | 106, 129, 146 | 51, 58, 51 | 3,079, 3,104, 2,888 |

**So the place that stood still is drawn**, with any of them. The materials went down too, which nobody had asked for: neighbours are in one page. The light maps take 5, 6 and 6 pages (5, 5 and 6 before). The PC takes as long as before (2.2 to 2.3 ms in the middle), and half a second more to read a level.

## The picture

On the model, 24 views of each level:

- **Sharing alone changes nothing**: the same picture to the bit with every vertex sent by itself, at every tolerance.
- The new coordinates round differently: 4 to 6% of the pixels differ, nearly all by one step of a colour; 1 to 6 in a million by more than 16 of 255. Tolerance 4 is the same in this as 0.
- A texture that is 960 texels from 0 is drawn as well as one at 0: 7.7 against 7.4 of 255 (rms) from the exact picture, with noise for a texture.
- A few pixels differ by more also at tolerance 0. Those looked into lie in triangles a third of a pixel wide, where coordinates come out far off; before, they read a neighbour in the page.
- **All joined**: 1% of the pixels differ by more than 8, 0.02 to 0.06% by more than 16 in two of the levels. Where it can be seen, it looks better: a hard edge in the light across a floor, where the compiler had cut it, is gone. It is not what the game shows, so it is
  not the default. `--join 255`; the user's to decide.

## Found on the way

- **Lights that are switched later**: whether two faces agree is judged with the lights as they are at the level's start. Faces with different lists of styles can disagree when one is switched. To be looked at when parts of the light maps are written anew
  (`quake2-list.md`); joining only faces with the same list would be the simple way.
- Through the program itself (`quake.py --model --at 110 515 13 --yaw 130`): 3,411 vertices, and a picture. With `--join -1` the same view is 4,175 and an error.
- `surfaces` in the sibling's reader says which faces are of one flat surface, but not whether they touch: the same floor can be at both ends of a level. A group here is what meets at corners.
- `bsp.py` stays as the sibling has it. `joined.py` puts its own light maps in place of the reader's, in a class made from it.
- Of 34 planted faults 33 are caught; the last one only changes the order in which different texels are written. Six got through at first: the made-up level had seams on whole texels only, and textures whose middle is a whole number.
