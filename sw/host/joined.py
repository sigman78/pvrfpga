"""A level of Quake 2 whose faces share their corners: fewer vertices a frame.

    level = JoinedLevel(pak, "demo1", tolerance=4)       # in place of bsp.Level

The level's compiler cuts large flat surfaces up, and every face has a light map of its own. A corner where two faces of one surface meet is one
vertex for the board only if all of it is the same: its place, and its coordinates in both textures. For that the light maps of
the two have to lie in the page as they do on the wall, one beside the other, and there the two share texels. They do not always say
the same about them: the compiler worked out each face's light by itself.

So faces are joined to groups. Two that meet at a corner come into one if no two faces of it differ by more than
`tolerance` (of 255) in a texel that both show. Then no face shows a light that is further than that from its own, as the file has it (made
brighter for the screen it can be more); with 0 all are as they were. What does not agree stays apart, as in bsp.Level.
"""

import numpy as np

from bsp import CLEAR, LIT, LUXEL, PAGE, Level, Packer

SPARE = 1 / 8            # of a texel: a coordinate can come out of the FPGA's division this much off, or less


def together(ids):
    """All pairs of places in `ids` with the same number there, as two arrays."""
    order = np.argsort(ids, kind="stable")
    ids, pairs = ids[order], [np.empty((2, 0), int)]
    for apart in range(1, len(ids)):
        same = np.flatnonzero(ids[apart:] == ids[:-apart])
        if not len(same):
            break
        pairs.append(np.stack([order[same], order[same + apart]]))
    return np.concatenate(pairs, axis=1)


def numbered(*columns):
    """A number for each row, the same for the same rows."""
    out = np.zeros(len(columns[0]), int)
    for column in columns:
        values = np.unique(column, return_inverse=True)[1].ravel()
        out = np.unique(out * (int(values.max(initial=0)) + 1) + values, return_inverse=True)[1].ravel()
    return out


def texels_of(polygon):
    """The texels that bilinear filtering takes for the points of a convex polygon (corners in texels; a
    whole number is a texel's centre). Returns their x, their y, how deep inside each one is (below 0: outside), and which are needed; the others are
    only for coordinates that are a little off."""
    low, high = np.floor(polygon.min(axis=0) - SPARE).astype(int), np.ceil(polygon.max(axis=0) + SPARE).astype(int)
    y, x = np.mgrid[low[1]:high[1] + 1, low[0]:high[0] + 1]
    x, y = x.ravel(), y.ravel()
    along = np.roll(polygon, -1, axis=0) - polygon
    along = along[np.abs(along).max(axis=1) > 1e-6]
    normals = np.concatenate([np.stack([-along[:, 1], along[:, 0]], axis=1) / np.hypot(*along.T)[:, None], np.eye(2)])
    span = polygon @ normals.T
    span_low, span_high = span.min(axis=0), span.max(axis=0)
    at = np.stack([x, y], axis=1) @ normals.T
    inside = np.minimum(at - span_low, span_high - at)                 # on each axis: how far inside
    reach = np.abs(normals).sum(axis=1)                                # of the square of 2 x 2 around a texel
    near = (inside > -(1 + SPARE) * reach).all(axis=1)
    return x[near], y[near], inside.min(axis=1)[near], (inside > -reach + 1e-6).all(axis=1)[near]


class JoinedLevel(Level):
    """`groups`: for each face the number of its group. All of a group have the same kind, texture, page and plane."""

    def __init__(self, pak, name, tolerance=4):
        self.tolerance = tolerance
        super().__init__(pak, name)
        self.groups = np.empty(len(self.counts), int)
        self.groups[self.place_of] = self._groups
        # The texture's coordinates of a group moved by whole textures, so that its middle is near 0. (gl.py would move each polygon by itself.)
        of = np.repeat(self.groups, self.counts)
        low, high = np.full((self.groups.max() + 1, 2), np.inf), np.full((self.groups.max() + 1, 2), -np.inf)
        np.minimum.at(low, of, self.tex_coords)
        np.maximum.at(high, of, self.tex_coords)
        self.tex_coords = self.tex_coords - np.floor((low + high)[of] / 2 + 0.5)

    def _own_light(self, face, lighting, width, height, style_level):
        """The light map that the file has for this face, as bsp.Level reads it."""
        light, start = np.zeros((height, width, 3)), int(face["light"])
        for style in face["styles"]:
            if style == 255:
                break
            light += style_level[style] * lighting[start:start + 3 * width * height].reshape(height, width, 3)
            start += 3 * width * height
        return np.rint(light * (255 / np.maximum(light.max(axis=2, keepdims=True), 255))).astype(int)

    def _light_maps(self, faces, starts, counts, s, t, kind, lighting):
        """In place of bsp.Level's: finds the groups, and puts one light map for each into the pages."""
        at = np.stack([s, t], axis=1) / LUXEL
        low = np.floor(np.minimum.reduceat(at, starts)).astype(int)
        sides = np.ceil(np.maximum.reduceat(at, starts)).astype(int) - low + 1
        of = np.repeat(np.arange(len(faces)), counts)
        part = np.zeros(len(faces), int)                               # which thing of the level (a door) it belongs to: two never join
        for number, model in enumerate(self.models):
            part[model["first_face"]:model["first_face"] + model["faces"]] = number
        surface = numbered(faces["plane"], faces["side"], faces["texinfo"], part, kind)

        # What each lit face shows of its light map: a row for each texel.
        rows, style_level = [], self.styles()
        for n in np.flatnonzero(kind == LIT).tolist():
            x, y, deep, needed = texels_of(at[starts[n]:starts[n] + counts[n]])
            own = self._own_light(faces[n], lighting, int(sides[n, 0]), int(sides[n, 1]), style_level)
            light = own[np.clip(y - low[n, 1], 0, sides[n, 1] - 1), np.clip(x - low[n, 0], 0, sides[n, 0] - 1)]
            rows.append((np.full(len(x), n), x, y, deep, needed, light))
        face, x, y, deep, needed, light = (np.concatenate(column) for column in zip(*rows))
        box_low, box_high = low.copy(), low.copy()
        np.minimum.at(box_low, face, np.stack([x, y], axis=1))
        np.maximum.at(box_high, face, np.stack([x, y], axis=1))

        # Which faces differ too much where both need a texel, and which meet at a corner; then join.
        rows = np.flatnonzero(needed)
        a, b = rows[together(numbered(surface[face[rows]], x[rows], y[rows]))]
        differ = np.abs(light[a] - light[b]).max(axis=1) > self.tolerance
        apart = np.unique(np.stack([face[a], face[b]])[:, differ], axis=1)
        meet = np.sort(of[together(numbered(surface[of], s, t))], axis=0)
        meet = meet[:, (meet[0] != meet[1]) & (kind[meet[0]] <= CLEAR)]
        meet, corners = np.unique(meet, axis=1, return_counts=True)
        group = self._join(len(faces), meet[:, np.argsort(-corners, kind="stable")], apart, box_low, box_high)

        # The light maps: each texel from the face that it is deepest in, of those that need it.
        self._groups = np.unique(group, return_inverse=True)[1].ravel()
        page, place, packer = np.full(len(faces), -1), np.zeros((len(faces), 2), int), Packer()
        heads = np.flatnonzero((group == np.arange(len(faces))) & (kind == LIT))
        size = box_high - box_low + 1
        where = {n: packer.place(int(size[n, 0]), int(size[n, 1])) for n in heads[np.lexsort((-size[heads, 0], -size[heads, 1]))].tolist()}
        for n, (number, left, top) in where.items():
            page[n], place[n] = number, (left, top)
        lit = kind == LIT
        page[lit], place[lit] = page[group[lit]], place[group[lit]] - box_low[group[lit]]
        self.pages = np.zeros((packer.pages, PAGE, PAGE, 3), np.uint8)
        order = np.lexsort((deep, needed))                             # (the last one written stays)
        face, x, y = face[order], x[order], y[order]
        # One of the same texel twice in an assignment: numpy keeps the last, but does not promise it.
        texel = (page[face] * PAGE + y + place[face, 1]) * PAGE + x + place[face, 0]
        last = len(texel) - 1 - np.unique(texel[::-1], return_index=True)[1]
        self.pages.reshape(-1, 3)[texel[last]] = light[order][last]
        return page, np.where(lit[of, None], (at + place[of] + 0.5) / PAGE, 0)

    @staticmethod
    def _join(faces, meet, apart, low, high):
        """Joins the pairs `meet`, in their order, where no pair of `apart` comes into one group and it fits a page. Returns for each face the first one of its group,
        whose `low` and `high` are then the group's."""
        head = list(range(faces))

        def find(n):
            while head[n] != n:
                head[n] = head[head[n]]
                n = head[n]
            return n
        members, foes = {}, {}
        for a, b in apart.T.tolist():
            foes.setdefault(a, set()).add(b)
            foes.setdefault(b, set()).add(a)
        for a, b in meet.T.tolist():
            a, b = sorted((find(a), find(b)))
            if a == b:
                continue
            first, second = members.get(a, {a}), members.get(b, {b})
            box_low, box_high = np.minimum(low[a], low[b]), np.maximum(high[a], high[b])
            if not foes.get(a, set()).isdisjoint(second) or (box_high - box_low >= PAGE).any():
                continue
            head[b] = a
            members[a], foes[a] = first | second, foes.get(a, set()) | foes.get(b, set())
            low[a], high[a] = box_low, box_high
        return np.array([find(n) for n in range(faces)])
