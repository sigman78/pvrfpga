"""Tests for sw/host/gl.py: what its draw calls look like, drawn by the reference model.

The model says for every frame whether the tiles' lists are right (refmodel.py),
and it draws what the words say. What it cannot say is whether they say what the
program meant. So the pictures here are held to what they should show, worked out in
another way: rays through a room, colours by OpenGL's formulas, texels counted off.
"""

import sys
from pathlib import Path

import numpy as np
import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "sw" / "host"))

import gl as opengl  # noqa: E402
from conftest import model_sources  # noqa: E402
from gl import GL, HEIGHT, WIDTH, FrameTooLarge, Missing, perspective  # noqa: E402
from refmodel import PVR_REF, ModelBoard  # noqa: E402

SQUARE = np.array([(-1, 1), (1, 1), (1, -1), (-1, -1)], float)      # the whole picture, from its upper left corner on
SQUARE_ST = np.array([(0, 0), (1, 0), (1, 1), (0, 1)], float)


@pytest.fixture(scope="module", autouse=True)
def _the_model_is_built():
    if not PVR_REF.exists() or PVR_REF.stat().st_mtime < max(path.stat().st_mtime for path in model_sources()):
        pytest.fail("build/ref/pvr_ref is not there or older than its sources: make ref")


@pytest.fixture
def gl():
    context = GL(ModelBoard())
    context.dither = False
    context.enable("depth_test")
    return context


def flat(z, left=-1.0, right=1.0, top=1.0, bottom=-1.0):
    """A rectangle at a depth of -1 to 1, in the picture's own coordinates (with the matrices as they are at first)."""
    return np.array([(left, top, z), (right, top, z), (right, bottom, z), (left, bottom, z)], float)


def draw(gl, points, st=None, st2=None, colors=None):
    gl.multi_draw_arrays([len(points)], points, st, st2, colors)


def picture(gl):
    gl.flush()
    return gl.board.image.astype(int)


def as565(values):
    """0 to 255 as a colour of the framebuffer looks when it is widened to 8 bits again."""
    r, g, b = (np.asarray(values)[..., k].astype(int) for k in range(3))
    r, g, b = r >> 3, g >> 2, b >> 3
    return np.stack([r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2], axis=-1)


def noise(rng, width, height):
    """Colours that 16 bits hold exactly, so that what goes in is what comes out."""
    return as565(rng.integers(0, 256, (height, width, 3))).astype(np.uint8)


# ---- textures ----------------------------------------------------------------------
@pytest.mark.parametrize("size", [(64, 64), (64, 16), (8, 128), (256, 256), (1, 4), (256, 1)])
def test_every_texel_is_where_it_should_be(gl, size):
    width, height = size
    texels = noise(np.random.default_rng(1), width, height)
    image = gl.tex_image_2d(texels, mipmap=False)
    gl.bind_texture(0, image)
    # The texture again and again over the picture, a pixel for a texel.
    draw(gl, flat(0), SQUARE_ST * (WIDTH / width, HEIGHT / height))
    want = np.tile(texels, (HEIGHT // height + 1, WIDTH // width + 1, 1))[:HEIGHT, :WIDTH]
    assert np.array_equal(picture(gl), want)


@pytest.mark.parametrize("size", [(256, 256), (256, 64), (32, 256)])
@pytest.mark.parametrize("level", [1, 2, 3])
def test_a_smaller_picture_shows_the_mip_level_for_it(gl, size, level):
    width, height = size
    # Smooth across and down, and a fine pattern that is grey from level 1 on.
    v, u = np.mgrid[:height, :width]
    texels = np.stack([u * 255 / width, v * 255 / height, (u + v) % 2 * 255], axis=-1)
    gl.bind_texture(0, gl.tex_image_2d(texels / 255, clamp=True))
    w, h = width >> level, height >> level
    draw(gl, flat(0, -1, -1 + 2 * w / WIDTH, 1, 1 - 2 * h / HEIGHT), SQUARE_ST)
    got = picture(gl)[:h, :w]
    step = 1 << level
    want = texels.reshape(h, step, w, step, 3).mean(axis=(1, 3))
    assert np.abs(got[1:-1, 1:-1] - want[1:-1, 1:-1])[..., :2].max() <= 12
    assert np.abs(got[1:-1, 1:-1, 2] - 127.5).max() <= 8


@pytest.mark.parametrize("bias, above", [(0, 0.41), (-7, -0.02)])
def test_between_two_levels_it_is_a_blend_of_both(gl, bias, above):
    """Each level a green of its own: the size says which one is seen, and between two sizes there is something between.
    The board's level is 0.41 above the logarithm (indexed.cpp, MIP_CONSTANT); a bias of -7 gives OpenGL's."""
    gl.lod_bias = bias
    image = gl.tex_image_2d(np.zeros((64, 64, 3)))
    at = image.base
    for level in range(7):
        texels = (64 >> level) ** 2
        gl.board.mem_write(at, [10 * level << 5] * texels)
        at += texels
    gl.bind_texture(0, image)
    seen = []
    sizes = np.array([1.5, 2, 2.4, 2.83, 3.4, 4, 5, 8, 12])
    for smaller in sizes:
        draw(gl, flat(0), SQUARE_ST * (WIDTH / 64 * smaller, HEIGHT / 64 * smaller))
        seen.append((middle(picture(gl))[1] >> 2) / 10)
    off = np.array(seen) - np.log2(sizes) - above
    assert np.abs(off).max() < 0.16 and abs(off.mean()) < 0.1


def level_seen(gl, sizes):
    """The MIP level at each of these texels a pixel, by textures whose levels have a green each."""
    image = gl.tex_image_2d(np.zeros((64, 64, 3)))
    at = image.base
    for level in range(7):
        texels = (64 >> level) ** 2
        gl.board.mem_write(at, [10 * level << 5] * texels)
        at += texels
    gl.bind_texture(0, image)
    seen = []
    for smaller in sizes:
        draw(gl, flat(0), SQUARE_ST * (WIDTH / 64 * smaller, HEIGHT / 64 * smaller))
        seen.append((middle(picture(gl))[1] >> 2) / 10)
    return np.array(seen)


@pytest.mark.parametrize("mode", ["linear_mipmap_nearest", "nearest_mipmap_nearest"])
def test_the_nearest_level_is_opengls(gl, mode):
    gl.texture_mode = mode
    sizes = 2.0 ** np.array([-1, 0, 0.35, 0.65, 1, 1.35, 1.65, 2, 3.35, 3.65])
    assert level_seen(gl, sizes).tolist() == [0, 0, 0, 1, 1, 1, 2, 2, 3, 4]


@pytest.mark.parametrize("bias", [0, -7, 32])
def test_without_mipmapping_it_is_the_full_texture_whatever_the_bias(gl, bias):
    gl.texture_mode, gl.lod_bias = "linear", bias
    assert level_seen(gl, [0.5, 1, 3, 9]).tolist() == [0] * 4


@pytest.mark.parametrize("mode, step", [("linear_mipmap_linear", False), ("linear_mipmap_nearest", False), ("linear", False),
                                        ("nearest_mipmap_linear", True), ("nearest_mipmap_nearest", True)])
def test_texels_are_squares_only_with_nearest(gl, mode, step):
    """And never those of a texture without MIP levels, as light maps are."""
    gl.texture_mode = mode
    for mipmap in (True, False):
        gl.bind_texture(0, gl.tex_image_2d(np.array([[[0.0] * 3, [1.0] * 3]]), mipmap=mipmap, clamp=True))
        draw(gl, flat(0), SQUARE_ST)
        between = np.count_nonzero(np.isin(picture(gl)[HEIGHT // 2, :, 1], (0, 255), invert=True))
        assert (between == 0) == (step and mipmap)


@pytest.mark.parametrize("mipmap", [False, True])
def test_a_larger_picture_has_no_steps(gl, mipmap):
    gl.bind_texture(0, gl.tex_image_2d(np.array([[[0.0] * 3, [1.0] * 3]]), mipmap=mipmap, clamp=True))
    draw(gl, flat(0), SQUARE_ST)
    row = picture(gl)[HEIGHT // 2, :, 1]
    want = np.clip((np.arange(WIDTH) + 0.5) / WIDTH * 2 - 0.5, 0, 1) * 255
    assert np.abs(row - want).max() <= 18           # (the board blends in sixteenths)


def test_textures_do_not_lie_on_each_other(gl):
    rng = np.random.default_rng(2)
    pictures = [noise(rng, *size) for size in ((16, 16), (1, 1), (32, 8), (128, 128), (4, 4))]
    images = [gl.tex_image_2d(texels, mipmap=True) for texels in pictures]
    assert all(image.base % 64 == 0 for image in images)
    for n, (texels, image) in enumerate(zip(pictures, images)):
        gl.bind_texture(0, image._replace(mipmap=False))
        draw(gl, flat(0, -1 + n * 0.4, -1 + n * 0.4 + 2 * image.width / WIDTH, 1, 1 - 2 * image.height / HEIGHT), SQUARE_ST)
    got = picture(gl)
    for n, texels in enumerate(pictures):
        at = round(n * 0.2 * WIDTH)
        assert np.array_equal(got[:texels.shape[0], at:at + texels.shape[1]], texels)


def written(gl, monkeypatch):
    """What is written to the board from here on: (address, words) of each."""
    out, write = [], gl.board.mem_write
    monkeypatch.setattr(gl.board, "mem_write", lambda addr, words: (out.append((addr, len(words))), write(addr, words)))
    return out


@pytest.mark.parametrize("size", [(64, 64), (128, 32), (16, 64)])
def test_a_part_of_a_texture_anew(gl, size):
    """Parts of any size at any place: then the memory is that of the whole picture, and what is drawn too."""
    rng, texels = np.random.default_rng(5), noise(np.random.default_rng(4), *size)
    before = gl.tex_image_2d(noise(rng, 32, 32), mipmap=False)
    image = gl.tex_image_2d(texels, mipmap=False)
    after = gl.tex_image_2d(noise(rng, 32, 32), mipmap=False)
    others = gl.board.memory[before.base:before.base + 1024].copy(), gl.board.memory[after.base:after.base + 1024].copy()
    for n in range(40):
        width, height = (int(rng.integers(1, side + 1)) for side in size)
        x, y = int(rng.integers(0, size[0] - width + 1)), int(rng.integers(0, size[1] - height + 1))
        part = noise(rng, width, height)
        texels[y:y + height, x:x + width] = part
        gl.tex_sub_image_2d(image, x, y, part if n % 2 else part / 255.0)
        assert np.array_equal(gl.board.memory[image.base:image.base + size[0] * size[1]], opengl.image_words(texels / 255.0, False))
    assert np.array_equal(others[0], gl.board.memory[before.base:before.base + 1024]) and np.array_equal(others[1], gl.board.memory[after.base:after.base + 1024])
    gl.bind_texture(0, image)
    draw(gl, flat(0, -1, -1 + 2 * size[0] / WIDTH, 1, 1 - 2 * size[1] / HEIGHT), SQUARE_ST)
    assert np.array_equal(picture(gl)[:size[1], :size[0]], texels)


def test_only_what_changed_is_sent(gl, monkeypatch):
    texels = noise(np.random.default_rng(6), 256, 256)
    image = gl.tex_image_2d(texels, mipmap=False)
    out = written(gl, monkeypatch)
    gl.tex_sub_image_2d(image, 0, 0, texels)
    assert not out
    place = opengl.place_of(256, 256)
    for apart, writes in ((1, 1), (opengl.GAP + 1, 1), (opengl.GAP + 2, 2)):       # two texels, so far apart in the memory
        for at in (0, apart):
            texels[place == at] ^= 0x80
        gl.tex_sub_image_2d(image, 0, 0, texels)
        assert len(out) == writes and out[0][0] == image.base and sum(count for _, count in out) == (apart + 1 if writes == 1 else 2)
        assert gl.texels == sum(count for _, count in out)
        draw(gl, flat(0))
        assert gl.flush().texels == sum(count for _, count in out) and gl.texels == 0
        del out[:]
    draw(gl, flat(0))
    assert gl.flush().texels == 0


def test_a_part_of_a_texture_only_where_it_can_be(gl):
    rng = np.random.default_rng(7)
    plain, other = (gl.tex_image_2d(noise(rng, 32, 16), mipmap=False) for _ in range(2))
    part = noise(rng, 8, 8)
    for image in (gl.tex_image_2d(noise(rng, 32, 32)), gl.tex_image_2d(noise(rng, 33, 16), mipmap=False)):
        with pytest.raises(Missing):
            gl.tex_sub_image_2d(image, 0, 0, part)
    for x, y in ((-1, 0), (0, -1), (25, 0), (0, 9)):
        with pytest.raises(ValueError, match="beyond"):
            gl.tex_sub_image_2d(plain, x, y, part)
    gl.tex_sub_image_2d(plain, 24, 8, part)
    for unit in (0, 1):                                               # after a draw call with it: that one would show it too
        gl.bind_texture(0, other)
        gl.bind_texture(unit, plain)
        draw(gl, flat(0), SQUARE_ST, SQUARE_ST)
        with pytest.raises(Missing):
            gl.tex_sub_image_2d(plain, 0, 0, part)
        gl.tex_sub_image_2d(gl.tex_image_2d(noise(rng, 32, 16), mipmap=False), 0, 0, part)
        gl.flush()
        gl.bind_texture(1, None)
        gl.tex_sub_image_2d(plain, 0, 0, part)


def words_drawn(gl, *what):
    draw(gl, *what)
    (batch,), _stats = gl.frame(gl.calls)
    gl.calls = []
    return batch.words


def test_a_texture_out_of_range_is_moved_by_whole_ones(gl):
    gl.bind_texture(0, gl.tex_image_2d(noise(np.random.default_rng(3), 64, 32)))
    near, far, farther = (words_drawn(gl, flat(0), SQUARE_ST * 4 + shift) for shift in ((-2, -2), (1000, -3000), (-70, 71)))
    assert np.array_equal(near, far) and np.array_equal(near, farther)


@pytest.mark.parametrize("texels", [512, 1792])
def test_a_texture_in_range_stays_where_it_is_and_is_the_same(gl, texels):
    """A corner has to have the same coordinates in all polygons that meet there. What it costs is the rounding of a coordinate: a sixteenth of a texel."""
    ramp = np.zeros((64, 64, 3))
    ramp[..., 1] = (32 - np.abs(np.arange(64) - 31.5)) / 32
    gl.bind_texture(0, gl.tex_image_2d(ramp, mipmap=False))
    shift = np.array([texels / 64, -texels / 64])
    assert not np.array_equal(words_drawn(gl, flat(0), SQUARE_ST * 2 - 1), words_drawn(gl, flat(0), SQUARE_ST * 2 - 1 + shift))
    pictures = []
    for moved in (0, shift):
        draw(gl, flat(0), SQUARE_ST * 2 - 1 + moved)
        pictures.append(picture(gl))
    assert np.abs(pictures[0] - pictures[1]).max() <= 5                 # (one step of green)


# ---- vertices that are one ----------------------------------------------------------
def fan(gl, squares, st=0.0, colors=None):
    """A row of squares that meet, each a polygon with corners of its own."""
    x = np.linspace(-0.9, 0.9, squares + 1)
    points = np.concatenate([flat(0, left, right, 0.5, -0.5) for left, right in zip(x, x[1:])])
    gl.multi_draw_arrays([4] * squares, points, points[:, :2] + st, None, colors)
    return gl.frame(gl.calls)


def test_polygons_that_meet_share_vertices(gl):
    gl.bind_texture(0, gl.tex_image_2d(noise(np.random.default_rng(3), 64, 64)))
    _words, stats = fan(gl, 7)
    assert (stats.vertices, stats.triangles) == (16, 14)


@pytest.mark.parametrize("what", ["coordinates", "colours"])
def test_vertices_that_differ_in_anything_stay_apart(gl, what):
    gl.bind_texture(0, gl.tex_image_2d(noise(np.random.default_rng(3), 64, 64)))
    own = np.repeat(np.arange(7), 4)[:, None]
    _words, stats = fan(gl, 7, own * 0.01) if what == "coordinates" else fan(gl, 7, colors=np.hstack([own / 7, own * 0, own * 0, own * 0 + 1]))
    assert stats.vertices == 28


def test_sharing_changes_no_pixel(gl, monkeypatch):
    rng = np.random.default_rng(4)
    gl.bind_texture(0, gl.tex_image_2d(noise(rng, 64, 64)))
    gl.load_matrix("projection", perspective(90, WIDTH / HEIGHT, 4))
    corners = np.stack(np.meshgrid(np.linspace(-60, 60, 13), np.linspace(-45, 45, 10)), axis=-1)
    corners = np.dstack([corners, -40 + 25 * rng.random(corners.shape[:2])])
    squares = np.stack([corners[:-1, :-1], corners[:-1, 1:], corners[1:, 1:], corners[1:, :-1]], axis=2).reshape(-1, 3)
    pictures, vertices = [], []
    for shared in (True, False):
        if not shared:
            monkeypatch.setattr(opengl, "same_rows", lambda rows: (np.arange(len(rows)), np.arange(len(rows))))
        gl.multi_draw_arrays([3] * (len(squares) // 2), squares.reshape(-1, 4, 3)[:, [0, 1, 2, 0, 2, 3]].reshape(-1, 3), squares.reshape(-1, 4, 3)[:, [0, 1, 2, 0, 2, 3]].reshape(-1, 3)[:, :2] / 9)
        vertices.append(gl.flush().vertices)
        pictures.append(gl.board.image.copy())
    assert np.array_equal(*pictures) and vertices[0] < vertices[1] / 3


@pytest.mark.parametrize("columns", [9, 12])
@pytest.mark.parametrize("mixed", [True, False])
def test_the_same_rows_are_found(monkeypatch, columns, mixed):
    """Also when the number that they are sorted by is the same for rows that differ."""
    rng = np.random.default_rng(5)
    kinds = rng.integers(0, 1 << 16, (40, columns)).astype("<u2")
    kinds[1::2] = kinds[::2]                                            # every second differs from the one before it in one bit
    kinds[np.arange(1, 40, 2), rng.integers(0, columns, 20)] ^= 1 << rng.integers(0, 16, 20).astype("<u2")
    of = rng.integers(0, 40, 300)
    if not mixed:
        unique = np.unique
        monkeypatch.setattr(np, "unique", lambda values, *more, **others: unique(values if others.get("axis") == 0 else values * np.uint64(0), *more, **others))
    first, like = opengl.same_rows(kinds[of])
    assert np.array_equal(kinds[of][first][like], kinds[of]) and len(first) == len(set(of.tolist()))
    assert (np.diff(first) > 0).all() and all(of[n] not in of[:n] for n in first.tolist())


# ---- a room, and rays through it -----------------------------------------------------
def view_matrix(eye, yaw, pitch):
    a, b = np.radians(yaw), np.radians(pitch)
    forward = np.array([np.cos(b) * np.cos(a), np.cos(b) * np.sin(a), np.sin(b)])
    right = np.array([np.sin(a), -np.cos(a), 0])
    out = np.eye(4)
    out[:3, :3] = right, np.cross(right, forward), -forward
    out[:3, 3] = -out[:3, :3] @ eye
    return out


ROOM = np.array([400.0, 300.0, 200.0])


def walls():
    """The six walls of a room from 0 to ROOM, each cut into a 4 x 4 of polygons."""
    out = []
    for axis in range(3):
        u, v = [k for k in range(3) if k != axis]
        for side in (0.0, 1.0):
            for i in range(4):
                for j in range(4):
                    corners = np.zeros((4, 3))
                    corners[:, axis] = side
                    corners[:, u], corners[:, v] = (np.array([0, 1, 1, 0]) + i) / 4, (np.array([0, 0, 1, 1]) + j) / 4
                    out.append(corners * ROOM)
    return np.array(out)


def seen_by_rays(eye, matrix):
    """Where the ray through each pixel's centre meets the room's walls, from 0 to 1 along its sides."""
    x, y = np.meshgrid((np.arange(WIDTH) + 0.5) / WIDTH * 2 - 1, 1 - (np.arange(HEIGHT) + 0.5) / HEIGHT * 2)
    rays = np.stack([x, y * HEIGHT / WIDTH, -np.ones_like(x)], axis=-1) @ matrix[:3, :3]        # an angle of 90 degrees across
    with np.errstate(divide="ignore"):
        far = np.where(rays > 0, (ROOM - eye) / rays, -eye / rays)
    return (eye + rays * far.min(axis=-1)[..., None]) / ROOM


VIEWS = [((200, 150, 100), 30, 0), ((20, 20, 30), 45, 10), ((390, 290, 190), 200, -35), ((200, 10, 100), 90, 0),
         ((100, 100, 5), 300, 60), ((395, 150, 100), 0, 0), ((200, 150, 100), 0, -90)]


@pytest.mark.parametrize("eye, yaw, pitch", VIEWS)
@pytest.mark.parametrize("how", ["texture", "second texture", "colours"])
def test_a_room_is_what_rays_see(gl, eye, yaw, pitch, how):
    """Every pixel shows the right place of the wall: transform, clipping, perspective, no hole, none behind the eye."""
    eye = np.array(eye, float)
    gl.load_matrix("projection", perspective(90, WIDTH / HEIGHT, 2))
    gl.load_matrix("modelview", view_matrix(eye, yaw, pitch))
    gl.clear((1, 0, 1))
    corners = walls()
    v, u = np.mgrid[:256, :256] / 255.0
    ramp = np.stack([u, v, 0 * u], axis=-1)
    clamped = [gl.tex_image_2d(ramp, mipmap=False, clamp=True), gl.tex_image_2d(np.ones((8, 8, 3)), mipmap=False)]
    want = seen_by_rays(eye, gl.matrices["modelview"])
    for axes in ((0, 1), (0, 2), (1, 2)):
        # The colour says where along two of the three sides; the third is constant on the walls that are taken.
        across = 3 - sum(axes)
        chosen = corners[np.ptp(corners[..., across], axis=1) == 0]
        points = chosen.reshape(-1, 3)
        place = (points / ROOM)[:, axes]
        st = (place * 255 + 0.5) / 256
        if how == "texture":
            gl.bind_texture(0, clamped[0])
            gl.multi_draw_arrays([4] * len(chosen), points, st)
        elif how == "second texture":
            gl.bind_texture(0, clamped[1])
            gl.bind_texture(1, clamped[0])
            gl.multi_draw_arrays([4] * len(chosen), points, np.zeros_like(st), st)
        else:
            gl.multi_draw_arrays([4] * len(chosen), points, colors=np.column_stack([place, np.zeros(len(place)), np.ones(len(place))]))
    got = picture(gl)
    assert gl.board.counts["background"] == 0
    near = [np.abs(got[..., :2] / 255 - want[..., axes]).max(axis=-1) for axes in ((0, 1), (0, 2), (1, 2))]
    off = np.min(near, axis=0)                      # (which wall it is, two pixels in a hundred next to an edge may have otherwise)
    assert (got[..., 2] <= 8).all()
    assert off.max() < 0.05 and np.median(off) < 0.012
    # And not just near to one of the three: the wall that the ray meets.
    wall = np.argmin(np.minimum(want, 1 - want), axis=-1)
    right = np.choose(wall, [near[2], near[1], near[0]])
    assert (right > 0.03).mean() < 0.01


def test_a_floor_from_the_feet_to_the_horizon(gl):
    """From the near plane to where a level's sky is: 1/w goes over more than the 15 halvings that a vertex can say."""
    near, far, below, wide = 4.0, 1e6, 2.0, 4.0
    gl.load_matrix("projection", perspective(90, WIDTH / HEIGHT, near))
    ramp = np.tile(np.arange(256)[None, :, None] / 255, (8, 1, 3))
    gl.bind_texture(0, gl.tex_image_2d(ramp, mipmap=False, clamp=True))
    draw(gl, np.array([(0, -below, -near), (wide, -below, -near), (wide, -below, -far), (0, -below, -far)]), SQUARE_ST)
    got = picture(gl)[..., 0] / 255
    x, y = np.meshgrid((np.arange(WIDTH) + 0.5) / WIDTH * 2 - 1, 1 - (np.arange(HEIGHT) + 0.5) / HEIGHT * 2)
    away = below / np.maximum(-y * HEIGHT / WIDTH, 1e-9)               # how far ahead the ray of a pixel meets the floor
    want = x * away / wide
    inside = (away > near) & (want > 0.03) & (want < 0.97)
    assert inside.sum() > 10000
    assert np.abs(got - want)[inside].max() < 0.03


def test_nothing_nearer_than_the_near_plane(gl):
    gl.load_matrix("projection", perspective(90, WIDTH / HEIGHT, 4))
    draw(gl, flat(-3.5, -9, 9, 9, -9))
    assert gl.flush().triangles == 0
    # A floor 2 below the eye, from behind it to far ahead: it begins where it is 4 away, half as far down as across.
    draw(gl, np.array([(-500, -2, 100), (500, -2, 100), (500, -2, -5000), (-500, -2, -5000)], float))
    rows = np.flatnonzero(picture(gl)[:, WIDTH // 2, 0])
    assert abs(rows[-1] - (HEIGHT / 2 + WIDTH / 2 * 2 / 4)) <= 1


# ---- depth, light, blending ----------------------------------------------------------
RED, GREEN, WHITE = (1, 0, 0), (0, 1, 0), (1, 1, 1)


def middle(image):
    return tuple(int(part) for part in image[HEIGHT // 2, WIDTH // 2])


@pytest.mark.parametrize("func, mask, test, want", [
    ("less", True, True, "near"), ("lequal", True, True, "near"), ("always", True, True, "last"),
    ("less", False, True, "last"), ("less", True, False, "last"), ("equal", True, True, "none")])
def test_what_is_in_front(gl, func, mask, test, want):
    """A near rectangle in red, then one behind it in green."""
    gl.clear((0, 0, 1))
    gl.depth_func(func)
    gl.depth_mask(mask)
    gl.enable("depth_test", test)
    gl.color(*RED)
    draw(gl, flat(-0.5))
    gl.color(*GREEN)
    draw(gl, flat(0.5))
    assert middle(picture(gl)) == {"near": (255, 0, 0), "last": (0, 255, 0), "none": (0, 0, 255)}[want]


def test_without_the_depth_test_no_depth_is_left(gl):
    gl.disable("depth_test")
    gl.color(*RED)
    draw(gl, flat(-0.5))
    gl.enable("depth_test")
    gl.color(*GREEN)
    draw(gl, flat(0.5))
    assert middle(picture(gl)) == (0, 255, 0)


def test_a_part_of_the_depths(gl):
    """What has the front three tenths is in front of what is nearer and has all; and it takes no material of its own, nor another colour."""
    red, green = np.tile((1.0, 0, 0, 1), (4, 1)), np.tile((0, 1.0, 0, 1), (4, 1))
    gl.enable("depth_test")
    for part, front in (((0, 0.3), [255, 0, 0]), ((0, 1), [0, 255, 0]), ((-1, 0.6), [0, 255, 0]), ((0.9, 7), [0, 255, 0]), ((0.95, 1), [0, 255, 0])):
        gl.clear()
        draw(gl, flat(0.0, right=-0.99999), colors=red)               # (too narrow for a pixel: its vertices are not sent)
        gl.depth_range(*part)
        draw(gl, flat(0.6, right=0.0), colors=red)
        gl.depth_range(0, 1)
        draw(gl, flat(-0.2), colors=green)
        stats = gl.flush()
        assert stats.materials == 1 and gl.board.image[240, 100].tolist() == front and gl.board.image[240, 500].tolist() == [0, 255, 0], part
    for other, front in ((0.19, [0, 255, 0]), (0.21, [255, 0, 0])):    # 0.4 is 0.7 of the way, and that in the middle half is 0.6 of all: 0.2
        gl.clear()
        gl.depth_range(0.25, 0.75)
        draw(gl, flat(0.4), colors=red)
        gl.depth_range(0, 1)
        draw(gl, flat(other), colors=green)
        gl.flush()
        assert gl.board.image[240, 100].tolist() == front


def test_at_the_same_depth_lequal_draws_and_less_does_not(gl):
    for func, want in (("less", (255, 0, 0)), ("lequal", (0, 255, 0))):
        gl.depth_func("less")
        gl.color(*RED)
        draw(gl, flat(0.2))
        gl.depth_func(func)
        gl.color(*GREEN)
        draw(gl, flat(0.2))
        assert middle(picture(gl)) == want


@pytest.mark.parametrize("env, formula", [("modulate", lambda a, b: a * b / 255), ("modulate2x", lambda a, b: np.minimum(2 * a * b / 255, 255)),
                                          ("add", lambda a, b: np.minimum(a + b, 255))])
def test_a_light_map_on_a_wall(gl, env, formula):
    """Each unit's texture by its own coordinates, and the two put together by OpenGL's formula."""
    rng = np.random.default_rng(4)
    wall, light = noise(rng, 64, 32), noise(rng, 16, 16)
    gl.bind_texture(0, gl.tex_image_2d(wall, mipmap=False))
    gl.bind_texture(1, gl.tex_image_2d(light, mipmap=False, second=True))
    gl.tex_env(env)
    draw(gl, flat(0), SQUARE_ST * (WIDTH / 64, HEIGHT / 32), SQUARE_ST[:, ::-1] * (HEIGHT / 16, WIDTH / 16))        # the light turned: a corner's s goes down
    walls_, lights = np.tile(wall, (15, 10, 1)), np.tile(light.transpose(1, 0, 2), (30, 40, 1))
    assert np.abs(picture(gl) - formula(walls_.astype(int), lights.astype(int))).max() <= 10


def test_a_colour_goes_over_the_texture(gl):
    gl.bind_texture(0, gl.tex_image_2d(np.full((8, 8, 3), 255, np.uint8)))
    gl.color(1, 0.5, 0.25)
    draw(gl, flat(0), SQUARE_ST)
    assert np.abs(np.array(middle(picture(gl))) - (255, 127, 64)).max() <= 8


@pytest.mark.parametrize("func, formula", [
    (("src_alpha", "one_minus_src_alpha"), lambda s, d, a: s * a + d * (1 - a)), (("src_alpha", "one"), lambda s, d, a: s * a + d),
    (("dst_color", "zero"), lambda s, d, a: s * d), (("dst_color", "src_color"), lambda s, d, a: 2 * s * d)])
@pytest.mark.parametrize("array", [False, True])
def test_blending(gl, func, formula, array):
    source, there, alpha = np.array([0.8, 0.4, 0.2]), np.array([0.2, 0.6, 0.6]), 0.33
    gl.color(*there)
    draw(gl, flat(0.5))
    gl.enable("blend")
    gl.blend_func(*func)
    gl.depth_mask(False)
    if array:
        draw(gl, flat(0), colors=np.tile([*source, alpha], (4, 1)))
    else:
        gl.color(*source, alpha)
        draw(gl, flat(0))
    assert np.abs(np.array(middle(picture(gl))) - 255 * np.clip(formula(source, there, alpha), 0, 1)).max() <= 9


def test_glass_over_glass_in_the_order_given_and_none_through_a_wall(gl):
    gl.color(0, 0, 0)
    draw(gl, flat(0.5, right=0))                    # a wall on the left half, glass before and behind it
    gl.enable("blend")
    gl.depth_mask(False)
    for color, z in ((RED, 0.8), (GREEN, 0.2)):
        gl.color(*color, 0.5)
        draw(gl, flat(z))
    got = picture(gl)
    assert np.abs(got[240, 100] - (0, 127, 0)).max() <= 8
    assert np.abs(got[240, 500] - (64, 127, 0)).max() <= 8


# ---- limits and what is not there ------------------------------------------------------
def test_an_empty_frame_is_the_background(gl):
    gl.clear((0, 1, 0))
    stats = gl.flush()
    assert stats.triangles == 0 and (gl.board.image == (0, 255, 0)).all()


def many(count, size=0.002):
    """`count` small rectangles, side by side."""
    rng = np.random.default_rng(5)
    at = rng.uniform(-0.9, 0.9, (count, 1, 2))
    return np.concatenate([at + SQUARE * size * 4, np.zeros((count, 4, 1))], axis=2).reshape(-1, 3)


def test_a_full_frame_is_drawn_and_one_more_polygon_is_an_error_without_batches(gl):
    gl.board.batches = False
    gl.multi_draw_arrays([4] * 1024, many(1024))
    assert gl.flush().vertices == 4096
    gl.multi_draw_arrays([4] * 1025, many(1025))
    with pytest.raises(FrameTooLarge, match="4100 vertices"):
        gl.flush()
    big = np.tile(flat(0), (30, 1))                 # 300 tiles each, most of them in both triangles' boxes
    gl.multi_draw_arrays([4] * 30, big)
    assert gl.flush().entries < 16384
    gl.multi_draw_arrays([4] * 60, np.tile(flat(0), (60, 1)))
    with pytest.raises(FrameTooLarge, match="entries"):
        gl.flush()


def test_too_many_materials_are_an_error_without_batches(gl):
    gl.board.batches = False
    gl.enable("blend")
    points = many(256).reshape(-1, 4, 3)
    for n in range(256):
        gl.blend_func("src_alpha", "one" if n else "one_minus_src_alpha")
        gl.color(1, 1, 1, n / 255)
        draw(gl, points[n])
    assert gl.flush().materials == 256
    gl.color(1, 1, 1, 1)
    for blend in ("one", "one_minus_src_alpha"):
        gl.blend_func("src_alpha", blend)
        for n in range(256):
            gl.color(1, 1, 1, n / 255)
            draw(gl, points[n])
    with pytest.raises(FrameTooLarge, match="materials"):
        gl.flush()


# ---- batches --------------------------------------------------------------------------
def a_heap(gl, count=260):
    """Rectangles all over the picture, large and small, over and behind each other: with a texture, with two, with colours, some of them translucent."""
    rng = np.random.default_rng(11)
    textures = [gl.tex_image_2d(noise(rng, 32, 32)) for _ in range(12)]
    lights = [gl.tex_image_2d(noise(rng, 16, 16), mipmap=False) for _ in range(3)]
    for n in range(count):
        (x, y), (wide, high) = rng.uniform(-1.1, 1, 2), rng.uniform(0.02, 0.5 if n % 6 else 2, 2)
        gl.enable("blend", n % 5 == 0)
        gl.bind_texture(0, textures[rng.integers(12)] if n % 4 else None)
        gl.bind_texture(1, lights[rng.integers(3)] if n % 4 > 1 else None)
        gl.color(*rng.uniform(0.3, 1, 3), rng.choice([0.25, 0.5, 0.75]))
        colors = np.hstack([rng.uniform(0, 1, (4, 3)), np.ones((4, 1))]) if n % 7 == 0 else None
        draw(gl, flat(rng.uniform(-1, 1), x, x + wide, y + high, y), SQUARE_ST * rng.uniform(1, 3) if n % 4 else None, SQUARE_ST if n % 4 > 1 else None, colors)


def fields(words):
    """A frame's words taken apart: positions with attributes, triangles, their materials, the materials' words, offsets, entries."""
    words = words.astype(int)
    vertices, triangles, materials, entries = words[0] & 0x7FFF, *words[1:4]
    size, at, out = 9 if words[0] >> 15 else 6, 4, []
    for count, wide in ((vertices, 3), (vertices, size), (triangles, 3), (materials, 8), (301, 1), (entries, 1)):
        out.append(words[at:at + count * wide].reshape(-1, wide))
        at += count * wide
    assert at == len(words)
    positions, attributes, three, table, offsets, entries = out
    return np.hstack([positions, attributes]), three & 0xFFF, three[:, 0] >> 12 | three[:, 1] >> 12 << 4, table, offsets.ravel(), entries.ravel()


def needs(whole, tiles):
    """What these tiles of a frame need, counted one by one."""
    _vertices, triangles, look, table, offsets, entries = whole
    mine = {int(entry) & 0xFFF for tile in tiles for entry in entries[offsets[tile]:offsets[tile + 1]]}
    looks = {int(look[n]) for n in mine}
    return {"triangles": len(mine), "vertices": len({int(v) for n in mine for v in triangles[n]}),
            "materials": len({0} | looks | {int(table[n, 7]) >> 8 for n in looks}), "entries": int(sum(offsets[tile + 1] - offsets[tile] for tile in tiles))}


COLUMNS = [20 * ty + tx for tx in range(20) for ty in range(15)]


@pytest.mark.parametrize("name, most", [("vertices", 300), ("triangles", 160), ("materials", 60), ("entries", 700)])
def test_a_picture_in_batches_is_the_picture_in_one(gl, monkeypatch, name, most):
    a_heap(gl)
    (one,), whole_stats = gl.frame(gl.calls)
    calls = gl.calls
    whole = picture(gl)
    assert one[:3] == (0, 299, False) and whole_stats.batches == 1
    monkeypatch.setitem(opengl.MAX, name, most)
    gl.calls = calls
    batches, stats = gl.frame(calls)
    assert np.array_equal(picture(gl), whole)
    assert stats.batches == len(batches) >= 3 and stats.words == sum(len(batch.words) for batch in batches)
    assert stats[:8] == whole_stats[:8]                        # (the picture's, whatever it is cut into)
    begin = 0
    for batch in batches:
        assert batch.columns and batch.first == COLUMNS[begin]
        end = COLUMNS.index(batch.last) + 1
        has = needs(fields(one.words), COLUMNS[begin:end])
        assert dict(zip(("vertices", "triangles", "materials", "entries"), map(int, batch.words[:4] & 0x7FFF))) == has     # what they need and no more,
        assert all(has[each] <= opengl.MAX[each] for each in has)
        if end < 300:                                                                                       # and the next tile would be too much
            assert any(count > opengl.MAX[each] for each, count in needs(fields(one.words), COLUMNS[begin:end + 1]).items())
        begin = end
    assert begin == 300


def test_a_batch_that_needs_no_long_vertices_has_short_ones(gl, monkeypatch):
    light = gl.tex_image_2d(noise(np.random.default_rng(3), 16, 16), mipmap=False)
    gl.bind_texture(0, light)
    for n in range(40):                                         # the right half has light maps, the left has not
        gl.bind_texture(1, light if n >= 20 else None)
        x = n / 20 - 1
        draw(gl, flat(0, x, x + 0.05, 0.5, -0.5), SQUARE_ST, SQUARE_ST if n >= 20 else None)
    calls, whole = gl.calls, picture(gl)
    monkeypatch.setitem(opengl.MAX, "vertices", 30)
    gl.calls = calls
    longer = [int(batch.words[0]) >> 15 for batch in gl.frame(calls)[0]]
    assert longer == sorted(longer) and 0 < sum(longer) < len(longer)
    assert np.array_equal(picture(gl), whole)


def test_a_really_large_picture(gl):
    """Beyond every limit at once, and beyond 15 bits of triangles."""
    rng = np.random.default_rng(13)
    at = rng.uniform(-0.99, 0.97, (17000, 1, 2))
    points = np.concatenate([at + (SQUARE + 1) * 0.008, np.repeat(rng.uniform(-1, 1, (17000, 1, 1)), 4, axis=1)], axis=2)
    colors = np.repeat(np.hstack([rng.uniform(0, 1, (17000, 3)), np.ones((17000, 1))]), 4, axis=0)
    gl.multi_draw_arrays([4] * 17000, points.reshape(-1, 3), None, None, colors)
    stats = gl.flush()
    assert stats.triangles > 1 << 15 and stats.vertices > 1 << 16 and stats.batches >= 17
    # In front at each pixel: the nearest rectangle that has its middle, painted one after the other from the back.
    image = np.zeros((HEIGHT, WIDTH, 3), int)
    sides = np.stack([points[:, :, 0].min(1), points[:, :, 0].max(1), -points[:, :, 1].max(1), -points[:, :, 1].min(1)], axis=1)
    sides = np.rint((sides + 1) * (WIDTH * 8, WIDTH * 8, HEIGHT * 8, HEIGHT * 8)) / 16
    for n in np.argsort(-points[:, 0, 2], kind="stable"):
        left, right, top, bottom = np.ceil(sides[n] - 0.5).astype(int)
        image[top:bottom, left:right] = as565(np.rint(colors[4 * n, :3] * 255)[None])[0]
    assert (np.abs(gl.board.image.astype(int) - image).max(axis=2) > 8).mean() < 0.002          # (at the same depth, to 16 bits, another may be in front)


def test_a_tile_that_is_too_much_by_itself_is_an_error(gl):
    gl.multi_draw_arrays([4] * 2100, np.tile(flat(0) / 100, (2100, 1)))
    with pytest.raises(FrameTooLarge, match="tile 9, 7, alone a frame of 4200 triangles") as error:
        gl.flush()
    assert error.value.counts == {"triangles": 4200, "vertices": 4, "materials": 1, "entries": 4200}
    draw(gl, flat(0))
    assert gl.flush().triangles == 2                            # the next is none the worse for it


def test_the_model_wants_every_tile_in_one_batch(gl):
    draw(gl, flat(0))
    words = gl.frame(gl.calls)[0][0].words
    with pytest.raises(RuntimeError, match="every tile once"):
        gl.board.draw_batches([(0, 150, False, words)])
    with pytest.raises(RuntimeError, match="tiles' lists"):
        gl.board.draw_batches([(0, 149, False, words), (150, 299, False, words)])           # lists of tiles that are not the batch's


def test_each_of_many_materials_is_its_own(gl):
    rng = np.random.default_rng(7)
    colors = noise(rng, 100, 1)[0]
    for n, color in enumerate(colors):
        gl.bind_texture(0, gl.tex_image_2d(color[None, None]))
        x, y = n % 10 / 5 - 1, 1 - n // 10 / 5
        draw(gl, flat(0, x, x + 0.2, y, y - 0.2), SQUARE_ST)
    got = picture(gl)[24::48, 32::64].reshape(-1, 3)
    assert np.array_equal(got, colors)


def test_the_same_state_is_one_material(gl):
    image = gl.tex_image_2d(np.zeros((8, 8, 3), np.uint8))
    for color in (RED, GREEN, WHITE):               # (the colour is the vertices')
        gl.bind_texture(0, image)
        gl.color(*color)
        draw(gl, flat(0), SQUARE_ST)
    assert gl.flush().materials == 1


def test_what_is_missing_says_so(gl):
    for call in (lambda: gl.enable("fog"), lambda: gl.blend_func("one", "one"), lambda: gl.depth_func("greater"), lambda: gl.tex_env("decal"),
                 lambda: gl.tex_image_2d(np.zeros((8, 8, 4))), lambda: gl.clear(depth=False), lambda: gl.bind_texture(2, None)):
        with pytest.raises(Missing):
            call()
    draw(gl, flat(0))
    with pytest.raises(Missing):
        gl.clear()


def test_the_model_finds_a_triangle_missing_from_a_list(gl):
    """The check that every picture here leans on."""
    draw(gl, flat(0, -0.5, 0.5, 0.5, -0.5))
    ((*_all, words),), stats = gl.frame(gl.calls)
    gl.board.draw_frame(words)
    lists = len(words) - stats.entries - 301
    broken = np.delete(words, len(words) - 5)
    broken[3] -= 1
    tile = np.searchsorted(words[lists:lists + 301], stats.entries - 5, side="right")
    broken[lists + tile:lists + 301] -= 1
    with pytest.raises(RuntimeError, match="1 tiles' lists"):
        gl.board.draw_frame(broken)
    with pytest.raises(RuntimeError, match="too soon"):
        gl.board.draw_frame(words[:-1])


def test_clipping_many_at_once_is_clipping_each(gl):
    rng = np.random.default_rng(6)
    counts = rng.integers(3, 9, 200)
    corners = np.concatenate([rng.normal(0, 1.5, (counts.sum(), 3)), rng.uniform(0.2, 3, (counts.sum(), 1)), rng.random((counts.sum(), 2))], axis=1)
    got, got_counts, which = opengl.clip(corners, counts, gl.planes)
    at, wants = 0, []
    for n, count in enumerate(counts):
        polygon = list(corners[at:at + count])
        at += count
        for plane in gl.planes:
            kept = []
            for a, b in zip(polygon, polygon[1:] + polygon[:1]):
                da, db = a[:4] @ plane, b[:4] @ plane
                if da >= 0:
                    kept.append(a)
                if (da >= 0) != (db >= 0):
                    kept.append(a + da / (da - db) * (b - a))
            polygon = kept
        if len(polygon) >= 3:
            wants.append((n, np.array(polygon)))
    assert which.tolist() == [n for n, _ in wants] and got_counts.tolist() == [len(polygon) for _, polygon in wants]
    assert np.allclose(got, np.concatenate([polygon for _, polygon in wants]))
