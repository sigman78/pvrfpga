"""Reads the models of Quake 2 (.md2, version 8): monsters, things that lie about, the player's guns.

    model = Model(pak, "models/monsters/soldier/tris.md2")
    points = model.between(146, 147, 0.3)                # three tenths on the way from pose 146 to pose 147
    front = model.towards(points, eye)                   # its triangles that are turned to an eye
    points[model.corners[front]]

A model is a net of triangles over a set of points, and each pose has another place for every point. A corner of a triangle is a point and a
place in the skin, by numbers of their own: where the skin has a seam, one point has two places in it.

The format is as id Software published it with the game's source. The file has a direction for each point too, as a number in a table of 162 that is a part
of that source; it is not here, and not needed: the mean of the directions of the triangles about a point is the same but for the table's rounding.
None of the game's data is in this repository, and what is made from it does not belong here.
"""

import io
import struct

import numpy as np


class Model:
    """`corners`: a row of three points for each triangle; clockwise as seen from the front. `tex_coords`: their places in the skin, 0 to 1.
    `ids`: a number for each corner, the same for those that are one vertex. `skins`: the names of its pictures. `poses`: the names of its poses."""

    def __init__(self, pak, path):
        data = pak[path]
        magic, version = struct.unpack_from("<4si", data)
        if magic != b"IDP2" or version != 8:
            raise ValueError(f"{path} is not a model of Quake 2")
        width, height, _size, skins, points, places, triangles, _strips, poses, at_skins, at_places, at_triangles, at_poses = struct.unpack_from("<13i", data, 8)
        self.path = path
        self.skins = [data[at:at + 64].split(b"\0")[0].decode("latin1").lower() for at in range(at_skins, at_skins + 64 * skins, 64)]
        numbers = np.frombuffer(data, "<u2", 6 * triangles, at_triangles).reshape(-1, 2, 3).astype(int)
        texels = np.frombuffer(data, "<i2", 2 * places, at_places).reshape(-1, 2)
        self.corners = numbers[:, 0]
        self.tex_coords = ((texels + 0.5) / (width, height))[numbers[:, 1]]
        self.ids = np.unique(np.concatenate([numbers[:, 0].reshape(-1, 1), texels[numbers[:, 1].ravel()]], axis=1), axis=0, return_inverse=True)[1].reshape(-1, 3)
        self._poses = np.frombuffer(data, np.dtype([("scale", "<3f4"), ("move", "<3f4"), ("name", "S16"), ("points", "u1", (points, 4))]), poses, at_poses)
        self.poses = [name.decode("latin1") for name in self._poses["name"]]
        self._points, self._normals = {}, {}

    def points(self, number):
        """The points in one of the poses, as the file has them."""
        if number not in self._points:
            pose = self._poses[number]
            self._points[number] = pose["points"][:, :3] * pose["scale"].astype(float) + pose["move"]
        return self._points[number]

    def between(self, number, after, part):
        """The points on the way from a pose to another."""
        here = self.points(number)
        return here + part * (self.points(after) - here) if part else here

    def normals(self, number):
        """For each point in one of the poses the direction that the surface has there: the mean of its triangles'."""
        if number not in self._normals:
            a, b, c = np.moveaxis(self.points(number)[self.corners], 1, 0)
            out = np.zeros((len(self.points(number)), 3))
            for corner in self.corners.T:
                np.add.at(out, corner, unit(np.cross(c - a, b - a)))
            self._normals[number] = unit(out)
        return self._normals[number]

    def towards(self, points, eye):
        """The numbers of the triangles whose front an eye sees, with the points at these places."""
        a, b, c = np.moveaxis(points[self.corners], 1, 0)
        return np.flatnonzero((np.cross(c - a, b - a) * (eye - a)).sum(axis=1) > 0)


def unit(vectors):
    return vectors / np.maximum(np.linalg.norm(vectors, axis=1, keepdims=True), 1e-9)


def skin(pak, name):
    """A skin as an array of height x width x 3 bytes. One that is not in the file is a grey."""
    from PIL import Image
    if name not in pak:
        return np.full((64, 64, 3), 128, np.uint8)
    return np.asarray(Image.open(io.BytesIO(pak[name])).convert("RGB"))
