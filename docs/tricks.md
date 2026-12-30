# Tricks that paid off

What worked better than its size suggests, here, and could work again: in another part of this design or in the sibling ([vgafpga](https://github.com/sigman78/fpga3d)).
Kept at the user's wish, 2026-12-22. Each has what it gave as measured, when it applies, and where it could go next. What to do about timing and
block RAM placement in general is in the sibling's `docs/timing-notes.md` and is not repeated.

"Simulation" is the bench with the SDRAM model; clocks are of a whole frame. Places marked "idea" are not tried.

## The short list

| | Trick | What it gave | Cost |
| --- | --- | --- | --- |
| 1 | Do not do work whose weight is 0 | trilinear frames 14 to 24% fewer clocks | 155 LUT4 |
| 2 | Keep one number for many pixels, on the safe side | `large` 1,813,815 to 655,843 clocks | about 3,000 LUT4 |
| 3 | Look early, decide late | 400 leaves nearest first: 2,072,259 to 1,184,398 clocks | 4 block RAMs, about 500 LUT4 |
| 4 | Two stages on different tiles, two sets of memory | `town` 1,100,803 to 737,917 clocks | 24 block RAMs; most of them saved again by 17 |
| 5 | Give block RAMs their places | 1 of 8 seeds to 8 of 8, no RTL changed | a script |
| 6 | Count what is on its way; do not carry "wait" back | the worst path at 51 and at 59 MHz gone, the first of the cuts that led to 84 and more | short queues |
| 7 | Compare in one clock, decide in the next, undo what slipped through | worst seed 80.74 to 86.40 MHz, no clock more | 2 LUT4, 20 registers |
| 8 | A tree in place of a loop that overrules itself | the worst path gone, no clock more | 30 LUT4 |
| 9 | Tell the tool which memory is never read while written | worst seed 84.22 to 86.26 MHz | none: 192 LUT4 fewer |
| 10 | One queue whose words get a late part | no wait registers, one pointer | none in memory |
| 17 | A write port that is idle while you read is a second read port | a second lookup in every clock, 0 block RAMs | 1,150 LUT4, and fixed places for its RAMs (14 of 16 seeds without, 16 with) |
| 18 | A far user of the reset gets a reset register of its own | with the bookkeeping of 7: worst seed 79.88 to 87.77 MHz | a register each |
| 19 | The plain case is the general one with a constant | colour in perspective: no stage and no clock a pixel, old images the same to the bit | 4 multipliers |
| 20 | Take the input a stage earlier, and a register is free | the worst seed 81.36 to 86.01 MHz, no clock more | 2 registers more in all |
| 11 | Make the simulation nastier than the chip | hidden dependences show at once | none |
| 21 | A register stage on the request, and the bus answers a clock later | with a second master on the bus: 5 of 8 placements to 7 of 7, no RTL of the targets changed | two clocks an access, where the link takes 20 and more for one |
| 22 | A stand-in is only as right as what it assumes: read the moments in the RTL | a picture could be lost, and every test passed | none |
| 24 | Look for equal vertices in the finished words | sharing that cannot change a pixel, for all that is drawn: 16 to 27% fewer with light maps that lie together | none on the PC that could be measured |
| 25 | A chain in place of registers that are chosen by a counter | the slowest path of 4 in 8 placements gone, no clock more | none: fewer LUTs |
| 12 | The model says how much work, not only which picture | faults that change no pixel are caught | a counter each |

## Less work

**1. Do not do work whose weight is 0.** Trilinear looked up two MIP levels for every pixel. For about half of the pixels of a level the second has weight 0: nearer
than level 0, at the last level, exactly on one. Leaving it out changes no pixel. `halls` 14.2% with light maps and 18.9% without, `town` 15.4%, `demo` 24.5%
(simulation; `hist/2026-12-22-second-level.md`).
*Applies* where a unit that is the bottleneck is asked for something a multiplication by 0 then removes. The weight has to be known *before* the unit is asked,
which is mostly a matter of moving a small sum forward.
The PC can do the same for whole polygons: where two textures are mixed by the vertex alpha and it is 0, or 255, at every corner, only one is seen, and it alone is
drawn (`lagoon`'s ground; same pixels in 15 frames compared; the graphics API does it for every program). Not quite free where the second one is left: its coordinates
move to the first pair, which has four bits more, and 3% of the pixels of pure noise changed. Both textures must be filtered alike, or the one that is left looks different: that was wrong at first.
*Next:* the sibling's `rast_engine` makes the second visit whenever trilinear is on (`levels2`); the same holds there for the second texture's levels. Ideas here: a bilinear
pixel exactly on a texel needs one word, not four (fewer misses, no clock); fog of weight 0.

**2. One number for many pixels, on the safe side.** Each 8x8 block keeps a depth that is never nearer than the farthest visible one in it. A triangle behind it is not
walked there. The number need not be exact: too far costs time, never a pixel. `large` 1,813,815 to 655,843 clocks, `random` 1,038,241 to 626,509; nothing
for small triangles (`hist/2026-12-21-walk-by-blocks.md`). I had estimated a few hundred LUTs; it is about 3,000.
*Applies* where many cheap decisions come out the same. Choose the side on which an error is only slow, and leave the exact test behind it.
*Next:* the sibling draws at once and has a depth buffer: a farthest depth per 8x8 block would save it reads as well (idea).

**3. Look early, decide late.** Pixels behind something already drawn are left out before shading, by a second copy of the depths that may be out of date.
The real test stays at the end. So the early look needs no interlock and may miss: it finds 96% and more of what an ideal one would
(`hist/2026-12-22-look-before-shading.md`).
*Applies* to any long pipeline with the exact test at its end. Two conditions: a stale answer must be wrong in the harmless direction only, and the late test must not rely on the early one.

**4. Overlap stages, a set of memory each.** Pass 2A works on the next tile while 2B shades this one. A third of `town`'s clocks, two fifths of `mesh`'s
(`hist/2026-12-21-passes-overlapped.md`). The same was done with the flush. The block RAMs cost more than they look: they spread and took the clock with them (1 of 8 seeds) until 5.
*Applies* when stages wait for each other by turns. Measure the waiting first: a stage that is always the slow one gains nothing.

## The clock

**5. Block RAMs placed by a script** before the placer runs (`scripts/ram_floorplan.py`; the sibling's idea). Worst / middle seed 73.84 / 80.84 to 88.10 / 90.21 MHz
(`hist/2026-12-21-block-rams-placed.md`). *Next:* any new memory of more than a few block RAMs, before touching its RTL. Multipliers too: keeping `tile_attr`'s
in one half took 6 of 8 seeds to 16 of 16. **Do both together:** places for the texture cache's RAMs alone took the two-lookup cache from 14 of 16 seeds to 4,
since other multipliers were pushed away; those held too, 16 of 16 (`hist/2026-12-22-cache-floorplan.md`). Try positions by placement alone and total wire, 4 minutes for 12.

**6. Count, do not wait.** "Wait" from the end of a pipeline back to its start was the first slow path of the design. Now who sends counts what is on its way
and stops when the queue at the end could not take it; between the two nothing ever waits, and the flag is a register
(`hist/2026-12-20-renderer-in-the-design.md`). It has a second use: clocks added between the counter and the queue need no change of control. That is how trick 1 got its four.
*Applies* to every pipeline longer than three or four stages. The queue must hold the pipeline's length, or it limits the rate.

**7. Compare, then decide, then undo.** The cache compared eight tags, joined the answers and stopped the lookups behind in one clock. Now each comparison ends in a register, the
decision is a cell behind it, and the one lookup that slipped through is stopped a stage later, before anyone can see it. Worst seed 80.74 to 86.40 MHz
(`hist/2026-12-22-tag-comparison.md`).
*Applies* where something is stopped early only because that is the obvious place. Ask: what is the *last* stage at which stopping it is still invisible?
A proof is worth having here ("every lookup is answered three clocks later, unless a miss stops it").

The same with bookkeeping: what a decision changes in a table (a bit among 32 cleared, a count) can follow a clock later, out of the decision's register, if nobody
reads it in between. With the reset below it took the worst of 16 seeds from 79.9 to 87.8 MHz.

**18. A far user of the reset gets its own register.** One reset for the whole chip is a wire of 9 ns to the corners. Each unit far off (the memory controller, the host port) takes it a clock or two later.

**8. A tree, not a loop.** `for (i) if (x[i]) n = i;` reads well and becomes a chain, ten cells for 32 bits, each with its wire. Written as pairs that are joined it is a few cells
deep (`rtl/common/leading_zeros.sv`, proved for all 2^32 inputs; `hist/2026-12-22-leading-zeros.md`).
*Next:* the sibling's `rast_persp` still has the loop; the module can be taken with its proof as it is. Look for the pattern in every priority choice.

**9. `no_rw_check` where it is true.** The tool puts a bypass behind each block RAM in case a word is read while written, a cell in the slowest place there is. Tell it
where that cannot matter (`BYPASS` of `rtl/common/ram_sync.sv`). **Not everywhere:** the bypass also brings registers for the write side, and two memories whose
writes come out of logic needed them; off in all 14 it was worse than before (13 of 15 seeds).
*Applies* where the write comes straight out of registers. (`hist/2026-12-22-blender-memory.md`)

**10. A queue whose words get a late part.** A value that takes four clocks to work out from its pixel would hold 200 bits in registers for four clocks. The pixel goes into the queue at once
and the value follows into the same word; the word is offered when it is whole (`rtl/common/fifo_late.sv`, proved). My first form had two queues side by side,
each looking at the other: that became the slowest path of the design in 14 of 16 placements.
With one queue none of its registers is among the slow ones (`hist/2026-12-22-second-level.md`).
*Applies* where a few late bits belong to a wide word and there is a queue behind anyway. The queue is then also the delay line.

**17. A write port that is idle while you read is a second read port.** The texture cache is never read while it is filled, so the port that fills it can look up as well: twice the
lookups from the same block RAMs, 1,150 LUT4 (Fable's idea; prototype, `hist/2026-12-22-plan-two-textures.md`). It is not free: twice the words come out of the same RAMs, and the routing got slow (14 of 16 seeds, one never routed). With trick 5 it is 16 of 16. In the design since, for the two MIP levels of a trilinear pixel: `halls` 22% fewer clocks in simulation, 15% on the board.
The next level's coordinates cost nothing but a shift, since rounding down twice is rounding down once. The first thought was a second cache at 16 to 22 block RAMs.
With it: **a simpler rule may be nearly as good.** "Not filled last" for "not used last" costs 2 to 3% more fetches in the worst scenes and takes the notes from four memories with a write for every hit to one
bit a set. Count it in the model first; it took minutes.
*Applies* to every memory that is filled in one phase and read in another: tables, the frame's copy, the tile's colours. The ECP5's block RAM has two full ports up to 18 bits wide.
The frame's copy has it since: positions and triangles once for two passes that read at the same time, 16 block RAMs fewer. With it: **two sets of which one is only written and the other only read are one memory**, the set above the address, if a block RAM has the words: 4 fewer (`hist/2026-12-29-one-copy.md`).
The memory then stands between its two readers, and wants its place there and not where the first copy was: 3 of 6 seeds, and 8 of 8.

**25. A chain in place of registers that are chosen.** The loader put a record's word 0 to 7 each into a register of its own, by a counter. Every record has the same number of words, so when the last is there the others are so many places back in a shift register: no counter in front of any enable. It was the slowest path in 4 of 8 placements and is gone, with no clock more and fewer LUTs. *Applies* to every wide word put together from narrow ones, if its length is fixed for each kind (`rtl/tile/tile_load.sv`).

**19. The plain case is the general one with a constant.** Linear colour goes through the division for perspective too, divided by 1 (shifted by 7, times 65536). So there is one way and no choice behind the
multiplier; what is chosen is two constants, well before they are used, in registers (the sibling's, `rtl/rast/rast_persp_color.sv`). *Applies* where two kinds of items share a pipeline and one is a special case of the
other's sum. Look for constants that give the old result to the bit, or every old image changes.
With it: **products ahead of a stage that takes one item a clock.** The set-up works out one plane in each clock, so the colours times 1 / w are three multipliers just in front of it, not twelve and not a phase of their own: no clock for a
textured triangle.

**20. Take the input a stage earlier.** The fog's product and sum were in one clock. The depth it starts from travels with the pixel for thirty stages, so the unit got a stage more and its input from one stage before: the weight
comes when it came. *Applies* to every side sum whose input waits in a delay line anyway: look there before adding a stage to the pipeline (`hist/2026-12-22-perspective-colour.md`).
The same **behind a comparison**: a depth test's result went through "is the quad valid, is the pixel inside, which pass is it, which function" to the memories' write enables. All of these are known a clock before the comparison: combine them there, one bit for each use, and only gate its result. Two to three levels of logic less, no clock more (`hist/2026-12-30-batches-of-tiles.md`).

**27. More than fits: cut the picture, not the list of triangles.** A frame in parts by draw order needs each tile's depth out and in again. In runs of tiles nothing is kept between the parts, each part is an ordinary frame, and all the hardware needs is a first and a last tile. What lies across a cut is sent twice: take the tiles along the screen's shorter side,
and fill each part until the next tile does not fit; looking for better cuts saved little (`hist/2026-12-30-batches-of-tiles.md`).

## Checking

**11. Nastier than the chip.** In simulation `ram_sync` returns the *inverted* old word when a word is read while written. The chip may return anything there, and
simulators return something plausible, which hides the mistake. One line, and every user of the module is tested for it.
*Next:* the sibling's memories return the old word (`rtl/common/ram_dual_clock.sv` has `no_rw_check` and no such check). Other places for the idea: outputs without
`valid` set to noise, SDRAM data outside its window.

**12. Compare the work, not only the picture.** The model counts quads, set-ups, texture blocks, pixels left out, and the bench holds the RTL to them. "Never evict the older
way", "walk a hidden block all the same" change no pixel; the counts stop them. Where the RTL's choice depends on timing (3), the bench gives the RTL's choice to the model
and checks that it was allowed.

**13. Plant faults, and believe the ones that get through.** After each step the finished RTL is broken in 10 to 40 places, and every fault has to be stopped or explained. The list of survivors is
the list of missing tests: today's found that no frame had a texture without MIP levels under a material with MIP on, after the logic for it had moved out of a unit test's reach.
A small scene closed it. *Look there first after moving logic between modules.*

**14. Same to the clock.** A change that is only for timing must leave every old frame the same to the clock. It is a stronger check than the picture and costs nothing.
Draw each frame in a run of its own, or the frames before it shift the counts.

**15. Count in the model before building.** The two-way cache, the walk by blocks (five forms of it) and both textures at each pixel were counted first. It said beforehand
where there is nothing to gain: a depth per block does nothing for `mesh`, and one visit for two textures needs the second way first.

**16. Say once what the picture means.** Hardware held to a model finds every difference, and no mistake that both make. One small test of the meaning does: a texture whose levels
have a colour each, and the question which colour comes out. A fixed MIP level had been two levels off
in every frame since the PC's format changed, on the board too, and thirty lines of such a test would have shown it then. What did show it was 14: `live` should have
stayed the same to the clock after a repair for perspective only, and did not (`hist/2026-12-22-fixed-level.md`).

**22. A stand-in is only as right as what it assumes.** The board's stand-in had the display count a refresh and take the new picture in one moment. The hardware has 1.1 ms between, a picture can be lost in it, and every
test passed. Read such moments in the RTL, both of them, before writing the stand-in (`hist/2026-12-29-quake-level-by-keyboard.md`).

**23. A clock from a counter.** When something slow to ask only counts, the PC still gets its time: an answer `n` says that count `n` lies before the answer and count `n + 1` after the question. The narrowest of
all these, let out by the crystals' drift, is within half a round trip. Ask just around the count: other answers say nothing new (`DisplayClock` in `sw/host/liveboard.py`).

**24. Look for equal vertices in the finished words.** Not by place, and not by what the program knows about its corners: when a frame's vertices are ready to be sent, those with the same words are one. It cannot change a pixel, it needs no
word from who draws, and it takes no time that shows (one 64-bit number for each row, sorted, then compared in full). What is left to do is to have neighbours come out the same: the same shift of the texture, light maps that
lie together (`same_rows` in `sw/host/gl.py`, `sw/host/joined.py`). *Applies* to any mesh that comes as separate polygons.

**25. Keep a copy of what changes, and send the difference.** A program says which rectangle of a texture is new, generously; the library compares with its copy and sends only the words that differ, and short gaps
between them, as it knows what is in those. The program need not know the order of the texels in the memory. With what changes laid together in one corner of one page, 204 light maps went from 1,656 writes to 45
(`tex_sub_image_2d` in `sw/host/gl.py`). *Applies* to anything that is written again and again over a link where each write has a price.

**26. Where a table says maybe, ask a second time.** What a level's table lets through is all that may be seen from anywhere near by; for a model it is worth a dozen or more straight lines from the eye to its corners, through the level's own tree. 58 to 64% of the models went, none that showed a pixel in 288 tries, for about 1 ms with
all lines in one call (`hist/2026-12-29-monsters-counted.md`; in the demo since `hist/2026-12-29-monsters-drawn.md`). Three things to get right: begin the lines at the near plane, not at the eye; rock that a line begins in hides nothing, since it has no inside that is drawn; and spread the ends over the surface, always the point farthest from those taken, so that more lines can only find more. *Applies* to what is dear to draw and cheap to test: not to single walls.

**28. Threads tested on a made-up clock.** Give each thread a time of its own, which goes on when it sleeps or uses the device, and always let the one that is earliest run. What would be at the same time is at the same time, every run is the same, a wait for ever is found at once, and frame rates can be tested to a few
percent in a second or two (`World` in `sim/cocotb/test_liveboard.py`).

**29. Tell when something will be done from its own count, not from when it was found to be done.** Else looking late makes the next look later still (`hist/2026-12-30-sending-thread.md`).

## What looked good and was not

- **Faults put in on purpose, and every one found.** All 36 copies failed because a program was missing in them, and no test had looked at a fault. Run one copy without a fault too, and see it pass; then 34 were found, and the other two said something (`hist/2026-12-30-walking-and-doors.md`).
- **A test that could not fail.** The board's picture was right after textures had changed, so the cache forgets? It was right without forgetting too: the frame was large enough to push everything old out. Break on purpose what a test is for, and see it fail, before
  believing it; here it took a view of 68 texture blocks (`hist/2026-12-29-water-and-lights.md`).
- **A saving counted by a part of what has to be equal.** Corners at the same place: 24 to 26%. Corners with the same light too: 16 to 17%. Count with the whole condition, or call it the most there can be.
- **"The slow path is not in what I changed, so it is bad luck."** Synthesis arranges the whole design anew: a comparison in an untouched file got a level longer, and 5 of 16 placements failed by it. Count the levels in both netlists before trying more seeds (`hist/2026-12-30-batches-of-tiles.md`).
- **Judging by one seed, or by the count that pass.** Edits that change no logic move the slow path. 16 seeds, and the row of the register that was changed.
- **A trial netlist that was not looked into.** What nobody uses, synthesis removes: a prototype's second read path was gone, and its 16 good placements said nothing about it. Count the registers that should be there.
- **A placement without a time limit.** One seed that does not route holds up everything behind it, and slow routing is a result to read, not to wait for.
- **A region whose side has no site on it.** nextpnr's refinement can push a cell out of its region and then looks for a new site at the region's nearest point for ever: 3 of 57 placements hung.
  Sides on rows and columns that have a site for the cell cannot (`scripts/ram_floorplan.py`). Found by reading the placer's source, in minutes, after two rounds of calling it bad luck.
- **A checker that follows what it checks.** The bench replayed the blocks the hardware asked for, so asking for too many was right by definition. It now also adds up what each pixel should ask for, from the model.
- **Giving away free sites on a floorplan.** Ten RAMs put into a row's free end pushed out what the placer had there, and it moved memories that have no fixed place to the other end of the chip,
  80 columns from their logic: 4 of 16 seeds failed, in paths the change had not touched. After a RAM is added, look where those without a fixed place went.
- **Freeing sites on a floorplan** does the same. With 20 block RAMs gone, two memories without a fixed place, which had stood well while the rows above were full, went up to 50 rows or 50 columns from their logic: one seed of eight failed by it in each of two layouts. Place without routing (`--no-route --write`), and list where each group stands: minutes, and it names them.
- **A region that nobody looked at again.** The shading set-up's multipliers were held in two rows, and their logic stood two rows higher. The slow paths' coordinates showed it at once; seeds never would have.
- **Committing a timing change before its placements are read** (af7f763). And place exactly the source that is committed.
- **One median of a board run, for a difference of 2%.** The same bitstream's medians of 16 frames of `halls` differ by up to 3% from load to load. Load the two in turn, several times, or take the simulation's count.
- **Both textures at one visit**, for the clocks: with one lookup a clock it is only 1 to 3% faster than a second pass over the triangles, since the lookups are the work
  (`hist/2026-12-22-plan-two-textures.md`). Look for what the bottleneck does, not for how often the pipeline is entered.

## For the sibling, in this order

1. No second visit where the next level has weight 0 (1). It has trilinear on both textures, so more to gain than here. The weight is known in `rast_persp` only, after
   the walk has decided on the visits: the sum has to move forward.
2. `leading_zeros.sv` for `rast_persp` (8), if that path shows in its table of registers.
3. The inverted word in `ram_dual_clock` for memories with one clock (11).
4. A farthest depth per block (2): needs a study in its model first.
