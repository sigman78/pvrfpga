"""A level of Quake 2 drawn by the tile renderer, through sw/host/gl.py.

    python sw/host/quake.py PAK                                               # walk through it, on the board
    python sw/host/quake.py PAK --compare                                     # one picture, on the board and on the model
    python sw/host/quake.py PAK --bench 40                                    # what frames take at 40 places
    python sw/host/quake.py PAK --model --at 128 -320 60 --yaw 90 --out build/view.png     # no board
    python sw/host/quake.py PAK --survey                                      # no board: what frames all over the level hold

The picture is on the board's screen; a window on the PC takes the keys, and the mouse once it is clicked, and shows what a frame takes, and at its top what keeps the frame
rate from its target: the PC, the link, or the FPGA (limit()). A gamepad works too, also one that is connected later, and whichever window has the focus (pad.py). The layout is
that of the sibling's walk.py.

    gamepad          keys
    left stick       W A S D               walk
    right stick      arrows, the mouse     look around
    A, B             space, C              jump, crouch; in flight up, down
    right trigger    left shift            faster, in flight
    Y                N                     fly, and walk again
    X                F                     the next of FILTERS
    Start            O                     the next frame made while this one is drawn, or not (liveboard.py)
    Back             P                     print the place, as arguments for this program
                     Esc                   end

One walks, jumps and swims by the game's measures (player.py), and doors open by themselves for who comes near, some by a button or where one steps. What has to be shot in the
game breaks when it is touched. Lifts, doors that swing and what else moves in other ways stand still, as at the level's start. --fly: begin in flight.

Water ripples, and lights flicker and flash as the game has them (animated.py); --still: nothing moves. Monsters and things stand where they do when the
level begins (things.py), and a crosshair is in the middle; --gun: the gun in its place; --skill hard: more monsters; --empty: none of all that.

PAK is the game's pak0.pak: the free demo's will do. It is not in this
repository, and neither may be a picture made of it: its licence does not allow that.

The level's reader (bsp.py) and View here are the sibling's: vgafpga, sw/host/bsp.py (aa073e3) and walk.py (f4b7eb2), and so are pad.py, player.py and Visit (67ae232). joined.py, animated.py, md2.py and things.py are not.
"""

import argparse
import collections
import signal
import sys
import time

import numpy as np

import gl
from animated import AnimatedLevel
from bsp import CLEAR, PLAIN, SKY, Pak
from gl import runs
from joined import JoinedLevel, light_of
from hostlink import FB_STATUS, STATUS, BytesTaken, HostLinkError, add_link_options, frame_format, open_link
from liveboard import REFRESH, LiveBoard
from md2 import skin
from pad import Pad
from player import Doors, Player, Solids
from refmodel import ModelBoard
from things import GUN, SKILLS, Things

NEAR = 4.0
GAMMA = 1.7            # the game is dark, and was made for monitors set brighter
FAR_AWAY = 1e6         # the sky: so far that its depth is the farthest there is
GUN_DEPTHS = 0.0, 0.3  # the gun's part of the depths, as in the game: it does not go into walls
CROSSHAIR = np.array([(-6, 1), (6, 1), (6, -1), (-6, -1), (-1, 6), (1, 6), (1, -6), (-1, -6)], float)     # two bars, in pixels from the middle

# The sky's six sides: which of (across, up, away) x, y and z are, and with which sign, counted from 1 (the game's own table).
SKY_SIDES = {"rt": (3, -1, 2), "lf": (-3, 1, 2), "bk": (1, 3, 2), "ft": (-1, -3, 2), "up": (-2, -1, 3), "dn": (2, -1, -3)}


def view_matrix(eye, yaw, pitch):
    """From the level's axes (z up) to the eye's: x to the right, y up, looking along -z. `yaw`
    turns to the left from the x axis, and `pitch` looks up; in degrees."""
    a, b = np.radians(yaw), np.radians(pitch)
    forward = np.array([np.cos(b) * np.cos(a), np.cos(b) * np.sin(a), np.sin(b)])
    right = np.array([np.sin(a), -np.cos(a), 0])
    out = np.eye(4)
    out[:3, :3] = right, np.cross(right, forward), -forward
    out[:3, 3] = -out[:3, :3] @ eye
    return out


# How the textures are looked up: GL.texture_mode and GL.lod_bias (docs/texture-sharpness.md).
FILTERS = {"game": ("linear_mipmap_nearest", 0),               # the game's own default, and the one here: as sharp as the next, and the fastest
           "sharper": ("linear_mipmap_linear", -7),            # trilinear, at OpenGL's level
           "trilinear": ("linear_mipmap_linear", 0),           # as the scenes have it: 0.41 of a level too smooth
           "squares": ("nearest_mipmap_nearest", 0)}           # each texel a square, near by


class View:
    """A level in the board's memory, and how it is drawn. `seconds`: the time in the level, to be set before a picture; it counts for an AnimatedLevel.
    `things`: a things.Things, or None. `models`: how many of them are in the last picture, and `left_out`: how many are not, the farthest, as it would
    have been too large for a frame."""

    def __init__(self, context, level, gamma=1.0, things=None):
        """`gamma`: every colour c of the picture, 0 to 1, is c ** (1 / gamma): above 1 the dark parts are
        brighter. It is done to the textures and light maps, whose products the colours are, so it costs nothing
        later; the light maps make up for the doubling (tex_env) not being raised to that power."""
        self.gl, self.level, self.things, self.power = context, level, things, 1 / gamma
        self.models = self.left_out = 0
        self.crosshair = things is not None and not things.gun

        def bright(picture):
            return (picture / 255.0) ** (1 / gamma)

        used = set(level.texture[level.kind <= CLEAR].tolist())
        self.textures = {n: context.tex_image_2d(bright(level.picture(level.texture_names[n]))) for n in sorted(used)}
        self.sky = {side: context.tex_image_2d(bright(picture), mipmap=False, clamp=True) for side, picture in (level.sky() or {}).items()}
        self.light = bright(np.arange(256)) * 2 ** (1 / gamma) / 2     # what each value of a light map is as a colour
        self.pages = [context.tex_image_2d(self.light[page], mipmap=False, second=True) for page in level.pages]
        # Skins are made twice as bright, as the game does; walls are too, but by tex_env.
        self.skins = {name: context.tex_image_2d(bright(np.minimum(2.0 * skin(level.pak, name), 255))) for name in (things.skins if things else ())}
        self.projection = gl.perspective(90, gl.WIDTH / gl.HEIGHT, NEAR)
        self.seconds = 0.0
        # Of each of the level's things (doors): how far it is from where it was at the start, and whether it is no more there. The last: the level itself.
        self.offsets, self.gone = np.zeros((len(level.things) + 1, 3)), np.zeros(len(level.things) + 1, bool)

        # The polygons to draw: each face is one, but water is triangles, which come after all of those. Of a face: its first one and how many.
        self.first, self.polygons = np.arange(len(level.counts)), np.ones(len(level.counts), int)
        self.counts, self.starts, self.points, self.tex_coords, self.light_coords = level.counts, level.starts, level.points, level.tex_coords, level.light_coords
        self.moves = isinstance(level, AnimatedLevel)
        if self.moves:
            water, corners = level.water, len(level.water.points)
            self.first[water.faces], self.polygons[water.faces] = len(level.counts) + water.first, water.count
            self.counts = np.append(self.counts, np.full(corners // 3, 3))
            self.starts = np.append(self.starts, len(self.points) + np.arange(0, corners, 3))
            self.points = np.concatenate([self.points, water.points])
            self.tex_coords = np.concatenate([self.tex_coords, water.tex_coords(0)])
            self.light_coords = np.concatenate([self.light_coords, np.zeros((corners, 2))])
            # What the board has of the light maps that change: how bright each one's styles were when it was written, and the pages they are in.
            self.brightness = level.styles()[level.maps.styles]
            self.changed = {page: level.pages[page].copy() for page in np.unique(level.maps.page).tolist()}

    def filter(self, name):
        self.gl.texture_mode, self.gl.lod_bias = FILTERS[name]

    def faces(self, eye):
        """The faces to draw: those that may be seen from here and are turned to the eye, as Level sorted them."""
        level = self.level
        faces = level.visible(*level.eye_clusters(eye))
        if not self.changed_things():
            return faces[level.normals[faces] @ eye > level.dists[faces]]
        faces = faces[~self.gone[level.thing_of[faces]]]
        return faces[level.normals[faces] @ eye > level.dists[faces] + (level.normals[faces] * self.offsets[level.thing_of[faces]]).sum(axis=1)]

    def follow(self, solids):
        """From now on doors and the like are where `solids` (player.Solids) has them."""
        self.offsets[:-1], self.gone[:-1] = solids.offsets, solids.gone

    def changed_things(self):
        return self.gone.any() or self.offsets.any()

    def draw(self, eye, yaw, pitch=0.0):
        """Draw the level as seen from `eye`. Returns the Stats, and the seconds that it took to choose the faces and make the draw calls."""
        started = time.perf_counter()
        gl, level = self.gl, self.level
        eye = np.asarray(eye, float)
        look = view_matrix(eye, yaw, pitch)
        gl.load_matrix("projection", self.projection)
        gl.load_matrix("modelview", look)
        gl.clear()
        faces = self.faces(eye)
        if self.moves:
            self._move(faces)
        kinds = level.kind[faces]

        gl.enable("depth_test")
        gl.disable("blend")
        gl.color(1, 1, 1)
        gl.depth_mask(True)
        gl.depth_func("less")
        gl.tex_env("modulate2x")                     # (the game's light maps: 128 is a wall as its texture is)
        self._draw(faces[kinds <= PLAIN])
        if self.sky and (kinds == SKY).any():
            gl.depth_func("lequal")                  # where nothing is: at the farthest depth
            self._draw_sky(eye)
        first, vertices = len(gl.calls), self._draw_things(eye, look) if self.things else []
        clear = faces[kinds == CLEAR]
        if len(clear):
            away = ((level.middles[clear] + self.offsets[level.thing_of[clear]] - eye) ** 2).sum(axis=1)
            gl.enable("blend")
            gl.blend_func("src_alpha", "one_minus_src_alpha")
            gl.depth_mask(False)
            gl.depth_func("less")
            self._draw(clear[np.argsort(-away, kind="stable")])
        stats = self._flush(first, vertices)
        return stats, time.perf_counter() - started - stats.prepare - stats.send

    def _draw_things(self, eye, look):
        """What stands in the level, the nearest first, and the gun: a draw call for each. Returns for each of the things which vertices its corners are."""
        gl, things, seconds = self.gl, self.things, self.seconds if self.moves else 0.0
        gl.depth_func("less")
        gl.bind_texture(1, None)
        vertices = []
        for number in things.choose(eye, gl.planes @ self.projection @ look, seconds).tolist():
            mesh = things.mesh(number, eye, seconds, self.power)
            if len(mesh.ids):
                self._draw_mesh(mesh, things.things[number].skin)
                vertices.append(mesh.ids)
        if things.gun:
            gl.depth_range(*GUN_DEPTHS)
            self._draw_mesh(things.gun_mesh(eye, np.stack([-look[2, :3], -look[0, :3], look[1, :3]]), seconds, self.power), things.gun_model.skins[0])
            gl.depth_range(0, 1)
        if self.crosshair:
            self._draw_crosshair()
        return vertices

    def _draw_crosshair(self):
        """In front of all, with 8 vertices; the gun has 145 and as many triangles."""
        gl, kept = self.gl, self.gl.matrices
        # Far away, but for its depth: the nearest vertex of a frame is what the texture coordinates of all others are scaled by.
        gl.load_matrix("projection", FAR_AWAY * np.eye(4))
        gl.load_matrix("modelview", np.eye(4))
        gl.depth_range(0, 0)
        gl.bind_texture(0, None)
        gl.multi_draw_arrays([4, 4], np.c_[CROSSHAIR * (2 / gl.width, 2 / gl.height), np.zeros(8)], None, None, np.tile((0.4, 1.0, 0.4, 1.0), (8, 1)))
        gl.depth_range(0, 1)
        gl.matrices = kept

    def _draw_mesh(self, mesh, name):
        self.gl.bind_texture(0, self.skins[name])
        self.gl.multi_draw_arrays(np.full(len(mesh.ids) // 3, 3), mesh.points, mesh.tex_coords, None, mesh.colors)

    def _flush(self, first, vertices):
        """Have the frame made and drawn. If it is too large, again without the farthest things, as many as it takes. Theirs are the calls from number `first` on.
        (A thing that the picture's side cuts can have more vertices than are reckoned here; then one too many may go.)"""
        calls, self.models, self.left_out = self.gl.calls, len(vertices), 0
        while True:
            self.gl.calls = calls[:first + self.models] + calls[first + len(vertices):]
            try:
                return self.gl.flush()
            except gl.FrameTooLarge as error:
                if not self.models:
                    raise
                beyond = [error.counts[name] - gl.MAX[name] for name in ("vertices", "triangles")]
                gone = np.zeros(2)
                while self.models and (not gone.any() or (gone < beyond).any()):
                    self.models -= 1
                    gone += len(np.unique(vertices[self.models])), len(vertices[self.models]) // 3
                self.left_out = len(vertices) - self.models

    def _move(self, faces):
        """What moves, of these faces, to where it is at this time. Light maps are written anew when they are seen and not before, as in the game."""
        level, maps = self.level, self.level.maps
        if (self.polygons[faces] > 1).any():
            self.tex_coords[len(level.tex_coords):] = level.water.tex_coords(self.seconds)
        seen = np.unique(level.map_of[faces])
        seen = seen[seen >= 0]
        brightness = level.lights.at(self.seconds)[maps.styles[seen]]
        old = (self.brightness[seen] != brightness).any(axis=1)
        seen, brightness = seen[old], brightness[old]
        self.brightness[seen] = brightness
        sizes = maps.begins[seen + 1] - maps.begins[seen]
        rows = runs(maps.begins[seen], sizes)
        x, y, page = maps.x[rows], maps.y[rows], np.repeat(maps.page[seen], sizes)
        light = light_of(maps.layers[rows], np.repeat(brightness, sizes, axis=0))
        for number in np.unique(page).tolist():
            of, now = page == number, self.changed[number]
            now[y[of], x[of]] = light[of]
            left, right, top, bottom = (int(end(at[of])) for at in (x, y) for end in (np.min, np.max))
            self.gl.tex_sub_image_2d(self.pages[number], left, top, self.light[now[top:bottom + 1, left:right + 1]])

    def _draw(self, faces):
        """Draw these faces in this order: a draw call for each run of them with the same textures."""
        if not len(faces):
            return
        gl, level = self.gl, self.level
        polygons = runs(self.first[faces], self.polygons[faces])
        faces = np.repeat(faces, self.polygons[faces])                 # (of each polygon, from here on)
        counts = self.counts[polygons]
        begins = np.cumsum(counts) - counts
        rows = runs(self.starts[polygons], counts)
        points, tex_coords, light_coords = self.points[rows], self.tex_coords[rows], self.light_coords[rows]
        if self.changed_things():
            points += np.repeat(self.offsets[level.thing_of[faces]], counts, axis=0)
        like = np.stack([level.texture[faces], level.page[faces], np.rint(100 * level.alpha[faces]).astype(int)])
        firsts = np.append(0, np.flatnonzero((like[:, 1:] != like[:, :-1]).any(axis=0)) + 1).tolist()
        for first, last in zip(firsts, firsts[1:] + [len(faces)]):
            face = faces[first]
            begin, end = int(begins[first]), int(begins[last - 1] + counts[last - 1])
            page = int(level.page[face])
            gl.bind_texture(0, self.textures[int(level.texture[face])])
            gl.bind_texture(1, self.pages[page] if page >= 0 else None)
            if level.kind[face] == CLEAR:
                gl.color(1, 1, 1, float(level.alpha[face]))
            gl.multi_draw_arrays(counts[first:last], points[begin:end], tex_coords[begin:end], light_coords[begin:end] if page >= 0 else None)

    def _draw_sky(self, eye):
        self.gl.bind_texture(1, None)
        for side, axes in SKY_SIDES.items():
            corners = np.array([(-1, -1, 1), (-1, 1, 1), (1, 1, 1), (1, -1, 1)], float)       # across, up, away
            points = np.stack([np.sign(axis) * corners[:, abs(axis) - 1] for axis in axes], axis=1) * FAR_AWAY + eye
            self.gl.bind_texture(0, self.sky[side])
            self.gl.multi_draw_arrays([4], points, np.stack([(corners[:, 0] + 1) / 2, (1 - corners[:, 1]) / 2], axis=1))


class Unsent:
    """A board that takes everything and draws nothing: for what the PC's part takes."""

    batches = True

    def mem_write(self, addr, words):
        pass

    def draw_frame(self, words, background=0):
        pass

    draw_batches = draw_frame


def places(level):
    """Where things and monsters stand in the level: places a player can be, more or less. The eye is 46 above the floor, they are 24."""
    out = []
    for thing in level.entities:
        if thing.get("classname", "").startswith(("monster_", "item_", "weapon_", "ammo_", "info_player")) and "origin" in thing:
            at = np.array([float(part) for part in thing["origin"].split()]) + (0, 0, 22)
            if level.cluster(at) >= 0:
                out.append(at)
    return out


def left_out(counts):
    """In words: in how many frames, of which this is said for each, models were left out."""
    fewer = sum(count > 0 for count in counts)
    return f"models left out, the farthest, in {fewer} of {len(counts)}" + (f", {max(counts)} at most" if fewer else "")


def survey(view, level):
    """Four directions from each of those places: what the frames hold."""
    names = ("triangles", "vertices", "materials", "entries", "words", "batches")
    rows, beyond, fewer = [], 0, []
    for eye in places(level):
        for yaw in (0, 90, 180, 270):
            try:
                stats, made = view.draw(eye, yaw)
            except gl.FrameTooLarge as error:
                print(f"at {' '.join(f'{part:.0f}' for part in eye)}, yaw {yaw}: {error}")
                view.gl.calls, beyond = [], beyond + 1
                continue
            rows.append([getattr(stats, name) for name in names] + [2 * stats.words / 1000, 1000 * (made + stats.prepare)])
            fewer.append(view.left_out)
    print(f"{len(rows) + beyond} views, {beyond} of them beyond a frame's limits; {left_out(fewer)}")
    print(f"{'':12}{'median':>9}{'95%':>9}{'most':>9}{'limit':>9}")
    for name, column in zip(names + ("kB", "PC, ms"), np.array(rows).T):
        digits = 1 if name in ("kB", "PC, ms") else 0
        print(f"{name:12}" + "".join(f"{value:9.{digits}f}" for value in (*np.percentile(column, (50, 95)), column.max())) + f"{gl.MAX.get(name, ''):>9}")


# ---- on the board --------------------------------------------------------------------
def inside_of(level):
    """A function that says whether (x, y, z) is in the level, and not in a wall or outside: as level.cluster(), without numpy, which for one place at a
    time takes seven times as long."""
    planes = [(*map(float, normal), float(dist)) for normal, dist in zip(level.planes["normal"], level.planes["dist"])]
    nodes = [(*planes[plane], int(front), int(back)) for plane, (front, back) in zip(level.nodes["plane"], level.nodes["children"])]
    inside = [bool(cluster >= 0) for cluster in level.leaves["cluster"]]

    def test(x, y, z):
        node = 0
        while node >= 0:
            a, b, c, dist, front, back = nodes[node]
            node = front if a * x + b * y + c * z >= dist else back
        return inside[-1 - node]
    return test


class Flyer:
    """Where the eye is and looks, and how keys and gamepad move it. With `inside` it stops at walls, and slides along them: behind them nothing says what
    is hidden, and all of the level is too much for a frame. Doors and what else can move it goes through."""

    SPEED, TURN = 320.0, 120.0          # units (the game's players run 300) and degrees a second
    STICK = 220.0, 140.0                # degrees a second, to the side and up, with the gamepad's stick all the way out (the sibling's)
    AWAY, STEP = 8.0, 4.0               # from a wall: more than the near plane's corners, which are 6.4 away, or one sees through it

    def __init__(self, eye, yaw, pitch=0.0, inside=None):
        self.eye, self.yaw, self.pitch, self.inside = np.array(eye, float), float(yaw), float(pitch), inside

    def _free(self, place, away):
        """Whether `place` is in the level, and what is `away` from it to each side."""
        x, y, z = place.tolist()
        inside = self.inside
        return inside(x, y, z) and (not away or (inside(x + away, y, z) and inside(x - away, y, z) and inside(x, y + away, z) and inside(x, y - away, z)
                                                 and inside(x, y, z + away) and inside(x, y, z - away)))

    def _go(self, way):
        if self.inside is None or not self._free(self.eye, 0):       # (from outside every way is open: one leads back)
            self.eye += way
            return
        away = self.AWAY if self._free(self.eye, self.AWAY) else 0  # (put down close to a wall: not stuck there)
        steps = int(np.ceil(np.linalg.norm(way) / self.STEP))
        for _ in range(steps):
            for part in (way, *np.diag(way)):                       # all of it, or else what of it is along an axis
                if self._free(self.eye + part / steps, away):
                    self.eye += part / steps
                    if part is way:
                        break

    def turn(self, left, up):
        self.yaw = (self.yaw + left) % 360
        self.pitch = min(max(self.pitch + up, -89.0), 89.0)

    def move(self, seconds, forward=0, right=0, up=0, fast=False):
        """Each from -1 to 1: forward is where the eye looks, right is level, and up is straight up."""
        turned = view_matrix(np.zeros(3), self.yaw, self.pitch)[:3, :3]
        way = -forward * turned[2] + right * turned[0] + (0, 0, up)
        length = np.linalg.norm(way)
        if length:
            self._go(way / max(length, 1) * self.SPEED * (3 if fast else 1) * seconds)


class Visit:
    """Somebody in the level, on foot or in flight; and its doors, which open for both. `view` draws them where they are."""

    EYE = 22.0                          # above a player's middle, standing

    def __init__(self, view, eye, yaw, pitch=0.0, flying=False, inside=None):
        self.view, self.flyer, self.flying = view, Flyer(eye, yaw, pitch, inside), flying
        self.solids = Solids(view.level)
        self.doors, self.player = Doors(self.solids), self._landed()
        self.flying |= self.player is None

    @property
    def eye(self):
        return self.flyer.eye if self.flying else self.player.eye

    def _landed(self):
        """A player whose eye is where the flyer's is, or as near as there is room for a body; None if there is none. (Close to a floor the feet would be in it, and
        what one is in does not stop one: one would fall through.) The body is always about that place, so it comes out on the same side of every wall."""
        eye, aside = self.flyer.eye, (0, -8, 8, -16, 16)
        near = self.solids.near(eye - 100, eye + 100)
        for high, height in ((Player.TALL, self.EYE), (Player.SMALL, -2.0)):
            ways = np.array([(x, y, z) for x in aside for y in aside for z in np.arange(height - high[2], height - Player.LOW[2] + 1, 2)])
            for way in ways[np.argsort((ways ** 2).sum(axis=1), kind="stable")]:
                place = eye - (0, 0, height) + way
                if not len(near.touching(place, Player.LOW, high)):
                    player = Player(self.solids, place)
                    player.crouched, player.view = high is Player.SMALL, height
                    return player
        return None

    def change(self):
        """From walking to flying, or back; where there is no room to stand it stays in flight."""
        if self.flying:
            self.player = self._landed()
            self.flying = self.player is None
        else:
            self.flyer.eye, self.flying = self.player.eye.copy(), True

    def move(self, seconds, forward=0, right=0, up=0, fast=False):
        """As Flyer.move; on foot `up` is to jump, and to crouch below 0."""
        if self.flying:
            self.flyer.move(seconds, forward, right, up, fast)
            self.doors.move(seconds, place=self.flyer.eye - (0, 0, self.EYE))
        else:
            self.player.move(seconds, self.flyer.yaw, forward, right, up > 0, up < 0, self.flyer.pitch)
            self.doors.move(seconds, self.player)
        self.view.follow(self.solids)


# What is measured of a frame, and what it is called: the PC's part, the board's, all of it, how much it was, and where the program was in the time of `frame`.
Row = collections.namedtuple("Row", "choose make send draw frame lag triangles vertices kB light models left_out pc link fpga screen")
CALLED = {"choose": "PC: what to draw", "make": "PC: make the frame", "send": "send it", "draw": "board draws", "frame": "a frame",
          "lag": "keys to screen", "triangles": "triangles", "vertices": "vertices", "kB": "kB",
          "pc": "of a frame: PC", "link": "  link", "fpga": "  wait for FPGA", "screen": "  wait for screen",
          "light": "kB of light maps", "models": "models", "left_out": "models left out"}
WHOLE = "triangles", "vertices", "models", "left_out"                  # (numbers without a part behind the point)


class Frames:
    """Draws frames and gathers their Rows. With overlap a frame's times are known only when the next has been sent; each Row is of one frame all the same."""

    def __init__(self, view, board):
        self.view, self.board, self.made = view, board, {}

    def draw(self, eye, yaw, pitch=0.0):
        """Draw one. Returns the Rows, by frame number, of those that were finished meanwhile: none, one or two."""
        number, writing = self.board.count, self.board.writing
        stats, choose = self.view.draw(eye, yaw, pitch)
        choose -= self.board.writing - writing                         # (light maps: they are written on the way, when the board has drawn)
        self.made[number] = stats, choose, self.view.models, self.view.left_out
        return self.finished()

    def finished(self):
        rows = {}
        for took in list(self.board.timings)[-2:]:
            if took.number in self.made:
                stats, choose, *models = self.made.pop(took.number)
                rows[took.number] = Row(1000 * choose, 1000 * stats.prepare, took.send, took.draw, took.frame, took.lag,
                                        stats.triangles, stats.vertices, 2 * stats.words / 1000, 2 * stats.texels / 1000, *models,
                                        took.pc, took.link, took.fpga, took.screen)
        return rows


class Health:
    """Whether everything got there: what the board says of it, from here to wrong()."""

    def __init__(self, link):
        self.link, self.count = link, BytesTaken(link)
        link.write(FB_STATUS, 1)          # forget an earlier late line
        self.lost = link.read(STATUS) & 1

    def wrong(self):
        wrong = self.count.wrong()
        if self.link.read(FB_STATUS) & 1:
            print("a line of the display came too late")
        if self.link.read(STATUS) & 1 and not self.lost:
            print("a byte from the PC was lost")
            wrong = True
        return wrong


def table(rows, percents=((50, "median"), (95, "95%"), (100, "most"))):
    """Lines of text about these frames."""
    numbers = np.percentile(np.array(rows), [percent for percent, _ in percents], axis=0)
    lines = [f"{'':20}" + "".join(f"{name:>8}" for _, name in percents)]
    for n, field in enumerate(Row._fields):
        digits = 0 if field in WHOLE else 1
        lines.append(f"{CALLED[field]:20}" + "".join(f"{number:8.{digits}f}" for number in numbers[:, n]))
    return lines


Limit = collections.namedtuple("Limit", "what frame pc link draw waits")
Limit.__doc__ = """What the frame rate is limited by, "PC", "LINK", "PC + LINK" (about as long) or "FPGA", or None: it is at its target. And the times it is told from, in ms: a frame's, the PC's and the
link's part of it, the FPGA's for the drawing, and how long the PC waits, for the drawing or the screen."""


def limit(rows, overlap, target):
    """What to make faster first. The PC makes a frame and then sends it, one after the other; the FPGA draws at the same time if pictures overlap, or else after both.
    Of what comes one after the other the longest counts, and of two ways at the same time the longer way. `target`: frames a second."""
    frame, pc, link, draw = (float(np.mean([getattr(row, name) for row in rows])) for name in ("frame", "pc", "link", "draw"))
    if frame <= 1.03 * 1000 / target:                                  # (one refresh missed of thirty)
        what = None
    elif draw > (pc + link if overlap else max(pc, link)):
        what = "FPGA"
    else:
        what = "PC + LINK" if min(pc, link) > 0.85 * max(pc, link) else "PC" if pc > link else "LINK"
    return Limit(what, frame, pc, link, draw, max(frame - pc - link, 0.0))


SIGNS = {None: ("ON TARGET", (30, 110, 50)), "PC": ("LIMIT: PC", (150, 80, 10)), "PC + LINK": ("LIMIT: PC + LINK", (140, 60, 65)),
         "LINK": ("LIMIT: LINK", (130, 40, 120)), "FPGA": ("LIMIT: FPGA", (160, 30, 30))}
WHY = {"PC": "makes it", "LINK": "sends it", "PC + LINK": "both", "FPGA": "draws it"}
PARTS = {"PC": (230, 150, 50), "LINK": (210, 100, 200), "waits": (70, 70, 80), "FPGA": (230, 80, 80)}      # the colours of the bars


def sign(window, fonts, limit, overlap, target):
    """The sign at the window's top, and under it a frame as it goes: the PC's way, below it the FPGA's, and a line where the target is."""
    from pygame import draw
    big, small = fonts
    wide, (words, colour) = window.get_width() - 24, SIGNS[limit.what]
    draw.rect(window, colour, (0, 0, window.get_width(), 64))
    window.blit(big.render(f"{words}   {1000 / limit.frame:.1f} fps", True, (255, 255, 255)), (12, 4))
    part = {"PC": limit.pc, "LINK": limit.link, "PC + LINK": limit.pc + limit.link, "FPGA": limit.draw}
    why = f"{WHY[limit.what]}: {part[limit.what]:.1f} of {limit.frame:.1f} ms" if limit.what else f"a frame every {limit.frame:.1f} ms"
    window.blit(small.render(f"{why}; target {1000 / target:.1f} ms, {target:.1f} fps", True, (255, 255, 255)), (12, 40))
    scale = wide / max(limit.frame, 1000 / target)
    for top, bars, at in ((72, (("PC", limit.pc), ("LINK", limit.link), ("waits", limit.waits)), 0.0), (98, (("FPGA", limit.draw),), 0.0 if overlap else limit.pc + limit.link)):
        for name, takes in bars:
            draw.rect(window, PARTS[name], (12 + scale * at, top, max(scale * takes - 1, 1), 22))
            if scale * takes > 80:
                window.blit(small.render(f"{name} {takes:.1f}", True, (200, 200, 200) if name == "waits" else (0, 0, 0)), (16 + scale * at, top + 2))
            at += takes
    draw.line(window, (90, 230, 120), (12 + scale * 1000 / target, 68), (12 + scale * 1000 / target, 124), 3)


def fly(view, board, somebody, minutes=5.0, filter="game", target=1 / REFRESH):
    """The window and its loop, until Esc or for so many minutes: others wait for the board. The picture is on the board's screen; the window has
    the keys, and the numbers. It takes the mouse when it is clicked. A gamepad needs neither. `somebody`: a Visit. `target`: frames a second."""
    import pygame

    pygame.init()
    window = pygame.display.set_mode((560, 500))
    pygame.display.set_caption("quake: click here for keys and mouse")
    font, big = pygame.font.SysFont("monospace", 16), pygame.font.SysFont("monospace", 30, True)
    pad, flyer = Pad(), somebody.flyer
    # Ctrl-C ends it between two frames: in the middle of one, the board would take what it is sent next for the rest of it.
    stop = []
    before = signal.signal(signal.SIGINT, lambda *_: stop.append(True))
    frames, recent, every, then = Frames(view, board), collections.deque(maxlen=120), [], time.perf_counter()
    begin, end, taken, turns, missing = then, then + 60 * minutes, False, 0, ""
    view.filter(filter)
    by_filter = {name: [] for name in FILTERS}
    try:
        while not stop and time.perf_counter() < end:
            for event in pygame.event.get():
                key, button = event.key if event.type == pygame.KEYDOWN else None, pad.event(event)
                if event.type == pygame.QUIT or key == pygame.K_ESCAPE:
                    stop.append(True)
                elif event.type == pygame.MOUSEBUTTONDOWN and not taken:
                    pygame.event.set_grab(True)
                    pygame.mouse.set_visible(False)
                    pygame.mouse.get_rel()
                    taken = True
                elif key == pygame.K_n or button == pygame.CONTROLLER_BUTTON_Y:
                    somebody.change()
                elif key == pygame.K_o or button == pygame.CONTROLLER_BUTTON_START:
                    board.overlap = not board.overlap
                    recent.clear()
                elif key == pygame.K_f or button == pygame.CONTROLLER_BUTTON_X:
                    filter = list(FILTERS)[(list(FILTERS).index(filter) + 1) % len(FILTERS)]
                    view.filter(filter)
                    recent.clear()
                elif key == pygame.K_p or button == pygame.CONTROLLER_BUTTON_BACK:
                    print("--at " + " ".join(f"{part:.0f}" for part in somebody.eye) + f" --yaw {flyer.yaw:.0f} --pitch {flyer.pitch:.0f}" + " --fly" * somebody.flying, flush=True)
            now = board.input_at = time.perf_counter()
            seconds, then = min(now - then, 0.1), now
            keys, (across, down), sticks = pygame.key.get_pressed(), pygame.mouse.get_rel(), pad.held()
            held = lambda plus, minus: int(keys[plus]) - int(keys[minus])  # noqa: E731
            both = lambda key, stick: min(max(key + stick, -1), 1)  # noqa: E731
            if not taken:
                across = down = 0
            turn = flyer.TURN * seconds
            flyer.turn(-0.15 * across + turn * held(pygame.K_LEFT, pygame.K_RIGHT) + flyer.STICK[0] * seconds * sticks.left,
                       -0.15 * down + turn * held(pygame.K_UP, pygame.K_DOWN) + flyer.STICK[1] * seconds * sticks.up)
            somebody.move(seconds, both(held(pygame.K_w, pygame.K_s), sticks.forward), both(held(pygame.K_d, pygame.K_a), sticks.right),
                          both(held(pygame.K_SPACE, pygame.K_c), sticks.lift), keys[pygame.K_LSHIFT] or sticks.fast)
            view.seconds = now - begin
            try:
                rows = frames.draw(somebody.eye, flyer.yaw, flyer.pitch).values()
            except gl.FrameTooLarge as error:
                if not missing:
                    print(f"not drawn, at {' '.join(f'{part:.0f}' for part in somebody.eye)}, yaw {flyer.yaw:.0f}: {error}", flush=True)
                missing, rows = str(error), []
                time.sleep(REFRESH)
            else:
                missing = ""
            recent.extend(rows), every.extend(rows), by_filter[filter].extend(rows)
            turns += 1
            if recent and turns % 15 == 0:
                window.fill((16, 16, 24))
                sign(window, (big, font), limit(list(recent)[-30:], board.overlap, target), board.overlap, target)
                lines = [("in flight" if somebody.flying else "on foot") + " (N); " + ("overlapped" if board.overlap else "one at a time") + f" (O); {max(end - now, 0) / 60:.1f} min left",
                         f"textures: {filter} (F); gamepad: {(pad.name or 'none')[:25]}"]
                lines += ["NOT DRAWN, the picture stands still:", *missing.replace("a frame of ", "").split(", ")] if missing else table(recent)[:-4]
                for n, line in enumerate(lines):
                    window.blit(font.render(line, True, (220, 220, 220)), (12, (128 if n < 2 else 138) + 22 * n))
                pygame.display.flip()
        board.finish()
    finally:
        signal.signal(signal.SIGINT, before)
        pygame.quit()
    if not stop:
        print(f"{minutes:g} minutes are over")
    if every:
        print(f"{len(every)} frames; {left_out([row.left_out for row in every])}")
        print("\n".join(table(every)))
        for name, rows in by_filter.items():
            if rows:
                draws = [row.draw for row in rows]
                print(f"textures {name}: {len(rows)} frames, the board draws {np.median(draws):.1f} ms in the middle, {max(draws):.1f} at most")


def bench(view, board, count):
    """At each of `count` places eight frames, turning by a degree each. The first two are not counted: a player does not jump."""
    rng = np.random.default_rng(9)
    spots = places(view.level)
    chosen = [(spots[rng.integers(len(spots))], float(rng.integers(0, 360))) for _ in range(count)]
    begin = time.perf_counter()
    for board.overlap in (False, True):
        frames, rows, counted = Frames(view, board), {}, set()
        for eye, yaw in chosen:
            for turn in range(8):
                board.input_at = time.perf_counter()
                view.seconds = board.input_at - begin
                if turn >= 2:
                    counted.add(board.count)
                try:
                    rows |= frames.draw(eye, yaw + turn)
                except gl.FrameTooLarge as error:
                    print(f"not drawn, at {' '.join(f'{part:.0f}' for part in eye)}, yaw {yaw + turn:.0f}: {error}")
        board.finish()
        rows |= frames.finished()
        rows = [row for number, row in rows.items() if number in counted]
        frames = np.array([row.frame for row in rows])
        print(f"{'overlapped' if board.overlap else 'one at a time'}, {len(rows)} frames: {1000 / frames.mean():.1f} a second, "
              f"{(frames < 1500 * REFRESH).mean():.0%} of them one refresh of the screen after the one before; {left_out([row.left_out for row in rows])}")
        print("\n".join("  " + line for line in table(rows)))


def compare(view, board, eye, yaw, pitch, gamma, filter="game", seconds=0.0):
    """The same picture from the board and from the model. The board draws the moments before it too: what moves has then been moved there, more
    than once, and the model has it as it is at that time from the start."""
    for before in (4, 3, 2, 1, 0):
        view.seconds = max(seconds - 0.1 * before, 0)
        view.draw(eye, yaw, pitch)
    got = board.picture()
    model = ModelBoard()
    right = View(gl.GL(model), view.level, gamma, view.things)
    right.filter(filter)
    right.seconds = seconds
    right.draw(eye, yaw, pitch)
    differ = int((got != model.image).any(axis=2).sum())
    print(f"{differ} of {got.shape[0] * got.shape[1]} pixels DIFFER from the model's" if differ else "the model's picture, every pixel")
    return got, differ


def save(image, path):
    from PIL import Image
    Image.fromarray(image).save(path)
    print(f"the picture: {path}")


def main():
    parser = argparse.ArgumentParser(description="A level of Quake 2, drawn by the tile renderer.")
    add_link_options(parser)
    parser.set_defaults(link="ft245")
    parser.add_argument("pak", help="the game's pak0.pak")
    parser.add_argument("--map", default="demo1", help="which level (default demo1)")
    parser.add_argument("--at", type=float, nargs=3, metavar=("X", "Y", "Z"), help="where the eye is (default: where the player starts)")
    parser.add_argument("--yaw", type=float, help="the direction, in degrees to the left from the x axis")
    parser.add_argument("--pitch", type=float, default=0.0, help="degrees up")
    parser.add_argument("--gamma", type=float, default=GAMMA, help=f"brighter dark parts (default {GAMMA}; 1: as the level's files have it)")
    parser.add_argument("--filter", choices=FILTERS, default="game", help="how the textures are looked up, to begin with (default game)")
    parser.add_argument("--join", type=int, default=4, metavar="LIGHT", help="faces of one flat surface share corners, and so are fewer vertices, where their light maps "
                        "differ by no more than this, of 255 and before --gamma (default 4; 0: only where they are the same; 255: all; -1: none)")
    parser.add_argument("--still", action="store_true", help="nothing moves: no waves in the water, and lights and monsters as at the level's start")
    parser.add_argument("--skill", choices=SKILLS, default="medium", help="which monsters and things are there (default medium, as in the game; hard: more monsters)")
    parser.add_argument("--gun", action="store_true", help="the gun in the player's hand, and no crosshair: 145 vertices and 140 triangles more in each frame")
    parser.add_argument("--empty", action="store_true", help="no monsters, no things, no gun and no crosshair")
    parser.add_argument("--time", type=float, default=1.0, metavar="SECONDS", help="with --model or --compare: how long the level has been going on (default 1)")
    parser.add_argument("--overlap", action=argparse.BooleanOptionalAction, default=True, help="begin with the next frame made while this one is drawn: more frames a second (the default); "
                        "or one at a time: each is seen sooner")
    parser.add_argument("--fly", action="store_true", help="begin in flight, and not on foot")
    parser.add_argument("--target", type=float, default=1 / REFRESH, metavar="FPS", help=f"the frame rate that the window's sign is about (default {1 / REFRESH:.1f}, the screen's)")
    parser.add_argument("--minutes", type=float, default=5.0, help="walking ends by itself after so many, as others may wait for the board (default 5)")
    parser.add_argument("--compare", action="store_true", help="one picture, on the board and on the model")
    parser.add_argument("--bench", type=int, metavar="N", help="what frames take on the board at N places")
    parser.add_argument("--model", action="store_true", help="one picture, on the reference model: no board")
    parser.add_argument("--out", metavar="FILE", help="with --model or --compare: save the picture")
    parser.add_argument("--survey", action="store_true", help="draw nothing: say what frames from all over the level hold")
    args = parser.parse_args()

    pak = Pak(args.pak)
    if f"maps/{args.map}.bsp" not in pak:
        parser.error("levels there: " + " ".join(name[5:-4] for name in pak.names(r"maps/.*\.bsp")))
    level = (JoinedLevel if args.still else AnimatedLevel)(pak, args.map, args.join)
    things = None if args.empty else Things(pak, level, args.skill, gun=GUN if args.gun else None)
    eye, yaw = level.start()
    eye, yaw = args.at or eye, yaw if args.yaw is None else args.yaw

    def ready(board):
        started = time.perf_counter()
        view = View(gl.GL(board), level, args.gamma, things)
        print(f"{args.map}: {len(level.counts)} faces, {len(view.textures)} textures, {len(view.pages)} pages of light maps; "
              f"{(view.gl.next - gl.TEXTURES) / 1e6:.2f} million words of textures, there in {time.perf_counter() - started:.1f} s; {args.filter}")
        if things:
            print(f"{len(things.things)} monsters and things, {args.skill}, {len(things.skins)} skins"
                  + (": not known: " + ", ".join(f"{count} {name}" for name, count in things.unknown.items()) if things.unknown else ""))
        view.filter(args.filter)
        return view

    if args.survey:
        survey(ready(Unsent()), level)
        return 0
    if args.model:
        board = ModelBoard()
        view = ready(board)
        view.seconds = args.time
        stats, made = view.draw(eye, yaw, args.pitch)
        print(f"seen: {stats.polygons} polygons in {stats.calls} draw calls; in view {stats.drawn}, {stats.clipped} of them cut")
        if things:
            print("things: " + ", ".join(f"{count} {what}" for what, count in things.counts.items()) + f"; {view.models} drawn, {view.left_out} left out")
        print("the frame: " + ", ".join(f"{getattr(stats, name)} of {most} {name}" for name, most in gl.MAX.items()) + f"; {2 * stats.words / 1000:.1f} kB" + (f" in {stats.batches} batches" if stats.batches > 1 else ""))
        print(f"PC: {1000 * made:.1f} ms to choose, {1000 * stats.prepare:.1f} ms to make the frame")
        print("the model: " + ", ".join(f"{name} {value}" for name, value in board.counts.items()) + f"; drawn in {stats.send:.1f} s")
        if args.out:
            save(board.image, args.out)
        return 0

    with open_link(args) as link:
        if not frame_format(link):
            return 1
        board = LiveBoard(link, overlap=args.overlap)
        health = Health(link)
        view = ready(board)
        failed = False
        if args.compare:
            image, differ = compare(view, board, eye, yaw, args.pitch, args.gamma, args.filter, args.time)
            if args.out:
                save(image, args.out)
            failed = differ != 0
        elif args.bench:
            bench(view, board, args.bench)
        else:
            fly(view, board, Visit(view, eye, yaw, args.pitch, args.fly, inside_of(level)), args.minutes, args.filter, min(args.target, 1 / REFRESH))
        return 1 if health.wrong() or failed else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except HostLinkError as error:
        sys.exit(f"quake.py: {error}")
