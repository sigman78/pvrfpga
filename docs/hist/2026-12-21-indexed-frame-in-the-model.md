# The indexed frame in the reference model, and what it measured

2026-12-21. Step 1 of "Order under the cap" in `2026-12-30-performance-record.md`: the frame as vertices,
triangles, materials and packed tile lists, with triangle set-up as the board is to do it,
in the reference model only (`sim/ref_model/indexed.hpp`, `indexed.cpp`; `pvr_ref indexed
SCENE`). No hardware reads the format; frames from records stay what the hardware is held to.

## What is there

- The format and its words (`IndexedFrame::pack`, `unpack`): 9 words a vertex in two tables
  (positions 3, attributes 6), 3 a triangle, 4 a material, 301 offsets, an entry a word.
- The PC's part (`build_indexed`): vertices shared where every field is equal, materials
  shared, lists by the edge functions or by bounding boxes, vertices numbered by tile or as
  submitted. It is fed by a log of what `submit()` rounded, so every scene works unchanged.
- The board's part (`board_setup`): edges in whole numbers (the PC's, bit for bit); planes by
  a 17-bit reciprocal of the area (`pixel.hpp`'s, the one perspective has) and a start
  worked out from the rounded steps and vertex 0; Q, S, T brought to one scale by shifts;
  the MIP word from two products, a larger-plus-half-smaller length and a table of 16;
  culling by the area's sign. It makes a record of `format.hpp`, so Pass 2A and 2B are the
  existing ones.
- The model sets a triangle up once. That this is what per-tile set-up gives is checked: a
  triangle moved by a tile has the same steps and the same values a tile on.

## Numbers (seed 1)

| Scene | Triangles | Vertices | Frame, bytes | As records, bytes | Entries, boxes | Entries, edges | Quads, boxes | Quads, edges |
|---|---|---|---|---|---|---|---|---|
| `boxes` | 2,053 | 2,940 | 75,270 | 254,572 | 5,544 | 4,707 | 289,780 | 253,577 |
| `town` | 2,053 | 4,051 | 95,292 | 254,572 | 5,544 | 4,707 | 289,780 | 253,577 |
| `random` | 1,577 | 4,269 | 100,768 | 195,548 | 9,629 | 6,923 | 1,077,249 | 899,252 |
| `small` | 3,286 | 9,626 | 204,216 | 407,464 | 5,717 | 5,307 | 132,547 | 130,353 |
| `large` | 443 | 957 | 40,368 | 54,932 | 21,915 | 9,933 | 4,607,006 | 2,283,919 |
| `layers` | 2,616 | 7,848 | 173,374 | 324,384 | 9,318 | 7,898 | 719,986 | 669,050 |

Findings:

- **Vertices are the limit, not triangles.** The scenes have 1.4 to 3.0 vertices a triangle,
  not the 0.5 to 1 of a mesh: five of eleven are over 4,096 vertices, `small` at 3,286
  triangles has 9,626. Positions are shared (`sheet`: 825 positions under 4,608 vertices);
  it is a colour a triangle, or a texture coordinate a face, that keeps vertices apart.
- **Lists by the edge functions** have 7 to 55% fewer entries than bounding boxes give, and
  Pass 2A visits 2 to 50% fewer quads (`town`: 15% and 12.5%). More than was guessed.
- **A vertex cache saves about half at best**, and there is little to save. `town`: 1,749
  shading set-ups look up 5,247 vertices, 31,500 attribute words uncached; 64 lines of one
  vertex fetch 19,400, 256 lines 16,000. Lines of 4 or 8 vertices fetch more words than
  lines of one unless there are 256 of them. Numbering vertices by tile matters only for
  the long lines (`small`, 256 lines of 8: 57,600 words against 185,000). The record cache
  in front has already taken the repeats.
- **Planes by reciprocal are accurate enough.** Depth at 25 million pixels of triangles of
  any shape is at most 1.97 units from the exact plane; texture coordinates at the vertices
  at most 0.02 texels; the MIP level at a triangle's middle within 4 sixteenths of the PC's.
- **Images against those from records.** Without textures, 0 to 168 pixels of 307,200
  differ. With textures 2 to 8% differ, nearly all by one step of a channel (`demo`: 6,001
  by more). The cause is not set-up error but Q's scale: the PC makes Q 2^31 at a
  triangle's nearest vertex, the shift makes it anything from 2^30 to 2^31, and the
  per-pixel MIP arithmetic follows a logarithm by straight pieces between powers of two.
  With Q scaled as the PC does, and everything else the board's, `town` goes from 12,420
  pixels to 2,182 and `demo` from 25,763 to 3,900 (313 by more than a step).

## Faults

Fourteen planted in `indexed.cpp`. The first round stopped seven of eleven and named three
checks that were missing, now there: depth at pixels (a start made from 32-bit steps was off
by 61,440), a texture turned on the screen (a length without its smaller part), a
translucent entry. Twelve of fourteen stopped. The two that are not, a product not rounded
and a reciprocal of 15 bits, cost precision inside the tolerances; they will be pinned when
hardware is compared word for word.

## Not done

- Triangles drawn into a texture before the frame still come from records.
- Clocks are not modelled; the counts above are entries, quads and set-ups.
- Translucent triangles are listed and, as before, not drawn.

## Decided (user, 2026-12-21)

- One number a vertex stays. 4,096 vertices are then the limit that binds first; scenes
  with a colour a triangle reach it at about 1,400 triangles.
- Q's scale by shifts stays, and the images may drift from those from records "under
  control": `pvr_ref test` holds every scene within 0.2% of the pixels without textures,
  12% with, 3% by more than a step.
