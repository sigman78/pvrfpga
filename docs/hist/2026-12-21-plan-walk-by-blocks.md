# Step 5: a walk that visits fewer quads

> Archived 2026-12-30. **Built** the day it was written (`2026-12-21-walk-by-blocks.md`); the text below is from before. What holds now: `../design.md`, "The walk by blocks".

Planning document, 2026-12-21. Nothing of this is built. Numbers called estimates are
estimates; the rest is measured (`hist/2026-12-21-passes-overlapped.md`). The ideas are 10
and 18 in `goal-10k-tri.md`; idea 18, the depth test per block, is the user's.

## Why

After step 4 a frame costs the longer of Pass 2A and Pass 2B. Pass 2A is the longer one
only where triangles are large and many deep:

| Scene | Clocks a frame | Pass 2A at work | Pass 2B waiting for it | Quads visited | Visits for each of the screen's 76,800 quads |
| --- | --- | --- | --- | --- | --- |
| large | 1,813,815 (46 frames a second) | 1,794,443 | 1,457,124 | 1,679,496 | 21.9 |
| random | 1,038,241 (80) | 984,368 | 612,587 | 870,547 | 11.3 |
| town | 737,917 (113) | 413,908 | 44,450 | 253,577 | 3.3 |
| mesh | 552,154 (151) | 387,162 | 1,985 | 194,360 | 2.5 |

`large` is the only scene of the set under 60 frames a second. Pass 2A visits a quad a
clock, every quad of the triangle's bounding box in the tile. Two kinds of visit give
nothing:

- **Empty quads.** In the model's count over the scenes, 41 to 72% of the quads visited
  have no pixel of the triangle (`pvr_ref run all`; `large`: 72%).
- **Hidden quads.** `large` visits each quad of the screen 21.9 times, and 28% of the
  visits have a pixel inside: about 6 triangles deep at a pixel (estimate from those two),
  so most pixels inside lose the depth test, how many depending on the order.

Shading is once a pixel already; nothing here changes Pass 2B's work.

## What is proposed

A tile is 4 x 4 blocks of 8 x 8 pixels (16 quads each). The walk goes block by block, and a
block is entered only if two tests pass. Both are evaluated where the edge functions and
the depth plane already are, at the block's corners.

1. **Edges (idea 10).** For each edge, its value at the block corner that lies farthest
   inside. Negative: the whole block is outside. Three additions of constants that are set
   up once a triangle (the corner's offset times A and B).
2. **Depth (idea 18).** Each block has a word: the farthest depth still visible in it. The
   triangle's nearest depth in the block is the plane at one corner, chosen by the signs of
   its steps. Not nearer than the block's word: the block is skipped.

Within a block the quads are walked as now. Idea 10's other half (a row's first and last
quad from the edges) is left out of the first version: the count below says whether it is
still worth anything once blocks are rejected.

### Keeping a block's farthest depth

- **Cheap form.** When a triangle with depth write covers a whole block (all three edges
  not negative at all four corners), the block's word becomes the smaller of what it was
  and the triangle's farthest corner there. Nothing else lowers it. Sixteen words of 16
  bits a set of memories: registers, no block RAM.
- **Exact form.** The largest depth over the block's 64 pixels after every write. Needs a
  mask of the pixels written (64 bits a block) or a second look at the block, and is only
  worth its logic if the count says the cheap form leaves much behind.

### What must stay exactly as it is

The image is the model's, bit for bit, so a block is skipped only when no pixel in it could
have been written:

- depth at the corner is the same arithmetic as at a pixel (the plane is evaluated at
  pixel centres; the corner used is a pixel of the block, not a point outside it);
- of two triangles at the same depth the first stays: "not nearer" rejects, which is the
  pixel test's own rule;
- a triangle without depth test is never rejected by depth; one without depth write never
  lowers a block's word;
- the clear sets every block's word to the farthest depth.

`QUADS` changes its meaning (quads visited by the new walk), and the model defines the new
count.

## To be counted in the model first

One run of `pvr_ref` over all scenes, quads visited by each variant, before any RTL:

| Variant | Question it answers |
| --- | --- |
| A. today | the base |
| B. blocks rejected by edges | idea 10's block half alone |
| C. B, and rows trimmed by edges | whether the other half of 10 still pays |
| D. B, and depth per block, cheap form | idea 18 as it would be built first |
| E. B, and depth per block, exact | what the cheap form leaves behind |
| F. D and E with a tile's opaque triangles nearest first | how much 18 depends on order |

Plus clocks: a block step costs a clock or two, so for each variant the estimate is quads
visited plus blocks looked at, and `mesh` and `town` must not get slower (a triangle inside
one block skips the block step).

(The expectation written here before the count was wrong in both halves: the edges alone
leave two thirds of `large`'s quads, and the depth test takes most of them already in the
order given.)

## Counted (2026-12-21)

`pvr_ref indexed all` now prints these (`sim/ref_model/walk.hpp`; a study beside the model's
walk, which is unchanged). Quads visited as a share of today's; "blocks" is the block steps
a walk by blocks adds, as a share of today's quads. The model's `large` here is the whole
scene of 443 triangles; the bench draws the 318 of them that fit the format's 16,384 list
entries.

| Scene | Quads today | Blocks | B edges | C edges and rows | D depth, cheap | E depth, exact | D nearest first | E nearest first |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| large | 2,283,919 | 6% | 67% | 57% | **19%** | 18% | 8% | 7% |
| random | 899,252 | 7% | 60% | 39% | 47% | 44% | 38% | 34% |
| layers | 669,050 | 8% | 73% | 52% | 55% | 46% | 53% | 36% |
| switches | 427,214 | 8% | 75% | 58% | 72% | 70% | 61% | 54% |
| town | 253,577 | 9% | 75% | 51% | 70% | 67% | 57% | 44% |
| mesh | 194,360 | 13% | 87% | 52% | 87% | 87% | 87% | 87% |
| small | 130,353 | 13% | 83% | 39% | 83% | 83% | 83% | 83% |
| demo | 111,558 | 7% | 74% | 66% | 64% | 63% | 63% | 62% |
| fine | 21,256 | 33% | 97% | 60% | 97% | 97% | 97% | 97% |

What the count says:

- **The depth test per block is the step for `large`**: a fifth of today's quads in the
  order the scene is given, and with the block steps a quarter. The edges alone leave two
  thirds. Estimate from that for the bench's `large`: Pass 2A at about 0.55 million clocks
  for 1.79 million, the frame then at Pass 2B's and the flush's 0.4 to 0.6 million: over
  100 frames a second for 46.
- **The cheap form is enough.** Exact is one to three points better in the given order.
  It is worth more only together with nearest-first order and many small triangles in
  layers (`town` 57% against 44%, `layers` 53% against 36%), and those scenes do not wait
  for Pass 2A.
- **Nearest first helps, and is not needed**: `large` 19% to 8%, `random` 47% to 38%.
- **Rows trimmed by the edges** take as much again as the blocks do where triangles are
  small (`small` 83% to 39%, `mesh` 87% to 52%), but there Pass 2A waits for its set-up,
  not for quads. In `random` (60% to 39%) it competes with the depth test (47%); the two
  together were not counted.
- **A block step must not cost a clock where it rejects nothing**: in `fine` the steps are
  a third of the quads, in `mesh` an eighth, and they reject next to nothing. The RTL has
  to look at a block while it walks (the first quad of a block goes ahead and is dropped
  if the block is rejected), or leave the step out for a triangle whose box is in one
  block.

Two things the count found that the design has to hold:

1. **A depth plane that wraps.** A triangle thinner than a pixel has steps of any size, and
   its pixels' depths are what the low 32 bits give (`format.hpp` promises nothing there).
   The plane at a block's corner then says nothing about them: the first count left out
   blocks in which such a triangle would have won a pixel (`small`, `random`). The rule
   that is always right: test a block by depth only if the plane, taken with more bits
   than 32, is within 0 to 65,535 at the block's nearest corner and at its farthest. Then
   no pixel's depth in the block has wrapped. That needs the depth at the tile's origin
   with a few bits above its 32 from the set-up, which has them (it starts from vertex 0).
   Blocks not tested for this reason: 36% in `small`, 5% in `random`, under 1% in `large`.
   `pvr_ref test` now holds, for every scene, that no block left out had a pixel to win.
2. **A triangle without depth test that writes depth** can put a farther depth where a
   nearer one was, so it must raise a block's word (to its farthest depth there if it
   covers the block, else to the larger of that and the word), not lower it.

## Built (2026-12-21)

B and D together: blocks left out by their edges, and by a depth word per block in the
cheap form. The model's `Hsr::triangle` (`sim/ref_model/pipeline.cpp`) is the definition;
`pvr_ref test` holds its image to the old walk's for every scene and its quads to no more
than the study's count for the edges alone. `rtl/tile/tile_hsr.sv` follows it quad for
quad (`QUADS` is compared by the bench).

How it differs from the plan above:

- **The wrap needs no more bits.** The plan was a few more bits of the depth at the tile's
  origin. What is built: the depth at the block's nearest corner pixel, in the same 32
  bits the pixels use, plus the way to the farthest corner (seven steps across and seven
  down, without their signs, 36 bits). If that sum stays within 32 bits, no pixel's depth
  wraps on the way and all 64 are between the two corners; if not, the block is not tested
  by depth, and a triangle without depth test sets its word to "farthest".
- **One set of words, not two.** Only Pass 2A reads them, and it clears them with the
  tile.
- **A block costs no clock of its own where it is taken.** The blocks the box touches are
  looked at a clock each, in four stages ahead of the quads (first pixel; corners; depth
  word; the word's write), while the quads of the block before are walked. A block left
  out costs one clock, a triangle one more clock than before (five from the record to its
  first quad).
- No multiplier added: seven steps are a shift and a subtraction, once a triangle.

Clocks a frame in the bench, before (step 4) and after:

| scene | before | after | |
|---|---|---|---|
| `large` (318 triangles drawn) | 1,813,815 | 655,843 | 46 to 127 frames a second |
| `random` (seed 2) | 1,038,241 | 626,509 | 80 to 133 |
| `town` | 737,917 | 728,897 | Pass 2B is its time |
| `switches` | 749,211 | 735,604 | |
| `mesh`, `fine`, `small`, `demo`, `live`, `odd` | | +28 to +87 | the clock a triangle |
| `plain`, `looks` | | -146, -213 | |

In `large` Pass 2A is still the longer pass (636,375 clocks; Pass 2B waits 298,535 of its
339,379), so nearest-first order (F: 8% of the old quads for 19% now) would still show
there. Nowhere else.

Scene `blocks` was added for what no other scene had: a layer drawn twice at the same
depth, triangles without depth test (60 ordinary ones and 400 thinner than a pixel with
depths across the whole range) writing farther depths over a near layer, and a layer in
between that has to win exactly there.

Cost: 30,275 LUTs of 83,640 (36%) where step 4 had 27,200, so about 3,000 and not the
"few hundred" estimated below: three stages each hold three edge functions and a depth of
32 bits, with their adders. No multiplier and no block RAM more (87 and 138).

Eight seeds: 8 of 8 meet 83.33 MHz, 86.01 to 94.15, middle 88.97 (before: 88.10 to 94.06,
middle 90.21). The first build had the word's read and comparison in front of its write
(84.08 to 91.02); the word as the stage before read it is now kept in a register.

## Decisions for the user

B and D are built. Still open, each with its number above: nearest-first order, the exact
form and the rows. My recommendation: none of them now; `large` is the only scene that
would gain.

1. **May the PC give a tile's opaque triangles nearest first?** The image does not change;
   the frame the PC sends does (list order), and triangles without depth test or write
   must keep their place among the others. Without it the depth test depends on luck.
   The count (F against D) says how much.
2. **Cheap or exact form**, after the count.
3. **Whether `large` at 60 is a goal at all**: 318 triangles up to 600 pixels across, six
   deep, is not what 4,095 small triangles look like. If not, step 5 is headroom and
   translucent triangles could come first.

## Order of work

1. Model: the six counts above; a line in `goal-10k-tri.md`; the decisions.
2. Model: the chosen walk as `Hsr`'s definition, quads and image; `pvr_ref test` holds the
   image to today's for every scene.
3. RTL: `tile_hsr` walks by blocks (states for the block step; three corner sums an edge;
   the depth corner), the block words beside each set of memories.
4. Bench: image, `QUADS`, set-up records as now; deliberate faults (a block skipped that
   has a pixel, a word lowered by a triangle without depth write, the wrong corner, the
   tie at equal depth, the clear).
5. Timing (eight seeds, with `scripts/ram_floorplan.py`), the board under the sharing
   rule, the history entry.

## Cost, as far as known

- Logic in Pass 2A only: estimate a few hundred LUTs and no multiplier (corner offsets are
  shifts of A and B by 3 bits and sums).
- Two sets of 16 words in registers.
- Risk: the walk's state machine is on the list of slow paths at times
  (`u_hsr.wstate`); the block tests go into registers before they decide anything.

## Not in this step

A second tile core (11), 14-bit tags (9), the set-up unit that overlaps triangles (17),
translucent triangles.
