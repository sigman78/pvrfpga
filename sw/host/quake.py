"""A level of Quake 2 drawn by the tile renderer, through sw/host/gl.py.

    python sw/host/quake.py PAK --out build/view.png                          # where the player starts
    python sw/host/quake.py PAK --at 128 -320 60 --yaw 90 --out build/view.png
    python sw/host/quake.py PAK --survey                                      # what frames all over the level take

PAK is the game's pak0.pak: the free demo's will do. It is not in this
repository, and neither may be a picture made of it: its licence does not allow that.

The level's reader (bsp.py) and View here are the sibling's: vgafpga f4b7eb2, sw/host/bsp.py and walk.py.

So far it draws on the reference model, a picture at a time.
"""

import argparse
import sys
import time

import numpy as np

import gl
from bsp import CLEAR, PLAIN, SKY, Level, Pak
from refmodel import ModelBoard

NEAR = 4.0
GAMMA = 1.7            # the game is dark, and was made for monitors set brighter
FAR_AWAY = 1e6         # the sky: so far that its depth is the farthest there is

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


class View:
    """A level in the board's memory, and how it is drawn."""

    def __init__(self, context, level, gamma=1.0):
        """`gamma`: every colour c of the picture, 0 to 1, is c ** (1 / gamma): above 1 the dark parts are
        brighter. It is done to the textures and light maps, whose products the colours are, so it costs nothing
        later; the light maps make up for the doubling (tex_env) not being raised to that power."""
        self.gl, self.level = context, level

        def bright(picture, scale=1.0):
            return (picture / 255.0) ** (1 / gamma) * scale

        used = set(level.texture[level.kind <= CLEAR].tolist())
        self.textures = {n: context.tex_image_2d(bright(level.picture(level.texture_names[n]))) for n in sorted(used)}
        self.sky = {side: context.tex_image_2d(bright(picture), mipmap=False, clamp=True) for side, picture in (level.sky() or {}).items()}
        self.pages = [context.tex_image_2d(bright(page, 2 ** (1 / gamma) / 2), mipmap=False, second=True) for page in level.pages]
        self.projection = gl.perspective(90, gl.WIDTH / gl.HEIGHT, NEAR)

    def faces(self, eye):
        """The faces to draw: those that may be seen from here and are turned to the eye, as Level sorted them."""
        level = self.level
        faces = level.visible(*level.eye_clusters(eye))
        return faces[level.normals[faces] @ eye > level.dists[faces]]

    def draw(self, eye, yaw, pitch=0.0):
        """Draw the level as seen from `eye`. Returns the Stats, and the seconds that it took to choose the faces and make the draw calls."""
        started = time.perf_counter()
        gl, level = self.gl, self.level
        eye = np.asarray(eye, float)
        gl.load_matrix("projection", self.projection)
        gl.load_matrix("modelview", view_matrix(eye, yaw, pitch))
        gl.clear()
        faces = self.faces(eye)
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
        clear = faces[kinds == CLEAR]
        if len(clear):
            away = ((level.middles[clear] - eye) ** 2).sum(axis=1)
            gl.enable("blend")
            gl.blend_func("src_alpha", "one_minus_src_alpha")
            gl.depth_mask(False)
            gl.depth_func("less")
            self._draw(clear[np.argsort(-away, kind="stable")])
        made = time.perf_counter() - started
        return gl.flush(), made

    def _draw(self, faces):
        """Draw these faces in this order: a draw call for each run of them with the same textures."""
        if not len(faces):
            return
        gl, level = self.gl, self.level
        counts = level.counts[faces]
        begins = np.cumsum(counts) - counts
        rows = np.repeat(level.starts[faces] - begins, counts) + np.arange(int(counts.sum()))
        points, tex_coords, light_coords = level.points[rows], level.tex_coords[rows], level.light_coords[rows]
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

    def mem_write(self, addr, words):
        pass

    def draw_frame(self, words, background=0):
        pass


def places(level):
    """Where things and monsters stand in the level: places a player can be, more or less. The eye is 46 above the floor, they are 24."""
    out = []
    for thing in level.entities:
        if thing.get("classname", "").startswith(("monster_", "item_", "weapon_", "ammo_", "info_player")) and "origin" in thing:
            at = np.array([float(part) for part in thing["origin"].split()]) + (0, 0, 22)
            if level.cluster(at) >= 0:
                out.append(at)
    return out


def survey(view, level):
    """Four directions from each of those places: what the frames hold."""
    names = ("triangles", "vertices", "materials", "entries", "words")
    rows, beyond = [], 0
    for eye in places(level):
        for yaw in (0, 90, 180, 270):
            try:
                stats, made = view.draw(eye, yaw)
            except gl.FrameTooLarge as error:
                print(f"at {' '.join(f'{part:.0f}' for part in eye)}, yaw {yaw}: {error}")
                view.gl.calls, beyond = [], beyond + 1
                continue
            rows.append([getattr(stats, name) for name in names] + [2 * stats.words / 1000, 1000 * (made + stats.prepare)])
    print(f"{len(rows) + beyond} views, {beyond} of them beyond a frame's limits")
    print(f"{'':12}{'median':>9}{'95%':>9}{'most':>9}{'limit':>9}")
    for name, column in zip(names + ("kB", "PC, ms"), np.array(rows).T):
        digits = 1 if name in ("kB", "PC, ms") else 0
        print(f"{name:12}" + "".join(f"{value:9.{digits}f}" for value in (*np.percentile(column, (50, 95)), column.max())) + f"{gl.MAX.get(name, ''):>9}")


def main():
    parser = argparse.ArgumentParser(description="A level of Quake 2, drawn by the tile renderer.")
    parser.add_argument("pak", help="the game's pak0.pak")
    parser.add_argument("--map", default="demo1", help="which level (default demo1)")
    parser.add_argument("--at", type=float, nargs=3, metavar=("X", "Y", "Z"), help="where the eye is (default: where the player starts)")
    parser.add_argument("--yaw", type=float, help="the direction, in degrees to the left from the x axis")
    parser.add_argument("--pitch", type=float, default=0.0, help="degrees up")
    parser.add_argument("--gamma", type=float, default=GAMMA, help=f"brighter dark parts (default {GAMMA}; 1: as the level's files have it)")
    parser.add_argument("--out", metavar="FILE", help="save the picture")
    parser.add_argument("--survey", action="store_true", help="draw nothing: say what frames from all over the level hold")
    args = parser.parse_args()

    pak = Pak(args.pak)
    if f"maps/{args.map}.bsp" not in pak:
        parser.error("levels there: " + " ".join(name[5:-4] for name in pak.names(r"maps/.*\.bsp")))
    started = time.perf_counter()
    level = Level(pak, args.map)
    read = time.perf_counter()
    board = Unsent() if args.survey else ModelBoard()
    context = gl.GL(board)
    view = View(context, level, args.gamma)
    print(f"{args.map}: {len(level.counts)} faces, {len(view.textures)} textures, {len(view.pages)} pages of light maps; read in {read - started:.1f} s, "
          f"made ready in {time.perf_counter() - read:.1f} s, {(context.next - gl.TEXTURES) / 1e6:.2f} million words of textures")
    if args.survey:
        survey(view, level)
        return 0

    eye, yaw = level.start()
    stats, made = view.draw(args.at or eye, yaw if args.yaw is None else args.yaw, args.pitch)
    print(f"seen: {stats.polygons} polygons in {stats.calls} draw calls; in view {stats.drawn}, {stats.clipped} of them cut")
    print("the frame: " + ", ".join(f"{getattr(stats, name)} of {most} {name}" for name, most in gl.MAX.items()) + f"; {2 * stats.words / 1000:.1f} kB")
    print(f"PC: {1000 * made:.1f} ms to choose, {1000 * stats.prepare:.1f} ms to make the frame")
    print("the model: " + ", ".join(f"{name} {value}" for name, value in board.counts.items()) + f"; drawn in {stats.send:.1f} s")
    if args.out:
        from PIL import Image
        Image.fromarray(board.image).save(args.out)
        print(f"the picture: {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
