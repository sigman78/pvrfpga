# Step 5: a walk that visits fewer quads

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

Expectation, not measured: B takes most of the empty quads of `large` and `random`; D
takes little in the order the scenes are given and much with F.

## Decisions for the user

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
