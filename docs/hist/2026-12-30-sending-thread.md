# A thread that sends (2026-12-30)

The Quake demo made a picture, sent it, and only then made the next, while the board drew beside that. Now making, sending and drawing are done at the same time, and a frame takes as long as the longest of the three. All
of it on the PC (`sw/host/liveboard.py`, `quake.py`); the bitstream is the same, `build/batches2/top_ulx3s.bit`. On the board since the afternoon: twice as many pictures in the fullest view, and 30 to 32 a second with 8,000 triangles.

## How it works

- **One thread has the link** while pictures are on their way: it sends, has the board draw, asks, and hands pictures to the display, one step after the other. The program only leaves a picture and goes on. What goes wrong in the thread is raised in the program at its next call; the thread is ended between two commands, before the link is closed.
- **It sends in pieces of 32 kB** while the board draws, and looks in between whether the board is done. It does not ask before the board can be: what the same batch of the last picture took, by the board's own count, says when.
- **A third place for frames** (`0x240000`; `END` moved to `0x260000`, textures begin far behind it). The game's fullest pictures are a large batch and a small one: both are sent long before the large one is drawn, and the next picture needs somewhere to go.
- **A changed light map** waits in the picture it belongs to and is written when all before it is drawn. The words are copied, as the program goes on changing its own.
- **`begin()`: a picture is begun as late as nothing is lost by it.** With three things at once pictures would queue up, and each would be seen late. From the last eight pictures' times it is worked out when the next could be done at the earliest, and it is begun 6 ms before it has to be. *Simulated*, on the tests' made-up clock and against no waiting at all: at the screen's rate 26 ms from the keys to the screen and not 82; in a mixture like the fullest view 63 and not 77, for 5% fewer pictures.
- **One at a time** (`--no-overlap`, O) is as it was: nothing is begun before the last picture is there.

The sign in the window follows: the longest of the PC's, the link's and the FPGA's time is the limit, or those that are within 15% of it; three bars, side by side or one after the other. Where the program and the link wait is in `LiveBoard.timings`, and in the table at the end of a run.

## Does Python let two threads run?

One at a time, but what waits for the USB does not count. *Measured* with the real `quake.py` and `gl.py` and a chip that only takes its time: making a picture 15.4 ms alone and 15.1 beside the sending; sending 17.9 and 18.1. No second process is needed.

## On the board

*Measured*, 2026-12-30, afternoon, monsters of `hard`, the view turning, 88 to 140 pictures each. "Simulated" is what a stand-in for the chip and the board had said before, with the real program and threads (`build/thread/realtime.py`, not in the repository).

| pictures a second | before, *board* | with the thread, *board* | *simulated* | PC, link, FPGA, ms | keys to screen, ms: *board*, *simulated* |
| --- | --- | --- | --- | --- | --- |
| the level's start | 56.4 | **59.4**, the screen's rate | 59.6 | 6.0, 4.8, 11.5 | 33, 35 |
| the fullest view of `demo1` | 23.7 | **48.5** | 50 | 15.4, 20.6, 14.8 | 66, 70 |
| all of `demo1` in view, 8,082 triangles | 17 to 18 | **31.0** | 31 | 23.4, 32.2, 14.5 | 83, 82 |
| all of `demo2` in view, 7,735 | 17 to 18 | **32.5** | 30 | 23.2, 30.7, 12.8 | 84, 85 |
| all of `demo3` in view, 7,945 | - | **30.5** | - | 24.2, 32.7, 13.3 | 89, - |

- One at a time, the control: 42.9 and 23.3 a second in the first two views, 40.7 and 22.1 the time before.
- 40 places in `demo1` (`--bench 40`): 58.9 a second overlapped, 98% of the pictures one refresh after the one before; 52.9 and 92% one at a time. From the keys to the screen 25 ms in the middle and 45 at 95%.
- **Right in every pixel**: doors shut, half open and open, 12 of 12; the last picture of an overlapped run in each of four large views, two and three batches; and 12 overlapped runs that end at a picture by chance, 320 pictures, light maps written in 80 of them. The pictures in between are not compared: that they arrived is known from the board's counts (no byte lost, no late line, no list entry passed over).
- The demo itself for 5 minutes, `demo1`, medium: 17,844 frames, 59.5 a second, none left out, no byte lost. A frame took 17.0 ms in the middle, 18.0 at 95%, 40.0 at most; from the keys to the screen 28.4, 30.0 and 83.3 (48.8 in the middle in the walk of the night before). The view stood nearly still most of the time (1,379 triangles in the middle, 1,390 at 95%), so this says little about walking.
- Open: whether it looks steady while one walks and turns. Nobody has said yet.

The goal of 30 to 40 a second at 8,000 triangles is just met. **The link is the limit in all large views.**

### Why the link takes longer than it need

In the fullest view sending took 18.5 to 19.4 ms, and 15.3 one at a time, where only the second batch goes beside a drawing. *Measured* there, 162 to 165 kB a picture:

| | sending, ms |
| --- | --- |
| the board idle, whatever the size of the pieces | 11.2 (14.7 MB/s) |
| overlapped, pieces of 32 kB | 18.5 |
| overlapped, pieces of 128 kB or all at once | 17.9 |
| overlapped, the program only asleep, its pictures made before | 18.5 |
| overlapped, Python changes threads after 0.1 ms and not 5 | 18.5 |

So it is neither the threads nor the pieces: **the board takes bytes more slowly while it draws**. That fits the PC being the last at the memory (`pvr_core.sv`), known since the lagoon; that it is the memory was not measured by itself. The stand-in had no such thing, but a link of 12 MB/s all the time. Larger pieces give 1.5 pictures a second more for about 3 ms more of lag: left at 32 kB.

If the bytes went as fast as to an idle board, sending and asking would be about 13 ms in the fullest view and 24 with all of `demo1`: the PC would be the limit in the one, and both about equal in the other, at some 60 and 40 pictures a second (*estimate*). What it costs the drawing is not in it: in the fullest view there would be only about 1 ms to spare, with a whole level 9.

## Checked

- `test_liveboard.py`: 107 tests. The program's clock and threads are made up there (`World`), so that every run is the same: always the thread that is earliest goes on. The board in it refuses a frame written over before it is drawn, a register written while it draws, a picture drawn into that is on the screen, and two threads on the link at once.
- Faults put in on purpose: 47 of 48 found, and the copy without one passes. The one left: two pictures on their way and not three, which costs 2 to 4% of the pictures in some mixtures and is no error.
- The tests on real threads: `quake.py` as it is started, on a board that draws as the model does. And the scripts for the board on it: doors shut, half open and open, and the fullest view in two batches, the model's in every pixel.
- The whole loop on the three levels with keys by chance: 6,004 pictures, each drawn and shown.

## What went wrong on the way

- Light maps: one that waited was written after a newer one that did not have to. Now nothing overtakes.
- When the board would be done was told from when it was *found* to be done. Looking late made the next look later still: a quarter fewer pictures with three batches. The board's own count does not depend on when it is asked.
- `begin()` first took the longest of the last times for all it did not know. For what is on its way that is the wrong side: it began too late. The shortest for those, the longest for the new one.
- After an error in the thread `begin()` waited for ever, as what it waited for was always still to come.
