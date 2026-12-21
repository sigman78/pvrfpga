# 100 MHz, two records, and a board with two users

2026-12-20. Three things the user said after the first two steps: push for a higher clock
without going overboard; for the triangle record take the best split for now and revisit;
and agree with the session working on the Voodoo-class firmware how and when to take the
board.

## The clock

100 MHz, `SYS_DIV=5`. It is the next thing the PLL can make after 83.33, and everything it
needs was already there: the sibling ran its SDRAM at 100 MHz first and measured the clock
phase for it on this board (126 to 342 degrees good, middle 234), before it fell back to
83.33 for its drawing units' sake. The frame by itself places at 109.2 to 118.5 MHz over
eight seeds, middle 112.7; the slowest ends are the host FIFO's write pointer and the
self-test, not the SDRAM controller.

What had to follow the number: the controller was proven at 83.33 MHz / CAS latency 2 /
read delay 6 as "the board" and at 100 MHz only with CAS latency 3. Now the board's set is
100 MHz / CL 2 / delay 6, and 83.33 stays as a fifth set, so the way back is proven too. The
simulation got a fourth run the same way. Its tables of expected clock counts were keyed by
frequency alone, and 100 MHz now appears twice (with and without the pin registers), so they
are keyed by both.

On the board: ID reads back, the link test passes, the self-test covers 16,777,216 words in
0.36 s a pass (93.7 million a second; it was 80 million at 83.33 by the sibling's log), the
word-by-word test passes, a 640x480 image loads from the PC in 2.24 s with no late lines.
Whether the image looks right on the monitor nobody has said yet.

A tile now has 5,600 clocks and the memory 200 MB/s. Both margins are what the renderer will
eat; the rule for "not overboard" is in the plan: cheap cuts, then back to 83.33.

## The record

Asked: one record a triangle, or one for Pass 2A and one for Pass 2B? The model counted how
often the SDRAM has to change row while a tile's triangles are fetched one after the other,
for records of 64, 32 and 16 words (a row holds 8, 16 or 32 of them):

| Scene | List entries | Row changes in Pass 2A, record of 64 / 32 / 16 words |
| --- | --- | --- |
| boxes | 5,544 | 2,037 / 1,700 / 1,465 |
| random | 9,985 | 8,622 / 8,026 / 6,918 |
| small | 5,639 | 5,376 / 5,263 / 5,051 |
| large | 21,229 | 11,153 / 7,408 / 4,136 |
| sheet | 3,871 | 1,081 / 928 / 835 |
| layers | 9,318 | 3,086 / 2,749 / 2,528 |

The SDRAM has no bursts, so reading 22 words out of a record of 64 costs the same as out of
one of 32; only the rows differ, and not by much: a smaller record saves a row change (about
8 clocks) for one triangle in ten or so. Where triangles are scattered ("random", "small")
nearly every fetch changes row whatever the size. So memory traffic does not settle it. Two
records are taken for another reason: Pass 2B's can grow to what shading needs (three colour
planes, texture coordinates, 1/w: 72 bytes and more) without Pass 2A's growing, and Pass 2A's can
shrink later. Pass 2B fetches for 6 to 91% of the list entries, about 40% where there is
overdraw.

## The board

Two sessions, one ULX3S, one serial port. The other session answered within minutes; what
was agreed is in the plan. Its one correction to my proposal was worth having: I had offered
to put its bitstream back with `make prog` in its checkout, and it pointed out that its
sources had moved on since that file was built, so make would have started a place and
route in its working tree. The borrower now leaves the board as it is and says so.

## Angles for a write-up

- A proof that follows a Makefile variable: "the board's numbers" as a set that has to move
  when the default moves.
- Record size against a memory without bursts: what locality is left to win.
- Two agents sharing a board by message: the rule, and the thing the first draft got wrong.
