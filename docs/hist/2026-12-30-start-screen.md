# A start screen (2026-12-30)

What the screen shows from the bitstream's start until a program draws: the project's name in large dots, white at the top and light blue at the bottom; under each of its seven letters a section of a bar in one of the Spectrum's seven colours, in steps from dark to full, the
lower half three quarters as bright; and a dotted border of one pixel. It was the test pattern before. The user's wish, with the picture as the framebuffer's first contents if that is not too complex. It is not.

To look at it without the board: `python sim/models/start_screen_model.py start.png`.

## How it works

- **`rtl/video/start_screen.sv` writes the picture into the memory once after a reset**, 307,200 words in about 8 ms, and is then done. It works each pixel out from x and y: the letters are 6 x 84 bits of constants, no block RAM, no multiplier.
- It is the seventh user of the memory, behind the display and the renderer and before the self-test and the PC. **Nobody waits for it.** (My first version held the PC and the self-test back for the 8 ms. The user asked whether that is needed: it is not, no program is there so early.)
- The framebuffer is on after a reset now (`FB_CTRL` 1), at word `0xF80000` (`FB_BASE`): the last framebuffer that fits into the memory. Textures begin at word 0 and framebuffers at `0x080000`, so the picture stays until a program shows another, and `hostlink.py fb on --base 0xF80000` brings it back.
- Until it is written the test pattern is shown, for the first half of the first frame. Without that the display would ask for lines before the SDRAM has started, and `FB_STATUS` would say "too late" after every start.
- `hostlink.py fb off` still shows the test pattern: it is the one picture that needs no memory.

**The memory tests write over it, and that is seen now.** `hostlink.py memtest` puts 2,048 random words all over the memory: 44 of them are pixels of the picture, single coloured dots, 40 of them on black (*counted*, with its default seed). The user saw them on the board and took them for a glitch. `hostlink.py bist` fills all of the memory and leaves noise. Either stays until something is drawn or the board is reset (FIRE1).

## Details of the picture

- The block of name and bar is 440 x 128 and in the middle to the pixel.
- The border is every fourth pixel, where x + y is a multiple of 4. Along the border that sum changes by one from pixel to pixel, so the dots have even distances round all four corners.

## Checked

- The module alone: every word against the same picture in Python (`sim/models/start_screen_model.py`), with a memory that takes the words at once and one that lets it wait; no word twice, none outside, none after the end. The picture's meaning is said once more in a test of its own (in the middle, dots at even distances, each section one colour).
- The whole system (`test_core.py`): fifteen lines as the monitor gets them, no late line, the test pattern before, and the PC writing and reading the memory meanwhile.
- Five faults put in on purpose, all found: shown before it is there, the wrong place, off after a reset, `busy` ending early, a word that changes while it waits. A copy without a fault passes.

## The clock

83.33 MHz in 15 of 16 placements, 80.73 to 91.55 MHz, middle 87.51 (the version before: 16 of 16, 84.93 to 93.60, middle 88.67). The one that misses it does so in the blending's `room`, which was not changed and is among the slow paths of every placement. Seed 3, the default, is the fastest. 174 LUTs, 22 carry cells and 128 flip-flops more; 148 block RAMs and 121 multipliers as before.

## On the board

*Measured*, 2026-12-30, `build/start-screen/top_ulx3s.bit`, seed 3:

- Right after loading, with nothing sent before: `FB_CTRL` 1, `FB_BASE` `0xF80000`, no late line, and all 307,200 pixels in the memory as in the reference. The same after the second loading at the end, and on the monitor the picture is clean (the user, looking at it).
- `test` and `memtest` over the serial line and over the FT232H, and `bist` over all 32 MB: right, no byte lost.
- The Quake pictures of `2026-12-30-sending-thread.md`: 12 of 12 with doors, four large views and nine overlapped runs that end by chance, all the model's in every pixel. The board draws them in the same time (14.8 ms in the fullest view), and the link is as fast. 48.0 pictures a second there and 31.1 with all of `demo1`; `demo2` and `demo3` were slower than in the afternoon (25.9 and 22.5), as the PC took 38 and 44 ms to make a picture and not 23 and 24: it was busy with something else.

## Two things on the way

- `shade * 3` took a hardware multiplier, for a number of 5 bits. Synthesis said so only in its count: 122 and not 121. Written as a sum it takes none.
- The first version held a self-test back with one more gate in front of the memory's arbiter. That put the self-test's way through the arbiter among the slowest in 8 of 8 placements, and one of them missed the clock because of it.
