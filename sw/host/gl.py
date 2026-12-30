"""A small part of OpenGL 1.1 on the tile renderer: what a game of the late
nineties draws its levels with.

    gl = GL(board)                                      # refmodel.ModelBoard
    wall = gl.tex_image_2d(picture)                     # an array of height x width x 3
    gl.load_matrix("projection", perspective(90, 4 / 3, 4))
    gl.load_matrix("modelview", view)
    gl.clear()
    gl.bind_texture(0, wall)
    gl.multi_draw_arrays(counts, vertices, tex_coords)  # convex polygons
    gl.flush()                                          # the frame is made, sent and drawn

The calls are those of the sibling's sw/host/gl.py (https://github.com/sigman78/fpga3d), so that one
program draws on both, and so are the clipping and the making of textures.
What is behind them is not: the sibling's FPGA is told each draw call, this one gets a
whole frame (sim/ref_model/indexed.hpp) of vertices, triangles, materials and a list of triangles for each
tile. So flush() is once a frame, and clear() costs nothing.

A picture with more than a frame can hold is cut into batches: runs of tiles, column after column, each a frame of its own with
what its tiles need. The board draws them one after the other into the same framebuffer.

What is not there raises Missing, a picture that cannot be drawn FrameTooLarge (one tile alone is beyond a frame's limits,
or the board has no batches): nothing is left out silently.
"""

import collections
import time

import numpy as np

WIDTH, HEIGHT, TILE = 640, 480, 32
TILES_X, TILES_Y = WIDTH // TILE, HEIGHT // TILE
TILES = TILES_X * TILES_Y
MAX = {"vertices": 4096, "triangles": 4095, "materials": 256, "entries": 16384}         # of a frame
MEMORY = 1 << 24                   # words
TEXTURES = 0x400000                # where they begin: behind the framebuffers and frames
TEXELS = 2047                      # how far from 0 a texture coordinate can be, in texels
GAP = 48                           # words that did not change are sent as well between two that did, if they are no more: for fewer writes
E_MAX = 15                         # how often 1/w can be halved from the nearest vertex on before its last bits go

DEPTH_FUNCS = {"less": 0, "always": 1, "lequal": 2, "equal": 3}
REPLACE, ADD, ALPHA, MODULATE, MODULATE2X = range(5)                        # blend functions
# glBlendFunc's (source, destination).
BLEND_FUNCS = {("src_alpha", "one_minus_src_alpha"): ALPHA, ("src_alpha", "one"): ADD,
               ("zero", "src_color"): MODULATE, ("dst_color", "zero"): MODULATE, ("dst_color", "src_color"): MODULATE2X}
# How textures with MIP levels are looked up, by OpenGL's names (glTexParameter's GL_TEXTURE_MIN_FILTER): mode bits FILTER, MIPMAP and TRILINEAR.
# The board has one filter for smaller and for larger: with "nearest_..." the texels of an enlarged texture are squares.
TEXTURE_MODES = {"linear_mipmap_linear": 1 << 1 | 1 << 2 | 1 << 3, "linear_mipmap_nearest": 1 << 1 | 1 << 2, "linear": 1 << 1,
                 "nearest_mipmap_linear": 1 << 2 | 1 << 3, "nearest_mipmap_nearest": 1 << 2}
# How unit 1's texture goes over unit 0's.
TEX_ENVS = {"modulate": MODULATE, "modulate2x": MODULATE2X, "add": ADD}


class Missing(NotImplementedError):
    """Something of OpenGL that this, or the board, does not have."""


class FrameTooLarge(ValueError):
    """More than a frame can hold. `counts` says how much of each it would have been: the frame, or a `tile` that is too much by itself."""

    def __init__(self, counts, tile=None):
        self.counts = counts
        super().__init__(("a frame of " if tile is None else f"tile {tile % TILES_X}, {tile // TILES_X}, alone a frame of ") + ", ".join(f"{counts[name]} {name} (at most {most})" for name, most in MAX.items() if counts[name] > most))


# The state that a draw call is made in. (Not the matrices: those are kept beside it.)
State = collections.namedtuple("State", "texture0 texture1 combine blend blend_func depth_test depth_mask depth_func color depth_range", defaults=((0.0, 1.0),))
TextureImage = collections.namedtuple("TextureImage", "base width height mipmap clamp")
Batch = collections.namedtuple("Batch", "first last columns words")
Batch.__doc__ = """A frame, and which tiles it is for: from `first` to `last`, by columns or by rows. (Tiles are counted by rows either way.)"""
Stats = collections.namedtuple("Stats", "calls polygons drawn clipped triangles vertices materials entries words prepare send texels batches")
Stats.__doc__ = """What a flush() did. `calls` and `polygons`: given to it. `drawn`: the polygons of them that were in
view, and `clipped`: those of the drawn that reached beyond it. `triangles`, `vertices`, `materials`, `entries` (of the tiles' lists)
and `words` (of 16 bits): of the frame; if it was cut, into `batches`, what they have in common is counted once but for the words. `prepare` and `send`: seconds, to make it, and to hand it over and have it drawn. `texels`: written by
tex_sub_image_2d() since the frame before."""


# ---- matrices ----------------------------------------------------------------------
def perspective(fov_x, aspect, near):
    """A projection matrix as gluPerspective makes it, but from the angle across, and with
    the far plane at infinity. `aspect` is width by height."""
    f = 1 / np.tan(np.radians(fov_x) / 2)
    return np.array([[f, 0, 0, 0], [0, f * aspect, 0, 0], [0, 0, -1, -2 * near], [0, 0, -1, 0]], float)


# ---- textures ----------------------------------------------------------------------
_orders, _places = {}, {}


def _order(width, height):
    """For each place in the memory, which texel of the picture (counted row after row) is there: Morton
    order, and of a texture that is not square one square after the other."""
    if (width, height) not in _orders:
        v, u = np.mgrid[:height, :width]
        turns = min(width, height).bit_length() - 1
        low = (1 << turns) - 1
        place = ((u | v) >> turns) << (2 * turns)
        for bit in range(turns):
            place |= ((u & low) >> bit & 1) << (2 * bit) | ((v & low) >> bit & 1) << (2 * bit + 1)
        order = np.empty(width * height, int)
        order[place.ravel()] = np.arange(width * height)
        _orders[width, height] = order
    return _orders[width, height]


def place_of(width, height):
    """The other way round: for each texel of the picture (height x width) its place in the memory."""
    if (width, height) not in _places:
        places = np.empty(width * height, int)
        places[_order(width, height)] = np.arange(width * height)
        _places[width, height] = places.reshape(height, width)
    return _places[width, height]


def pack565(picture):
    """An array of colours, 0 to 1 in its last dimension, as RGB565 words."""
    r, g, b = (np.rint(np.clip(picture[..., part], 0, 1) * most).astype(np.int64) for part, most in ((0, 31), (1, 63), (2, 31)))
    return r << 11 | g << 5 | b


def image_words(picture, levels=True):
    """The texels of an array of height x width x 3 with colours from 0 to 1, as they are in the memory, with the
    MIP levels behind them. Those are worked out from the picture's own colours, before they are cut to 16 bits."""
    out = []
    while True:
        height, width = picture.shape[:2]
        out.append(pack565(picture).ravel()[_order(width, height)])
        if not levels or (width, height) == (1, 1):
            return np.concatenate(out).astype("<u2")
        if height > 1:
            picture = (picture[::2] + picture[1::2]) / 2
        if width > 1:
            picture = (picture[:, ::2] + picture[:, 1::2]) / 2


def size_for(side):
    """The power of two that a texture of `side` texels is resized to: the nearest one by ratio, 256 at most."""
    return min(256, 1 << max(0, round(float(np.log2(side)))))


# ---- polygons ----------------------------------------------------------------------
def runs(starts, counts):
    """The numbers start, start + 1, ... of each run, one run after the other."""
    return np.repeat(starts - (np.cumsum(counts) - counts), counts) + np.arange(int(counts.sum()))


def clip(corners, counts, planes):
    """Convex polygons without what is beyond any of the planes. `corners`
    has a row for each corner, one polygon after another, the first four of
    its columns the place (x, y, z, w), and `counts` says how many each polygon has. A plane is
    four numbers: inside is where their products with x, y, z, w add up to 0 or
    more. Returns the same two for what is left, and which polygon each was.

    Each plane is done for all polygons at once: a corner stays if it is
    inside, and behind it comes a new one if the next one is on the other side."""
    which = np.arange(len(counts))
    for plane in planes:
        if not len(counts):
            break
        starts = np.cumsum(counts) - counts
        inside = corners[:, :4] @ plane
        keep = inside >= 0
        if keep.all():
            continue
        after = np.arange(1, len(corners) + 1)
        after[starts + counts - 1] = starts                       # the one after a polygon's last is its first
        cut = keep != keep[after]
        # The new corner is always worked out from the inside one to the outside one,
        # so that two polygons with a common edge get the same.
        here = np.flatnonzero(cut)
        there = after[here]
        a, b = np.where(keep[here], here, there), np.where(keep[here], there, here)
        t = (inside[a] / (inside[a] - inside[b]))[:, None]
        new = corners[a] + t * (corners[b] - corners[a])
        gives = keep.astype(int) + cut
        at = np.cumsum(gives) - gives                             # where what each corner gives begins
        out = np.empty((int(gives.sum()), corners.shape[1]))
        out[at[keep]] = corners[keep]
        out[at[here] + keep[here]] = new
        counts = np.add.reduceat(gives, starts)
        left = counts >= 3
        if not left.all():
            out = out[np.repeat(left, counts)]
            counts, which = counts[left], which[left]
        corners = out
    return corners, counts, which


# ---- the frame's words -------------------------------------------------------------
def words_of(*fields):
    """Fields of (values, bits), the first the lowest, 48 bits together: three words for each row."""
    whole, at = 0, 0
    for values, bits in fields:
        whole = whole | (np.asarray(values).astype(np.int64) & ((1 << bits) - 1)) << at
        at += bits
    assert at == 48
    return np.stack([whole & 0xFFFF, whole >> 16 & 0xFFFF, whole >> 32], axis=1).astype("<u2")


def same_rows(rows):
    """Which rows of 16-bit words are the same: the numbers of those that are the first of their kind, in their order, and for each row
    which of these it is like."""
    wide = np.zeros((len(rows), (rows.shape[1] + 3) // 4 * 4), "<u2")
    wide[:, :rows.shape[1]] = rows
    wide = wide.view("<u8")
    mixed = np.zeros(len(rows), np.uint64)
    for column in wide.T:                                              # one number for each row, by which to sort
        mixed = (mixed ^ column) * np.uint64(0x9E3779B97F4A7C15)
        mixed ^= mixed >> np.uint64(29)
    first, like = np.unique(mixed, return_index=True, return_inverse=True)[1:]
    if not np.array_equal(wide[first[like]], wide):                    # two that differ got the same number
        first, like = np.unique(wide, axis=0, return_index=True, return_inverse=True)[1:]
    order = np.argsort(first)
    place = np.empty(len(first), int)
    place[order] = np.arange(len(first))
    return first[order], place[like.ravel()]


def tile_lists(xy, triangles, translucent):
    """Which triangles are to be drawn at all, and the tiles' lists of them. `xy`: the vertices in
    sixteenths of a pixel. Returns the numbers of those triangles, and the lists' 301 offsets and entries, which count
    them anew, and for each entry whether it is translucent (0 or 1). A triangle is in a tile's list if its edge functions allow a pixel there: as make_lists() in indexed.cpp, and
    `pvr_ref draw` compares the two."""
    corners = xy[triangles]
    a, b, c = corners[:, 0], corners[:, 1], corners[:, 2]
    area = (b[:, 0] - a[:, 0]) * (c[:, 1] - a[:, 1]) - (c[:, 0] - a[:, 0]) * (b[:, 1] - a[:, 1])
    # The pixels whose centres can be inside.
    low = np.maximum((corners.min(axis=1) - 8 + 15) >> 4, 0)
    high = np.minimum((corners.max(axis=1) - 8) >> 4, (WIDTH - 1, HEIGHT - 1))
    drawn = np.flatnonzero((area != 0) & (low <= high).all(axis=1))
    corners, low, high = corners[drawn], low[drawn], high[drawn]
    turned = area[drawn] < 0
    corners[turned] = corners[turned][:, [0, 2, 1]]
    after = np.roll(corners, -1, axis=1)
    da, db = corners[..., 1] - after[..., 1], after[..., 0] - corners[..., 0]
    e0 = 8 * (da + db) + corners[..., 0] * after[..., 1] - after[..., 0] * corners[..., 1] - ~((da > 0) | ((da == 0) & (db > 0)))

    # Every tile of each one's box, then without those where an edge function is below 0 at its best pixel.
    first, last = low // TILE, high // TILE
    across, down = (last - first + 1).T
    of = np.repeat(np.arange(len(drawn)), across * down)
    n = runs(np.zeros(len(drawn), int), across * down)
    tx, ty = first[of, 0] + n % across[of], first[of, 1] + n // across[of]
    x0, x1 = np.maximum(low[of, 0], TILE * tx), np.minimum(high[of, 0], TILE * tx + TILE - 1)
    y0, y1 = np.maximum(low[of, 1], TILE * ty), np.minimum(high[of, 1], TILE * ty + TILE - 1)
    da, db = da[of], db[of]
    best = e0[of] + 16 * da * np.where(da > 0, x1[:, None], x0[:, None]) + 16 * db * np.where(db > 0, y1[:, None], y0[:, None])
    touched = (best >= 0).all(axis=1)
    of, tile = of[touched], (ty * TILES_X + tx)[touched]
    behind = translucent[drawn][of].astype(int)
    order = np.argsort(tile * 2 + behind, kind="stable")          # in a tile the opaque ones first, else as given
    offsets = np.append(0, np.cumsum(np.bincount(tile, minlength=TILES_X * TILES_Y)))
    return drawn, offsets, of[order], behind[order]


# ---- batches -----------------------------------------------------------------------
COLUMN_PLACE = np.arange(TILES) % TILES_X * TILES_Y + np.arange(TILES) // TILES_X          # which one each tile is, column after column
AT_PLACE = np.argsort(COLUMN_PLACE)


def cuts(triangles, look, seconds, offsets, entries):
    """Where to cut a picture that is too much for one frame: the tiles are taken column after column until the next would be too much. Returns the
    places where the batches begin, and TILES. `triangles`: each one's vertices; `look`: its material; `seconds`: each material's second one."""
    tile = np.repeat(np.arange(TILES), np.diff(offsets))
    order = np.argsort(COLUMN_PLACE[tile], kind="stable")
    at, entries = COLUMN_PLACE[tile][order], entries[order]
    both = np.stack([look[entries], seconds[look[entries]]], axis=1).ravel()
    uses = []
    # Number 0 is in every batch: as a second material it says that there is none.
    for name, ids, places in (("triangles", entries, at), ("vertices", triangles[entries].ravel(), np.repeat(at, 3)),
                              ("materials", both[both > 0], np.repeat(at, 2)[both > 0])):
        # For each use of a thing, the place of the use before it. It is new in a batch if that lies before the batch.
        by_id = np.argsort(ids, kind="stable")
        same = ids[by_id][1:] == ids[by_id][:-1]
        before = np.full(len(ids), -1)
        before[by_id[1:][same]] = places[by_id[:-1][same]]
        uses.append((name, places, before, MAX[name] - (name == "materials")))
    listed = np.append(0, np.cumsum(np.bincount(at, minlength=TILES)))
    begins = [0]
    while begins[-1] < TILES:
        begin = begins[-1]
        most = {"entries": listed[begin + 1:] - listed[begin]}
        end = begin + int(np.searchsorted(most["entries"], MAX["entries"], side="right"))
        for name, places, before, limit in uses:
            rest = slice(np.searchsorted(places, begin), None)
            most[name] = np.cumsum(np.bincount(places[rest][before[rest] < begin] - begin, minlength=TILES - begin))
            end = min(end, begin + int(np.searchsorted(most[name], limit, side="right")))
        if end == begin:
            raise FrameTooLarge({name: int(count[0]) + (name == "materials") for name, count in most.items()}, int(AT_PLACE[begin]))
        begins.append(end)
    return begins


PLAIN = 0, 0, 0xFF00               # the last three of a vertex's 9 words of attributes, if it has no second coordinates and no alpha: then 6 do


def frame_words(positions, attributes, triangles, look, materials, offsets, entries, behind):
    """A frame's words, as sim/ref_model/indexed.hpp has them."""
    longer = attributes.shape[1] > 6 and bool((attributes[:, 6:] != PLAIN).any())
    return np.concatenate([
        np.array([len(positions) | longer << 15, len(triangles), len(materials), len(entries)]),
        positions.ravel(), attributes[:, :9 if longer else 6].ravel(),
        (triangles | np.stack([look & 15, look >> 4, 0 * look], axis=1) << 12).ravel(),
        materials.ravel(), offsets, entries | behind << 15]).astype("<u2")


def cut(positions, attributes, triangles, look, materials, offsets, entries, behind):
    """The same as batches, each with what its tiles need and no more."""
    seconds = materials[:, 7] >> 8
    places = COLUMN_PLACE[np.repeat(np.arange(TILES), np.diff(offsets))]
    begins = cuts(triangles, look, seconds, offsets, entries)
    out = []
    for begin, end in zip(begins, begins[1:]):
        mine = (places >= begin) & (places < end)
        its_triangles, its_entries = np.unique(entries[mine], return_inverse=True)
        its_vertices, corners = np.unique(triangles[its_triangles], return_inverse=True)
        looks = look[its_triangles]
        its_materials = np.unique(np.concatenate([[0], looks, seconds[looks]]))
        table = materials[its_materials]
        table[:, 7] = table[:, 7] & 0xFF | np.searchsorted(its_materials, seconds[its_materials]) << 8
        lengths = np.bincount(AT_PLACE[places[mine]], minlength=TILES)
        out.append(Batch(int(AT_PLACE[begin]), int(AT_PLACE[end - 1]), True, frame_words(
            positions[its_vertices], attributes[its_vertices], corners.reshape(-1, 3), np.searchsorted(its_materials, looks), table,
            np.append(0, np.cumsum(lengths)), its_entries, behind[mine])))
    return out


# ---- the context -------------------------------------------------------------------
class GL:
    def __init__(self, board, textures=TEXTURES):
        """`board` has mem_write(address, words) and draw_frame(words, background); and if its `batches` is true, draw_batches(batches, background).
        Its memory from word address `textures` on is for textures."""
        self.board, self.width, self.height = board, WIDTH, HEIGHT
        self.next = textures
        self.kept = {}                     # what is in the memory of the textures that can be changed later, by their base
        self.texels = 0
        self.matrices = {"projection": np.eye(4), "modelview": np.eye(4)}
        self.state = State(None, None, "modulate", False, ALPHA, False, True, "less", (1.0, 1.0, 1.0, 1.0))
        self.dither, self.background = True, 0
        # For all textures with MIP levels, and at any time, as the game's gl_texturemode. `lod_bias` is in sixteenths of a level. The board's level is 0.41 above
        # OpenGL's, which is right for the nearest level; where two are blended -7 gives OpenGL's, for more texture blocks (docs/quake2.md, "Texture filters").
        self.texture_mode, self.lod_bias = "linear_mipmap_linear", 0
        self.calls = []
        # The picture's sides to the sixteenth of a pixel: a vertex has no place outside.
        self.planes = np.array([[0, 0, 1, 1], [1, 0, 0, 1], [-1, 0, 0, 1], [0, 1, 0, 1], [0, -1, 0, 1], [0, 0, -1, 1]], float)

    # -- state
    def _set(self, **what):
        self.state = self.state._replace(**what)

    def enable(self, what, on=True):
        """glEnable: "blend" or "depth_test". Texturing is on while a texture is bound."""
        if what not in ("blend", "depth_test"):
            raise Missing(f"enable({what!r})")
        self._set(**{what: bool(on)})

    def disable(self, what):
        self.enable(what, False)

    def blend_func(self, source, destination):
        if (source, destination) not in BLEND_FUNCS:
            raise Missing(f"blend_func({source!r}, {destination!r})")
        self._set(blend_func=BLEND_FUNCS[source, destination])

    def depth_func(self, func):
        if func not in DEPTH_FUNCS:
            raise Missing(f"depth_func({func!r})")
        self._set(depth_func=func)

    def depth_mask(self, on):
        self._set(depth_mask=bool(on))

    def depth_range(self, near, far):
        """glDepthRange: which part of the depths, 0 to 1, what is drawn takes up. What gets a part of its own, before the others', is in front of them all."""
        self._set(depth_range=(min(max(float(near), 0.0), 1.0), min(max(float(far), 0.0), 1.0)))

    def color(self, red, green, blue, alpha=1.0):
        """The colour, 0 to 1, of what is drawn without an array of colours."""
        self._set(color=(red, green, blue, alpha))

    def bind_texture(self, unit, image):
        """glActiveTexture and glBindTexture: the TextureImage for unit 0 or
        1; None: that unit is off."""
        if unit not in (0, 1):
            raise Missing(f"texture unit {unit}")
        self._set(**{f"texture{unit}": image})

    def tex_env(self, combine):
        """How unit 1's texture is put on unit 0's: one of TEX_ENVS."""
        if combine not in TEX_ENVS:
            raise Missing(f"tex_env({combine!r})")
        self._set(combine=combine)

    def load_matrix(self, which, matrix):
        self.matrices = {**self.matrices, which: np.array(matrix, float)}

    # -- textures
    def tex_image_2d(self, picture, mipmap=True, clamp=False, second=False):
        """A texture from an array of height x width x 3: bytes, or
        fractions from 0 to 1. `mipmap`: with MIP levels, looked up as
        `texture_mode` says; else bilinear (GL_LINEAR). `second`: it is for unit 1 (which is the same here)."""
        picture = np.asarray(picture)
        picture = picture / 255.0 if picture.dtype == np.uint8 else picture.astype(float)
        if picture.ndim != 3 or picture.shape[2] != 3:
            raise Missing("a texture with alpha: the board has it, this has not yet")
        height, width = picture.shape[:2]
        size = size_for(width), size_for(height)
        if size != (width, height):
            from PIL import Image
            image = Image.fromarray(np.rint(picture * 255).astype(np.uint8)).resize(size, Image.LANCZOS)
            picture = np.asarray(image) / 255.0
        words = image_words(picture, mipmap)
        base = (self.next + 63) // 64 * 64
        if base + len(words) > MEMORY:
            raise MemoryError("the board's memory is full of textures")
        self.board.mem_write(base, words)
        self.next = base + len(words)
        if not mipmap and size == (width, height):
            self.kept[base] = words
        return TextureImage(base, *size, mipmap, clamp)

    def tex_sub_image_2d(self, image, x, y, picture):
        """glTexSubImage2D: a part of a texture anew, from its texel (x, y) on. What is as before is not sent. A frame is drawn at its end, with the textures as
        they are then: so not after a draw call with this one."""
        if image.base not in self.kept:
            raise Missing("a part of a texture with MIP levels, or of one that was resized")
        if any(image in (call[0].texture0, call[0].texture1) for call in self.calls):
            raise Missing("a texture changed after a draw call with it, in one frame")
        picture = np.asarray(picture)
        height, width = picture.shape[:2]
        if min(x, y) < 0 or x + width > image.width or y + height > image.height:
            raise ValueError("beyond the texture")
        kept, places = self.kept[image.base], place_of(image.width, image.height)[y:y + height, x:x + width].ravel()
        words = pack565(picture / 255.0 if picture.dtype == np.uint8 else picture).ravel()
        places, words = places[changed := kept[places] != words], words[changed]
        if not len(places):
            return
        kept[places] = words
        places = np.sort(places)
        cuts = np.flatnonzero(np.diff(places) > GAP + 1)
        for first, last in zip(places[np.append(0, cuts + 1)].tolist(), places[np.append(cuts, len(places) - 1)].tolist()):
            self.board.mem_write(image.base + first, kept[first:last + 1])
            self.texels += last + 1 - first

    # -- drawing
    def clear(self, color=(0.0, 0.0, 0.0), depth=True):
        """glClear, before the frame's first draw call. The board has nothing to clear: the colour is what
        is seen where nothing is drawn. None for it: as before."""
        if self.calls:
            raise Missing("clear() between draw calls")
        if not depth:
            raise Missing("a frame that keeps the depths of the one before")
        if color is not None:
            self.background = int(pack565(np.array(color, float)))

    def multi_draw_arrays(self, counts, vertices, tex_coords0=None, tex_coords1=None, colors=None):
        """Convex polygons: `counts` says how many corners each has, and the
        other arrays have a row for each corner: (x, y, z), (s, t) in unit 0 and in unit 1, and
        (red, green, blue, alpha) from 0 to 1."""
        if len(counts):
            self.calls.append((self.state, self.matrices, counts, vertices, tex_coords0, tex_coords1, colors))

    def flush(self):
        """Make the frame of everything drawn since the last time, hand it over and have it drawn. Returns the Stats."""
        calls, self.calls = self.calls, []
        started = time.perf_counter()
        batches, stats = self.frame(calls)
        made = time.perf_counter()
        if len(batches) == 1 and batches[0][:3] == (0, TILES - 1, False):
            self.board.draw_frame(batches[0].words, self.background)
        else:
            self.board.draw_batches(batches, self.background)
        texels, self.texels = self.texels, 0
        return stats._replace(prepare=made - started, send=time.perf_counter() - made, texels=texels)

    def frame(self, calls):
        """The frame of these draw calls, a list of one Batch or more, and its Stats."""
        rows = [len(call[3]) for call in calls]
        counts = np.concatenate([call[2] for call in calls] + [[]]).astype(int)
        call_of = np.repeat(np.arange(len(calls)), [len(call[2]) for call in calls])     # each polygon's draw call

        # A row for each corner: x y z w, s t of both units, red green blue alpha.
        corners = np.zeros((sum(rows), 12))
        self._transform(calls, rows, corners)
        materials = Materials(self.dither, self.texture_mode, self.lod_bias)
        looks = []                                 # each call's material, and whether it is translucent
        at = 0
        for (state, _matrices, _counts, _vertices, first, second, colors), n in zip(calls, rows):
            if state.texture0 is not None:
                corners[at:at + n, 4:6] = first
            if state.texture0 is not None and state.texture1 is not None:
                corners[at:at + n, 6:8] = second
            corners[at:at + n, 8:12] = (*state.color[:3], 1.0) if colors is None else colors
            looks.append(materials.number(state, colors is not None))
            at += n
        looks = np.array(looks, int).reshape(-1, 2)

        polygons = len(counts)
        corners, counts, call_of, clipped = self._in_view(corners, counts, call_of)
        drawn = len(counts)
        starts = np.cumsum(counts) - counts

        # Each polygon as a fan about its first corner.
        fans = counts - 2
        polygon = np.repeat(np.arange(drawn), fans)
        n = runs(starts, fans)
        triangles = np.stack([starts[polygon], n + 1, n + 2], axis=1)
        w = corners[:, 3]
        xy = np.stack([np.rint((corners[:, 0] / w + 1) * WIDTH * 8), np.rint((1 - corners[:, 1] / w) * HEIGHT * 8)], axis=1)
        xy = np.clip(xy, 0, (WIDTH * 16, HEIGHT * 16)).astype(np.int64)
        look, translucent = looks[call_of[polygon]].T
        kept, offsets, entries, behind = tile_lists(xy, triangles, translucent != 0)
        triangles, look = triangles[kept], look[kept]
        # Without the vertices that no triangle has any more.
        used = np.zeros(len(corners), bool)
        used[triangles] = True
        triangles = (np.cumsum(used) - 1)[triangles]
        # Those that are the same in every word are one.
        positions, attributes = self._vertices(calls, corners, counts, call_of, xy, used)
        first, like = same_rows(np.concatenate([positions, attributes], axis=1))
        positions, attributes, triangles = positions[first], attributes[first], like[triangles]

        have = {"vertices": len(first), "triangles": len(triangles), "materials": len(materials.words), "entries": len(entries)}
        parts = positions, attributes, triangles, look, np.array(materials.words, int).reshape(-1, 8), offsets, entries, behind
        if all(have[name] <= most for name, most in MAX.items()):
            batches = [Batch(0, TILES - 1, False, frame_words(*parts))]
        elif getattr(self.board, "batches", False):
            batches = cut(*parts)
        else:
            raise FrameTooLarge(have)
        return batches, Stats(len(calls), polygons, drawn, clipped, have["triangles"], have["vertices"], have["materials"], have["entries"],
                              sum(len(batch.words) for batch in batches), 0.0, 0.0, 0, len(batches))

    def _vertices(self, calls, corners, counts, call_of, xy, used):
        """The words of the vertices: their positions, and their attributes, 9 words, or 6 if no vertex has second coordinates or an alpha."""
        starts = np.cumsum(counts) - counts
        textures = [(state.texture0, state.texture1 if state.texture0 else None) for state, *_ in calls]
        sizes = np.array([[side for image in pair for side in ((image.width, image.height) if image else (1, 1))] for pair in textures], float).reshape(-1, 4)
        clamps = np.array([[clamped for image in pair for clamped in (image.clamp if image else True,) * 2] for pair in textures], bool).reshape(-1, 4)
        texels = corners[:, 4:8] * np.repeat(sizes[call_of], counts, axis=0)
        if len(counts):
            # Coordinates of a repeating texture that are out of range: moved by whole textures, so that the polygon's middle is near 0. The others stay as they
            # are given, so that a corner has the same ones in all polygons that meet there, and can be one vertex.
            low, high = np.minimum.reduceat(texels, starts), np.maximum.reduceat(texels, starts)
            far = np.maximum(-low, high) >= TEXELS
            shift = np.where(far & ~clamps[call_of], sizes[call_of] * np.floor((low + high) / 2 / sizes[call_of] + 0.5), 0)
            texels -= np.repeat(shift, counts, axis=0)
        corners, texels, xy = corners[used], texels[used], xy[used]
        depth = (corners[:, 2] / corners[:, 3] + 1) / 2
        ranges = [state.depth_range for state, *_ in calls]
        if any(part != (0.0, 1.0) for part in ranges):
            near, far = np.array(ranges)[np.repeat(call_of, counts)[used]].T
            depth = near + np.clip(depth, 0, 1) * (far - near)
        z = np.clip(np.rint(1 + depth * 65533), 1, 65534)

        # 1/w as 24 bits, the first of them 1, and how often it was doubled for that; 1/2 to 1 for the vertex nearest the eye.
        over_w = 1 / corners[:, 3]
        mantissa, exponent = np.frexp(over_w / over_w.max() if len(over_w) else over_w)
        q = np.rint(mantissa * (1 << 24)).astype(np.int64)
        full = q == 1 << 24
        q, e = np.where(full, q >> 1, q), 1 - (exponent + full)
        q, e = np.maximum(q >> np.clip(e - E_MAX, 0, 24), 1), np.minimum(e, E_MAX)
        st = np.rint(texels * q[:, None] / 4096 / (1, 1, 16, 16))
        for part, most in ((st[:, :2], 1 << 23), (st[:, 2:], 1 << 19)):
            if len(part) and np.abs(part).max() >= most:
                raise ValueError("texture coordinates out of range: a polygon with more than 2,048 texels to a side of its middle")
        red, green, blue, alpha = np.rint(np.clip(corners[:, 8:12], 0, 1) * 255).T
        positions = words_of((xy[:, 0], 14), (xy[:, 1], 14), (z, 16), (e, 4))
        parts = [words_of((q, 24), (st[:, 0], 24)), words_of((st[:, 1], 24), (red, 8), (green, 8), (blue, 8))]
        longer = bool(st[:, 2:].any() or (alpha != 255).any())
        if longer:
            parts.append(words_of((st[:, 2], 20), (st[:, 3], 20), (alpha, 8)))
        return positions, np.concatenate(parts, axis=1)

    def _transform(self, calls, rows, corners):
        """The places in clip space, into `corners`: once for each run of calls with the same matrices."""
        first = at = 0
        while first < len(calls):
            last = first + 1
            while last < len(calls) and calls[last][1] is calls[first][1]:
                last += 1
            n = sum(rows[first:last])
            matrix = calls[first][1]["projection"] @ calls[first][1]["modelview"]
            places = np.concatenate([call[3] for call in calls[first:last]])
            corners[at:at + n, :4] = places @ matrix[:, :3].T + matrix[:, 3]
            first, at = last, at + n

    def _in_view(self, corners, counts, call_of):
        """The polygons without what is out of view; and how many had to be cut. Most are wholly in
        view or wholly beyond one side of it, and only the others go to clip()."""
        if not len(counts):
            return corners, counts, call_of, 0
        starts = np.cumsum(counts) - counts
        outside = ((corners[:, :4] @ self.planes.T < 0) << np.arange(len(self.planes))).sum(axis=1)
        seen = np.bitwise_and.reduceat(outside, starts) == 0
        cut = seen & (np.bitwise_or.reduceat(outside, starts) != 0)
        whole = seen & ~cut
        inside, inside_counts = corners[np.repeat(whole, counts)], counts[whole]
        if not cut.any():
            return inside, inside_counts, call_of[whole], 0
        pieces, piece_counts, which = clip(corners[np.repeat(cut, counts)], counts[cut], self.planes)
        # Back into the order they were given in.
        number = np.concatenate([np.flatnonzero(whole), np.flatnonzero(cut)[which]])
        order = np.argsort(number, kind="stable")
        both = np.concatenate([inside_counts, piece_counts])
        begins = np.cumsum(both) - both
        return np.concatenate([inside, pieces])[runs(begins[order], both[order])], both[order], call_of[number[order]], len(which)


class Materials:
    """The materials of a frame, each once: how the board is told a draw call's state."""

    def __init__(self, dither, texture_mode, lod_bias):
        self.dither, self.mode, self.lod_bias, self.words, self.numbers = dither, TEXTURE_MODES[texture_mode], lod_bias, [], {}

    def _add(self, words):
        if words not in self.numbers:
            self.numbers[words] = len(self.words)
            self.words.append(words)
        return self.numbers[words]

    def _texture(self, image):
        """Of a material's words what says which texture it is and how it is looked up: words 0 to 4."""
        look = self.mode | 1 << 8 if image.mipmap else 1 << 1          # (bit 8: it has MIP levels)
        bias = self.lod_bias if look & 1 << 2 else 0                   # (without mipmapping it would be the fixed level)
        sides = (image.width.bit_length() - 1) << 8 | (image.height.bit_length() - 1) << 12
        return 1 | look, bias & 0xFFFF, image.base & 0xFFFF, image.base >> 16 | sides, image.clamp * (1 | 1 << 2)

    def number(self, state, colors):
        """The number of the material for this state (`colors`: there is an array of them), and 1 if it is translucent."""
        flags = self.dither << 5 | colors << 9
        if state.depth_test:
            func = DEPTH_FUNCS[state.depth_func]
            flags |= (func & 1) << 6 | (func >> 1) << 12 | (not state.depth_mask) << 7
        else:
            flags |= 1 << 6 | 1 << 7                                    # OpenGL: without the test no depth is written either
        second = lod = low = high = wrap = 0
        if state.texture0 is not None:
            look, lod, low, high, wrap = self._texture(state.texture0)
            flags |= look
            if state.texture1 is not None:
                over = TEX_ENVS[state.combine]
                look, *where, sides = self._texture(state.texture1)
                if not self.words:
                    self._add((0,) * 8)                                 # number 0 says that there is no second one
                second = self._add((look, *where, sides | 1 << 6, 0, over | (over == ADD) * (255 << 8 | 3 << 6), 0))
        blend = 0
        if state.blend:
            blend = state.blend_func
            if blend in (ADD, ALPHA):
                blend |= (255 if colors else round(255 * min(max(state.color[3], 0), 1))) << 8
        return self._add((flags, lod, low, high, wrap, 0, blend, second << 8)), int(state.blend)
