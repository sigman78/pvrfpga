# A level of Quake 2, by keyboard, on the board (2026-12-29)

Step 2 of the demo (step 1: `2026-12-29-quake-level-on-the-model.md`). Written and tested without a board first; then the board drew the model's picture at the first try.

    python sw/host/quake.py PAK                  # fly through it
    python sw/host/quake.py PAK --compare        # one picture, on the board and on the model
    python sw/host/quake.py PAK --bench 40       # what frames take at 40 places

The bitstream is the one with the FT232H link, as `lagoon` used it: no change in the gateware.

## What there is

- **`sw/host/liveboard.py`**: the board in the model's place, below `gl.py`. Textures go over once. Each frame's words go into one of two places, and are drawn into one of three framebuffers.
- **`quake.py`**: a window (pygame, new among the dependencies) that has the keys, the mouse and the numbers. The picture is on the board's screen. Flying, without collisions, as nothing here knows what is solid.
- A frame beyond the limits is left out and said, with the place; the one before stays on the screen.

## Two ways to order the work

| | one at a time | overlapped (`--overlap`, key O) |
| --- | --- | --- |
| | make, send, draw, show, then the next | the next is made and sent while this one is drawn |
| Lag | least | longer: a frame waits for the one before it |
| Frames a second | the times add up | better where a frame takes longer than a refresh of the screen |

One at a time is the default, since lag is one of the things to find out. A frame that is ready within one refresh waits until it is on the screen before the keys are read for the next.

## What is measured

For each frame: choosing the faces, making the frame, sending, the board's drawing time by its own counter, the time from one frame to the next, triangles, vertices, kB. And **the lag from reading the keys to the first line
of the picture on the screen**. The board has no clock that the PC can read, only a count of refreshes. `DisplayClock` finds when it counts from many answers to "which one is it now": each leaves a little less room.
It has to ask around the moment of the count; asked always at the same phase, as at a steady 60 frames a second, it learns nothing.

Not in the lag: the keyboard and its USB, the window system before the program sees a key, the screen itself, and up to 16 ms more for the lower lines. And a picture handed over in the 1.1 ms after the count is
said to be seen a refresh later than it is. If frames end at any time, that is one in fifteen: it leaves the median alone and lifts the 95% a little.

At the end `--compare`, `--bench` and flying say whether every byte arrived, and whether a line of the display came too late.

## Found: the display counts before it takes

`FRAMES` counts when the vertical sync begins (line 490), and `FB_BASE` is taken when line 0 is fetched, at line 524: **1.1 ms later**. A program that sees the count change believes that its last picture is on the
screen. If it hands over the next one within that time, the last is never shown. `LiveBoard` waits that long before it hands over.

**`hostlink.py live` does not, and `play` does the same by its look**: at 14 to 16 ms a frame, as `lagoon` has, pictures are handed over just about then. Some may never have been shown, and nothing says so: "3,600 frames at 59.5 a second" counted
those drawn. No picture is ever torn by it. Not changed here, and not measured; it is in `2026-12-20-plan.md`. The stand-in board of `test_hostlink.py` had both at the same moment, so no test could show it.
A register that says which picture is taken would settle it better than waiting: with the hardware's swap, `2026-12-20-plan.md`.

## How it was checked

`sim/cocotb/test_liveboard.py`, 30 tests:

- On the stand-in board of `test_hostlink.py`, with the display as the RTL has it. It refuses a frame written over while it is drawn, a register of the renderer written then, and a picture drawn into that is
  on the screen or next. Every frame is drawn once and shown, in both orders and switching between them; the lag is held against the stand-in's own time; the window's loop is flown by keys, with pygame's dummy screen.
- The program as it is started, through the bytes of the FT232H, to a board that has the reference model for a renderer: `--compare` finds the model's picture, one wrong pixel, one lost byte, an older bitstream.
  By hand the same with the real level.
- 56 planted faults, all caught; 16 of them in what came after the first flight. On the way there some got through: most were missing tests, three were code that did nothing, and went.

## On the board

The start of `demo1`: **the model's picture, every pixel**, and every byte arrived. `--bench 40`, 240 frames in each order, turning by a degree each:

| ms | one at a time: median | 95% | most | overlapped: median | 95% | most |
| --- | --- | --- | --- | --- | --- | --- |
| choose faces and make the frame | 2.3 | 3.4 | 4.2 | 2.3 | 3.3 | 3.8 |
| send it | 1.9 | 5.3 | 6.7 | 5.5 | 9.3 | 11.4 |
| **board draws** | **8.1** | 10.9 | 11.8 | 8.2 | 11.0 | 11.8 |
| from frame to frame | 17.0 | 34.0 | 34.0 | 17.0 | 17.0 | 18.0 |
| **keys to screen** | **22.3** | 34.4 | 42.2 | **49.2** | 49.7 | 49.7 |

**51 frames a second one at a time, 59.6 overlapped**, which is every refresh. 431 triangles and 28 kB in the middle, 1,792 and 99 kB at most.

- **Drawing is not what limits it**: 11.8 ms at most of the 16.8. One at a time, the PC, the link and the board wait for each other, and the heaviest views miss a refresh.
- Overlapped costs 27 ms more lag, more than a refresh and a half, though the drawing has 5 ms to spare: the next frame is begun as soon as it can be, and then waits for the screen. Begun later it would be seen as soon. Not tried.
- Beside the drawing the largest frame, 99 kB, takes 11.4 ms: the link carries more there than was feared in step 1.

Flown by the user, five minutes, 2,038 frames drawn: 29 ms from keys to screen in the middle, drawing 14.3 ms at most.

## The first flight stood still

The user: "it hung when I moved the camera slightly up". It was neither the board nor the link. Up went through the ceiling, and **from inside a wall nothing says what is hidden**: the level has a list for each of its places of what can be seen from there, and
outside there is none, so everything is drawn. 11,460 vertices and 284 materials are beyond the limits; the program left out frame after frame, 3,257 of them, and said so in the terminal only.

- The eye now stops 8 units from a wall and slides along it. Doors and other parts that move it still goes through.
- The window says so if a frame is not drawn.
- The mouse is taken when the window is clicked, not before; and flying ends by itself after five minutes (`--minutes`), since others wait for the board.

Step 1's survey had looked from where things and monsters stand only. Now 55,456 views from anywhere inside the three levels, up and down too: none of these beyond a limit, at most 1,991 triangles, 3,445 of 4,096 vertices, 200 of 256 materials, 6,084 entries.
**Corrected the same day:** a search that climbs from the best views found a place inside `demo1` with 4,371 vertices, where the picture still stands still (`2026-12-29-quake2-list.md`). A random sample gives no bound.

A second flight with that, one minute: 2,974 frames, **every one drawn**, 50 a second one at a time; 28 ms from keys to screen in the middle, 44.5 at most; the board draws 9.1 ms in the middle, 15.2 at most;
1,939 triangles and 108.5 kB at most; every byte arrived.

## Next

Step 3: the list of what is slow and what is missing, `2026-12-29-quake2-list.md`.

## The missing sky

Found by the user on the sibling's board, and here too, as the loader was a copy: 86 of `demo1`'s 214 sky faces are marked as sky and as not to be drawn, and the second mark won. In 17 of 330 views from where
things stand there were pixels with nothing, 8% of the picture at most. With the sibling's repaired loader (vgafpga aa073e3) 3 are left: two of up to 3 pixels, and one from 4 units under a ceiling, where the near plane cuts it and
where one cannot fly. Its tests of the loader are here now (`sim/cocotb/test_bsp.py`), and one more: in a closed room no pixel is left out. The tables above and in step 1 were made with the old loader; a sky face adds next to nothing to them.
