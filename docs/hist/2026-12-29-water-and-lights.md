# Water that ripples, lights that flicker and flash (2026-12-29)

The user missed both on the first flight through the basement of `demo1`: the demo showed a level at one moment. On the PC only: no change in the frame's format or the gateware. On the board since the same day.

    python sw/host/quake.py PAK                                        # fly: it moves
    python sw/host/quake.py PAK --still                                # as before
    python sw/host/quake.py PAK --model --time 8.7 --at 56 -101 28 --yaw 280 --out build/view.png      # one moment

## What there is

`sw/host/animated.py`, by the rules of the game's published source. Everything depends on the time alone, so the same time is the same picture, on the board and on the model.

| | How | In `demo1` |
| --- | --- | --- |
| **Water** | cut along every 64th unit, triangles about the middle of each piece; the texture coordinates of each corner go to and fro by 4 texels (`EmitWaterPolys`) | 102 faces, 1,768 triangles |
| **Lights by a pattern** | a letter for each tenth of a second (`"mamama"`: a strobe) | styles 4 and 6 |
| **Lamps on timers** | the game's timers, relays and delays, with chance from a seed: 0.1 s of light every few seconds | 5 lamps |

**What waits for the game stays as it is at the start**: in `demo2` and `demo3` lamps wait for a door, a button, a monster or for the player to walk by. The blue tint under water is not there either.

## The light maps

A face has a light map for each style of light that falls on it, and shows their sum. When a style changes, the sum is worked out anew and written over the old one in the texture. As in the game, that is done for the faces that may be seen from here, when they are seen.

- `gl.py` has `glTexSubImage2D` for it. It keeps a copy of such textures, as a driver does, and **sends only the words that are others than before**. Textures are in Morton order, so a rectangle is many runs of words; where the gap between two is 48 words or less it is sent too, for fewer writes.
- `joined.py` puts the light maps that change together, on shelves of their own: one page of each level has them all, in 38, 20 and 40 rows. All that one place can see, 204 light maps at most, written at once: 1,656 writes as rectangles one by one, 45 now, and 18 kB.
- The first plan had two copies of these light maps, one for the frame that is drawn and one for the next. Not built: `LiveBoard` waits with a texture until the frame before is done. Overlapped, it waits so about ten times a second, and no frame is late for it (below).

**Joining faces had to be stricter.** Two faces were joined if their light agreed at the level's start. All five lamps are off then, so their light had never been compared. Now they need the same changing styles, and the differences in each of those count, all added up. It costs 0.3% of the vertices in `demo1`, and nothing that shows in the others.

## What it takes

*Counted*, on the PC and the model:

| | |
| --- | --- |
| Light maps written | in 7% of the frames at 60 a second; then 3.3 kB in the middle, 5.5 at 95%, 9.5 at most |
| The PC | 0.13 ms a frame more on average, 0.54 in a frame that writes light maps |
| Vertices, near water | 26 to 55 more in the middle, 355 at most |
| The fullest frame found | 3,742 of 4,096 vertices (`demo1`, 75,000 views; 3,472 and 3,442 in the others, about 30,000 each), from 3,508 (190,000 views) |
| Reading a level | as long as before, about a second |

## How it was checked

- **The light**: each of the 875 faces whose light changes, at random points, in 60 states of the lights, against its own light maps worked out from the file again: 4 of 255 off at most. (Measured, not certain: joining allows 4 for lights as bright as in the file, and pattern 6 goes to 1.33 of that.)
- **The memory**: 13,000 frames at random places and times, forwards and back. 19,974 light maps compared with those of a view made at that very time: every word.
- **Cracks in the water**: 292 views near water, still and moving: no pixel more with nothing in it. That does not show a crack with a floor below, so also with water of one loud colour, against the same water uncut: 106 views, some 10 million pixels.
  101 pixels inside the water are odd: 80 only in the uncut water (drawn twice), 18 only in the cut one, 3 in both. They are where a corner of one piece lies on another's side (23 places in the three levels). The game has those too.
- **The whole program** with the real levels, through the bytes of the FT232H to a board that has the model for a renderer: every pixel, at six places and times, in both orders. `--compare` draws the four tenths of a second before on the board, not on the model, so what has been written over is compared with what was never written over.
- `sim/cocotb/test_animated.py`, 32 tests, and more in `test_gl.py` and `test_liveboard.py`. 71 planted faults: nine got through at first. One of those was in code that did nothing, and went; the others are caught now.

**What this cannot show** is the texture cache: neither the stand-in board nor the model has one that can hold something old. That was for the board.

## On the board

The same day, with the bitstream as it was.

- **`--compare`: the model's picture, every pixel**, at nine places and moments of `demo1` and `demo3`, five of them in both orders. No byte lost.
- **The texture cache forgets.** At first this was looked for in the wrong place: with the bit that says so held back on purpose, the picture was right all the same. A frame there reads 2,000 blocks through a cache of 512, and old light is pushed out by itself.
  Close to a wall (`--time 8.75 --at 92.4 -425.2 22.7 --yaw -185 --pitch -80`, 68 blocks) the picture without the bit is wrong in 305,908 of 307,200 pixels, and right with it. (At two more such places the light was the same in the first and the last frame, so nothing could show.)
- `--bench 40`, moving, still, still, moving, load 13:

| | moving | still |
| --- | --- | --- |
| one at a time | 49.7 and 50.2 a second | 51.0 and 52.4 |
| overlapped | 59.8 and 59.7 | 59.5 and 59.5 |
| the board draws, middle and most | 6.8 to 6.9, 9.3 ms | 6.9, 9.2 ms |
| kB at 95% | 69.2 | 66.5 |

- Few of those frames write light maps. So also ten seconds each where the most lights change, 130 light maps, turning slowly: one at a time **41.4 a second and not 45.8**, overlapped 59.5 with both and no frame late. **Two copies of the light maps are not needed.**
- The gap in `tex_sub_image_2d`: 6, 16, 48, 128 or 400 words, a step of the lights took 2.0 ms with each, 1 ms of it the question whether it is done. It makes no difference that this can show; 48 stays.

## Found on the way

- **A corner cut twice was not the same from both sides.** New corners of the water were rounded to 1/1024 of a unit, to be the same in both pieces. On a slanting edge the second cut began at a rounded corner, and some came out 1/1024 apart. Now each is worked out from the whole edge, always from the same end, without rounding.
- **The table of sines in the source has 8 for its height, and the game halves it when it starts.** Read alone, the file with the water gives waves twice as high.
- JoinedLevel moves a group's texture by whole textures, so that its coordinates are small. For a wave that is wrong: it goes by the place in the level, and 64 texels are not a whole number of its periods. So first the wave, then the move.
