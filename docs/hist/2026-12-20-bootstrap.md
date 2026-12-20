# The frame, taken from the sibling project

2026-12-20. The user handed over a specification for a tile-based deferred renderer
(`docs/handoff.md`) and asked to start a new repository from the Voodoo-class project next
door, taking its lessons along. This is Phase 0 of that specification: audit, scaffold, and
the board frame working in simulation at the new resolution.

## What was done

- New repository with the sibling's tooling, board files, SDRAM controller and arbiter, video
  chain, host link, common blocks, and the tests and proofs that belong to them. The list is
  in `docs/reuse-audit.md`. The 2D accelerator and the rasteriser stayed behind.
- `rtl/pvr_core.sv`: the sibling's core with the two drawing units cut out. Three users of
  the memory are left (display, self-test, PC).
- The scan-out shows the framebuffer one to one instead of pixel-doubled, and lines may be
  further apart in memory than they are wide (`STRIDE`).
- `make check`: lint of 29 modules, 25 tests in 17 files, 10 proof files pass. `make bit`:
  110.1 MHz on the system clock against 83.33; 2,526 LUTs, 4 block RAMs.
- Not done: nothing was loaded into the board.

## What the audit found

The handoff describes the sibling from memory, and three of its four expectations were off
(`docs/reuse-audit.md` has the detail):

- It expects a 133 MHz SDRAM controller beside a 66.5 MHz core. What exists is one clock at
  83.33 MHz for both, with the SDRAM clock's phase measured on the board. Neither 66.5 nor
  133 MHz can be made by the PLL as it is set up (everything is 500 MHz / n, for the video
  clocks' sake).
- It asks to verify bursts of 64 bytes. There are none: the controller holds a row open and
  moves a word a clock within it, which does the same without a burst length to respect.
- It expects a 640x480 scan-out. It was 320x240 doubled.
- The host channel is as expected, a UART, but at 300 kB/s it carries 78 triangles of 64
  bytes in a 60th of a second. The handoff's 4,096 a frame cannot come that way at speed.

So the plan keeps one clock at 83.33 MHz. That is more clocks a tile than the handoff
budgeted (4,666 against 3,694) and more memory bandwidth (166.7 MB/s raw against a demand of
119 to 134), with nothing new to bring up.

## Native scan-out

The pixel-doubled version asked for line n+1 at the start of every second display line and
had two display lines to fetch 320 words. Now every display line asks for the next, 640
words in one line's time: 2,666 system clocks for about 700 of work when nobody else is
ahead of the display, and nobody is, since the display is the arbiter's first port. The
change is three lines in `fb_display.sv` (when to ask, which half, which column) and a
parameter threaded through four files.

The stride came out of thinking about Pass 2C before it exists. The SDRAM moves a word a
clock only within a row of 512 words. With lines 640 words apart, a tile's 32 words of a
line straddle a row boundary now and then; with lines 1,024 apart they never do, as long as
the framebuffer starts on a multiple of 32. It costs 384 unused words a line, 1% of the
memory in all. What it does not buy: each line of a tile is still in another row than the
line above, 32 row changes a tile. Keeping the framebuffer tile by tile (a tile is exactly
two rows) would remove those and give them to the display instead, 20 a line; that is no
gain, and the PC could no longer load a picture as lines.

## What the tests caught on the way

The first `make check` in the new repository failed in three places, all of them the tests
doing their job on my changes:

- `test_host_uart` and one more compared the ID register with the sibling's value after I
  had changed it in the hardware and in `hostlink.py` only.
- `test_fb_regs` read address 0x10 expecting 0, "nothing lives here": the new `FB_STRIDE`
  lives there.
- `test_core` ran the self-test over the framebuffer to get a picture into the memory
  without sending it down the serial line. The framebuffer is now 491,520 words instead of
  76,800, and the test's patience (200 polls) ran out.

The scan-out's own test passed at the first run after its expected picture and its memory
speeds were rewritten: in its tiny video mode a line is 192 system clocks, so the pretended
memory may take at most 4 clocks a word where it used to take up to 15.

## Tooling

`.tools/` (4.3 GB) is a copy-on-write copy of the sibling's: the file system is btrfs, so
`cp --reflink` took a moment and no space, and the two checkouts stay independent. The pins
in `scripts/bootstrap.sh` are the same, so a fresh clone downloads the same things.

## Angles for a write-up

- A handoff written from memory against the repository it describes: what survived contact.
- "Burst" as a property of the controller instead of the chip's mode register.
- Choosing a framebuffer stride for a renderer that does not exist yet.
