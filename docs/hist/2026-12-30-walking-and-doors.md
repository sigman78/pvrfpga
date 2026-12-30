# Walking, doors, and a sign for what is slow, in the Quake demo (2026-12-30)

`quake.py` begins on foot now, doors open and are drawn moving, frames overlap by default, and the window says what keeps the frame rate from its target. All of it on the PC: the bitstream is the same,
`build/batches2/top_ulx3s.bit`. Committed as `3bdc0fd`, and then run on the board (below).

## Walking

- `sw/host/player.py` is the sibling's (vgafpga, 67ae232), unchanged: the game's measures, collisions with the level's brushes, stairs, jump, crouch, water, ladders. `bsp.py` reads the brushes for it, and says for each face which part of the level it belongs to.
- Keys and gamepad are the sibling's too: A or space jumps, B or C crouches, **Y or N flies and walks again**. Overlap has moved from Y to Start (O on the keyboard, as before). `--fly` begins in flight.
- **Landing is ours** (`Visit._landed`). In flight the eye comes as near as 8 units to a floor, a player's eye is 46 above it, and what one is in does not stop one: one would fall through the floor. So the body is put at the nearest place where it is in nothing, always about the eye, and crouched if there is no room else; where there is none it stays in flight. *Counted*: of 4,500 landings at random places near where things stand in the three levels, 108 stay in flight and none falls out of the level.
- A move takes the PC 0.3 to 0.5 ms in the middle and 1.0 at most, *measured*.

## Doors

- They open for who comes near, on foot or in flight; those with a name by a button or where one steps; what has to be shot in the game breaks when it is touched (`player.Doors`, the sibling's).
- `View.follow` takes over where they are. No matrix for each, as the list had it: the corners are moved before they become vertices, so no draw call is split. Which faces are turned to the eye, and the order of what shows through, go by where a door is now.
- With all doors shut each of 1,808 views of the three levels gives the same bytes as before, before the two changes below.
- Two things are drawn otherwise on purpose. A door counts as seen from wherever it can go to, not only from where it stands at the start: 16 views of `demo3` have up to 12 vertices more. And **walls that are only there in the games of many** (all three skill flags) are gone; they were drawn, and would have been in the way: 161 of 644 views of `demo2` and 343 of 720 of `demo3` have fewer vertices, up to 318. Counts for these two levels from before today are too high by that; the largest are all `demo1`'s, which has no such walls (none of its 444 views is another).

Not there, as in the sibling: lifts (`func_plat`), doors that swing (four in `demo2`, two of them a bridge; one in `demo3`) and trains stay where they are at the start, and are in the way. Lamps that a door or button switches do not change. Monsters stop nobody. What is behind a shut door is drawn too.

## The sign

At the top of the window, large and in a colour of its own: `ON TARGET`, `LIMIT: PC`, `LIMIT: LINK` or `LIMIT: FPGA`, with the frame rate; below it bars for the last 30 frames, the PC's way over the FPGA's, and a line at the target. The target is the screen's 59.5, or `--target`.

- `LiveBoard` measures where the program is all the time: outside of it (the PC's part, with walking, doors and the window), sending and asking, waiting for the drawing, waiting for the screen. The four are a frame's time, without a rest.
- PC and link come one after the other, and the FPGA draws beside them if frames overlap. So the FPGA is the limit if it draws for longer than the other two take together (one at a time: than each of them); else it is the longer of the two, or both (`LIMIT: PC + LINK`) if they are within 15% of each other, as they are where the demo is slowest.

Overlapped by default (`--no-overlap`, or O): more frames a second, but the picture comes later: 49 ms from the keys to the screen where one at a time has about 31, *board*, from before.

## On the board

*Measured*, 2026-12-30, monsters of `hard`. Two doors of `demo1` shut, half open and open, from both sides: the model's picture in every pixel, 12 of 12. Then 120 frames each, the view turning, ms a frame:

| | | the sign | a second | PC | link | waits for the FPGA | for the screen | the FPGA draws | keys to screen |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| the level's start | overlapped | PC + LINK | 56.4 | 6.3 | 6.5 | 3.5 | 1.4 | 11.6 | 43 |
| | one at a time | FPGA | 40.7 | 6.3 | 4.2 | 13.1 | 1.0 | 11.6 | 34 |
| the fullest view of `demo1` | overlapped | PC + LINK | 23.7 | 16.5 | 14.7 | 10.0 | 1.0 | 14.7 | 73 |
| | one at a time | PC + LINK | 22.1 | 16.6 | 14.7 | 13.0 | 1.0 | 14.7 | 54 |

- **Overlapped, the PC still waits for the FPGA**: in the fullest view for 10 ms. Most likely that is the first of its two batches, as there are only two places for frames. It is not the screen.
- A light map that changes is written when the board has drawn, so such a frame waits for the drawing as well, overlapped or not.

**The user's walk**, `demo1`, medium, with overlap as it is by default, ended by hand after about seven and a half minutes: 26,242 frames, none left out, no late line and no byte lost. A frame took 17.0 ms in the middle and 23.0 at 95%, 44.1 at most; the board drew 8.1 and 11.4 of it; from input to screen 49 ms. All four filters were tried. How it feels is not known yet.

That table said 18.6 ms for "what to draw" at 95%, more than all of the PC's part (11.2). It held the waiting before a light map is written: since then only the PC's own work is in it (`LiveBoard.writing`), with a test.

## Checked

`test_player.py` (the sibling's, but for its routes), and new tests in `test_bsp.py` and `test_liveboard.py`: a moved door is the picture of a level that has it there from the start, with both readers, solid and clear; landing; walking by gamepad and keys; the sign with a slow board, a slow program, much to send and none of it. Of 36 faults put in on purpose 34 were found; one of the others showed that no test had two parts that move, and one a sum in the bars that was not needed. Both are put right. And the whole loop on the three real levels, with the board of the tests, which refuses what the real one could not take: 6,004 frames of walking by chance, all shown, never outside of the level. The whole suite: 415 passed, and after the last changes to the sign the tests of these files once more.
