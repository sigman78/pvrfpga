# Documents tidied (2026-12-30)

The user asked: is the C++ reference model up to date; archive what is finished, bring together what belongs together, update the rest; name vgafpga by its repository and not by a path; a new README with
pictures. Nothing in the gateware or the programs changed but comments and a few texts that the model prints.

## Is the reference model up to date?

**What it computes, yes; its comments were not.** It draws frame format 10, in batches too, and the hardware is held to it: the bench compares the image, the set-ups and the counts, `make sim` and the board's pictures agree with it in
every pixel. It has no clocks, and not the start screen (`sim/models/start_screen_model.py`) or the display.

The comments still said that no hardware reads the format, that the walk by blocks is not built, that shading has a colour per vertex only. They are right now. What is left in it from earlier designs, and marked as such:

- `WalkStudy` (`walk.hpp`): counts other ways to walk a tile. Two of them are still open (idea 10).
- `Binner`: lists by bounding box, for scenes drawn from records. The PC makes the lists for the board.
- Row changes of the SDRAM for records of 64, 32 and 16 words, and the estimate of Pass 2A's clocks: from when the passes read records from the SDRAM.
- The counts of a vertex cache (idea 15).

**`pvr_ref run` does not draw what the board draws.** It draws from the PC's exact records; the board sets triangles up from rounded vertices, and 7 to 14% of the pixels of the README's scenes differ, most of
them by one step of a channel. `pvr_ref indexed SCENE -o FILE.ppm` draws the board's picture. Noticed as the first pictures for the README were not the gateware's.

## What moved

| Before | Now |
| --- | --- |
| `plan.md` | `design.md`, `open.md`; the old text in `2026-12-20-plan.md` |
| `step5-walk.md`, `alpha-test.md`, `multitexture.md` | the rules that must stay exact in `design.md`; the plans here |
| `goal-10k-tri.md`, 565 lines | the target, where the time goes, the ideas with their numbers; the old text in `2026-12-30-performance-record.md` |
| `ft232h-link.md`, 425 lines | wiring, set-up, test, timing; the plan in `2026-12-21-plan-ft232h-link.md` |
| `quake2-list.md`, `texture-sharpness.md` | `quake2.md`; the two here |

New: an index of this folder by topic (`README.md`).

## Mistakes found on the way

- `gpu-spec.md`: CTL-10 was there twice (the start screen is CTL-12 now), one texture a pixel where there are two (LIM-15), the wrong rule for which block the cache gives up (LIM-18: the one not filled last), clock figures from before the start screen.
- `submission.md` had no `SKIPPED` register.

## Checks

A script went through all text files: every document that is named exists, or is named as another project's or as one of the early documents that are in the git history; section titles that are named exist; every number of the
specification is defined once. The pictures `lagoon`, `halls` and `demo` in the README are the simulated gateware's, compared with the model's: no pixel differs.

Lint, the model's own tests, `make sim` and the unit tests (359 run, the rest unchanged) pass; the proofs had nothing to run again.
