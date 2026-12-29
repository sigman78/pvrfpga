"""sw/host/animated.py, what moves in a level by itself, and how quake.py draws it: on the level of two rooms of test_bsp.py, with a timer for its lamp, water in
both rooms, and a second floor that the lamp lights."""

import math
import re
import sys
from pathlib import Path

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "sw" / "host"))

import animated  # noqa: E402
import bsp  # noqa: E402
import gl  # noqa: E402
import joined  # noqa: E402
import quake  # noqa: E402
import refmodel  # noqa: E402
from test_bsp import small_level  # noqa: E402

FLASH = """{ "classname" "func_timer" "spawnflags" "1" "wait" "2" "target" "go" }
    { "classname" "trigger_relay" "targetname" "go" "target" "lamp" } { "classname" "trigger_relay" "targetname" "go" "target" "lamp" "delay" "0.1" }"""
LAMP = '{ "classname" "light" "style" "40" "spawnflags" "1" "targetname" "lamp" }'


def lights(text, seed=1):
    return animated.Lights(bsp.entities(text), seed)


def on(text, seconds, style=40, seed=1):
    """The steps in which this style is bright, up to `seconds`."""
    them = lights(text, seed)
    return [n for n in range(int(seconds * 10)) if them.at(n * 0.1)[style]]


# ---- lights ------------------------------------------------------------------------
def test_patterns_go_by_the_tenth_of_a_second():
    them = lights("")
    assert [them.at(n / 10)[4] for n in range(6)] == [1, 0] * 3 and them.at(0.0999)[4] == 1 and them.at(0.1999)[4] == 0
    assert [round(12 * them.at(n / 10)[6]) for n in range(18)] == [ord(letter) - ord("a") for letter in "nmonqnmomnmomomnon"]
    assert them.at(1.2)[9] == 25 / 12 and them.at(0.7)[9] == 0
    assert all(them.at(n / 7)[0] == 1 and them.at(n / 7)[40] == 1 for n in range(30))
    assert them.changing == list(range(1, 12))


def test_a_lamp_flashes_when_its_timer_says():
    assert on(LAMP + FLASH, 10) == [30, 50, 70, 90]                       # 1 + wait, and then every wait
    assert 40 in lights(LAMP + FLASH).changing
    assert on(LAMP + FLASH.replace('"wait" "2"', '"wait" "2" "pausetime" "3" "delay" "0.5"'), 12) == [70, 90, 110]     # 1 + 3 + 0.5 + 2, and 0.5 till it does it
    assert on(LAMP + FLASH.replace('"wait" "2" ', ""), 5) == [20, 30, 40]
    assert on(LAMP.replace('"1"', '"0"') + FLASH, 6) == [n for n in range(60) if n not in (30, 50)]


def test_a_timer_by_chance_is_the_same_for_the_same_seed():
    text = LAMP + FLASH.replace('"wait" "2"', '"wait" "2" "random" "1.5"')
    steps = on(text, 400)
    apart = np.diff(steps)
    assert 5 <= apart.min() < 8 and 32 < apart.max() <= 36 and abs(apart.mean() - 20.5) < 1.5
    assert steps == on(text, 400) != on(text, 400, seed=2)
    them = lights(text)
    want = [them.at(n / 10)[40] for n in range(300)]
    rng = np.random.default_rng(1)
    assert all(them.at(n / 10)[40] == want[n] for n in rng.integers(0, 300, 200).tolist())           # in any order, back too
    apart = np.diff(on(LAMP + FLASH.replace('"wait" "2"', '"wait" "2" "random" "9"'), 400))            # more chance than time: 0.1 to 3.9
    assert apart.min() < 5 and apart.max() <= 40


@pytest.mark.parametrize("what, why", [(FLASH.replace('"spawnflags" "1"', ""), "waits to be started"), (FLASH.replace('"spawnflags" "1"', '"spawnflags" "513"'), "not at this difficulty"),
                                       (FLASH.replace('"target" "lamp"', '"target" "door"'), "leads elsewhere"), (FLASH.replace("trigger_relay", "func_button"), "a button waits for the player")])
def test_a_lamp_that_waits_stays_as_it_is(what, why):
    assert on(LAMP + what, 20) == [] and 40 not in lights(LAMP + what).changing, why


def test_a_timer_starts_and_stops_another():
    """The first fires at 3, 13, 23 ...: the second, which waits, begins, stops, begins ..."""
    text = LAMP + """{ "classname" "func_timer" "spawnflags" "1" "wait" "10" "target" "other" "delay" "0" "pausetime" "-8" }
        { "classname" "func_timer" "targetname" "other" "wait" "4" "target" "go" } { "classname" "func_timer" "targetname" "other" "spawnflags" "0" "wait" "99" "delay" "50" "target" "nobody" }
        { "classname" "trigger_relay" "targetname" "go" "target" "lamp" } { "classname" "trigger_relay" "targetname" "go" "target" "lamp" "delay" "0.1" }"""
    assert on(text, 40) == [30, 70, 110, 230, 270, 310] and 40 in lights(text).changing


# ---- water -------------------------------------------------------------------------
def area(polygon):
    return np.linalg.norm(np.cross(polygon[1:-1] - polygon[0], polygon[2:] - polygon[0]).sum(axis=0)) / 2


def test_water_in_pieces():
    rng = np.random.default_rng(1)
    for _ in range(60):
        angles = np.sort(rng.uniform(0, 2 * np.pi, rng.integers(3, 9)))
        polygon = np.stack([np.cos(angles) * rng.uniform(20, 300), np.sin(angles) * rng.uniform(20, 300), np.full(len(angles), 24.0)], axis=1) + rng.uniform(-500, 500, 3)
        pieces = animated.cut(polygon)
        assert np.isclose(sum(map(area, pieces)), area(polygon), rtol=1e-4)
        given = set(map(tuple, polygon.tolist()))
        for piece in pieces:
            assert (np.ptp(piece, axis=0) < 64 + 2 * 8).all()
            new = np.array([corner for corner in map(tuple, piece.tolist()) if corner not in given]).reshape(-1, 3)
            assert (new[:, :2] % 64 == 0).any(axis=1).all()
    square = np.array([(0, 0, 5), (128, 0, 5), (128, 128, 5), (0, 128, 5)], float)
    assert sorted(tuple(piece.min(axis=0)) for piece in animated.cut(square)) == [(0, 0, 5), (0, 64, 5), (64, 0, 5), (64, 64, 5)]
    assert len(animated.cut(square[:, [2, 0, 1]])) == 4 and len(animated.cut(np.minimum(square, 71.9))) == 1 and len(animated.cut(np.minimum(square, 72))) == 4


def test_a_cut_through_corners_that_are_there():
    """A square on its corner, one of them on the first cut: each piece lies in one square of 64 by 64 or is it, and all together are the square."""
    for shift in ((0, 0), (64, -128), (0, 32), (16, 0)):
        diamond = np.array([(128, 0, 3), (0, 128, 3), (-128, 0, 3), (0, -128, 3)], float) + (*shift, 0)
        for polygon in (diamond, np.roll(diamond, 1, axis=0), diamond[::-1]):
            pieces = animated.cut(polygon)
            assert np.isclose(sum(map(area, pieces)), 2 * 128 * 128) and all(len(piece) >= 3 for piece in pieces)
            inside = np.abs(np.concatenate(pieces)[:, :2] - shift).sum(axis=1)
            assert inside.max() <= 128 + 1e-9
            for piece in pieces:
                assert (np.ptp(piece, axis=0) < 64 + 2 * 8).all()
                ways = np.roll(piece, -1, axis=0) - piece                 # each side is along the square's or along a cut
                assert ((np.abs(ways[:, 0]) < 1e-9) | (np.abs(ways[:, 1]) < 1e-9) | (np.abs(np.abs(ways[:, 0]) - np.abs(ways[:, 1])) < 1e-9)).all()


def test_two_pieces_share_their_corners():
    """An edge from both sides, and in different company: the new corners on it are the same to the last bit."""
    rng = np.random.default_rng(2)
    for _ in range(100):
        a, b = np.append(rng.uniform(-300, 0, 2), 7), np.append(rng.uniform(0, 300, 2), 7)
        left, right = np.append(rng.uniform((-300, 200), (0, 400)), 7), np.append(rng.uniform((0, -400), (300, -200)), 7)
        on_it = []
        for polygon in (np.array([a, b, left]), np.array([b, a, right])):
            corners = np.concatenate(animated.cut(polygon))
            along, away = (b - a) / np.linalg.norm(b - a), corners - a
            off = np.abs(along[0] * away[:, 1] - along[1] * away[:, 0])
            on_it.append(set(map(tuple, corners[off < 0.01].tolist())))
        assert on_it[0] & on_it[1] >= {tuple(a), tuple(b)}
        inner = [{corner for corner in some if min(np.linalg.norm(np.array(corner) - end) for end in (a, b)) > 75} for some in on_it]
        near = [corner for corner in inner[0] if any(0 < np.linalg.norm(np.array(corner) - other) < 0.1 for other in inner[1])]
        assert not near


@pytest.fixture(scope="module")
def level(tmp_path_factory):
    path = tmp_path_factory.mktemp("level") / "small.pak"
    path.write_bytes(small_level(FLASH, floor=((0, 32, 6), (60, 40, 50)), pools=True))
    return animated.AnimatedLevel(bsp.Pak(path), "small")


def test_which_faces_are_water(level):
    assert sorted(np.flatnonzero(np.isin(level.place_of, level.water.faces)).tolist()) == [13, 14]
    assert level.kind[level.place_of[13]] == bsp.CLEAR and level.kind[level.place_of[14]] == bsp.PLAIN
    assert level.water.count.tolist() == [16, 16] and sorted(level.water.first.tolist()) == [0, 16]


@pytest.mark.parametrize("seconds", [0, 0.7, 100.3])
def test_water_moves_as_in_the_game(level, seconds):
    """Against the lines of EmitWaterPolys, corner by corner; whole textures apart."""
    got = level.water.tex_coords(seconds)
    for (x, y, _z), (s, t) in zip(level.water.points.tolist(), got.tolist()):
        os, ot = x, -y                                                # the texinfo of these faces
        want = (os + 4 * math.sin(ot * 0.125 + seconds)) / 64, (ot + 4 * math.sin(os * 0.125 + seconds)) / 64
        assert all(abs((a - b + 0.5) % 1 - 0.5) < 1e-9 for a, b in zip((s, t), want))
    assert np.abs(got).max() < 1.2                                    # and near 0
    for first, count in zip(level.water.first, level.water.count):    # one place in a face: the same coordinates
        them = slice(3 * first, 3 * (first + count))
        assert len({(*place, *st) for place, st in zip(map(tuple, level.water.points[them]), got[them].tolist())}) == 9 + 4


# ---- light maps --------------------------------------------------------------------
class Memory:
    """A board that only has a memory, and notes what is written."""

    def __init__(self):
        self.words, self.writes = np.zeros(1 << 24, np.uint16), []

    def mem_write(self, addr, words):
        self.words[addr:addr + len(words)] = words
        self.writes.append((addr, len(words)))

    def draw_frame(self, words, background=0):
        pass


IN_A, IN_B = np.array((0, 0, 60.0)), np.array((100, 0, 60.0))


def light_of(view, face):
    """The words of the light map that this face of the file shows."""
    level, n = view.level, view.level.map_of[view.level.place_of[face]]
    part = slice(level.maps.begins[n], level.maps.begins[n + 1])
    return view.gl.board.words[view.pages[level.maps.page[n]].base + gl.place_of(256, 256)[level.maps.y[part], level.maps.x[part]]].tolist()


def test_light_maps_after_a_walk_are_those_of_that_time(level):
    walk = quake.View(gl.GL(Memory()), level, 1.7)
    rng, seen = np.random.default_rng(3), set()
    for n in range(80):
        eye, walk.seconds = (IN_A, IN_B)[rng.integers(2)], float(rng.choice([n * 0.05, rng.uniform(0, 9), 3.05]))
        walk.draw(eye, float(rng.uniform(0, 360)), -20.0)
        fresh = quake.View(gl.GL(Memory()), level, 1.7)
        fresh.seconds = walk.seconds
        fresh.draw(IN_B, 0, 0)                                        # from there all is seen
        for face in (3, 4) if eye is IN_A else (3, 4, 8):
            assert light_of(walk, face) == light_of(fresh, face)
            seen.add((face, light_of(walk, face)[0]))
        for page, image in enumerate(walk.pages):                     # and what gl.py believes to be there is
            assert np.array_equal(walk.gl.kept[image.base], walk.gl.board.words[image.base:image.base + 65536]), page
    assert len({light for face, light in seen if face == 3}) == 2 and len({light for face, light in seen if face == 8}) >= 4


def test_only_what_is_seen_and_has_changed_is_written(level):
    view = quake.View(gl.GL(board := Memory()), level)
    view.seconds = 2.9
    view.draw(IN_B, 0)
    off = light_of(view, 3), light_of(view, 8)
    del board.writes[:]
    tried, change = [], view.gl.tex_sub_image_2d
    view.gl.tex_sub_image_2d = lambda *what: (tried.append(what), change(*what))
    stats, _ = view.draw(IN_B, 90)
    assert not board.writes and stats.texels == 0 and not tried
    view.seconds = 3.0                                                # the lamp's flash
    stats, _ = view.draw(IN_A, 0)
    assert light_of(view, 3) != off[0] and light_of(view, 8) == off[1]
    assert stats.texels == sum(count for _addr, count in board.writes) > 0
    view.draw(IN_B, 0)
    assert light_of(view, 8) != off[1]
    view.seconds = 3.1
    view.draw(IN_B, 0)
    assert (light_of(view, 3), light_of(view, 8)) == off


def test_the_light_is_what_the_file_says(level):
    """Floor A: 100, and 90 more with the lamp; floor B: 60, 40 with the lamp, and 50 by pattern 6 (m, o, m at these times); the ceiling 200, and 100 by
    pattern 1: too bright, so 255."""
    view = quake.View(gl.GL(Memory()), level)                         # (gamma 1: a light map is as it is in the file)
    for seconds, lamp, pattern in ((2.9, 0, 12), (3.0, 1, 14), (3.1, 0, 12)):
        view.seconds = seconds
        view.draw(IN_B, 0)
        for face, value in ((3, 100 + 90 * lamp), (8, 60 + 40 * lamp + 50 * pattern / 12)):
            assert set(light_of(view, face)) == {int(gl.pack565(np.rint(np.array([value, value, value / 2])) / 255))}
        assert len(set(light_of(view, 4))) == 1 and light_of(view, 4)[0] >> 11 == 31


# Two floors that agree while the lamp is off. The lamp by itself decides; and with a lamp that never goes on nothing does.
@pytest.mark.parametrize("floor, more, together", [(((0, 32), (100, 90)), FLASH, True), (((0, 32), (100, 86)), FLASH, True), (((0, 32), (100, 85)), FLASH, False),
                                                   (((0, 32), (98, 87)), FLASH, False), (((0,), (100,)), FLASH, False), (((32, 0), (90, 100)), FLASH, True),
                                                   (((0, 32), (100, 10)), "", True), (((0,), (100,)), "", True), (((0, 33), (100, 90)), FLASH + LAMP.replace("40", "33"), False)])
def test_who_is_joined_when_lights_change(tmp_path, floor, more, together):
    (tmp_path / "small.pak").write_bytes(small_level(more, floor=floor))
    level = animated.AnimatedLevel(bsp.Pak(tmp_path / "small.pak"), "small", 4)
    a, b = level.place_of[[3, 8]]
    assert (level.groups[a] == level.groups[b]) == together
    if more:
        assert level.map_of[a] >= 0 and (level.map_of[a] == level.map_of[b]) == together
        assert set(np.unique(level.map_of).tolist()) == set(range(-1, len(level.maps.page)))
    else:
        assert level.map_of[a] == -1


def test_nothing_is_joined_below_0(tmp_path):
    """Not the faces that have no light map either: here two walls that are one surface."""
    class Unlit(joined.JoinedLevel):
        def _light_maps(self, faces, starts, counts, s, t, kind, lighting):
            kind[[1, 6]] = bsp.PLAIN
            return super()._light_maps(faces, starts, counts, s, t, kind, lighting)
    (tmp_path / "small.pak").write_bytes(small_level(FLASH))
    for tolerance, fewer in ((-1, 0), (0, 1)):
        level = Unlit(bsp.Pak(tmp_path / "small.pak"), "small", tolerance)
        assert len(set(level.groups.tolist())) == len(level.counts) - fewer


def test_changing_maps_lie_together_and_on_nothing_else(level):
    maps, taken = level.maps, set()
    for n in range(len(maps.page)):
        part = slice(maps.begins[n], maps.begins[n + 1])
        texels = set(zip([int(maps.page[n])] * (part.stop - part.start), maps.x[part].tolist(), maps.y[part].tolist()))
        assert len(texels) == part.stop - part.start and not texels & taken
        taken |= texels
    others = np.flatnonzero((level.kind == bsp.LIT) & (level.map_of < 0))
    rows = {int(y) for face in others for y in np.floor(level.light_coords[level.starts[face]:level.starts[face] + level.counts[face], 1] * 256)}
    assert not rows & {y for _page, _x, y in taken}


# ---- pictures ----------------------------------------------------------------------
def test_the_picture_moves_and_comes_back(level, monkeypatch):
    noise = np.random.default_rng(4).integers(0, 256, (64, 64, 3), np.uint8)
    plain = level.picture
    monkeypatch.setattr(level, "picture", lambda name: noise if name in ("water", "slime") else plain(name), raising=False)
    view = quake.View(gl.GL(board := refmodel.ModelBoard()), level)
    pictures = []
    for seconds in (0, 1.2, 2 * math.pi):
        view.seconds = seconds
        view.draw(np.array((150, 0, 80.0)), 200, -30)
        pictures.append(board.image.astype(int))
        assert board.counts["background"] == 0
    assert (np.abs(pictures[1] - pictures[0]).max(axis=2) > 8).mean() > 0.2
    slime = pictures[0][300:, 200:440]                                # (the light of the room beside it may be another: patterns have their own period)
    assert (np.abs(slime - pictures[2][300:, 200:440]).max(axis=2) > 8).mean() < 0.01 and np.ptp(slime) > 100


def test_waves_leave_no_gaps_and_no_pixel_twice(level):
    """The water that shows what is behind, from above: each pixel is blended once, or it would stand out."""
    view = quake.View(gl.GL(board := refmodel.ModelBoard()), level)
    view.gl.dither, view.seconds = False, 0.4
    view.draw(np.array((0, 0, 100.0)), 0, -89)
    middle = board.image[100:380, 200:440].astype(int)
    assert middle.max() > 60 and np.ptp(middle.reshape(-1, 3), axis=0).max() <= 9


def test_the_programs_help_names_what_can_be_turned_off(capsys, monkeypatch):
    monkeypatch.setattr(sys, "argv", ["quake.py", "--help"])
    with pytest.raises(SystemExit):
        quake.main()
    said = capsys.readouterr().out
    assert re.search(r"--still\b", said) and re.search(r"--time SECONDS", said)
