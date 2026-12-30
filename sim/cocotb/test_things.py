"""sw/host/md2.py and things.py, the monsters and things of a level, and how quake.py draws them: on the level of two rooms of test_bsp.py, with models that
are boxes. Nothing of the game is needed, or here."""

import io
import struct
import sys
from pathlib import Path

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "sw" / "host"))

import animated  # noqa: E402
import bsp  # noqa: E402
import gl  # noqa: E402
import md2  # noqa: E402
import quake  # noqa: E402
import refmodel  # noqa: E402
import things  # noqa: E402
from test_animated import FLASH, LAMP  # noqa: E402
from test_bsp import small_level  # noqa: E402
from test_gl import as565  # noqa: E402

SKIN = (60, 40, 20)
SOLDIER, BOX, GUN = "models/monsters/soldier/tris.md2", "models/items/healing/medium/tris.md2", "models/weapons/v_blast/tris.md2"


def a_box(low, high, poses=1, skins=("skins/a.pcx",), moves=0.0):
    """A model that is a box. In each pose it is `moves` farther along x than in the one before. Its skin is 64 x 32, and each side has all of it."""
    low, high = np.array(low, float), np.array(high, float)
    corners = [(x, y, z) for x in (0, 255) for y in (0, 255) for z in (0, 255)]
    triangles = []
    for axis in range(3):
        for side in (0, 255):
            a, b = [n for n in range(3) if n != axis]
            ring = []
            for u, v in ((0, 0), (255, 0), (255, 255), (0, 255)):
                place = [0] * 3
                place[axis], place[a], place[b] = side, u, v
                ring.append(corners.index(tuple(place)))
            # Clockwise from outside: the cross product of the sides, as they follow each other, looks in.
            p = np.array([corners[n] for n in ring[:3]], float)
            inwards = np.cross(p[1] - p[0], p[2] - p[0])[axis] * (1 if side else -1) < 0
            order = [0, 1, 2, 3] if inwards else [0, 3, 2, 1]
            triangles += [[(ring[order[n]], order[n]) for n in (0, i, i + 1)] for i in (1, 2)]
    texels = [(0, 0), (63, 0), (63, 31), (0, 31)]
    pose = b"".join(struct.pack("<6f16s", *((high - low) / 255), *(low + (moves * n, 0, 0)), f"stand{n}".encode()) + b"".join(bytes([*c, 0]) for c in corners) for n in range(poses))
    parts = [b"".join(name.encode().ljust(64, b"\0") for name in skins), b"".join(struct.pack("<2h", *t) for t in texels),
             b"".join(struct.pack("<6H", *(n for n, _ in t), *(k for _, k in t)) for t in triangles), pose, b""]
    at = [68 + sum(map(len, parts[:n])) for n in range(5)]
    return struct.pack("<4s16i", b"IDP2", 8, 64, 32, 40 + 32, len(skins), 8, 4, len(triangles), 0, poses, at[0], at[1], at[2], at[3], at[4], at[4]) + b"".join(parts)


def a_skin(colour):
    from PIL import Image
    out = io.BytesIO()
    image = Image.new("P", (64, 32), 1)
    image.putpalette([0, 0, 0, *colour] + [0] * 762)
    image.save(out, "PCX")
    return out.getvalue()


FILES = {SOLDIER: a_box((-16, -16, -24), (16, 16, 32), 200, ("skins/light.pcx", "skins/x.pcx", "skins/a.pcx", "skins/x.pcx", "skins/a.pcx")), BOX: a_box((-8, -8, -15), (8, 8, 1)),
         "models/items/armor/jacket/tris.md2": a_box((-8, -2, -15), (8, 2, 1)), "models/monsters/flyer/tris.md2": a_box((-4, -4, -4), (4, 4, 4), 60, moves=0.5),
         "models/deadbods/dude/tris.md2": a_box((-8, -8, 0), (8, 8, 4), 6, moves=100), GUN: a_box((8, -10, -10), (20, -6, -6), 60),
         "skins/a.pcx": a_skin(SKIN), "skins/light.pcx": a_skin((20, 40, 60))}


def thing(name, origin, **more):
    return "{ " + " ".join(f'"{key}" "{value}"' for key, value in {"classname": name, "origin": origin, **more}.items()) + " }"


@pytest.fixture
def made(tmp_path):
    def make(*more, skill="medium", moving=False, gun=None, **level):
        path = tmp_path / "small.pak"
        path.write_bytes(small_level(" ".join(more), others=FILES, **level))
        pak = bsp.Pak(path)
        read = (animated.AnimatedLevel if moving else animated.JoinedLevel)(pak, "small")
        return things.Things(pak, read, skill, gun=gun)
    return make


def planes(eye, yaw, pitch=0.0):
    return gl.GL(quake.Unsent()).planes @ gl.perspective(90, gl.WIDTH / gl.HEIGHT, quake.NEAR) @ quake.view_matrix(eye, yaw, pitch)


def chosen(them, eye, yaw, seconds=0.0):
    return them.choose(eye, planes(eye, yaw), seconds).tolist()


# ---- the models ----------------------------------------------------------------------
def test_a_model_is_as_the_file_says():
    model = md2.Model({"a": a_box((-1, -2, -3), (4, 5, 6), 3, ("skins/One.pcx", "b"), moves=10)}, "a")
    assert model.skins == ["skins/one.pcx", "b"] and model.poses == ["stand0", "stand1", "stand2"] and model.corners.shape == (12, 3)
    assert np.allclose(model.points(0).min(axis=0), (-1, -2, -3)) and np.allclose(model.points(2).max(axis=0), (24, 5, 6), atol=1e-4)
    assert np.allclose(model.between(1, 2, 0.25) - model.points(0), (12.5, 0, 0), atol=1e-4) and np.allclose(model.between(2, 0, 0.5) - model.points(0), (10, 0, 0), atol=1e-4)
    assert np.allclose(model.tex_coords.reshape(-1, 2).min(axis=0), (0.5 / 64, 0.5 / 32)) and np.allclose(model.tex_coords.reshape(-1, 2).max(axis=0), (63.5 / 64, 31.5 / 32))
    # Two corners have one number if they are the same point with the same place in the skin.
    rows = np.concatenate([model.corners.reshape(-1, 1), model.tex_coords.reshape(-1, 2)], axis=1)
    same = (rows[:, None] == rows[None]).all(axis=2)
    assert ((model.ids.ravel()[:, None] == model.ids.ravel()[None]) == same).all() and 8 < len(np.unique(model.ids)) < 36
    with pytest.raises(ValueError):
        md2.Model({"a": b"IDP2" + bytes(80)}, "a")


def test_which_side_is_the_front_and_where_a_surface_looks():
    model = md2.Model({"a": a_box((-1, -1, -1), (1, 1, 1))}, "a")
    points = model.points(0)
    for eye, count in (((9, 0, 0), 2), ((9, 0.5, -9), 4), ((-9, 9, 9), 6), ((0, 0, 0), 0)):
        front = model.towards(points, np.array(eye, float))
        assert len(front) == count and all((points[model.corners[n]].mean(axis=0) @ eye) > 0 for n in front)
    normals = model.normals(0)
    assert np.allclose(np.linalg.norm(normals, axis=1), 1) and (np.sign(normals) == np.sign(points)).all() and (np.abs(normals) > 0.3).all()


def test_a_skin_that_is_missing_is_grey():
    assert (md2.skin({"a": a_skin(SKIN)}, "a") == SKIN).all() and md2.skin({}, "a").shape == (64, 64, 3)


# ---- lines ---------------------------------------------------------------------------
class Pillar:
    """A level with nothing but a pillar in it: x from -10 to 10, y from -20 to 20. In two parts, one behind the other."""

    planes = np.array([((1, 0, 0), 10), ((1, 0, 0), -10), ((0, 1, 0), 20), ((0, 1, 0), -20), ((1, 0, 0), 0)], [("normal", "<f4", 3), ("dist", "<f4")])
    nodes = np.array([(0, (-1, 1)), (1, (2, -1)), (2, (-1, 3)), (3, (4, -1)), (4, (-2, -3))], [("plane", int), ("children", "<i4", 2)])
    leaves = np.array([(0,), (1,), (1,)], [("contents", "<i4")])


def test_how_far_a_line_goes():
    rock = things.Rock(Pillar)
    lines = [((-50, 0, 0), (50, 0, 0), 0.4, False), ((50, 0, 0), (-50, 0, 0), 0.4, False), ((-50, 30, 0), (50, 30, 0), 1, True), ((-50, 0, 0), (-11, 0, 0), 1, True),
             ((0, 0, 0), (50, 0, 0), 0, True), ((-5, 0, 0), (50, 0, 0), 0, True), ((0, 0, 0), (5, 0, 0), 0, False), ((0, -100, 5), (0, 100, 5), 0.4, False),
             ((-50, 40, 0), (50, -40, 9), 0.4, False), ((-50, 0, 0), (-50, 0, 0), 1, True)]
    starts, ends = np.array([line[0] for line in lines], float), np.array([line[1] for line in lines], float)
    assert np.allclose(rock.reach(starts, ends), [line[2] for line in lines]) and rock.open(starts, ends).tolist() == [line[3] for line in lines]


def test_a_line_that_leaves_rock_can_be_stopped_by_other_rock(made):
    """From outside the level through a wall into the room, and out again on the other side."""
    rock = made().rock
    starts, ends = np.array([(-100, 0, 64)] * 2, float), np.array([(0, 0, 64), (300, 0, 64)], float)
    assert rock.reach(starts, ends).tolist() == [0, 0] and rock.open(starts, ends).tolist() == [True, False]


def test_lines_are_as_a_walk_in_small_steps():
    rng, rock = np.random.default_rng(3), things.Rock(Pillar)
    starts, ends = rng.uniform(-60, 60, (300, 3)), rng.uniform(-60, 60, (300, 3))
    parts = np.linspace(0, 1, 4001)
    inside = np.abs(starts[:, None] + parts[:, None] * (ends - starts)[:, None]) < (10, 20, 1e9)
    inside = inside.all(axis=2)
    want = np.where(inside.any(axis=1), parts[inside.argmax(axis=1)], 1)
    assert np.allclose(rock.reach(starts, ends), want, atol=1 / 3000) and 30 < (want < 1).sum() < 200
    enters = (inside[:, 1:] & ~inside[:, :-1]).any(axis=1) | inside[:, -1]
    assert (rock.open(starts, ends) == ~enters).all()


# ---- what stands where -----------------------------------------------------------------
def test_things_come_to_rest_on_the_floor_or_on_a_part_that_can_move(made):
    # The door is a sheet at x -40, y -16 to 16, up to z 40; the trigger one at x 0, and that holds nothing.
    them = made(thing("item_health", "10 0 80"), thing("item_health", "-40 0 80"), thing("monster_soldier", "128 0 100", angle=90), thing("monster_flyer", "128 0 100"),
                thing("item_health", "-40 40 20"), thing("item_health", "-40 0 20"), thing("item_health", "-55 40 80"))       # (the last is partly in the wall)
    assert [t.origin.round(3).tolist() for t in them.things] == [[10, 0, 15], [-40, 0, 55], [128, 0, 24], [128, 0, 100], [-40, 40, 15], [-40, 0, 15], [-55, 40, 15]]
    assert [t.yaw for t in them.things] == [0, 0, 90, 0, 0, 0, 0]
    # Above nothing at all a monster stays where it is put, and a thing goes down as far as it looks.
    them.rock, place, floors = things.Rock(Pillar), np.array([50.0, 50, 500]), np.empty((0, 2, 3))
    assert them._fall(place, things.KINDS["monster_soldier"], floors)[2] == 500 and abs(them._fall(place, things.KINDS["item_health"], floors)[2] - 372) <= 1


@pytest.mark.parametrize("flags, holds", [(0, True), (1, False), (7, True), (0x200, False), (0x400, True)])
def test_a_wall_that_is_not_there_holds_nothing(made, flags, holds):
    wall = '{ "classname" "func_wall" "model" "*1" "origin" "20 0 8" "spawnflags" "%d" }' % flags
    assert made(wall, thing("item_health", "20 0 80")).things[0].origin[2] == (55 if holds else 15)


def test_who_is_there(made):
    listed = [thing("monster_soldier", "0 0 24", spawnflags=0x100), thing("monster_soldier_light", "0 0 24", spawnflags=0x200), thing("monster_soldier_ss", "0 0 24", spawnflags=0x400),
              thing("monster_soldier", "0 0 24", spawnflags=2), thing("item_health", "0 0 24", spawnflags=2), thing("misc_deadsoldier", "0 0 24", spawnflags=8),
              thing("misc_wonder", "0 0 24"), thing("misc_wonder", "0 0 24"), thing("item_quad", "0 0 24"), thing("path_corner", "0 0 24"), '{ "classname" "monster_soldier" }']
    names = {skill: [t.name for t in made(*listed, skill=skill).things] for skill in ("easy", "medium", "hard")}
    always = ["item_health", "misc_deadsoldier"]
    assert names == {"easy": ["monster_soldier_light", "monster_soldier_ss", *always], "medium": ["monster_soldier", "monster_soldier_ss", *always],
                     "hard": ["monster_soldier", "monster_soldier_light", *always]}
    them = made(*listed)
    assert them.unknown == {"misc_wonder": 2, "item_quad": 1} and list(them.things[-1].kind.poses) == [3] and them.skins == ["skins/a.pcx"]
    assert made(*listed, skill="easy").skins == ["skins/a.pcx", "skins/light.pcx"]


# ---- light -----------------------------------------------------------------------------
def test_the_light_is_a_sample_of_the_floor_below(made):
    them = made(floor=((0,), ("rising",)))                                    # B's floor: 60 and one more for each of 9 x 9 samples, row by row, 16 units apart; the first is at y 64
    for x, y in ((128, 0), (64.5, -63), (100, 37), (190, 63), (127, 1), (143, -15), (144, -16)):
        layers, styles = them._light_at((x, y, 90))
        want = 60 + (64 - y) // 16 * 9 + (x - 64) // 16                       # (the one before the place, as the game has it)
        assert np.allclose(layers[0], (want, want, want // 2)) and not layers[1:].any(), (x, y)
    assert not them._light_at((500, 0, 90))[0].any()
    changes = made(LAMP, FLASH, moving=True, floor=((0, 40), ("rising", 50)))      # the same with a lamp that flashes: its light is kept elsewhere
    for x, y in ((128, 0), (100, 37), (190, -63)):
        layers, styles = changes._light_at((x, y, 90))
        want = 60 + (64 - y) // 16 * 9 + (x - 64) // 16
        assert np.allclose(layers[0], (want, want, want // 2)) and np.allclose(layers[1 + styles.tolist().index(40)], (50, 50, 25))


def test_the_light_flickers_with_the_floor(made):
    them = made(LAMP, FLASH, thing("item_health", "128 0 24"), thing("monster_soldier", "128 30 24"), moving=True, floor=((0, 40), (50, 60)))
    eye = np.array([128.0, -50, 60])
    dark, lit = (them.mesh(1, eye, seconds).colors[:, :3] for seconds in (2.95, 3.05))
    assert np.allclose(lit / dark, 110 / 50, rtol=0.02)
    glow = [them.mesh(0, eye, seconds).colors[:, 0].max() for seconds in np.arange(0, 2.9, 0.02)]
    assert np.isclose(min(glow) / max(glow), 0.8 * 50 / (50 + 25.5), atol=0.04)     # (0.1 more at most; 0.8 times at least)


# ---- a thing's triangles ----------------------------------------------------------------
def test_a_mesh_stands_and_looks_where_it_should(made):
    them = made(thing("monster_soldier", "128 0 24", angle=90), thing("item_armor_jacket", "0 0 24", angle=30), thing("item_health", "0 40 24", angle=30))
    mesh = them.mesh(0, np.array([128.0, -200, 40]))
    assert len(mesh.ids) == 6 and np.allclose(mesh.points[:, 1], -16, atol=1e-3) and np.allclose(mesh.points[:, 2].max(), 56, atol=1e-3)
    # What turns does so by a hundred degrees a second, from 0 whatever its angle.
    for seconds, angle in ((0, 0), (0.45, 45), (4, 40)):
        points = np.unique(np.concatenate([them.mesh(1, np.array(eye, float), seconds).points for eye in ((900, 0, 0), (-900, 0, 0), (0, 900, 0), (0, -900, 0))]).round(3), axis=0)
        cos, sin = np.cos(np.radians(angle)), np.sin(np.radians(angle))
        assert np.isclose(points[:, 0].max(), 8 * cos + 2 * sin, atol=2e-3) and np.isclose(points[:, 1].max(), 8 * sin + 2 * cos, atol=2e-3)
    still = [them.mesh(2, np.array([90.0, 40, 9]), seconds).points for seconds in (0, 3.3)]
    assert np.array_equal(*still)


def test_monsters_go_through_their_poses_by_the_time(made):
    kind = things.KINDS["monster_flyer"]
    them = made(thing("monster_flyer", "128 0 64"), thing("monster_flyer", "128 10 64"))
    at = lambda n, seconds: them.mesh(n, np.array([-900.0, 0, 64]), seconds).points[0, 0] - 124
    first = them.things[0].first
    places = [at(0, seconds) / 0.5 for seconds in np.arange(0, 9, 0.05)]                # (each pose is half a unit farther than the one before)
    want = (first + np.arange(0, 9, 0.05) * 10) % len(kind.poses)
    want = np.where(want > len(kind.poses) - 1, (len(kind.poses) - want) * (len(kind.poses) - 1), want) + kind.poses[0]     # back to the first in one step
    assert np.allclose(places, want, atol=0.01) and first != them.things[1].first
    assert made(thing("monster_flyer", "128 0 64")).things[0].first == first


def test_the_side_to_the_light_is_brighter(made):
    them = made(thing("monster_soldier", "128 0 24"))
    front, back = (them.mesh(0, np.array([x, 0.0, 28])).colors[:, 0].mean() for x in (999, -999))
    assert 1.3 < front / back < 2.9 and front <= 2 * 128 / 255 and back >= 0.7 * 128 / 255
    raised = them.mesh(0, np.array([999, 0.0, 28]), power=0.5).colors
    assert np.allclose(raised[:, 0] ** 2, them.mesh(0, np.array([999, 0.0, 28])).colors[:, 0]) and (raised[:, 3] == 1).all()


# ---- which are drawn --------------------------------------------------------------------
def test_who_is_chosen(made):
    them = made(thing("item_health", "50 0 24"), thing("item_health", "20 0 24"), thing("item_health", "-50 0 24"), thing("item_health", "170 0 24"))
    assert chosen(them, np.array([-20.0, 32, 30]), 0) == [1, 0] and them.counts == {"sent": 3, "in view": 2, "reached": 2}      # (B is not seen from A, so the file says)
    assert chosen(them, np.array([-10.0, 20, 30]), 180) == [2]
    assert chosen(them, np.array([130.0, 20, 30]), 0) == [3] and chosen(them, np.array([200.0, 0, 77]), 180) == [0, 1, 2]
    assert not chosen(made(), np.array([0.0, 0, 60]), 0)


def test_what_the_player_stands_in_is_not_drawn(made):
    """The player's box is 16 to each side of the eye, 46 below it and 10 above. The thing's is 15 to each side of 0, and up to 30; the monster's from 40 to 96."""
    low, high = made(thing("item_health", "0 0 24")), made(thing("monster_flyer", "0 0 64"))
    for them, eye, there in ((low, (30.5, 0, 30), 0), (low, (31.5, 0, 30), 1), (low, (-30.5, 0, 30), 0), (low, (-31.5, 0, 30), 1), (low, (0, 30.5, 30), 0), (low, (0, -31.5, 30), 1),
                             (low, (0, 0, 75.5), 0), (low, (0, 0, 76.5), 1), (high, (0, 0, 30.5), 0), (high, (0, 0, 29.5), 1)):
        chosen(them, np.array(eye, float), 0)
        assert them.counts["sent"] == there, eye


def test_what_stands_behind_rock_is_not_chosen(made):
    them = made(thing("item_health", "50 0 80"), thing("item_health", "50 25 80"), thing("item_health", "50 -45 80"))
    them.rock = things.Rock(Pillar)
    assert chosen(them, np.array([-50.0, 0, 40]), 0) == [2] and them.counts["in view"] == 3
    assert chosen(them, np.array([-50.0, 14, 40]), 0) == [1]
    # One that turns is looked for where it is turned to: the shadow ends at y 50, and it is 2 to each side, or 8.
    turns = made(thing("item_armor_jacket", "50 42 80"))
    turns.rock = things.Rock(Pillar)
    assert chosen(turns, np.array([-50.0, 0, 40]), 0) == [] and chosen(turns, np.array([-50.0, 0, 40]), 0, 0.9) == [0]
    # Nearer to the pillar than the near plane, its side is cut away, and the picture shows what is behind; a little farther away it does not.
    assert chosen(them, np.array([-13.0, 0, 40]), 0) == [0, 1, 2] and chosen(them, np.array([-15.0, 0, 40]), 0) == []


def test_lines_go_to_all_parts_of_a_surface():
    model = md2.Model({"a": a_box((-10, -10, -10), (10, 10, 10))}, "a")
    probes = things.spread(model.points(0), model.corners, 26)
    assert len(np.unique(probes.round(3), axis=0)) == 26 and (np.abs(probes).max(axis=1) > 9.99).all()
    corners = {tuple(place) for place in np.sign(probes[np.abs(probes).min(axis=1) > 9].round(3))}
    middles = {tuple(place) for place in np.sign(probes.round(3)).tolist() if np.count_nonzero(place) == 1}
    assert len(corners) == 8 and len(middles) == 6
    assert np.array_equal(things.spread(model.points(0), model.corners, 40)[:26], probes)


# ---- in the picture ----------------------------------------------------------------------
def view_of(them, board=None, gamma=1.0, crosshair=False, batches=True):
    view = quake.View(gl.GL(board or refmodel.ModelBoard()), them.level, gamma, them)
    view.gl.board.batches = batches
    assert view.crosshair == (them.gun is None)
    view.gl.dither, view.crosshair = False, crosshair
    return view


def test_a_monster_in_the_picture(made):
    """It is where a line through the pixel says, as bright as the skin twice, the floor's light and the side's direction make it; and it hides and is hidden."""
    them = made(thing("monster_soldier", "128 0 24"))
    eye = np.array([70.0, 0, 28])
    view, empty = view_of(them), view_of(them)
    empty.things = None
    view.draw(eye, 0)
    empty.draw(eye, 0)
    shows = (view.gl.board.image != empty.gl.board.image).any(axis=2)
    rows, columns = np.nonzero(shows)
    half = 320 * 16 / 42                                                     # its side is 42 away and 16 to each side, 28 below the eye and 28 above
    assert abs(columns.min() - (320 - half)) <= 1 and abs(columns.max() - (319 + half)) <= 1 and abs(rows.min() - (240 - 320 * 28 / 42)) <= 1 and view.models == 1
    colours = view.gl.board.image[rows, columns].astype(float)
    mesh = them.mesh(0, eye)
    want = 2 * np.array(SKIN) * mesh.colors[:, :3].mean(axis=0)
    assert np.allclose(colours.mean(axis=0), want, atol=6), (colours.mean(axis=0), want)


def test_gamma_is_as_for_the_walls(made):
    them = made(thing("monster_soldier", "128 0 24"))
    plain, bright = ([view_of(them, gamma=gamma) for gamma in (1.0, 2.0)])
    eye = np.array([70.0, 0, 28])
    for view in (plain, bright):
        view.draw(eye, 0)
    for row, column in ((240, 320), (100, 300), (60, 320), (470, 320)):        # the monster three times and the floor
        a, b = (view.gl.board.image[row, column].astype(float) / 255 for view in (plain, bright))
        assert np.allclose(a ** 0.5, b, atol=0.05), (row, column, a, b)


def test_the_gun_is_in_front_at_the_lower_right_and_never_dark(made):
    them, without = made(gun=things.GUN), made()
    for eye, yaw, pitch in (((0, 0, 60), 0, 0), ((-55, 0, 60), 180, 0), ((-40, -55, 60), 200, 25)):        # (in the second its front is in the wall)
        view, empty = view_of(them), view_of(without)
        for _again in range(2):                                              # (the frame after it is as the first)
            view.draw(eye, yaw, pitch)
        empty.draw(eye, yaw, pitch)
        rows, columns = np.nonzero((view.gl.board.image != empty.gl.board.image).any(axis=2))
        # Its near end is 8 away, 6 to 10 to the right and as much below; its far end 20 away.
        assert abs(columns.min() - (320 + 320 * 6 / 20)) <= 1 and columns.max() == 639 and abs(rows.min() - (240 + 320 * 6 / 20)) <= 1 and rows.max() == 479
    dark = made(gun=things.GUN)
    dark._light_at = lambda _place: (np.zeros((things.LAYERS, 3)), np.full(things.LAYERS - 1, things.NONE))
    colors = dark.gun_mesh(np.zeros(3), np.eye(3)).colors
    assert (colors[:, :3] >= 0.07 - 1e-9).all() and (colors[:, :3] <= 0.2).all()


def test_the_crosshair_is_in_the_middle_in_front_of_all_and_changes_nothing_else(made):
    them = made(thing("monster_soldier", "128 0 24"))
    for eye, yaw in (((70, 0, 28), 0), ((-59, 0, 60), 180), ((190, 0, 28), 180)):                          # a monster, a wall 5 units away, and through the glass
        view, without = view_of(them, crosshair=True), view_of(them)
        for _again in range(2):                                              # (and the frame after it)
            stats, _made = view.draw(eye, yaw)
        plain, _made = without.draw(eye, yaw)
        image, want = view.gl.board.image, without.gl.board.image.copy()
        want[239:241, 314:326] = want[234:246, 319:321] = as565(np.array([102, 255, 102]))
        assert np.array_equal(image, want), (eye, np.argwhere((image != want).any(axis=2))[:5])
        assert (stats.vertices - plain.vertices, stats.triangles - plain.triangles, stats.materials - plain.materials) == (8, 4, 1)
    nobody = quake.View(gl.GL(refmodel.ModelBoard()), them.level)
    assert not nobody.crosshair


def test_still_things_stay_still(made):
    them = made(thing("item_armor_jacket", "128 0 24"), moving=True, gun=things.GUN)
    view = view_of(them, quake.Unsent())
    seen = []
    them.choose, choose = lambda eye, sides, seconds: (seen.append(seconds), choose(eye, sides, seconds))[1], them.choose
    view.seconds = 2.5
    view.draw((70, 0, 28), 0)
    them.level.moves = view.moves = False
    view.draw((70, 0, 28), 0)
    assert seen == [2.5, 0.0]


# ---- a frame that is too large -------------------------------------------------------------
def a_crowd(made, gun=things.GUN):
    return made(*[thing("item_health", f"{x} {y} 24") for x, y in ((184, 0), (160, 40), (142, -35), (165, -10), (130, 20))], gun=gun)


def test_the_farthest_are_left_out_when_a_frame_is_too_large_and_there_are_no_batches(made, monkeypatch):
    them = a_crowd(made)
    eye = np.array([75.0, 0, 30])
    order = chosen(them, eye, 0)
    assert order == sorted(range(5), key=lambda n: np.linalg.norm(them.middles[n] - eye))
    counts = {}
    whole = view_of(them, batches=False)
    whole.draw(eye, 0)
    assert (whole.models, whole.left_out) == (5, 0)
    for keep in range(5, -1, -1):                                            # how large the frame is with the `keep` nearest
        few = view_of(them, batches=False)
        them.choose, choose = lambda *args, keep=keep: choose(*args)[:keep], them.choose
        counts[keep] = few.draw(eye, 0)[0].vertices, few.gl.board.image.copy()
        them.choose = choose
    assert np.diff([counts[n][0] for n in range(6)]).min() > 3
    for keep in range(5, -1, -1):
        monkeypatch.setitem(gl.MAX, "vertices", counts[keep][0])
        view = view_of(them, batches=False)
        stats, _made = view.draw(eye, 0)
        assert (view.models, view.left_out, stats.vertices) == (keep, 5 - keep, counts[keep][0]) and np.array_equal(view.gl.board.image, counts[keep][1]), keep
    # Without any it is still too large: that is said, and the next frame is none the worse for it.
    monkeypatch.setitem(gl.MAX, "vertices", counts[0][0] - 1)
    with pytest.raises(gl.FrameTooLarge):
        view.draw(eye, 0)
    monkeypatch.setitem(gl.MAX, "vertices", 4096)
    assert view.draw(eye, 0)[0].vertices == counts[5][0] and (view.models, view.left_out) == (5, 0)


def test_too_many_triangles_leave_things_out_too(made, monkeypatch):
    them = a_crowd(made)
    eye = np.array([75.0, 0, 30])
    whole = view_of(them, quake.Unsent(), batches=False)
    most = whole.draw(eye, 0)[0].triangles
    monkeypatch.setitem(gl.MAX, "triangles", most - 1)
    stats, _made = whole.draw(eye, 0)
    assert whole.left_out == 1 and stats.triangles < most


def test_nothing_is_left_out_with_batches(made, monkeypatch):
    them = a_crowd(made)
    eye = np.array([75.0, 0, 30])
    view = view_of(them)
    stats, _made = view.draw(eye, 0)
    whole = view.gl.board.image.copy()
    monkeypatch.setitem(gl.MAX, "vertices", stats.vertices * 2 // 3)
    again, _made = view.draw(eye, 0)
    assert again.batches > 1 and (view.models, view.left_out, again.vertices) == (5, 0, stats.vertices) and np.array_equal(view.gl.board.image, whole)


def test_left_out_in_words():
    assert quake.left_out([0, 0]) == "models left out, the farthest, in 0 of 2" and quake.left_out([0, 3, 1]) == "models left out, the farthest, in 2 of 3, 3 at most"
