"""sw/host/bsp.py, the reader of Quake 2's levels, on a level of two rooms that is made here. (No data of the game: it does not
belong in this repository.) The level and most tests are the sibling's, as the reader is: https://github.com/sigman78/fpga3d, aa073e3 and, of the parts that move, 67ae232, sim/cocotb/test_walk.py;
but a plane is in the level only once here."""

import io
import random
import struct
import sys
from pathlib import Path

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "sw" / "host"))

import bsp  # noqa: E402
import gl  # noqa: E402
import quake  # noqa: E402
import refmodel  # noqa: E402
from animated import AnimatedLevel  # noqa: E402
from player import Solids  # noqa: E402


# ---- a level -----------------------------------------------------------------------
SKY_COLOURS = {"rt": (255, 0, 0), "lf": (0, 255, 0), "bk": (255, 255, 0), "ft": (0, 255, 255), "up": (0, 0, 255), "dn": (255, 0, 255)}


def small_level(more="", floor=((0,), (128,)), pools=False, others=None, door='"origin" "-40 0 8"'):
    """A .pak with a level of two rooms side by side, open to each other: A, x from -64 to 64, and B, from 64 to 192. Both are 128
    wide and high. B has sky for a ceiling and glass across it. From A only A is seen (so the file says), from B both. In A there is a door, whose place is
    given by its origin, and a trigger; and a light that is switched off lights A's floor.

    For test_animated.py: `more` things; the styles and light of B's `floor`; and `pools`: water across A, 13, which shows what is behind, and across B, 14, which does not. For test_things.py: `others`, more files by name.
    `door`: the door's keys. It is 8 thick, and 32 wide and high; as it is here, it stays shut."""
    planes, points, edges, surf_edges, faces, lighting = [], [], [(0, 0)], [], [], bytearray()
    texinfo = [("wall", 0), ("sky", bsp.SURF_SKY | bsp.SURF_NODRAW), ("glass", bsp.SURF_TRANS33), ("hidden", bsp.SURF_NODRAW),
               ("water", bsp.SURF_WARP | bsp.SURF_TRANS33), ("slime", bsp.SURF_WARP)]

    def plane(normal, dist):                                           # (each once, as in the game's files: for test_joined.py)
        packed = struct.pack("<4fi", *normal, dist, 0)
        if packed not in planes:
            planes.append(packed)
        return planes.index(packed)

    def face(axis, at, facing, low, high, texture=0, styles=(0,), light=(128,)):
        """A rectangle across `axis` at `at`; `low` and `high` are its corners in the other two."""
        a, b = [n for n in range(3) if n != axis]
        ring = []
        for u, v in ((low[0], low[1]), (high[0], low[1]), (high[0], high[1]), (low[0], high[1])):
            place = [0.0] * 3
            place[axis], place[a], place[b] = at, u, v
            ring.append(place)
        first = len(surf_edges)
        for n in range(4):
            points.append(ring[n])
            edges.append((len(points) - 1, len(points) if n < 3 else len(points) - 4))
            surf_edges.append(len(edges) - 1)
        if len(faces) % 2:                                             # in every second face, two edges are used backwards
            for n in range(first, first + 4, 2):
                edges[surf_edges[n]] = edges[surf_edges[n]][::-1]
                surf_edges[n] = -surf_edges[n]
        normal = [0.0] * 3
        normal[axis] = 1.0
        start = -1 if texture else len(lighting)
        if not texture:
            size = (int((high[0] - low[0]) // 16) + 1) * (int((high[1] - low[1]) // 16) + 1)
            for value in light:
                values = range(60, 60 + size) if value == "rising" else [value] * size
                lighting.extend(b"".join(bytes([part, part, part // 2]) for part in values))
        info = len(texinfo) * axis + texture
        faces.append(struct.pack("<HhihH4Bi", plane(normal, at), 0 if facing > 0 else 1, first, 4, info, *(tuple(styles) + (255,) * 4)[:4], start))

    A, B = ((-64, 0), (64, 128)), ((64, 0), (192, 128))
    face(0, -64, 1, (-64, 0), (64, 128))                               # A: 0 to 4
    face(1, -64, 1, *A)
    face(1, 64, -1, *A, light=("rising",))
    face(2, 0, 1, (-64, -64), (64, 64), styles=(0, 32), light=(100, 90))
    face(2, 128, -1, (-64, -64), (64, 64), styles=(0, 1), light=(200, 100))
    face(0, 192, -1, (-64, 0), (64, 128))                              # B: 5 to 10
    face(1, -64, 1, *B)
    face(1, 64, -1, *B)
    face(2, 0, 1, (64, -64), (192, 64), styles=floor[0], light=floor[1])
    face(2, 128, -1, (64, -64), (192, 64), 1)
    face(0, 128, -1, (-64, 0), (64, 128), 2)
    face(0, 0, 1, (-16, 0), (16, 32))                                    # the door, 11, and a trigger, 12
    face(0, 0, 1, (-16, 0), (16, 32), 3)
    if pools:
        face(2, 20, 1, (-64, -64), (64, 64), 4)
        face(2, 30, 1, (64, -64), (192, 64), 5)
    of_leaves = [0, 1, 2, 3, 4, 13, 5, 6, 7, 8, 9, 10, 14] if pools else list(range(11))

    walls = [plane((1, 0, 0), -64), plane((-1, 0, 0), -192), plane((0, 1, 0), -64), plane((0, -1, 0), -64), plane((0, 0, 1), 0), plane((0, 0, -1), -128)]
    middle = plane((1, 0, 0), 64)
    # First between the rooms, and then each room's six walls; at the floors, 5 and 11, are their faces.
    nodes = [struct.pack("<3i6h2H", middle, 7, 1, *[0] * 6, 0, 0)]
    for room, floor_face in ((-2, 3), (-3, 8)):
        nodes += [struct.pack("<3i6h2H", wall, len(nodes) + n + 1 if n < 5 else room, -1, *[0] * 6, *((floor_face, 1) if n == 4 else (0, 0))) for n, wall in enumerate(walls)]
    leaves = [(1, -1, 0, 0, 0, 1), (0, 0, 0, 6, 0, 0), (0, 1, 6, 7, 0, 0)] if pools else [(1, -1, 0, 0, 0, 1), (0, 0, 0, 5, 0, 0), (0, 1, 5, 6, 0, 0)]      # rock, A, B
    leaves += [(1, -1, 0, 0, 1, 1), (1, -1, 0, 0, 2, 1)]                                                                       # what the door and the trigger are
    # Brushes: the rock under the floor, the door, and the trigger.
    brushes, sides = [], []
    for low, high in (((-64, -64, -40), (192, 64, 0)), ((-8, -16, 0), (0, 16, 32)), ((-8, -16, 0), (0, 16, 32))):
        brushes.append((len(sides), 6, bsp.CONTENTS_SOLID))
        sides += [plane([sign * (n == axis) for n in range(3)], high[axis] if sign > 0 else -low[axis]) for axis in range(3) for sign in (1, -1)]
    # 26 clusters, of which only two are somewhere. A row has four bytes, and two of them that are 0 are packed: a 0 and how many.
    vis = struct.pack("<i52i", 26, 212, 212, *[216, 216] * 25) + bytes([1, 0, 2, 2, 3, 0, 2, 2])
    things = """{ "classname" "worldspawn" "sky" "s_" } { "classname" "info_player_start" "origin" "0 0 24" "angle" "180" }
        { "classname" "info_player_start" "origin" "128 0 24" "targetname" "back" }
        { "classname" "light" "origin" "0 0 90" "style" "32" "spawnflags" "1" "targetname" "lamp" }
        { "classname" "func_door" "model" "*1" DOOR } { "classname" "trigger_once" "model" "*2" }""".replace("DOOR", door) + more
    axes = [((0, 1, 0, 0), (0, 0, -1, 0)), ((1, 0, 0, 0), (0, 0, -1, 0)), ((1, 0, 0, 0), (0, -1, 0, 0))]
    lumps = {
        "entities": things.encode(), "planes": b"".join(planes), "vertices": b"".join(struct.pack("<3f", *p) for p in points), "visibility": vis,
        "nodes": b"".join(nodes), "faces": b"".join(faces), "lighting": bytes(lighting),
        "texinfo": b"".join(struct.pack("<8f2i32si", *s, *t, what, 0, name.encode(), -1) for s, t in axes for name, what in texinfo),
        "leaves": b"".join(struct.pack("<i2h6h4H", contents, cluster, 0, *[0] * 6, *rest) for contents, cluster, *rest in leaves),
        "leaf_brushes": struct.pack("<3H", 0, 1, 2), "brushes": b"".join(struct.pack("<3i", *brush) for brush in brushes),
        "brush_sides": b"".join(struct.pack("<Hh", side, 0) for side in sides),
        "leaf_faces": struct.pack(f"<{len(of_leaves)}H", *of_leaves), "edges": b"".join(struct.pack("<2H", *edge) for edge in edges),
        "surf_edges": struct.pack(f"<{len(surf_edges)}i", *surf_edges),
        "models": b"".join(struct.pack("<9f3i", *box, 0, 0, 0, head, first, count)
                           for box, head, first, count in (((-64, -64, 0, 192, 64, 128), 0, 0, 11), ((-8, -16, 0, 0, 16, 32), -4, 11, 1), ((-8, -16, 0, 0, 16, 32), -5, 12, 1))),
    }
    head, body = b"IBSP" + struct.pack("<i", 38), b""
    for name in bsp.LUMPS:
        lump = lumps.get(name, b"")
        head += struct.pack("<2i", 8 + 8 * len(bsp.LUMPS) + len(body), len(lump))
        body += lump + bytes(-len(lump) % 4)

    def wal(name, colour):
        return struct.pack("<32s2I4I32s3i", name.encode(), 32, 16, 100, 0, 0, 0, b"", 0, 0, 0) + bytes([colour]) * 512

    from PIL import Image
    skies = {}
    for side, colour in SKY_COLOURS.items():
        skies[side] = io.BytesIO()
        Image.new("RGB", (8, 8), colour).save(skies[side], "TGA")
    palette = bytearray(768)
    palette[3:6], palette[6:9] = bytes([200, 100, 50]), bytes([0, 255, 0])
    files = {"maps/small.bsp": head + body, "textures/wall.wal": wal("wall", 1), "textures/glass.wal": wal("glass", 2), "pics/colormap.pcx": bytes(palette)}
    files.update({f"env/s_{side}.tga": sky.getvalue() for side, sky in skies.items()} | (others or {}))
    data, table = b"", b""
    for name, content in files.items():
        table += struct.pack("<56s2i", name.encode(), 12 + len(data), len(content))
        data += content
    return b"PACK" + struct.pack("<2i", 12 + len(data), len(table)) + data + table


@pytest.fixture(scope="module")
def level(tmp_path_factory):
    path = tmp_path_factory.mktemp("level") / "small.pak"
    path.write_bytes(small_level())
    return bsp.Level(bsp.Pak(path), "small")


def test_where_things_are(level):
    eye, yaw = level.start()
    assert (eye.tolist(), yaw) == ([0, 0, 46], 180)                    # (not the start that has a name)
    assert [level.cluster(np.array(place)) for place in ((0, 0, 50), (100, 0, 50), (0, 0, 200), (-70, 0, 9))] == [0, 1, -1, -1]
    assert np.flatnonzero(level.clusters_seen(0)).tolist() == [0, 25] and np.flatnonzero(level.clusters_seen(1)).tolist() == [0, 1, 25]
    assert level.clusters_seen(-1).all()


def numbers(level, faces):
    """The faces' numbers in the file."""
    return sorted(np.argsort(level.place_of)[faces].tolist())


def test_what_is_seen_from_where(level):
    door = 11                                                          # (12, the trigger, never)
    assert numbers(level, level.visible(0)) == [0, 1, 2, 3, 4, door]
    assert numbers(level, level.visible(1)) == list(range(11)) + [door]
    assert numbers(level, level.visible(0, 1)) == list(range(11)) + [door]
    assert (np.diff(level.visible(1)) > 0).all()
    (thing,) = level.things
    assert numbers(level, thing.faces) == [door] and thing.places.tolist() == [0] and thing.number == 1
    assert (thing.low.tolist(), thing.high.tolist()) == ([-48, -16, 8], [-40, 16, 40])
    assert numbers(level, np.flatnonzero(level.thing_of == 0)) == [door] and (level.thing_of >= -1).all() and (level.thing_of >= 0).sum() == 1


def test_an_eye_near_water_looks_from_both_sides(level):
    """The leaves made into air above water, by their contents only: B is 16 units from A's edge."""
    def clusters(contents, place, other):
        class Leaves(bsp.Level):
            def __init__(self):
                self.leaves = np.zeros(2, bsp.LEAF)
                self.leaves["contents"], self.leaves["cluster"] = contents, (0, 1)

            def leaf(self, at):
                return 0 if at[2] >= 0 else 1
        return Leaves().eye_clusters(np.array((0, 0, place), float)) == other
    water = 32
    assert clusters((0, water), 5, [0, 1]) and clusters((0, water), 20, [0])
    assert clusters((0, water), -5, [1, 0]) and clusters((0, water), -20, [1])
    assert clusters((0, bsp.CONTENTS_SOLID), 5, [0])


def test_faces_lie_and_look_where_the_file_says(level):
    at = level.place_of
    for number, normal, kind in ((0, (1, 0, 0), bsp.LIT), (2, (0, -1, 0), bsp.LIT), (4, (0, 0, -1), bsp.LIT), (9, (0, 0, -1), bsp.SKY), (10, (-1, 0, 0), bsp.CLEAR)):
        face = at[number]
        points = level.points[level.starts[face]:level.starts[face] + level.counts[face]]
        assert level.normals[face].tolist() == list(normal) and level.kind[face] == kind
        assert np.allclose(points @ level.normals[face], level.dists[face])
        assert len(np.unique(points, axis=0)) == 4
    assert level.alpha[at[10]] == 0.33 and level.alpha[at[0]] == 1
    door = level.points[level.starts[at[11]]:level.starts[at[11]] + 4]
    assert door.min(axis=0).tolist() == [-40, -16, 8] and door.max(axis=0).tolist() == [-40, 16, 40] and level.dists[at[11]] == -40


def test_light_maps(level):
    """Each corner of a face is at the centre of its light map's corner texel; before it is the same texel again. The floor
    has the steady light alone, since the other one is off; the ceiling has two, more than white, and is as bright as can be in the
    light's own colour."""
    for number, value in ((0, 128), (3, 100), (8, 128), (4, 255)):
        face = level.place_of[number]
        corners = level.light_coords[level.starts[face]:level.starts[face] + 4] * bsp.PAGE
        low, high = corners.min(axis=0), corners.max(axis=0)
        assert (high - low).tolist() == [8, 8] and (low % 1).tolist() == [0.5, 0.5]
        x, y = (low - 1.5).astype(int)
        part = level.pages[level.page[face], y:y + 10, x:x + 10]
        assert np.abs(part - (value, value, value / 2)).max() <= 0.5
    assert (level.page >= 0).tolist() == (level.kind == bsp.LIT).tolist()


def test_a_light_map_is_the_right_way_round(level):
    face = level.place_of[2]
    x, y = (level.light_coords[level.starts[face]:level.starts[face] + 4].min(axis=0) * bsp.PAGE - 1.5).astype(int)
    rows = 60 + np.arange(81).reshape(9, 9)
    want = np.pad(rows, ((1, 0), (1, 0)), "edge")                     # the first column and row are there twice
    assert (level.pages[level.page[face], y:y + 10, x:x + 10, 0] == want).all()
    # The first texel is that of the lowest coordinates: x = -64 and, as t goes down, z = 128.
    corners = {tuple(point[[0, 2]].tolist()): (at * bsp.PAGE - 1.5 - (x, y)).round().tolist() for point, at in
               zip(level.points[level.starts[face]:], level.light_coords[level.starts[face]:level.starts[face] + 4])}
    assert corners == {(-64, 128): [0, 0], (64, 128): [8, 0], (64, 0): [8, 8], (-64, 0): [0, 8]}


def test_light_maps_do_not_overlap():
    rnd, packer, used = random.Random(6), bsp.Packer(), set()
    sizes = sorted(((rnd.randint(2, 18), rnd.randint(2, 18)) for _ in range(900)), key=lambda size: -size[1])
    for width, height in sizes:
        page, x, y = packer.place(width, height)
        assert x + width <= bsp.PAGE and y + height <= bsp.PAGE
        place = {(page, x + a, y + b) for a in range(width) for b in range(height)}
        assert not place & used
        used |= place
    assert packer.pages == 2


def test_no_pixel_is_left_out_and_the_sky_is_where_its_faces_are(level):
    """The rooms are closed, and from B both are seen: whatever the direction, something is at every pixel. The ceiling of B is sky, by a face that is marked as not drawn too."""
    board = refmodel.ModelBoard()
    view = quake.View(gl.GL(board), level)
    for eye in ((90, -20, 40), (140, 10, 50)):
        for yaw, pitch in ((0, 0), (90, 30), (200, -40), (300, 80)):
            view.draw(np.array(eye, float), yaw, pitch)
            assert board.counts["background"] == 0, (eye, yaw, pitch)
    view.draw(np.array((160, 0, 50.0)), 0, 89)
    assert (np.abs(board.image[200:280, 280:360].astype(int) - SKY_COLOURS["up"]) <= 8).all()


# ---- doors, and what else can move -----------------------------------------------------
def other_level(tmp_path, kind=bsp.Level, **how):
    (tmp_path / "other.pak").write_bytes(small_level(**how))
    return kind(bsp.Pak(tmp_path / "other.pak"), "small")


def test_where_a_door_goes():
    size = np.zeros(3), np.array([8.0, 32, 30])
    assert np.allclose(bsp.travel({"classname": "func_door", "angle": "90", "lip": "4"}, *size), (0, 28, 0))
    assert np.allclose(bsp.travel({"classname": "func_door", "angle": "-1"}, *size), (0, 0, 22))                # its height, less a lip of 8
    assert np.allclose(bsp.travel({"classname": "func_door", "angle": "-2"}, *size), (0, 0, -22))
    assert np.allclose(bsp.travel({"classname": "func_button", "angle": "180"}, *size), (-4, 0, 0))             # (a button's is 4)
    assert not bsp.travel({"classname": "func_wall", "angle": "90"}, *size).any() and not bsp.travel({"classname": "func_door", "lip": "9"}, *size).any()


def test_a_door_is_seen_from_where_it_goes(tmp_path):
    """It stands in A, and opens into B."""
    level = other_level(tmp_path, door='"origin" "50 0 8" "angle" "0" "lip" "-40"')
    assert level.things[0].places.tolist() == [0, 1]


def test_brushes_of_the_level_and_its_parts(level):
    solids = Solids(level)
    assert solids.there.tolist() == [True, True, False] and solids.owner.tolist() == [-1, 0, -1]                # what only triggers is not in the way
    assert solids.low[1].tolist() == [-48, -16, 8] and solids.high[1].tolist() == [-40, 16, 40]                 # the door, at its origin
    assert solids.low[0].tolist() == [-64, -64, -40] and solids.high[0].tolist() == [192, 64, 0]


@pytest.mark.parametrize("flags, there", [(0, True), (0x700, False), (0xF00, False), (0x200, True), (0x800, True)])
def test_a_wall_for_the_games_of_many_is_not_there(tmp_path, flags, there):
    level = other_level(tmp_path, more=' { "classname" "func_wall" "model" "*2" "origin" "20 0 8" "spawnflags" "%d" }' % flags)
    assert [thing.entity["classname"] for thing in level.things] == ["func_door"] + ["func_wall"] * there
    assert level.thing_of[level.place_of[[10, 11, 12]]].tolist() == [-1, 0, 1 if there else -1]


@pytest.mark.parametrize("reader", [bsp.Level, AnimatedLevel])
@pytest.mark.parametrize("kind", [bsp.LIT, bsp.CLEAR])
def test_a_door_is_drawn_where_it_is_now(tmp_path, kind, reader):
    """The same picture as of a level whose door is there from the start; and none when it is gone."""
    here, there = (other_level(tmp_path, reader, door=f'"origin" "{at}"') for at in ("-40 0 8", "-20 10 28"))
    pictures = []
    for level, offset in ((there, None), (here, (20, 10, 20)), (here, None), (here, "gone")):
        faces = level.things[0].faces
        level.texture[faces] = level.texture_names.index("glass")          # another colour than the wall behind it
        level.kind[faces], level.alpha[faces] = kind, 0.66 if kind == bsp.CLEAR else 1
        board, solids = refmodel.ModelBoard(), Solids(level)
        view = quake.View(gl.GL(board), level)
        if offset == "gone":
            solids.remove(0)
        elif offset:
            solids.place(0, offset)
        view.follow(solids)
        view.draw(np.array([20.0, 0, 40]), 180)
        pictures.append(board.image.tobytes())
    assert pictures[0] == pictures[1] != pictures[2] != pictures[3] != pictures[0]


def test_a_door_that_moved_past_the_eye_turns_its_back(level):
    """Which side of a face the eye is on is that of where it is now."""
    view, solids = quake.View(gl.GL(refmodel.ModelBoard()), level), Solids(level)
    eye, door = np.array([-30.0, 0, 40]), level.things[0].faces[0]
    assert door in view.faces(eye)
    solids.place(0, (20, 0, 0))
    view.follow(solids)
    assert door not in view.faces(eye) and len(view.faces(eye)) == 5       # (A's own)
    solids.place(0, (0, 0, 0))
    view.follow(solids)
    assert door in view.faces(eye)


def test_clear_things_are_sorted_by_where_they_are_now(tmp_path, monkeypatch):
    """From far to near: the glass across B, at 128, and a door of glass, which moves from before it to behind it."""
    level = other_level(tmp_path, door='"origin" "100 0 8"')
    door, glass = level.things[0].faces[0], int(np.flatnonzero(level.kind == bsp.CLEAR)[0])
    level.kind[door] = bsp.CLEAR
    view, solids, drawn = quake.View(gl.GL(refmodel.ModelBoard()), level), Solids(level), []
    level.normals[glass] *= -1                                              # (it is seen from B's far side here, and the door too)
    level.dists[glass] *= -1
    draw = view._draw
    monkeypatch.setattr(view, "_draw", lambda faces: (drawn.append(faces.tolist()), draw(faces)))
    for offset, want in (((0, 0, 0), [door, glass]), ((60, 0, 0), [glass, door])):
        solids.place(0, offset)
        view.follow(solids)
        view.draw(np.array([185.0, 0, 40]), 180)
        assert drawn[-1] == want
