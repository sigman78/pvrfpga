"""What moves in a level of Quake 2 by itself: water that ripples, lights that flicker, lamps on timers.

    level = AnimatedLevel(pak, "demo1")                  # in place of joined.JoinedLevel
    level.water.tex_coords(seconds)                      # of its triangles' corners
    level.lights.at(seconds)[level.maps.styles]          # how bright the lights of each light map that changes are

Everything here depends on the time alone, in seconds since the level began: the same time gives the same picture, on the board and on the model. The
rules are those of the game, from its source as id Software published it (ref_gl/gl_warp.c, client/cl_fx.c, game/g_spawn.c, g_func.c, g_misc.c, g_utils.c).

Not here: what needs the game itself. Lamps that wait for a door, a button or a monster stay as they are at the level's start.
"""

import collections
import heapq
import math
import random
import struct

import numpy as np

from bsp import CLEAR, LUMPS, SURF_WARP, TEXINFO, flags
from joined import JoinedLevel

STEP = 0.1               # seconds: the game's own step, for timers and for patterns

# The light styles that go by a pattern: how bright, step after step, from a (dark) over m (as the light map has it) to z.
PATTERNS = {1: "mmnmmommommnonmmonqnmmo", 2: "abcdefghijklmnopqrstuvwxyzyxwvutsrqponmlkjihgfedcba", 3: "mmmmmaaaaammmmmaaaaaabcdefgabcdefg", 4: "mamamamamama",
            5: "jklmnopqrstuvwxyzyxwvutsrqponmlkj", 6: "nmonqnmomnmomomno", 7: "mmmaaaabcdefgmmmmaaaammmaamm", 8: "mmmaaammmaaammmabcdefaaaammmmabcdefmmmaaaa",
            9: "aaaaaaaazzzzzzzz", 10: "mmamammmmammamamaaamammma", 11: "abcdefghijklmnopqrrqponmlkjihgfedcba"}
SWITCHED = 32            # from this style on a light is switched, by its name
START_ON = START_OFF = 1  # flags, of a timer and of a light
NOT_MEDIUM = 0x200       # not there at the middle level of difficulty, which is the game's default


def number(thing, key, otherwise=0.0):
    return float(thing.get(key, otherwise))


class Lights:
    """How bright each of the 256 light styles is at a time. `changing`: those that are not always the same.

    Lamps are followed as the game does it: a timer that runs from the start fires its target every `wait` seconds, more or less
    `random`; relays pass that on, some a little later; a lamp that is fired goes on or off. Chance comes from `seed`."""

    def __init__(self, entities, seed=1):
        self.seed, self.named = seed, collections.defaultdict(list)
        for thing in entities:
            if "targetname" in thing:
                self.named[thing["targetname"]].append(thing)
        self.timers = [thing for thing in entities if thing.get("classname") == "func_timer" and flags(thing) & START_ON and not flags(thing) & NOT_MEDIUM]
        self.lamps = [thing for thing in entities if thing.get("classname") == "light" and "targetname" in thing and number(thing, "style") >= SWITCHED]
        reached = self._reached()
        self.changing = sorted(PATTERNS.keys() | {int(lamp["style"]) for lamp in self.lamps if id(lamp) in reached})
        self._begin()

    def _reached(self):
        """The things that the timers fire, sooner or later, by their id()."""
        reached, todo = {}, list(self.timers)
        while todo:
            for thing in self.named.get(todo.pop().get("target"), []):
                if id(thing) not in reached:
                    reached[id(thing)] = thing
                    if thing.get("classname") in ("trigger_relay", "func_timer"):
                        todo.append(thing)
        return reached

    def _begin(self):
        self.step, self.now, self.queue, self.queued, self.random = 0, 0.0, [], 0, random.Random(self.seed)
        self.on = {id(lamp): not flags(lamp) & START_OFF for lamp in self.lamps}
        self.running = {}                                              # of each timer that runs, by its id(), the number of its next tick
        self.brightness = np.ones(256)
        for lamp in self.lamps:
            self.brightness[int(lamp["style"])] = self.on[id(lamp)]
        for timer in self.timers:
            self._wind(timer, 1 + number(timer, "pausetime") + number(timer, "delay") + self._wait(timer))
        self._patterns()

    def at(self, seconds):
        """The brightness of the styles, 1 as the light maps have it. (An array that changes with the next call.)"""
        step = int(seconds / STEP + 1e-6)
        if step < self.step:
            self._begin()
        while self.queue and self.queue[0][0] <= step:
            due, turn, what, thing = heapq.heappop(self.queue)
            self.now = due * STEP
            what(thing, turn)
        if step > self.step:
            self.step = step
            self._patterns()
        return self.brightness

    def _patterns(self):
        for style, pattern in PATTERNS.items():
            self.brightness[style] = (ord(pattern[self.step % len(pattern)]) - ord("a")) / (ord("m") - ord("a"))

    def _later(self, seconds, what, thing):
        """Do that in the first step that is so much later. Returns its number."""
        self.queued += 1
        heapq.heappush(self.queue, (math.ceil((self.now + seconds) / STEP - 0.01), self.queued, what, thing))
        return self.queued

    def _wait(self, timer):
        wait, spread = number(timer, "wait") or 1.0, number(timer, "random")
        return wait + self.random.uniform(-1, 1) * (spread if spread < wait else wait - STEP)

    def _wind(self, timer, seconds):
        self.running[id(timer)] = self._later(seconds, self._tick, timer)

    def _tick(self, timer, turn):
        if self.running.get(id(timer)) == turn:                        # (else it was stopped meanwhile)
            self._wind(timer, self._wait(timer))
            self._fire(timer)

    def _fire(self, thing):
        if number(thing, "delay"):
            self._later(number(thing, "delay"), self._use_targets, thing)
        else:
            self._use_targets(thing)

    def _use_targets(self, thing, _turn=None):
        for target in self.named.get(thing.get("target"), []):
            kind = target.get("classname")
            if target is thing:
                continue
            if kind == "trigger_relay":
                self._fire(target)
            elif kind == "func_timer":
                if self.running.pop(id(target), None) is None:
                    self._wind(target, number(target, "delay"))
            elif id(target) in self.on:
                self.on[id(target)] = not self.on[id(target)]
                self.brightness[int(target["style"])] = self.on[id(target)]


# ---- water -------------------------------------------------------------------------
PIECE, EDGE = 64, 8      # water is cut into pieces along every 64th unit, but 8 at least from what is there
WAVE = 4.0               # texels: how far its texture is moved to and fro
TILE = 64                # texels of a water texture's side, whatever its size


def cut(polygon):
    """A convex polygon in pieces of PIECE x PIECE x PIECE, more or less, as the game's SubdividePolygon. A new corner is worked out from the whole edge that it is on,
    always from the same end: so it is the same in all pieces, and polygons, that meet there."""
    corners = [tuple(corner) for corner in polygon.tolist()]
    return [np.array(piece) for piece in _cut(corners, [tuple(sorted(edge)) for edge in zip(corners, corners[1:] + corners[:1])])]


def _cut(corners, edges):
    """`edges`: of each corner, the ends of the edge that the side from it to the next one is a part of."""
    for axis in range(3):
        low, high = (end(corner[axis] for corner in corners) for end in (min, max))
        at = float(PIECE * math.floor((low + high) / 2 / PIECE + 0.5))
        if high - at < EDGE or at - low < EDGE:
            continue
        # The corners of both halves, each with the edge behind it; None: the cut, which leads from where one leaves a half to where one comes back.
        halves, crossed = ([], []), []
        for corner, after, edge in zip(corners, corners[1:] + corners[:1], edges):
            here, there, new = corner[axis] - at, after[axis] - at, None
            if here * there < 0:
                start, end = edge
                part = (at - start[axis]) / (end[axis] - start[axis])
                new = tuple(at if way == axis else a + part * (b - a) for way, (a, b) in enumerate(zip(start, end)))
            if new or here == 0:
                crossed.append(new or corner)
            for half, sign in zip(halves, (1, -1)):
                leaves = there * sign < 0
                if here * sign >= 0:
                    half.append((corner, None if leaves and here == 0 else edge))
                if new:
                    half.append((new, None if leaves else edge))
        line = tuple(crossed)
        return [piece for half in halves for piece in _cut([corner for corner, _ in half], [edge or line for _, edge in half])]
    return [corners]


class Water:
    """The faces of a level that are water, as triangles: `points`, three corners for each. `faces`: which faces, `first` and `count`: the triangles of each."""

    def __init__(self, level, faces, across):
        """`across`: for each of `faces` the two directions in which its texture runs (the texinfo's s and t)."""
        self.faces, points, texels, counts, group = faces, [np.empty((0, 3))], [np.empty((0, 2))], [], []
        for face, ways in zip(faces.tolist(), across):
            pieces = cut(level.points[level.starts[face]:level.starts[face] + level.counts[face]])
            # About the middle of each piece: a wave shows only at corners.
            fans = [np.stack([np.tile(piece.mean(axis=0), (len(piece), 1)), piece, np.roll(piece, -1, axis=0)], axis=1).reshape(-1, 3) for piece in pieces]
            points += fans
            texels += [fan @ ways.T for fan in fans]
            counts.append(sum(len(fan) for fan in fans) // 3)
            group += [level.groups[face]] * 3 * counts[-1]
        self.points, self.texels, self.count = np.concatenate(points), np.concatenate(texels), np.array(counts, int)
        self.first = np.cumsum(self.count) - self.count
        # Whole textures to take away, so that a group's middle is near 0 (as JoinedLevel does): after the wave, which goes by the place in the level.
        self.shift = np.zeros_like(self.texels)
        for n in set(group):
            of = np.array(group) == n
            self.shift[of] = np.floor((self.texels[of].min(axis=0) + self.texels[of].max(axis=0)) / 2 / TILE + 0.5)

    def tex_coords(self, seconds):
        """Of all the corners, at this time."""
        return (self.texels + WAVE * np.sin(self.texels[:, ::-1] / 8 + seconds)) / TILE - self.shift


class AnimatedLevel(JoinedLevel):
    """`lights`, and `water`; see joined.JoinedLevel for `maps`, the light maps that the lights change."""

    def __init__(self, pak, name, tolerance=4, seed=1):
        self.seed = seed
        super().__init__(pak, name, tolerance)
        data = pak[f"maps/{name}.bsp"]
        at, size = struct.unpack_from("<2i", data, 8 + 8 * LUMPS.index("texinfo"))
        texinfo = np.frombuffer(data[at:at + size], TEXINFO)
        info = np.empty(len(self.counts), int)
        info[self.place_of] = self._texinfo
        faces = np.flatnonzero((texinfo["flags"][info] & SURF_WARP != 0) & (self.kind <= CLEAR))
        self.water = Water(self, faces, np.stack([texinfo["s"][info[faces], :3], texinfo["t"][info[faces], :3]], axis=1).astype(float))

    def _light_maps(self, faces, *more):
        self.lights = Lights(self.entities, self.seed)
        self.changing, self._texinfo = self.lights.changing, faces["texinfo"].astype(int)
        return super()._light_maps(faces, *more)
