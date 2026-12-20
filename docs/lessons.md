# Lessons carried over from the Voodoo-class project

What `../vgafpga` learned in building an immediate-mode rasteriser on the same board, read out
of its plan, worklog, review and history entries, and what each means here. Its `docs/hist/`
has the stories.

## Ways of working that paid

1. **A reference model before the hardware, compared access by access.** Every drawing unit
   there had a model that fixed formats, fill rule and rounding first; the hardware was then
   held to the same memory writes. Here: the C++ oracle in `sim/ref_model/` comes before any
   tile RTL, and the hardware's framebuffer, tag buffer and bins are compared with its.
2. **Which pixels is exact, the values in them to a stated tolerance.** Edges were laid down
   to the last bit (shared edges never draw twice or leave a gap; sheets of triangles write
   every pixel exactly once), stepped values within one last bit. A deferred renderer needs
   the first half twice over: Pass 2A and Pass 2B must agree on coverage, or a tag points at a
   triangle that does not cover its pixel.
3. **A rule between two modules is one line that is an assumption in the proof and a check
   in simulation** (`rtl/common/promise.sv`). Before that, proofs assumed things that nothing
   checked. Every valid/ready stage here gets its rules that way from the start.
4. **Prove and simulate at the board's numbers.** The SDRAM controller was proven at 100 MHz
   and 25 MHz while the board ran it at 83.33, whose clock counts match neither; a review
   found it. Tests of the rasteriser used small textures and caches the board never had.
5. **Deliberate faults after each step.** Each step there ended with tens of planted faults;
   the survivors found test gaps, and more than once logic that was not needed.
6. **Only run what a change can have broken.** `make check` passes over tests and proofs
   whose inputs have not changed; `FRESH=1` before a merge and before the board.
7. **Relax a target that fights back, and say so.** 100 MHz went to 83.33 MHz when the 2D
   accelerator made it tight; the features went on and timing was won back later in a round
   of its own.

## What the hardware taught

8. **Timing on this chip is placement.** One netlist spans 82 to 94 MHz over eight seeds, and
   the slow paths are 66 to 80% routing. So: `make seeds` and judge by the middle, not by one
   run; a block RAM's output goes into a register before any logic; a "ready" that depends on
   a comparison gets a `pipe_reg` in front; a signal that decides who gets the memory is a
   flip-flop of its own, not a comparison.
9. **Memory bandwidth is the limit, not logic.** One 16-bit SDRAM served colour, depth and
   textures. That is the reason for this project: with hidden surfaces removed in block RAM,
   the SDRAM sees each pixel written once and no depth traffic at all. A 640x480 depth buffer
   would be 300 block RAMs of the chip's 208.
10. **Flip-flops that only carry a value past a slow stage want to be a memory**
    (`delay_line`): 1,759 fewer there. Pass 2B will carry tags and pixel positions past the
    perspective division in the same way.
11. **For the texture cache, size and placement decided; two ways did not help.** 1,024
    blocks of 64 words in Morton order, direct-mapped, four memories by the address's lowest
    bits so that the four texels of a filtered pixel come out in one clock; a miss costs about
    78 clocks. Without MIP levels a cache cannot work at all: a texture seen small is read all
    over. The handoff's blocks of 16 words (4x4) are a quarter of that; the oracle is to
    measure both before the hardware picks.
12. **A replay queue instead of a reorder buffer.** Pixels behind a cache miss were given
    again from a short queue, so nothing downstream had to put answers back in order.
13. **Counters that are exact against the model** (pixels, fetches, clocks busy) made the
    board's behaviour checkable from the PC and gave every later decision its numbers.
14. **Python on every clock is slow.** More than half of the rasteriser tests' time was the
    Python memory stand-in. Unit tests stay in cocotb; whole frames here run in a C++
    Verilator bench linked with the oracle.

## Small things that cost an hour each

- A failed place and route must not leave a file that the next `make bit` packs
  (`.DELETE_ON_ERROR`).
- `sby` started from inside `make -j` takes itself for part of make's job pool and runs its
  tasks one after another; start it without `MAKEFLAGS`.
- `.venv/bin` before the tool bundle on `PATH`: the bundle has a python3 of its own.
- The tools run under the bundle's loader: `pgrep -f nextpnr`, not `pgrep nextpnr`.
- `wifi_gpio0` high in every bitstream, or the ESP32 does not boot normally.
