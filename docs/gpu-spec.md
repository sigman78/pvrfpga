# pvrfpga GPU specification

Revision of 2026-12-30, frame format 10, as run on the board: two textures a pixel, vertex alpha, colour in perspective,
frames in batches of tiles, the FT232H link, the start screen.

This document specifies the GPU as a programmer or a hardware engineer needs it: numeric
formats, limits, the order of operations on a pixel, every piece of state and what it
selects. It is also the checklist of the project: each numbered item carries a status.

| Status | Meaning |
| --- | --- |
| `OK` | Implemented. Bit-exact against the reference model in simulation, and run on the board |
| `PLAN` | Not implemented; decided, with a plan document named |
| `?` | Open. A missing part, a gap or a finding of this revision's author: something a GPU of this class would be expected to have, or a question the design has not answered. Not decided |
| `NO` | Not supported, by decision or as a consequence of the architecture |
| `NO?` | Proposed as not supported; not yet confirmed |

Normative definitions: the arithmetic is `sim/ref_model/` (`pvr_ref`), which the hardware
is held to bit for bit; the frame's layout is `sim/ref_model/indexed.hpp`; the registers
are the header of `rtl/tile/tile_render.sv`. Where this document and those disagree, they
are right and this document has a defect. Section 14 collects every `?`.

## 1. Overview

pvrfpga is a fixed-function, tile-based deferred renderer for the ULX3S
(ECP5-85F, 32 MB SDRAM, DVI), with up to two textures a pixel.

- **Retained mode.** The host writes a complete frame description into memory and starts
  it. There is no immediate drawing command, and no state changes during a frame other
  than the material a triangle names.
- **Deferred shading.** Visibility is resolved for a tile of 32 x 32 pixels before any
  pixel of it is shaded; each opaque pixel is shaded once. A tile's translucent triangles
  are drawn over it afterwards, in the host's order (OUT-3).
- **Division of work.** The host transforms, lights, clips, snaps vertices to the
  sub-pixel grid, shares vertices, and sorts triangles into tiles. The device does
  triangle set-up, culling, hidden surface removal, attribute interpolation, texturing,
  fog, dithering and the framebuffer write.

Per-pixel order of operations (section 7 to 10):

```
coverage -> depth test -> [visible triangle per pixel] -> colour and S,T,Q planes
  -> perspective division (texture coordinates; colour if SHD-3 says so) -> MIP level -> texel fetch and filter
  -> texture, vertex colour and second texture combined (MAT-6 to MAT-8) -> fog -> [translucent: blend] -> tile, 8 bits a channel -> dither -> RGB565 -> framebuffer
```

## 2. Implementation limits

| ID | Limit | Value | Status |
| --- | --- | --- | --- |
| LIM-1 | Display mode | 640 x 480, 59.5 Hz, DVI | `OK` |
| LIM-2 | Other display modes | fixed: 300 tiles in the format and the tile loop | `NO` |
| LIM-3 | Colour buffer format | RGB565; line pitch 1,024 words; base address by register | `OK` |
| LIM-4 | Colour buffer with alpha, or 8 bits a channel | the memory word is 16 bits. Within a tile the colours have 8 bits a channel (OUT-15) | `NO?` |
| LIM-5 | `MAX_TRIANGLES` | 4,095 a batch (12-bit tag, `0xFFF` reserved); a frame may be several batches, each a run of its tiles (CTL-11), so a frame has no limit but the time | `OK` |
| LIM-6 | 14-bit tags (16,383 triangles a batch) | not needed since a frame may be several batches (`goal-10k-tri.md`, idea 9) | `NO?` |
| LIM-7 | `MAX_VERTICES` | 4,096 a batch (12-bit index), no limit for a frame of several (CTL-11). In one batch, with monsters too few for about 1% of the views of a level of Quake 2, 6,361 at most on foot (`hist/2026-12-29-monsters-counted.md`); enough for nearly all, 8 of 89,824 frames are beyond, if the PC leaves out models behind walls and nobody moves (`hist/2026-12-29-monsters-drawn.md`). 60 of 208 block RAMs are free since both passes share one copy (`hist/2026-12-29-one-copy.md`); with a smaller frame too the whole design with 6,144 vertices and triangles would take 166 of the 208 (`goal-10k-tri.md`, 29 to 31: ideas). Batches need none: 7,929 triangles with 10,542 vertices are three (`hist/2026-12-30-batches-of-tiles.md`) | `OK` |
| LIM-8 | `MAX_MATERIALS` | 256 a batch, number 0 in each | `OK` |
| LIM-9 | `MAX_ENTRIES` (tile list entries, summed over tiles) | 16,384 a batch; no limit per tile but that a tile cannot be divided: what one tile needs has to fit in one batch (LIM-5, 7, 8) | `OK` |
| LIM-10 | Tile size | 32 x 32 pixels | `OK` |
| LIM-11 | `MAX_TEXTURE_SIZE` | 256 texels a side | `OK` |
| LIM-12 | Texture dimensions | powers of two, 1 to 256, width and height independent | `OK` |
| LIM-13 | Textures over 256 a side | 12 coordinate bits are kept per pixel | `NO?` |
| LIM-14 | Texture memory | any address in 2^24 words that is a multiple of 64 | `OK` |
| LIM-15 | Texture units | 2: two textures a pixel in one pass (TEX-27); more by drawing the triangle again with EQUAL | `OK` |
| LIM-16 | Sub-pixel bits | 4 | `OK` |
| LIM-17 | Depth bits | 16 | `OK` |
| LIM-18 | Texture cache | 512 blocks of 64 texels: 256 sets of two, by the lowest 8 bits of the block's number. Of a set's two the one that was not filled last is replaced | `OK` |
| LIM-19 | System clock | 83.33 MHz; 15 of 16 placements meet it (80.7 to 91.6 MHz, `hist/2026-12-30-start-screen.md`) | `OK` |
| LIM-20 | 100 MHz | the best of 16 placements has 91.6 MHz | `?` |

Exceeding a limit: the host tool refuses to build the frame. The device clamps the counts
in the header to the limits and skips list entries that name a triangle beyond the count
or stand out of order (FRM-9), and counts them in `PASSED`. No other input is validated by the device (section 13).

## 3. Coordinate systems and numeric formats

| ID | Quantity | Format | Range | Status |
| --- | --- | --- | --- | --- |
| FMT-1 | Window x, y | unsigned 10.4 fixed point, pixels | 0 to 1,023 15/16; x right, y down | `OK` |
| FMT-2 | Pixel centre | (px + 1/2, py + 1/2) | | `OK` |
| FMT-3 | Depth z | unsigned 16 bits, smaller is nearer | 1 to 65,534 at a vertex | `OK` |
| FMT-4 | Depth interpolation | linear in window space; 16.16 internally, steps rounded to nearest | error under 1/128 unit over the screen | `OK` |
| FMT-5 | 1/w | 24-bit mantissa (top bit set) x 2^-e, e 4 bits | dynamic range 2^15 within a frame | `OK` |
| FMT-6 | s, t | u/w and v/w as signed 24 bits, u and v in texels, scaled by 1/4096 | about +-2,000 texels at the nearest vertex (derived from the widths; not tested at the limit) | `OK`, limit `?` |
| FMT-7 | Vertex colour | R, G, B unsigned 8 bits | 0 to 255 | `OK` |
| FMT-8 | Colour interpolation | linear in window space, or in perspective (SHD-3); linear: 16.16; 10 bits signed taken and clamped to 0..255 | | `OK` |
| FMT-9 | Texel | RGB565 | | `OK` |
| FMT-10 | Texture coordinate at a pixel | u, v in sixteenths of a texel, signed, 18 bits | within +-4,096 texels; what is seen beyond the texture's sides: TEX-16 | `OK` |
| FMT-11 | Level of detail | signed, sixteenths of a MIP level | | `OK` |
| FMT-12 | Plane accuracy | a step is right to about 1 part in 2^14; a plane is exact at vertex 0 | | `OK` |
| FMT-13 | W-buffer, 24-bit or floating-point depth | | | `NO?` |
| FMT-14 | Depth precision at distance | 16 bits linear in z; no guidance for the host on near/far ratio | | `?` |

Coordinates outside FMT-1 cannot be expressed. There is no guard band (RAS-7).

## 4. Frame description

A frame is one block of 16-bit words at `FRAME_BASE`:

| Part | Words | Contents |
| --- | --- | --- |
| Header | 4 | vertex, triangle, material and entry counts; bit 15 of the vertex count: vertices of 12 words (FRM-3) |
| Positions | 3 a vertex | x[13:0], y[27:14], z[43:28], e[47:44] |
| Attributes | 6 a vertex | q[23:0], s[47:24], t[71:48], R[79:72], G[87:80], B[95:88]. Of 12-word vertices 9: also s2[115:96], t2[135:116], the upper 20 of 24 bits, signed, on the scale of s and t; [143:136] the vertex alpha (OUT-18) |
| Triangles | 3 a triangle | three 12-bit vertex indices, an 8-bit material index |
| Materials | 8 a material | mode word, LOD word, texture address and size (2), sampler word, depth bias, blend word (OUT-5), alpha test word (DEP-10) |
| Offsets | 301 | start of each tile's list in the entries; the last is the end |
| Entries | 1 an entry | triangle index [11:0], translucent [15]; a tile's opaque entries first (FRM-9) |

| ID | Item | Status |
| --- | --- | --- |
| FRM-1 | Indexed triangles with shared vertices | `OK` |
| FRM-2 | Every vertex carries every attribute (9 words, or 12 with a second pair of texture coordinates and an alpha) whether used or not | `OK` |
| FRM-3 | Vertex layouts that omit unused attributes | `OK` for the second pair of texture coordinates and the alpha: one bit of the header, for the whole frame. Else `?` (a bandwidth matter, not a functional one) |
| FRM-4 | Tile lists built by the host, by the triangles' edges | `OK` |
| FRM-5 | Tile lists built by the device | `NO?` |
| FRM-6 | Draw order: a tile's list order. Observable only with depth test or depth write off | `OK` |
| FRM-7 | Reserved bits: 4 in the mode word, 6 in the sampler word, 4 in a triangle's third word, 3 in an entry. The device ignores them; the host writes zeros | `OK` |
| FRM-8 | Frame format version field in the frame | `NO`: the device names the format it reads in a register (CTL-10), and scene files carry a version of their own |
| FRM-9 | A tile's list has its opaque entries first, then its translucent ones in the order they are drawn. An opaque entry behind a translucent one is skipped and counted in `PASSED` | `OK`; the skipping in simulation only |

## 5. Primitives and rasterisation

| ID | Item | Specification | Status |
| --- | --- | --- | --- |
| RAS-1 | Primitive | triangle | `OK` |
| RAS-2 | Strips and fans | expanded by the host; vertices are shared by index | `NO` |
| RAS-3 | Lines and points | none; the host may send thin triangles | `?` |
| RAS-4 | Coverage | a pixel is covered if its centre is inside | `OK` |
| RAS-5 | Fill rule | top-left: a centre on an edge belongs to the triangle if the edge is a left edge or a horizontal top edge. Exact; adjacent triangles neither overlap nor leave a pixel out | `OK` |
| RAS-6 | Winding | either; set-up reorders by the sign of the area | `OK` |
| RAS-7 | Clipping | host only, to FMT-1. No device clipper, no guard band | `OK` |
| RAS-8 | Culling | per material: none, negative area, positive area (positive is clockwise on screen) | `OK` |
| RAS-9 | Degenerate triangles (zero area) | skipped | `OK` |
| RAS-10 | Triangles thinner than a pixel | drawn; plane steps are unspecified, colour is clamped | `OK`, behaviour `?` (undefined results are permitted; should they be bounded?) |
| RAS-11 | Scissor rectangle | none. Render-to-texture clips to its power-of-two size only | `?` |
| RAS-12 | Viewport and depth-range transform | host | `NO` |
| RAS-13 | Depth bias (Glide's `grDepthBiasLevel`) | per material: a signed 16-bit number of depth units, added to the depth of each of the triangle's vertices in set-up; the sum is limited to 1..65,534 there. Below 0 is nearer. Fog goes by the depth with the bias. No part that goes with the slope (OpenGL's `factor`) | `OK` |
| RAS-14 | Anti-aliasing | none | `NO?` |
| RAS-15 | Wireframe or point fill modes | none | `NO?` |
| RAS-16 | Set-up cost | 46 clocks an entry for geometry; 44 (untextured), 47 (textured, mipmapping disabled or no mip chain) or 70 for shading, once per visible triangle. With a second texture 49, or 71 if the first needs an LOD; 24 more if the second does. With a vertex alpha other than 255 one more, where no LOD is worked out. With vertex colours in perspective (SHD-3) one more without a texture, else none | `OK` |

## 6. Material state

A material is the only per-triangle state: 8 words. Word 0 is the mode word, word 1 the LOD
word (MAT-1), words 2 and 3 the texture (MAT-2), word 4 the sampler word (TEX-16, TEX-2), word 5 the
depth bias (RAS-13), word 6 the blend word (OUT-5), word 7 the alpha test word (DEP-10).
Mode word:

| Bit | Name | Selects | Status |
| --- | --- | --- | --- |
| 0 | `TEXTURE` | texturing on | `OK` |
| 1 | `FILTER` | bilinear (else nearest) | `OK` |
| 2 | `MIPMAP` | 1: mipmapping enabled, the LOD word is the LOD bias. 0: disabled, the LOD word is the fixed level | `OK` |
| 3 | `TRILINEAR` | with mipmapping enabled: blend two adjacent MIP levels | `OK` |
| 4 | `FOG` | apply fog | `OK` |
| 5 | `DITHER` | dither to 565 | `OK` |
| 6 | `NO_DEPTH_TEST` | depth test always passes; with bit 12 set: EQUAL | `OK` |
| 7 | `NO_DEPTH_WRITE` | depth is not updated | `OK` |
| 8 | `TEX_LEVELS` | the texture has MIP levels stored | `OK` |
| 9 | `PERSP_COLOR` | vertex colour and vertex alpha in perspective (SHD-3; else linear on the screen); from frame format 10 on (format 6: with bit 2, a fixed level) | `OK` |
| 11:10 | `CULL` | 0 none, 1 negative, 2 positive | `OK` |
| 12 | `DEPTH_OR_EQUAL` | with bit 6 the depth function: neither LESS, bit 6 ALWAYS, bit 12 LEQUAL, both EQUAL | `OK` |
| 15:13 | reserved | | see section 14 for candidates |

| ID | Item | Status |
| --- | --- | --- |
| MAT-1 | LOD word. Mipmapping enabled: the LOD bias (signed sixteenths of a level). Disabled: the fixed level x 16, 0 for the topmost | `OK` |
| MAT-2 | Texture address (24 bits, low 6 ignored: must be a multiple of 64), log2 width, log2 height | `OK` |
| MAT-5 | Second texture | alpha test word [15:8]: the number of a second material, 0: none (so material 0 cannot be one). Of it count: the texture with filter, mipmapping, wrap and format, the LOD word, the blend function and the alpha. Sampler word of the second material: [6] its coordinates are the vertices' second pair (else the first), [8:7] times 1, 2, 4 or 8. The product has to fit s and t (FMT-6); `fits()` refuses it otherwise | `OK` (`hist/2026-12-22-two-textures.md`) |
| MAT-6 | Colour combine mode: how the first texture and the vertex colour are combined | blend word [5:3], for opaque triangles too. With t the texture's colour, c the vertex colour, a the texture's alpha, per channel: 0 modulate: t (c + 1) >> 8; 1 modulate 2x: min(255, t (c + 1) >> 7); 2 add: min(255, t + c); 3 add signed: t + c - 128, kept within 0 to 255; 4 decal: c + ((t - c) w >> 8), w = a + (a >> 7); 5 texture alone: t. 6 and 7 are reserved: they do what 4 and 5 do, the reference model refuses them. Without a first texture the colour is the vertices' in every mode. 0 to 4 are vgafpga's TEX-26 to the last bit | `OK` |
| MAT-7 | Alphas left out | blend word [6] the texture's alpha, [7] the vertices': not a factor of the alpha (OUT-18). In a second material the same two bits do that to the weight of the second texture (TEX-27): with [6] it is mixed by the vertices' alpha alone, with [7] by its own alone | `OK` |
| MAT-8 | Vertex colour last | sampler word [9], with two textures. 0: the first texture is combined with the vertex colour (MAT-6), then comes the second over that: a glow or a reflection keeps its own colour. 1: the two textures first, the vertex colour with what they give: one ground mixed into another is lit as a whole (vgafpga's order). Without a first or a second texture it does nothing | `OK` |
| MAT-3 | Invalid combinations (e.g. `TRILINEAR` without `TEX_LEVELS`, `CULL` = 3) | `?` behaviour not specified; the host tool does not produce them |
| MAT-4 | Global state: `BACKGROUND`, `FOG_COLOR`, fog table, render target | `OK` (registers, section 11) |

## 7. Depth and visibility

| ID | Item | Specification | Status |
| --- | --- | --- | --- |
| DEP-1 | Depth buffer | 16 bits a pixel, exists per tile only | `OK` |
| DEP-2 | Clear | every tile starts at the farthest value; no clear command, no clear value | `OK` |
| DEP-3 | Depth function | LESS. Of two fragments at equal depth the first in list order stays | `OK` |
| DEP-4 | Function ALWAYS | `NO_DEPTH_TEST` | `OK` |
| DEP-5 | Functions LEQUAL and EQUAL | mode bits 12 and 6. Equal depths are certain only for the same three vertices in the same order with the same bias | `OK` |
| DEP-13 | Functions GREATER, GEQUAL, NOTEQUAL, NEVER | none | `NO?` (of little use without a stencil buffer, and the block rejection does not serve them) |
| DEP-6 | Depth write mask | `NO_DEPTH_WRITE` | `OK` |
| DEP-7 | Depth of a pixel won without depth write | later triangles test against the old depth; fog uses the visible pixel's own depth (both are kept) | `OK` |
| DEP-8 | Depth buffer persistent across frames, or readable | does not exist outside the tile | `NO` |
| DEP-9 | Stencil | none | `NO?` |
| DEP-10 | Alpha test | material word 7, bits 7:0: the reference, for translucent entries only. A fragment is drawn if its alpha (OUT-16) is at least the reference; if not it changes neither colour nor depth. 0: every fragment is drawn. Works with every blend function (`replace` gives solid leaves). The image is that of alpha test, depth test and write for each triangle in turn, in list order. The only function: at least | `OK` (`hist/2026-12-22-alpha-test.md`) |
| DEP-14 | Limit of the alpha test | a reference above 0 together with ALWAYS and depth write is not allowed; the host refuses it (`fits()`), the result on the device is not specified. ALWAYS without depth write is allowed | `OK` (`hist/2026-12-22-alpha-test.md`) |
| DEP-15 | Order for the host (advice, not a rule) | the device draws a tile's opaque triangles first, whatever the host does. Among the translucent entries: first those with an alpha test, nearest first, then the blended ones, farthest first. Give what has no holes as opaque. The image is right in any order that is right without an alpha test; the order decides how many fragments are shaded for nothing | `OK`: fragments hidden by an alpha-tested one are left out before shading, so nearest first saves time (`hist/2026-12-22-look-before-shading.md`) |
| DEP-11 | Early rejection of hidden work | shading is deferred: once a pixel for opaque triangles; translucent ones are tested before they are shaded | `OK` |
| DEP-12 | Block rejection in the visibility pass (8 x 8, by edges and by depth) | `hist/2026-12-21-plan-walk-by-blocks.md`; a block's depth is lowered only by a triangle that covers it | `OK` |

## 8. Shading

| ID | Item | Specification | Status |
| --- | --- | --- | --- |
| SHD-1 | Flat shading | three equal vertex colours; no flat-shade mode bit | `OK` |
| SHD-2 | Gouraud shading | FMT-8 | `OK` |
| SHD-3 | Perspective-correct vertex colour and vertex alpha | material word 0 bit 9, with a texture or without: linear on the screen (FMT-8) if 0. If 1, at each vertex C = (c Q + 128) >> 8 for red, green, blue and alpha, with Q as for the texture (from the vertex's q and e, which count without a texture too); C and Q are linear on the screen; at the pixel c = C / Q, by the division of the texture coordinates, to the nearest, clamped to 0..255. As vgafpga's ATT-07 to the bit. Alphas that are all 255 stay 255. With a second material the first one's bit counts, the triangle's own. Right to 0.53 of a step where 1/w differs up to 16 times within a triangle, 0.9 at 100 times, 2.5 at 1,000 (rounding alone is 0.5) | `OK` |
| SHD-4 | Texture environment | MODULATE: texel x (colour + 1) / 256, per channel; others by MAT-6 | `OK` |
| SHD-5 | Environment REPLACE / DECAL | MAT-6, modes 5 and 4. (Before frame format 9: REPLACE as MODULATE with white vertices) | `OK` |
| SHD-6 | Environment ADD, BLEND | ADD for the vertex colour by MAT-6, for a second texture by TEX-27. BLEND (by a constant colour): none | `OK`; BLEND `?` |
| SHD-7 | Second (specular) colour added after texturing | none | `?` |
| SHD-8 | Lighting | host, into vertex colours | `NO` |
| SHD-9 | Programmable shading, per-pixel lighting, bump mapping | none | `NO` |

## 9. Texturing

| ID | Item | Specification | Status |
| --- | --- | --- | --- |
| TEX-1 | Internal format | RGB565 | `OK` |
| TEX-2 | Formats with alpha | sampler word [5:4]: 0 RGB565, 1 ARGB1555 (alpha [15], red [14:10], green [9:5], blue [4:0]), 2 ARGB4444 (alpha [15:12], red [11:8], green [7:4], blue [3:0]), 3 not to be used. Each channel is widened to 8 bits by repeating its upper bits (1555's alpha: 0 or 255; RGB565: alpha 255) before any filter; the alpha goes through the bilinear and the MIP filter as the colours do | `OK` (`hist/2026-12-21-texture-alpha.md`) |
| TEX-26 | Colours of transparent texels | the filter does not weight a texel's colour by its alpha: at an outline the colours of transparent texels show, so the host gives those a sensible colour | `OK` |
| TEX-3 | Paletted 8-bit | none | `?` |
| TEX-4 | Compressed formats | none | `NO?` |
| TEX-5 | Storage | Morton order; MIP levels follow level 0 down to 1 x 1 | `OK` |
| TEX-6 | Perspective correction | per pixel, u = 4096 S / Q by a reciprocal table | `OK` |
| TEX-7 | Affine mapping | equal 1/w at the three vertices | `OK` |
| TEX-8 | Magnification and minification filter | NEAREST or LINEAR (4 fraction bits each way), one bit for both | `OK` |
| TEX-9 | Separate min and mag filters | none | `?` |
| TEX-10 | MIP filter | none, NEAREST level, or LINEAR between two levels. LINEAR takes no clock more: both levels are looked up and filtered in one (`hist/2026-12-22-two-levels-a-clock.md`) | `OK` |
| TEX-11 | Mipmapping | per material. **Enabled**, for a texture that has a mip chain: the level or levels are selected automatically, from the LOD plus the LOD bias (TEX-12). **Disabled**: a fixed level (TEX-13). A texture without a mip chain is sampled from level 0. The LOD: once a triangle from the planes' steps, then per pixel by 1/w | `OK` |
| TEX-12 | LOD bias | per material, with mipmapping enabled: offsets the automatic LOD. The LOD itself is 0.41 above the logarithm: right for the nearest level, blurrier than OpenGL with trilinear filtering; a bias of -7/16 takes it back | `OK`; with trilinear filtering the half level should not be in it: a mistake, found 2026-12-29 (`hist/2026-12-29-texture-sharpness.md`) |
| TEX-13 | Fixed level | per material, with mipmapping disabled: every pixel is sampled from that level, by default the topmost, 0 (`hist/2026-12-22-fixed-level.md`) | `OK` |
| TEX-14 | LOD clamp (min and max level) | implicit: level 0 to the last stored | `OK`, explicit clamp `?` |
| TEX-15 | Wrap mode | REPEAT in s and t | `OK` |
| TEX-16 | CLAMP_TO_EDGE, MIRRORED_REPEAT, per axis | sampler word [1:0] for s, [3:2] for t: 0 REPEAT, 1 CLAMP_TO_EDGE, 2 MIRRORED_REPEAT, 3 not to be used. Applied to each of the four texels, in the level's own size | `OK` |
| TEX-17 | Border colour | none | `NO?` |
| TEX-18 | Anisotropic filtering | none; what it would be for: `hist/2026-12-29-texture-sharpness.md` | `NO?` |
| TEX-19 | Coordinate generation and matrix | host | `NO` |
| TEX-20 | Texture upload | the host writes memory; `CTRL` bit 1 invalidates the cache. A part of a texture (glTexSubImage2D): the host writes the words of those texels, which are not one run in Morton order (`tex_sub_image_2d` in `sw/host/gl.py`; textures without MIP levels) | `OK` |
| TEX-21 | Partial cache invalidation | all or nothing | `?` (a texture updated every frame flushes every other texture; at most 512 blocks, about half a millisecond. A level of Quake 2 with moving lights: about ten times a second) |
| TEX-22 | Render to texture | powers of two to 256 x 256; a separate frame; written in Morton order | `OK` |
| TEX-23 | MIP generation on the device | one render pass a level | `OK` |
| TEX-24 | Cube maps, 3D textures | none | `NO?` |
| TEX-27 | Two textures a pixel | first texture combined with the vertex colour (MAT-6), then the second texture's colour over that by one of the six blend functions (OUT-5, OUT-19), weighted by its texel's alpha, its material's and the vertices' as in OUT-18 (MAT-7); or the two textures first (MAT-8); then the fog. The pixel's alpha, for the alpha test and the blender, is the first texture's. The first may be left out: the vertex colour then. Opaque and translucent triangles. One clock a pixel; two where either texture is blended from two MIP levels at that pixel. More than two: another pass over the triangles | `OK` |
| TEX-25 | Non-power-of-two textures | none | `NO` |

## 10. Fog, blending and output

| ID | Item | Specification | Status |
| --- | --- | --- | --- |
| OUT-1 | Fog | per material; factor from a table of 64 entries indexed by depth, interpolated; one fog colour a frame | `OK` |
| OUT-2 | Fog by w or a vertex coordinate; linear / exponential modes | the table holds any curve over z | `NO?` |
| OUT-3 | Translucent triangles | by the entry's bit 15. In each tile all opaque triangles are drawn, then the translucent ones. These are tested against the depths the opaque ones left, with every depth function and bias; they write depth unless the material says otherwise, as opaque ones do | `OK` (`hist/2026-12-21-translucent-triangles.md`) |
| OUT-4 | Alpha as a constant of the material | blend word [15:8] | `OK` |
| OUT-16 | Alpha in the texel | the alpha that OUT-5 uses is texel alpha x (material's alpha + 1) >> 8: either one if the other is 255; the vertices' comes to it (OUT-18). Without a texture the material's. Functions 1 and 2 use it, the others do not; opaque triangles do not. A texel of alpha 0 changes no colour with these, but the triangle still writes depth there unless its material says otherwise, or has an alpha test (DEP-10) | `OK` |
| OUT-18 | Vertex alpha | 8 bits a vertex, in vertices of 12 words; in those of 9 it is 255. A plane like a colour's, linear on the screen or in perspective (SHD-3). The pixel's alpha is texel alpha x (own + 1) >> 8 with own = material's alpha x (vertex alpha + 1) >> 8, without a texture own: three factors, any of them alone if the others are 255 (vgafpga multiplies in another order, which can differ by one step). For the alpha test, and the blend functions that use an alpha. MAT-7 leaves factors out | `OK` |
| OUT-5 | Blend functions | blend word [2:0] (4 to 7 were reserved until frame format 6), for translucent entries only. With w = alpha + (alpha >> 7), per channel: 0 replace: s; 1 add: min(255, d + (s w >> 8)) (SRC_ALPHA / ONE; with alpha 255 ONE / ONE); 2 blend: d + ((s - d) w >> 8), rounded down (SRC_ALPHA / ONE_MINUS_SRC_ALPHA); 3 modulate: d (s + 1) >> 8 (DST_COLOR / ZERO) | `OK` |
| OUT-19 | Blend functions for a second texture | blend word [2:0]: 4 modulate 2x: min(255, d (s + 1) >> 7) (DST_COLOR / SRC_COLOR): a light map that also brightens, s = 127 changes nothing; 5 add signed: d + s - 128, kept within 0 to 255: detail that lightens and darkens, s = 128 changes nothing. Neither uses the alpha. 6 and 7 are reserved: they do what 0 does, the reference model refuses them | `OK` |
| OUT-6 | Order of blended fragments | the order of the tile's list: the host's. The device does not sort | `OK` |
| OUT-15 | Precision while blending | 8 bits a channel in the tile. A pixel is dithered once, when the tile is written out, if the triangle that wrote it last asks for it | `OK` |
| OUT-17 | Fog on blended fragments | towards the fog's colour, but added fragments towards black and multiplied ones towards white: the pixel below has the fog already. Those of OUT-19 towards the grey 128, which changes the pixel below by one step at most | `OK` |
| OUT-7 | Per-pixel sorted translucency on the device | none | `NO?` |
| OUT-8 | Destination alpha | none | `NO?` |
| OUT-9 | Colour mask, logic operations | none | `NO?` |
| OUT-10 | Dither | per material; 4 x 4 ordered pattern | `OK` |
| OUT-11 | Clear colour | `BACKGROUND`, applied wherever no fragment is visible | `OK` |
| OUT-12 | Preserve the previous frame's contents | impossible: every tile is written whole and the framebuffer is never read | `NO` |
| OUT-13 | Full-screen fill | a frame with no triangles: 305 words, 4.6 ms | `OK` |
| OUT-14 | Partial update (a region of the screen) | only by render target sizes | `?` |

## 11. Frame control

Registers at `0x0400` (32 bits):

| Offset | Name | Access | Function |
| --- | --- | --- | --- |
| `00` | `CTRL` | RW | W bit 0: start a frame. W bit 1: invalidate the texture cache. W bit 2, with bit 0: only the tiles of `TILES` (CTL-11); not for a render target. R bit 0: busy |
| `04` | `TRIANGLES` | R | triangle count of the last frame loaded |
| `08` | `FRAME_BASE` | RW | address of the frame description |
| `14` | `FB_BASE` | RW | address of the colour buffer or render target |
| `18` | `BACKGROUND` | RW | clear colour, RGB565 |
| `1C` | `FOG_COLOR` | RW | RGB565 |
| `20` | `FOG_TABLE` | W | [13:8] entry, [7:0] amount |
| `24`, `28`, `2C` | `CLOCKS`, `LOAD_CLOCKS`, `TILE_CLOCKS` | R | last frame: total, load, longest tile |
| `30` to `3C` | `PASSED`, `QUADS`, `RECORDS`, `TEX_BLOCKS` | R | counters since reset |
| `40` | `OVER` | R | last frame: tiles over the 60 Hz budget |
| `44` | `TARGET` | RW | [8] render to texture, [3:0] log2 width, [7:4] log2 height |
| `48` | `ID` | R | CTL-10 |
| `4C` | `SKIPPED` | R | translucent pixels left out before shading, as they were hidden by then (DEP-15); counter since reset. |
| `50` | `TILES` | RW | a run of tiles for `CTRL` bit 2: the first's column [4:0] and row [11:8], the last's column [20:16] and row [27:24]; [31] column after column, else row after row |

| ID | Item | Status |
| --- | --- | --- |
| CTL-1 | Start a frame; poll for completion | `OK` |
| CTL-2 | Registers must not be written while busy (writes are ignored) | `OK` |
| CTL-3 | The frame description may be overwritten once the load is over | `OK` by design, not exercised by the host tool, which writes the next frame to another place: `?` |
| CTL-4 | Double buffering: the host selects the displayed buffer; the change takes effect at the display's next frame (no tearing) | `OK` |
| CTL-5 | Swap by the device on frame completion; wait for vertical blank. Without it the host's round trips cost about 3 ms a frame with two framebuffers; a third hides them (`hostlink.py play`) | `?` |
| CTL-6 | Drawing time, the display on (board, 2026-12-30): a level of Quake 2 6.9 ms in the middle, 12.3 to 14.8 with 4,017 triangles in two batches, 12.8 to 14.5 with 7,700 to 8,100 in three batches; `lagoon` 14.2 on average. The frame rates with the PC and the link: `goal-10k-tri.md` | `OK` |
| CTL-7 | Floor: 4.6 ms a frame for the framebuffer write | `OK` |
| CTL-8 | Interrupts | `NO?` |
| CTL-9 | Reading a register that does not exist returns 0 | `OK` |
| CTL-10 | `ID`: [31:16] 0x5056, [15:0] the frame format the device reads (1: material of 8 words; 2: translucent triangles are drawn; 3: textures with alpha; 4: an alpha test; 5: the prototype on branch `multitexture`; 6: blend functions 4 and 5; 7: mipmapping is enabled or disabled by one bit; 8: a second texture; 9: vertex alpha, colour combine modes; 10: vertex colour and vertex alpha in perspective). A device without it reads as 0 | `OK` |
| CTL-11 | A frame in batches: each is a frame description of its own, in the same format, drawn into the same colour buffer for one run of the 300 tiles (`CTRL` bit 2, `TILES`). The other tiles keep what they show. The frame's counters are then the batch's. A device without `TILES` reads 0 there: that is how the PC finds out, `ID` is the same. A run that ends before it begins goes on to the last tile | `OK`, on the board with up to ten batches a frame |
| CTL-12 | After a reset the framebuffer is shown, at word `0xF80000`, with a start screen that the board draws itself (`rtl/video/start_screen.sv`), about 8 ms later | `OK` |

## 12. Host interface

| ID | Item | Specification | Status |
| --- | --- | --- | --- |
| HST-1 | Transport | USB serial, 3 Mbaud, and an FT232H in synchronous FIFO mode, side by side; register read and write commands | `OK` |
| HST-2 | Memory access | a window of two registers onto the SDRAM | `OK` |
| HST-3 | Throughput | 5,000 bytes in 1/60 s: a frame of about 100 triangles | `OK` |
| HST-4 | Throughput for `MAX_TRIANGLES` at 60 Hz | 77,000 bytes a frame is needed. The FT232H carries about 215,000 when nothing is drawn, 53,000 to 70,000 beside a frame of `lagoon` (simulation) | 4,017 triangles of Quake 2 (161 kB) at 48.5 Hz, 8,000 at 30 to 32 (board). For 60 Hz `?`: the PC is the last at the memory (`goal-10k-tri.md`, idea 38) |
| HST-5 | Preloaded frames | each started by three register writes | `OK` |
| HST-6 | Transform, lighting, clipping, binning on the device | none | `NO?` |
| HST-7 | 2D operations (fill, copy, outline) | none; OUT-13 covers fill | `NO` |
| HST-8 | Host library | `sw/host/hostlink.py` for registers, memory and files of frames; `sw/pvr/gpu.hpp`, a graphics API: textures once, then pipelines and indexed batches each frame (`graphics-api.md`); `sw/host/gl.py`, a small part of OpenGL 1.1 in Python, on the reference model, and through `sw/host/liveboard.py` on the board: a level of Quake 2 at 51 to 60 frames a second (`hist/2026-12-29-quake-level-by-keyboard.md`) | `OK` |

## 13. Errors and undefined behaviour

| ID | Condition | Behaviour | Status |
| --- | --- | --- | --- |
| ERR-1 | Entry names a triangle beyond the count | skipped, counted in `PASSED` | `OK` |
| ERR-2 | Counts beyond the limits | clamped | `OK` |
| ERR-3 | Vertex index beyond the count | reads a stale vertex; undefined image, no fault | `?` |
| ERR-4 | Material index beyond the count | reads a stale material; undefined image | `?` |
| ERR-5 | Offsets not ascending | the list is taken as empty | `OK` |
| ERR-6 | Texture address not a multiple of 64 | low bits ignored; the reference model refuses it | `OK` |
| ERR-7 | Texels changed without `CTRL` bit 1 | stale texels may be drawn | `OK` (documented) |
| ERR-8 | Error status register | none | `?` |

## 14. Open items

Every `?` above, grouped by what would close it. This list is the input for the next
planning round; nothing in it is decided.

**A. Alpha.** Closed with frame format 9: OUT-18, MAT-6 to MAT-8. Colour and alpha in perspective: SHD-3, frame format 10.

**B. Small independent modes.** Each is a mode bit, a few gates in one module, a scene in
the model:

| Item | Where | Mode bits |
| --- | --- | --- |
| RAS-11 scissor | set-up (bounding box) | registers |
| SHD-7 specular colour | three more planes, attribute words | 1 |
| TEX-9, TEX-14 filter and LOD controls | pixel pipeline | 1 to 2 |

The material has room for these since it is 8 words: 4 bits in the mode word, 6 in the
sampler word (FRM-7).

Left out of the depth bias: a part that goes with the triangle's slope (OpenGL's `factor`).
It would sit in a reserved word; it needs a cap for triangles thinner than a pixel.

**C. Format and robustness.** FRM-3, MAT-3, ERR-3, ERR-4, ERR-8, RAS-10, FMT-6, FMT-14,
CTL-3. No new function: defined behaviour for bad input, stated limits.

**D. System.** HST-4 (4,095 triangles), CTL-5 (swap), TEX-21 (cache
invalidation), OUT-14 (partial update), LIM-20 (100 MHz), TEX-3 (palettes), RAS-3 (lines
and points).

**E. Exclusions to confirm.** Every `NO?`: LIM-4, LIM-6, LIM-13, FMT-13, FRM-5, RAS-14, RAS-15,
DEP-9, DEP-13, TEX-4, TEX-17, TEX-18, TEX-24, OUT-2, OUT-7, OUT-8, OUT-9, CTL-8, HST-6.

## 15. Revision rule

A feature gets an ID and a status here before the reference model changes. When it is
built and has run on the board, its status becomes `OK` in the same commit.
