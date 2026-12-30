"""What stands in a level of Quake 2: monsters, things to pick up, dead bodies, barrels; and the gun in the player's hand.

    things = Things(pak, level, skill="medium")          # level: a joined.JoinedLevel or animated.AnimatedLevel
    for n in things.choose(eye, planes):                 # those to draw, the nearest first
        things.mesh(n, eye, seconds)                     # its triangles that are turned to the eye

They stand as they do at the level's start, by the rules of the game's source as id Software published it (game/g_items.c, g_misc.c, g_monster.c, m_*.c,
client/cl_ents.c, ref_gl/gl_mesh.c, gl_light.c). Monsters go through the poses of standing, and things turn: by the time alone, so the same time gives the same picture.
Nobody walks, sees or shoots: that is the game itself, and it is not here. What waits for a trigger is not there yet.

Of the things that the game would draw, more than half are behind walls: the level's table says what can be seen from anywhere near by. So here lines go from
the eye to some points of each (docs/hist/2026-12-29-monsters-counted.md), and what none of them reaches is left out.
"""

import collections
import random

import numpy as np

from bsp import CONTENTS_SOLID, LIT, PAGE, flags, vector
from joined import LAYERS, NONE, light_of
from md2 import Model

SKILLS = {"easy": 0x100, "medium": 0x200, "hard": 0x400}         # the flag that says: not there
WAITS = 2                                                        # a monster's flag: it comes when it is called
POSES = 10.0                                                     # a second
TURNS = 100.0                                                    # degrees a second

MAN = (-16, -16, -24), (16, 16, 32)                              # the box that a monster or thing takes up, about its origin
SMALL = (-15, -15, -15), (15, 15, 15)
EYE = np.array([(-16, -16, -46), (16, 16, 10)], float)           # and the player, about the eye

Kind = collections.namedtuple("Kind", "path box poses skin falls turns glows", defaults=(range(1), 0, 0, False, False))
Kind.__doc__ = """`poses`: those that it goes through as it stands. `falls`: how far down it looks for a floor, 0: it stays where it is put. `turns`: about itself.
`glows`: its light goes up and down."""


def _monster(name, first, last, skin=0, box=MAN, falls=256):
    return Kind(f"models/monsters/{name}/tris.md2", box, range(first, last + 1), skin, falls)


def _item(path, turns=True):
    return Kind(f"models/{path}/tris.md2", SMALL, falls=128, turns=turns, glows=True)


KINDS = {
    "monster_soldier_light": _monster("soldier", 146, 175), "monster_soldier": _monster("soldier", 146, 175, 2), "monster_soldier_ss": _monster("soldier", 146, 175, 4),
    "monster_infantry": _monster("infantry", 50, 71), "monster_gunner": _monster("gunner", 0, 29), "monster_berserk": _monster("berserk", 0, 4),
    "monster_parasite": _monster("parasite", 83, 99, box=((-16, -16, -24), (16, 16, 24))), "monster_flyer": _monster("flyer", 13, 57, falls=0),
    "monster_tank": _monster("tank", 0, 29, box=((-32, -32, -16), (32, 32, 72))),
    "misc_deadsoldier": Kind("models/deadbods/dude/tris.md2", ((-16, -16, 0), (16, 16, 16))),
    "misc_explobox": Kind("models/objects/barrels/tris.md2", ((-16, -16, 0), (16, 16, 40)), falls=256),
    "misc_banner": Kind("models/objects/banner/tris.md2", ((-16, -16, -16), (16, 16, 16)), range(16)),
    "misc_satellite_dish": Kind("models/objects/satellite/tris.md2", ((-64, -64, 0), (64, 64, 128))),
    "misc_gib_head": Kind("models/objects/gibs/head/tris.md2", ((-8, -8, -8), (8, 8, 8))),
    "misc_teleporter": Kind("models/objects/dmspot/tris.md2", ((-32, -32, -24), (32, 32, -16)), skin=1),
    "misc_teleporter_dest": Kind("models/objects/dmspot/tris.md2", ((-32, -32, -24), (32, 32, -16))),
    "item_health": _item("items/healing/medium", False), "item_health_small": _item("items/healing/stimpack", False),
    "item_health_large": _item("items/healing/large", False), "item_health_mega": _item("items/mega_h", False),
    **{f"item_armor_{name}": _item(f"items/armor/{name}") for name in ("body", "combat", "jacket", "shard")},
    "item_power_screen": _item("items/armor/screen"), "item_power_shield": _item("items/armor/shield"),
    **{f"weapon_{name}": _item(f"weapons/{path}") for name, path in (
        ("shotgun", "g_shotg"), ("supershotgun", "g_shotg2"), ("machinegun", "g_machn"), ("chaingun", "g_chain"), ("grenadelauncher", "g_launch"),
        ("rocketlauncher", "g_rocket"), ("hyperblaster", "g_hyperb"), ("railgun", "g_rail"), ("bfg", "g_bfg"))},
    **{f"ammo_{name}": _item(f"items/ammo/{name}/medium", False) for name in ("shells", "bullets", "cells", "grenades", "rockets", "slugs")},
    **{f"item_{name}": _item(f"items/{path}") for name, path in (
        ("quad", "quaddama"), ("invulnerability", "invulner"), ("silencer", "silencer"), ("breather", "breather"), ("enviro", "enviro"),
        ("ancient_head", "c_head"), ("adrenaline", "adrenal"), ("bandolier", "band"), ("pack", "pack"))},
    **{f"key_{name}": _item(f"items/keys/{path}") for name, path in (
        ("data_cd", "data_cd"), ("power_cube", "power"), ("pyramid", "pyramid"), ("data_spinner", "spinner"), ("pass", "pass"), ("blue_key", "key"),
        ("red_key", "red_key"), ("airstrike_target", "target"))},
}
GUN = Kind("models/weapons/v_blast/tris.md2", None, range(9, 53))      # the blaster, as it waits
GUN_LEAST = 0.1                                                  # as much light falls on it at least
LIGHT_FROM = np.array([1, 0, 1]) / np.sqrt(2)                    # models are brighter towards there, wherever they stand

PROBES = 48                                                      # the points of a thing that lines go to

Thing = collections.namedtuple("Thing", "name kind model skin first origin yaw")
Thing.__doc__ = "`skin`: the picture's name. `first`: how many of the kind's poses it is ahead of the others."
Mesh = collections.namedtuple("Mesh", "points tex_coords colors ids")
Mesh.__doc__ = "Triangles: a row for each corner. `colors`: red, green, blue and alpha. `ids`: a number for each, the same for those that are one vertex."


class Rock:
    """How far a straight line goes until it is in rock (or outside the level). Doors and other things that can move do not stop it."""

    def __init__(self, level):
        planes = level.planes[level.nodes["plane"]]
        self.normals, self.dists, self.children = planes["normal"].astype(float), planes["dist"].astype(float), level.nodes["children"].astype(int)
        self.solid = level.leaves["contents"] & CONTENTS_SOLID != 0

    def open(self, starts, ends):
        """For each line whether it enters no rock on its way. It may begin in rock: a face that is cut off by the near plane hides nothing, and rock has no inside."""
        before = self.reach(starts, ends)
        out, inside = before == 1, np.flatnonzero(before == 0)
        if len(inside):
            starts, ends = starts[inside], ends[inside]
            leaves = self.reach(starts, ends, ~self.solid)
            starts = starts + np.minimum(leaves + 1e-4, 1)[:, None] * (ends - starts)
            out[inside] = (leaves < 1) & (self.reach(starts, ends) == 1)
        return out

    def reach(self, starts, ends, stops=None):
        """For each line the part of it that is before the first rock: 1 if there is none, 0 if it begins there. `stops`: the leaves that stop it, if not rock."""
        stops = self.solid if stops is None else stops
        ways = ends - starts
        best = np.ones(len(ways))
        # Pieces of lines: which line, in which node of the tree, from which part of it to which.
        line, node, begin, end = np.arange(len(ways)), np.zeros(len(ways), int), np.zeros(len(ways)), np.ones(len(ways))
        while len(line):
            leaf = node < 0
            hit = np.flatnonzero(leaf & stops[np.where(leaf, -1 - node, 0)] & (end - begin > 1e-7))
            np.minimum.at(best, line[hit], begin[hit])
            on = np.flatnonzero(~leaf & (begin < best[line]))
            line, node, begin, end = line[on], node[on], begin[on], end[on]
            normals = self.normals[node]
            at = (normals * starts[line]).sum(axis=1) - self.dists[node]
            along = (normals * ways[line]).sum(axis=1)
            behind, ends_behind = at + begin * along < 0, at + end * along < 0
            cut = np.flatnonzero(behind != ends_behind)                # these go on in both halves
            middle = np.clip(-at[cut] / along[cut], begin[cut], end[cut])
            halves = self.children[node]
            near = halves[np.arange(len(line)), behind.astype(int)]
            far = halves[cut, ends_behind[cut].astype(int)]
            first_end = end.copy()
            first_end[cut] = middle
            line, node, begin, end = np.append(line, line[cut]), np.append(near, far), np.append(begin, middle), np.append(first_end, end[cut])
        return best


class Things:
    """`things`: all of them. `skins`: the pictures they need, by name. `unknown`: what is in the level's list and not in KINDS, and how often. `gun`: None: no gun."""

    def __init__(self, pak, level, skill="medium", seed=1, gun=GUN):
        self.level, self.rock, self.things, self.unknown = level, Rock(level), [], collections.Counter()
        models, clusters = {}, []
        not_there = SKILLS[skill]
        self.gun, self.gun_model = gun, gun and Model(pak, gun.path)
        floors = self._parts(not_there)
        for thing in level.entities:
            name = thing.get("classname", "")
            if "origin" not in thing or not name.startswith(("monster_", "item_", "weapon_", "ammo_", "key_", "misc_")) or flags(thing) & not_there:
                continue
            kind = KINDS.get(name)
            if kind is None or kind.path not in pak:
                self.unknown[name] += 1
                continue
            if name.startswith("monster_") and flags(thing) & WAITS:
                continue
            if name == "misc_deadsoldier":                             # (its flags are its pose)
                kind = kind._replace(poses=[next((pose for pose in range(1, 6) if flags(thing) & 1 << pose), 0)])
            if kind.path not in models:
                models[kind.path] = Model(pak, kind.path)
            model, origin = models[kind.path], vector(thing["origin"])
            if kind.falls:
                origin = self._fall(origin, kind, floors)
            first = random.Random(f"{seed} {thing['origin']}").randrange(len(kind.poses))
            yaw = 0.0 if kind.turns else float(thing.get("angle") or 0)
            self.things.append(Thing(name, kind, model, model.skins[min(kind.skin, len(model.skins) - 1)], first, origin, yaw))
            low, high = np.array(kind.box, float) + origin
            clusters.append(level._clusters_in(low - 1, high + 1))
        self.skins = sorted({thing.skin for thing in self.things} | ({self.gun_model.skins[0]} if gun else set()))
        self.origins = np.array([thing.origin for thing in self.things]).reshape(-1, 3)
        self.boxes = np.array([thing.kind.box for thing in self.things], float).reshape(-1, 2, 3) + self.origins[:, None]
        self.yaws, self.turns = np.array([thing.yaw for thing in self.things]), np.array([thing.kind.turns for thing in self.things], bool)
        # A ball about each, wherever it turns and whichever pose it has; and where on it the lines go.
        self.middles, self.reaches, self.probes = np.zeros_like(self.origins), np.zeros(len(self.things)), np.zeros((len(self.things), PROBES, 3))
        about = {}
        for n, thing in enumerate(self.things):
            key = thing.kind.path, tuple(thing.kind.poses)
            if key not in about:
                points = np.concatenate([thing.model.points(pose) for pose in thing.kind.poses])
                middle = (0, 0, (points[:, 2].min() + points[:, 2].max()) / 2)
                about[key] = middle, np.linalg.norm(points - middle, axis=1).max()
            self.middles[n], self.reaches[n] = thing.origin + about[key][0], about[key][1]
            self.probes[n] = spread(thing.model.points(thing.kind.poses[thing.first]), thing.model.corners, PROBES)
        self._clusters, self._sent = clusters, {}
        self.maps = {}
        self.lows, self.highs = (np.array([edge(level.points[first:first + count, :2], axis=0) for first, count in zip(level.starts.tolist(), level.counts.tolist())])
                                 for edge in (np.min, np.max))
        lights = [self._light_at(origin) for origin in self.origins]
        self.layers = np.array([layers for layers, _ in lights]).reshape(-1, LAYERS, 3)
        self.styles = np.array([styles for _, styles in lights], int).reshape(-1, LAYERS - 1)
        self.glows = np.array([thing.kind.glows for thing in self.things], bool)
        self.steady = level.styles()
        self.counts = {}

    # -- where they are
    def _parts(self, not_there):
        """The boxes of the level's parts that can move or break and are there, as two arrays of corners: things stand on some of them."""
        boxes = [np.empty((2, 3))][:0]
        for thing in self.level.entities:
            name, model = thing.get("classname", ""), thing.get("model", "")
            hidden = name in ("func_wall", "func_explosive", "func_object") and flags(thing) & 1 and not (name == "func_wall" and flags(thing) & 4)
            if model.startswith("*") and not name.startswith("trigger_") and not flags(thing) & not_there and not hidden:
                part = self.level.models[int(model[1:])]
                boxes.append(np.array([part["mins"], part["maxs"]], float) + vector(thing.get("origin", "0 0 0")))
        return np.array(boxes).reshape(-1, 2, 3)

    def _fall(self, origin, kind, floors):
        """Where a thing comes to rest: on the highest of what is below its box."""
        (left, front, down), (right, back, _up) = kind.box
        feet = np.array([(x, y, down + 1.0) for x in (left + 1, 0, right - 1) for y in (front + 1, 0, back - 1)]) + origin
        parts = self.rock.reach(feet, feet - (0, 0, kind.falls))
        parts = parts[parts > 0]                                       # (a foot in the wall holds nothing up)
        floor = feet[0, 2] - kind.falls * parts.min(initial=1)
        low, high = np.array(kind.box, float) + origin
        under = (floors[:, 0, :2] < high[:2]).all(axis=1) & (floors[:, 1, :2] > low[:2]).all(axis=1) & (floors[:, 1, 2] <= feet[0, 2] + 1)
        floor = floors[under, 1, 2].max(initial=floor)
        if floor <= feet[0, 2] - kind.falls and kind.falls > 128:      # (a monster above nothing stays; a thing goes down as far as it looks)
            return origin
        return np.array([origin[0], origin[1], floor - down])

    # -- light
    def _face_below(self, place, depth=2048.0):
        """The lit face straight below a place, and where on it that is; None if there is none. The tree's planes from here down, and at each the faces in it."""
        level, down = self.level, np.array([0, 0, -1.0])
        todo = [(0, 0.0, depth)]
        while todo:
            node, begin, end = todo.pop()
            if isinstance(node, tuple):                                # on a plane: the faces of its node
                number, at = node[0], place + begin * down
                first = int(level.nodes["first"][number])
                faces = level.place_of[first:first + int(level.nodes["count"][number])]
                near = (self.lows[faces] <= at[:2] + 1).all(axis=1) & (self.highs[faces] >= at[:2] - 1).all(axis=1) & (level.kind[faces] == LIT)
                for face in faces[near].tolist():
                    if self._on(face, at):
                        return face, at
                continue
            if node < 0:
                continue
            plane, (front, back) = level.planes[level.nodes["plane"][node]], level.nodes["children"][node].tolist()
            height, falls = float(place @ plane["normal"] - plane["dist"]), float(plane["normal"][2])
            behind, ends_behind = height - begin * falls < 0, height - end * falls < 0
            if behind == ends_behind:
                todo.append((back if behind else front, begin, end))
                continue
            middle = min(max(height / falls, begin), end)
            todo += [(front if behind else back, middle, end), ((node,), middle, middle), (back if behind else front, begin, middle)]
        return None

    def _on(self, face, place):
        """Whether a place in a face's plane is on the face, or a tenth of a unit from it."""
        level = self.level
        ring = level.points[level.starts[face]:level.starts[face] + level.counts[face]]
        along = np.roll(ring, -1, axis=0) - ring
        sides = np.cross(along, place - ring) @ level.normals[face] / np.maximum(np.linalg.norm(along, axis=1), 1e-9)
        return bool((sides <= 0.1).all() or (sides >= -0.1).all())

    def _light_at(self, place):
        """The light that falls on what stands at a place, as the game has it: that of the floor below. In layers, as a light map that changes, and
        the styles that change them (joined.ChangingMaps)."""
        level = self.level
        found = self._face_below(np.asarray(place, float))
        if found is None:
            return np.zeros((LAYERS, 3)), np.full(LAYERS - 1, NONE)
        face, at = found
        if face not in self.maps:                                      # from a place to its texel in the page
            rows = slice(level.starts[face], level.starts[face] + level.counts[face])
            middle = level.points[rows].mean(axis=0)
            texels = level.light_coords[rows] * PAGE - 0.5
            self.maps[face] = middle, texels.mean(axis=0), np.linalg.lstsq(level.points[rows] - middle, texels - texels.mean(axis=0), rcond=None)[0]
        middle, texel, turned = self.maps[face]
        # As the game does it: the sample before the place in both directions, and no blend of four.
        column, row = np.clip(texel + (at - middle) @ turned + 0.01, 0, PAGE - 1).astype(int)
        number = int(level.map_of[face])
        if number < 0:
            return np.concatenate([[level.pages[level.page[face]][row, column]], np.zeros((LAYERS - 1, 3))]), np.full(LAYERS - 1, NONE)
        begin, end = level.maps.begins[number], level.maps.begins[number + 1]
        away = np.abs(level.maps.x[begin:end] - column) + np.abs(level.maps.y[begin:end] - row)
        return level.maps.layers[begin + np.argmin(away)].astype(float), level.maps.styles[number]

    def _brightness(self, styles, seconds):
        lights = getattr(self.level, "lights", None)
        return (lights.at(seconds) if lights else self.steady)[styles]

    # -- what to draw
    def _in_table(self, eye):
        """What the game sends to a player whose eye is here: all that touches a cluster that can be seen from one within 8 units."""
        clusters = self.level._clusters_in(eye - 8, eye + 8)
        key = () if clusters is None else tuple(clusters.tolist())
        if key not in self._sent:
            seen = np.any([np.zeros(self.level.clusters, bool)] + [self.level.clusters_seen(cluster) for cluster in key], axis=0)
            self._sent[key] = np.array([n for n, touched in enumerate(self._clusters) if touched is None or seen[touched].any()], int)
        return self._sent[key]

    def choose(self, eye, planes, seconds=0.0):
        """The numbers of the things to draw, the nearest first. `planes`: the picture's sides, the near one first, four numbers each: inside is where their
        products with x, y, z, 1 add up to 0 or more. `counts` says then how many there were after each step."""
        eye = np.asarray(eye, float)
        sent = self._in_table(eye)
        # What the player would stand in is not drawn: one can fly through it here, and would look out of it.
        sent = sent[~((self.boxes[sent, 0] < eye + EYE[1]) & (self.boxes[sent, 1] > eye + EYE[0])).all(axis=1)]
        away = self.middles[sent] @ planes[:, :3].T + planes[:, 3]
        there = sent[(away >= -self.reaches[sent, None] * np.linalg.norm(planes[:, :3], axis=1)).all(axis=1)]
        reached = there
        if len(there):
            turned = np.radians(self.yaws[there] + self.turns[there] * TURNS * seconds)
            cos, sin = np.cos(turned)[:, None], np.sin(turned)[:, None]
            x, y, z = np.moveaxis(self.probes[there], 2, 0)
            points = (np.stack([cos * x - sin * y, sin * x + cos * y, z], axis=2) + self.origins[there, None]).reshape(-1, 3)
            # The lines begin where the picture does, at the near plane: with the eye close to a corner it shows what is behind that.
            here, inside = eye @ planes[0, :3] + planes[0, 3], points @ planes[0, :3] + planes[0, 3]
            starts = eye + np.where(inside > 0, -here / np.maximum(inside - here, 1e-9), 1)[:, None] * (points - eye)
            reached = there[self.rock.open(starts, points).reshape(len(there), PROBES).any(axis=1)]
        self.counts = {"sent": len(sent), "in view": len(there), "reached": len(reached)}
        return reached[np.argsort(((self.middles[reached] - eye) ** 2).sum(axis=1), kind="stable")]

    def mesh(self, number, eye, seconds=0.0, power=1.0):
        """The triangles of a thing that are turned to the eye. `power`: each colour, 0 to 1, is raised to that."""
        thing = self.things[number]
        light = light_of(self.layers[number:number + 1], self._brightness(self.styles[number:number + 1], seconds))[0] / 255
        if self.glows[number]:
            light = np.maximum(light + 0.1 * np.sin(7 * seconds), 0.8 * light)
        turned = np.radians(thing.yaw + thing.kind.turns * TURNS * seconds)
        cos, sin = np.cos(turned), np.sin(turned)
        axes = np.array([(cos, sin, 0), (-sin, cos, 0), (0, 0, 1)])     # forward, left and up, in the level
        return self._mesh(thing.model, thing.kind.poses, thing.first + POSES * seconds, thing.origin, axes, light, eye, power)

    def gun_mesh(self, eye, axes, seconds=0.0, power=1.0):
        """The gun: its origin is the eye, and `axes` are the directions forward, left and up of the player's look."""
        layers, styles = self._light_at(eye)
        light = light_of(layers[None], self._brightness(styles[None], seconds))[0] / 255
        if light.max() <= GUN_LEAST:
            light = np.full(3, GUN_LEAST)
        return self._mesh(self.gun_model, self.gun.poses, POSES * seconds, np.asarray(eye, float), axes, light, eye, power)

    @staticmethod
    def _mesh(model, poses, at, origin, axes, light, eye, power):
        step = int(at)
        pose, after = poses[step % len(poses)], poses[(step + 1) % len(poses)]
        points = model.between(pose, after, at - step if after != pose else 0)
        front = model.towards(points, axes @ (np.asarray(eye, float) - origin))
        # As bright as the surface is turned to the light, or away from it: 0.7 to 2 times.
        turned = model.normals(pose) @ (axes @ LIGHT_FROM)
        colors = np.ones((len(points), 4))
        colors[:, :3] = np.minimum(np.where(turned < 0, 1 + 0.3 * turned, 1 + turned)[:, None] * light, 1) ** power
        corners = model.corners[front].ravel()
        return Mesh((points @ axes + origin)[corners], model.tex_coords[front].reshape(-1, 2), colors[corners], model.ids[front].ravel())


def spread(points, corners, count):
    """`count` places on a surface, as far from each other as they can be: of the points, and of the middles of the triangles and of their sides, always the
    one that is the farthest from those that are taken. (A box has eight points, and may show the middle of a side where all eight are hidden.)"""
    a, b, c = np.moveaxis(points[corners], 1, 0)
    places = np.concatenate([points, (a + b) / 2, (b + c) / 2, (c + a) / 2, (a + b + c) / 3])
    away, taken = np.full(len(places), np.inf), [int(np.argmax(((places - places.mean(axis=0)) ** 2).sum(axis=1)))]
    while len(taken) < count:
        away = np.minimum(away, ((places - places[taken[-1]]) ** 2).sum(axis=1))
        taken.append(int(np.argmax(away)))
    return places[taken]
