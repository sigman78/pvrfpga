# A colour per vertex, and how Pass 2B gets from tags to colours

2026-12-20. Step 4 of Phase 1, first part: the shading record of a triangle, with red, green
and blue as planes, and the two ways of shading counted against each other (the handoff's
"option A or B", question 4 of the plan). First step towards the goal the user set the same
day: parity with what the Voodoo-class project draws.

![Boxes with a colour per vertex](2026-12-20-oracle-gouraud.png)

The bands on the big faces are the 16-bit colours; dithering, which the sibling has, is not
in yet.

## The shading record

128 bytes, 32 fields, of which nine are used: three planes of start, step across, step
down, in 16.16 modulo 2^32, exactly like the depth. The set-up makes all four planes with
one piece of code now. A pixel's channel is bits 25:16 of the plane's value, read as a
signed number and clamped to 0 to 255.

The deliberate faults said something about that clamp: taking it out changes nothing the
checks can see, and neither does reading one bit fewer. Both are right not to: half a unit
is added to every plane's start (so that dropping the fraction rounds to the nearest), a
covered pixel's true value lies between the vertices' values, and the rounding of the steps
adds up to a hundredth. So the value is within 0.5 to 255.5 and never leaves the 8 bits.
The clamp only ever acts on triangles thinner than a pixel, for which nothing is promised;
there it turns a wrapped colour into a merely wrong one. It stays, and the comment says
what it is for. (The same holds for depth: the vertices' keeping to 1 to 65534, which the
first entry gave a reason for, is not needed for that reason.)

## Way A or way B

- **A**: for each triangle that is visible in the tile, fetch its record, walk its bounding
  box's part of the tile a pixel a clock, colour the pixels whose tag is its number.
  Additions only.
- **B**: go through the 1,024 pixels once; a pixel's triangle comes from a small cache of
  records, fetched when it is not there, the one unused for longest making room.

Clocks a tile, mean over the frame, a fetch counted as 18 clocks (the colour planes' words):

| Scene | Visible triangles a tile | A | B, cache of 1 | 4 | 16 | 64 |
| --- | --- | --- | --- | --- | --- | --- |
| boxes | 7.2 | 2,234 | 2,266 | 1,614 | 1,153 | 1,153 |
| random | 12.6 | 7,382 | 3,902 | 2,463 | 1,251 | 1,251 |
| small | 16.1 | 1,730 | 2,935 | 1,857 | 1,314 | 1,314 |
| large | 4.2 | 3,924 | 2,225 | 1,189 | 1,100 | 1,100 |
| sheet | 11.7 | 2,505 | 3,437 | 2,045 | 1,235 | 1,235 |
| layers | 12.9 | 5,005 | 3,412 | 2,346 | 1,256 | 1,256 |

**B with a cache of 16.** With 16 entries every triangle is fetched once a tile in these
scenes (the fetches equal the visible triangles, to the first decimal), and 64 entries buy
nothing more: the handoff's 64-entry attribute cache is four times what is needed. Way A
walks two to seven times the tile's pixels, because the boxes of the triangles that are visible
overlap, and it is worst exactly where Pass 2A is worst too.

What B costs instead: a pixel's value is the plane's start at the tile's origin plus two
products of a step with a 5-bit number, for every plane, where A only adds. And the cache
holds records already moved to the tile's origin, read whole in a clock: 16 entries of 9
planes are 864 bits wide now, more with textures; that is logic-cell memory, not block RAM.
A record with textures will be two or three times the 18 words, so the fetches (7 to 16 a
tile) will count for more, but they are the same number in A.

## The checks

Colour of 15 million covered pixels within 0.501 of the plane; clipped triangles' red against
the uncut plane; the scenes now have a colour per vertex, and the passes still give the
immediate mode's image. Six deliberate faults: three stopped at once, two are no faults within
what is promised (above), one was a gap: colour not clipped along with a vertex at the screen's
side. The clip check looks at red now and stops it.

## Angles for a write-up

- Two mutants that survive because the code they break cannot be reached, and what that
  says about a clamp.
- "Option A or B" settled by counting, and a cache a quarter the size that was budgeted.
