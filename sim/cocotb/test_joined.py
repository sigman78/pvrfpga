"""sw/host/joined.py: faces of one flat surface that share their corners, on the level of two rooms of test_bsp.py. In it three pairs of faces are
one surface each: the floors (light 100 and 128), the walls at y = -64 (128 both) and those at y = 64 (60 to 140, and 128)."""

import random
import sys
from pathlib import Path

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "sw" / "host"))

import bsp  # noqa: E402
import gl  # noqa: E402
import joined  # noqa: E402
import quake  # noqa: E402
import refmodel  # noqa: E402
from test_bsp import small_level  # noqa: E402

WALLS, OTHER_WALLS, FLOORS = (1, 6), (2, 7), (3, 8)                     # by their numbers in the file


@pytest.fixture(scope="module")
def pak(tmp_path_factory):
    path = tmp_path_factory.mktemp("level") / "small.pak"
    path.write_bytes(small_level())
    return bsp.Pak(path)


@pytest.fixture(scope="module")
def apart(pak):
    return bsp.Level(pak, "small")


def pairs(level):
    """The groups of more than one face, by the file's numbers."""
    groups = level.groups[level.place_of]
    return {tuple(np.flatnonzero(groups == n).tolist()) for n in range(groups.max() + 1) if (groups == n).sum() > 1}


def corners(level, face, what):
    """Those of a face of the file, by the place of each."""
    n = level.place_of[face]
    part = slice(level.starts[n], level.starts[n] + level.counts[n])
    return {tuple(place): value for place, value in zip(level.points[part].tolist(), what[part].tolist())}


@pytest.mark.parametrize("tolerance, want", [(0, {WALLS}), (27, {WALLS}), (28, {WALLS, FLOORS}), (255, {WALLS, FLOORS, OTHER_WALLS})])
def test_who_is_joined(pak, tolerance, want):
    assert pairs(joined.JoinedLevel(pak, "small", tolerance)) == want


def test_nobody_is_joined_to_another_plane(pak):
    """One of the walls at y = -64 said to lie on another plane, with the same coordinates."""
    class Elsewhere(joined.JoinedLevel):
        def _light_maps(self, faces, *what):
            faces = faces.copy()
            faces["plane"][1] = 999
            return super()._light_maps(faces, *what)
    assert pairs(Elsewhere(pak, "small", 255)) == {FLOORS, OTHER_WALLS}


def test_nobody_is_joined_to_a_part_that_can_move(pak):
    """The wall at y = -64 of the first room made a part of its own, as a door is."""
    class Moved(joined.JoinedLevel):
        def _light_maps(self, *what):
            models, self.models = self.models, self.models.copy()
            self.models["first_face"][1], self.models["faces"][1] = 1, 1
            out = super()._light_maps(*what)
            self.models = models
            return out
    assert pairs(Moved(pak, "small", 255)) == {FLOORS, OTHER_WALLS}


@pytest.mark.parametrize("tolerance", [0, 28, 255])
def test_corners_that_meet_are_the_same(pak, apart, tolerance):
    level = joined.JoinedLevel(pak, "small", tolerance)
    for a, b in pairs(level):
        for what in (level.tex_coords, level.light_coords):
            first, second = corners(level, a, what), corners(level, b, what)
            both = first.keys() & second.keys()
            assert len(both) == 2 and all(first[place] == second[place] for place in both)
        assert level.page[level.place_of[a]] == level.page[level.place_of[b]]
    for face in range(len(level.counts)):                              # whole textures away from the ones of the file, and near 0
        ours, theirs = corners(level, face, level.tex_coords), corners(apart, face, apart.tex_coords)
        moved = np.array([np.subtract(ours[place], theirs[place]) for place in theirs])
        assert (moved == moved[0]).all() and (moved[0] % 1 == 0).all()


def test_a_groups_texture_is_about_0(pak, monkeypatch):
    monkeypatch.setattr(bsp.Level, "texture_size", lambda self, name: (96, 80))
    level = joined.JoinedLevel(pak, "small", 28)
    of = np.repeat(level.groups, level.counts)
    middles = np.array([(level.tex_coords[of == n].min(axis=0) + level.tex_coords[of == n].max(axis=0)) / 2 for n in range(level.groups.max() + 1)])
    assert np.abs(middles).max() <= 0.5 and np.abs(middles).max() > 0.3


def lights(level, face, weights):
    """The light at points of a face, as bilinear filtering makes it. `weights`: of the corners, in the order of their places."""
    at = corners(level, face, level.light_coords)
    at = weights @ np.array([at[place] for place in sorted(at)]) * bsp.PAGE - 0.5
    low = np.floor(at + 1e-9).astype(int)
    (x, y), (a, b) = low.T, np.clip(at - low, 0, 1).T[..., None]
    page = level.pages[level.page[level.place_of[face]]].astype(float)

    def texel(x, y, weight):                                           # (one of weight 0 may be outside)
        return np.where(weight > 1e-9, page[np.minimum(y, bsp.PAGE - 1), np.minimum(x, bsp.PAGE - 1)], 0) * weight
    return texel(x, y, (1 - a) * (1 - b)) + texel(x + 1, y, a * (1 - b)) + texel(x, y + 1, (1 - a) * b) + texel(x + 1, y + 1, a * b)


@pytest.mark.parametrize("tolerance", [0, 28, 255])
def test_no_light_is_further_off_than_allowed(pak, apart, tolerance):
    level, rng = joined.JoinedLevel(pak, "small", tolerance), np.random.default_rng(1)
    most = 0
    for face in np.flatnonzero(apart.kind[apart.place_of] == bsp.LIT).tolist():
        weights = np.concatenate([np.eye(4), (np.eye(4) + np.roll(np.eye(4), 1, axis=0)) / 2, rng.dirichlet([0.3] * 4, 400)])
        most = max(most, np.abs(lights(level, face, weights) - lights(apart, face, weights)).max())
    assert most <= tolerance + 1e-6 and (tolerance == 0 or most > 0)


def test_a_texel_is_from_the_face_that_it_lies_in(pak):
    """The floors meet at x = 64, which is a texel: there it is one of the two, and beside it on each side that side's own."""
    level = joined.JoinedLevel(pak, "small", 28)
    page = level.pages[level.page[level.place_of[3]], ..., 0]
    at = corners(level, 3, level.light_coords)
    x, y = np.rint(np.array(at[(64.0, 0.0 - 64, 0.0)]) * bsp.PAGE - 0.5).astype(int)
    row = page[y - 4 if page[y - 4, x] else y + 4]
    assert row[x - 3:x].tolist() == [100] * 3 and row[x] in (100, 128) and row[x + 1:x + 4].tolist() == [128] * 3


def test_a_texel_between_two_is_from_the_nearer_one(pak):
    """Half a texel on, the floors meet between two texels, and both faces show both."""
    class Between(joined.JoinedLevel):
        def _light_maps(self, faces, starts, counts, s, *what):
            s = s.copy()
            for face in FLOORS:
                s[starts[face]:starts[face] + counts[face]] += bsp.LUXEL / 2
            return super()._light_maps(faces, starts, counts, s, *what)
    level = Between(pak, "small", 50)
    assert FLOORS in pairs(level)
    at = np.array(corners(level, 3, level.light_coords)[(64.0, -64.0, 0.0)]) * bsp.PAGE - 0.5
    other = np.array(corners(level, 3, level.light_coords)[(64.0, 64.0, 0.0)]) * bsp.PAGE - 0.5
    x, y = int(at[0] - 0.5), int(round((at[1] + other[1]) / 2))
    assert at[0] % 1 == 0.5 and level.pages[level.page[level.place_of[3]], y, x - 1:x + 3, 0].tolist() == [100, 100, 128, 128]


@pytest.mark.parametrize("tolerance", [0, 255])
def test_no_two_groups_have_a_texel_in_common(pak, tolerance):
    """With those for coordinates that are a little off."""
    level, owner = joined.JoinedLevel(pak, "small", tolerance), {}
    for face in np.flatnonzero(level.kind == bsp.LIT).tolist():
        part = slice(level.starts[face], level.starts[face] + level.counts[face])
        x, y = joined.texels_of(level.light_coords[part] * bsp.PAGE - 0.5)[:2]
        assert min(x.min(), y.min()) >= 0 and max(x.max(), y.max()) < bsp.PAGE
        for texel in zip(x.tolist(), y.tolist()):
            assert owner.setdefault((level.page[face], *texel), level.groups[face]) == level.groups[face]


def test_the_picture_is_the_same_with_fewer_vertices(pak, apart):
    pictures, vertices = [], []
    for level in (apart, joined.JoinedLevel(pak, "small", 0), joined.JoinedLevel(pak, "small", 255)):
        board = refmodel.ModelBoard()
        context = gl.GL(board)
        context.dither = False
        view = quake.View(context, level)
        vertices.append(view.draw(np.array((150, 0, 50.0)), 170, -10)[0].vertices)
        pictures.append(board.image.astype(int))
        assert board.counts["background"] == 0
    assert np.abs(pictures[1] - pictures[0]).max() <= 9                 # (a coordinate rounded the other way: one step of the framebuffer's colours)
    assert vertices[0] > vertices[1] > vertices[2]


# ---- the parts ---------------------------------------------------------------------
def test_which_texels_a_polygon_needs():
    """Against points all over it: all that bilinear filtering takes for them are there, and with a coordinate a little off as well; and none is said to be needed without a
    point that takes it."""
    rng, done = np.random.default_rng(2), 0
    for _ in range(150):
        angles = np.sort(rng.uniform(0, 2 * np.pi, rng.integers(3, 8)))
        polygon = np.stack([np.cos(angles), np.sin(angles)], axis=1) * rng.uniform(0.3, 6, 2) + rng.uniform(-20, 20, 2)
        if rng.random() < 0.3:
            polygon = np.rint(polygon)
        edges = np.roll(polygon, -1, axis=0) - polygon
        turns = edges[:, 0] * np.roll(edges[:, 1], -1) - edges[:, 1] * np.roll(edges[:, 0], -1)
        if (turns < 0.05).any():                                       # (rounded, it can be none, or bent inwards)
            continue
        done += 1
        x, y, deep, needed = joined.texels_of(polygon[:: rng.choice([-1, 1])])
        every = set(zip(x.tolist(), y.tolist()))
        sure = {texel for texel, is_needed in zip(zip(x.tolist(), y.tolist()), needed) if is_needed}
        points = rng.dirichlet([0.4] * len(polygon), 6000) @ polygon
        along = np.linspace(0, 1, 400)[:, None, None]
        points = np.concatenate([points, (polygon * along + np.roll(polygon, -1, axis=0) * (1 - along)).reshape(-1, 2)])
        taken = set()
        for right, down in ((0, 0), (1, 0), (0, 1), (1, 1)):
            texel = np.floor(points).astype(int) + (right, down)
            weight = np.prod(1 - np.abs(points - texel), axis=1)
            taken |= set(map(tuple, texel[weight > 1e-5].tolist()))
            off = np.floor(points + rng.uniform(-1, 1, 2) / 16).astype(int) + (right, down)
            assert set(map(tuple, off.tolist())) <= every
        assert taken <= sure
        assert all(np.abs(points - texel).max(axis=1).min() < 1.03 for texel in sure)
        for texel, depth, is_needed in zip(zip(x.tolist(), y.tolist()), deep, needed):       # inside: how far from the outline
            from_corners = np.array(texel) - polygon
            inside = (edges[:, 0] * from_corners[:, 1] - edges[:, 1] * from_corners[:, 0] > 1e-9).all()
            assert (depth > 1e-9) == inside and (not inside or (is_needed and abs(depth - np.hypot(*(points[6000:] - texel).T).min()) < 0.03))
    assert done > 80


def test_pairs_and_numbers():
    rnd = random.Random(3)
    for size in (0, 1, 2, 50):
        ids = [rnd.randint(0, 9) for _ in range(size)]
        want = {(a, b) for b in range(size) for a in range(b) if ids[a] == ids[b]}
        assert {tuple(sorted(pair)) for pair in joined.together(np.array(ids, int)).T.tolist()} == want
    rows = [(rnd.randint(-1, 1), rnd.randint(0, 2), rnd.choice([0.5, 0.25])) for _ in range(60)]
    numbers = joined.numbered(*map(np.array, zip(*rows))).tolist()
    assert all((numbers[a] == numbers[b]) == (rows[a] == rows[b]) for a in range(60) for b in range(60))


def test_no_two_that_differ_come_together_and_all_fit_a_page():
    """With random faces: along a chain too, a to b to c where a and c differ."""
    rng = np.random.default_rng(4)
    refused = joins = 0
    for _ in range(40):
        faces = 30
        low = rng.integers(0, 500, (faces, 2))
        high = low + rng.integers(1, 60, (faces, 2))
        some = np.sort(rng.integers(0, faces, (2, 60)), axis=0)
        meet = some[:, some[0] != some[1]]
        some = np.sort(rng.integers(0, faces, (2, 25)), axis=0)
        apart = np.unique(some[:, some[0] != some[1]], axis=1)
        box_low, box_high = low.copy(), high.copy()
        group = joined.JoinedLevel._join(faces, meet, apart, box_low, box_high)
        assert (group[apart[0]] != group[apart[1]]).all()
        for head in set(group.tolist()):
            members = np.flatnonzero(group == head)
            assert head == members[0]
            assert box_low[head].tolist() == low[members].min(axis=0).tolist() and box_high[head].tolist() == high[members].max(axis=0).tolist()
            assert (box_high[head] - box_low[head]).max() < bsp.PAGE
        for a, b in meet.T.tolist():                                   # and two that meet and are not together had a reason
            if group[a] == group[b]:
                joins += 1
                continue
            refused += 1
            both = np.isin(group, (group[a], group[b]))
            assert (both[apart[0]] & both[apart[1]]).any() or (high[both].max(axis=0) - low[both].min(axis=0)).max() >= bsp.PAGE
    assert joins > 100 and refused > 100
