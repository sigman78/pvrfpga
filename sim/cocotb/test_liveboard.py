"""Tests for sw/host/liveboard.py and the loop of quake.py on it, without a board.

The board is test_hostlink.DrawingBoard: it refuses what the real one could not take (a frame written over while it is
drawn, a register of the renderer written then, a picture drawn into that is on the screen or next). Its time goes
on with every call, and here the program's clock is the same.
"""

import os
import random
import re
import sys
import time
import types
from pathlib import Path

import numpy as np
import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "sw" / "host"))

import bsp  # noqa: E402
import ft232h  # noqa: E402
import gl  # noqa: E402
import hostlink  # noqa: E402
import liveboard  # noqa: E402
import quake  # noqa: E402
import refmodel  # noqa: E402
import test_hostlink  # noqa: E402
from liveboard import REFRESH, DisplayClock, LiveBoard  # noqa: E402
from test_hostlink import DrawingBoard  # noqa: E402


class Link(DrawingBoard):
    """And as in rtl/video: the display takes FB_BASE a little after it has counted the refresh."""

    def __init__(self, seed, slow, quick=0.3):
        super().__init__(random.Random(seed), slow)
        self.quick = quick
        self.shown_at = {}

    def _pass(self, most=0.1):
        takes = liveboard.TAKES / REFRESH
        before = int(self.time - takes)
        self.time += self.rng.random() * most
        if int(self.time - takes) != before and self.regs[hostlink.FB_BASE] != self.shown:
            self.shown = self.regs[hostlink.FB_BASE]
            self.pictures.append(self.in_page[self.shown])
            self.shown_at[self.pictures[-1]] = int(self.time - takes) + liveboard.TOP / REFRESH
        if self.drawing and self.time >= self.done_at:
            self.drawing = None

    def write_many(self, pairs):
        super().write_many(pairs)
        if any(addr == hostlink.PVR_CTRL for addr, _ in pairs) and self.slow < self.quick:
            self.done_at = self.time + self.slow

    def fb_stride(self):
        return 1024


@pytest.fixture
def clock(monkeypatch):
    """The program's clock is the board's: links[-1] is the one that counts."""
    links = []

    class Time:
        @staticmethod
        def perf_counter():
            return links[-1].time * REFRESH + 1000 if links else 1000.0
        monotonic = perf_counter

        @staticmethod
        def sleep(seconds):
            until = links[-1].time + seconds / REFRESH
            while links[-1].time < until:
                links[-1]._pass(min(0.05, 1.01 * (until - links[-1].time) + 1e-6))
    monkeypatch.setattr(liveboard, "time", Time)
    return links


def some_frames(rng, count):
    return [np.array([n & 0xFFFF, *rng.integers(0, 65536, rng.choice([1, 500, 30000]))], np.uint16) for n in range(count)]


@pytest.mark.parametrize("overlap", [False, True, "by turns"])
@pytest.mark.parametrize("slow", [0.1, 0.8, 3.0])
def test_every_frame_is_drawn_once_and_shown_and_the_lag_is_right(clock, overlap, slow):
    link = Link(1, slow)
    clock.append(link)
    board = LiveBoard(link, overlap=overlap is True)
    frames = some_frames(np.random.default_rng(1), 150)
    began = []
    for n, words in enumerate(frames):
        if overlap == "by turns" and n % 7 == 0:
            board.overlap = not board.overlap
        board.input_at = liveboard.time.perf_counter()
        began.append(link.time)
        link._pass(0.3)                                   # (the program thinks)
        board.draw_frame(words, background=n)
        assert board.overlap or board.drawing is None
    board.finish()
    sent = [words.astype("<u2").tobytes() for words in frames]
    assert link.drawn == sent and link.pictures == sent
    assert link.regs[hostlink.PVR_BACKGROUND] == 149 and link.regs[hostlink.FB_CTRL] == 1
    # The lag, against when the board says that each came on the screen: all but the first few, when little is known of its clock yet.
    lags = np.array([timing.lag for timing in board.timings])
    right = np.array([link.shown_at[data] - at for data, at in zip(sent, began)]) * REFRESH * 1000
    # (One that the display took at once is said to be one refresh later.)
    off = np.round((lags - right) / REFRESH / 1000)
    assert len(lags) == 150 and set(off) <= {0, 1} and (off == 1).mean() < 0.15
    assert np.abs(lags - right - off * REFRESH * 1000)[5:].max() < 0.12 * REFRESH * 1000
    assert abs(np.median(lags - right - off * REFRESH * 1000)) < 0.045 * REFRESH * 1000
    assert [timing.number for timing in board.timings] == list(range(150))
    assert [timing.words for timing in board.timings] == [len(words) for words in frames]


def in_batches(rng, count):
    """Pictures of one to four batches each: (first, last, by columns, words), the runs one after the other."""
    out = []
    for n, words in enumerate(some_frames(rng, 4 * count)):
        if n % 4 == 0:
            cuts = np.unique(np.append(rng.integers(1, 300, rng.integers(0, 4)), (0, 300)))
            out.append([])
        if n % 4 < len(cuts) - 1:
            out[-1].append((int(gl.AT_PLACE[cuts[n % 4]]), int(gl.AT_PLACE[cuts[n % 4 + 1] - 1]), True, words))
    return out


@pytest.mark.parametrize("overlap", [False, True])
@pytest.mark.parametrize("slow", [0.1, 0.8, 3.0])
def test_a_picture_in_batches_is_shown_whole(clock, overlap, slow):
    link = Link(21, slow)
    clock.append(link)
    board = LiveBoard(link, overlap=overlap)
    assert board.batches
    said, write = [], link.write_many
    link.write_many = lambda pairs: (said.append(dict(pairs)), write(pairs))
    pictures = in_batches(np.random.default_rng(4), 80)
    for n, batches in enumerate(pictures):
        board.input_at = liveboard.time.perf_counter()
        if n == 40:
            board.mem_write(gl.TEXTURES, [1])
        if n % 9 == 5:
            pictures[n] = batches = batches[:1]
            board.draw_frame(batches[0][3])                   # one in one piece between them
        else:
            board.draw_batches(batches)
    board.finish()
    sent = [[words.astype("<u2").tobytes() for *_, words in batches] for batches in pictures]
    assert link.drawn == [each for batches in sent for each in batches] and link.pictures == [b"".join(batches) for batches in sent]
    assert [timing.words for timing in board.timings] == [sum(len(words) for *_, words in batches) for batches in pictures]
    assert np.allclose([timing.draw for timing in board.timings], [len(batches) * 1000 / board.clock_mhz / 1000 for batches in pictures])
    draws = [each for each in said if hostlink.PVR_CTRL in each]
    begins = np.cumsum([0] + [len(batches) for batches in pictures])
    for n, batches in enumerate(pictures):
        for k, (first, last, _columns, _words) in enumerate(batches):
            each = draws[begins[n] + k]
            assert each[hostlink.PVR_CTRL] == (3 if n in (0, 40) and k == 0 else 1) + (0 if n % 9 == 5 else 4)
            assert n % 9 == 5 or each[hostlink.PVR_TILES] == 1 << 31 | (last // 20 << 8 | last % 20) << 16 | first // 20 << 8 | first % 20
            assert each[hostlink.PVR_FB_BASE] == draws[begins[n]][hostlink.PVR_FB_BASE]
    slots = [each[hostlink.PVR_FRAME_BASE] for each in draws]
    assert all(a != b for a, b in zip(slots, slots[1:]))


def test_a_bitstream_without_batches_is_known(clock):
    link = Link(22, 0.5)
    clock.append(link)
    write = link.write_many
    link.write_many = lambda pairs: write([(addr, value) for addr, value in pairs if addr != hostlink.PVR_TILES])          # (it has no such register)
    board = LiveBoard(link)
    assert not board.batches
    with pytest.raises(hostlink.HostLinkError, match="no batches"):
        board.draw_batches([(0, 299, True, np.zeros(400, np.uint16))])
    board.draw_frame(np.zeros(400, np.uint16))
    context = gl.GL(board)
    points = np.random.default_rng(5).uniform(-1, 1, (6000, 3))
    context.multi_draw_arrays([3] * 2000, points)
    with pytest.raises(gl.FrameTooLarge, match="a frame of .* vertices"):
        context.flush()


def test_quick_frames_come_one_refresh_after_the_other_and_are_seen_at_the_next(clock):
    link = Link(2, 0.1)
    clock.append(link)
    board = LiveBoard(link)
    assert board.display.unsure() < 0.1 * REFRESH
    link.time += 30                                       # (textures, a window: not the first frame's)
    for words in some_frames(np.random.default_rng(2), 60):
        board.input_at = liveboard.time.perf_counter()
        board.draw_frame(words[:3])
    times = list(link.shown_at.values())
    assert max(timing.frame for timing in board.timings) < 2.2 * REFRESH * 1000
    assert np.allclose(np.diff(times), 1) and board.display.unsure() < 0.03 * REFRESH
    assert max(timing.lag for timing in list(board.timings)[5:]) < 1.15 * REFRESH * 1000


def test_the_cache_forgets_when_textures_have_changed(clock):
    link = Link(3, 0.5)
    clock.append(link)
    board = LiveBoard(link, overlap=True)
    said = []
    write = link.write_many
    link.write_many = lambda pairs: (said.extend(value for addr, value in pairs if addr == hostlink.PVR_CTRL), write(pairs))
    mem_write = link.mem_write

    def textures_wait(addr, data):
        assert addr < gl.TEXTURES or not link.drawing, "textures changed under a frame that is drawn with them"
        mem_write(addr, data)
    link.mem_write = textures_wait
    link.quick, link.slow = 2, 1.9
    words = np.zeros(400, np.uint16)
    for change in (True, False, False, True, False):
        if change:
            board.mem_write(gl.TEXTURES, [1, 2, 3])       # (also while a frame is drawn that has the old ones)
        board.draw_frame(words)
    assert said == [3, 1, 1, 3, 1]
    assert link.memory[gl.TEXTURES] == b"\x01\x00\x02\x00\x03\x00"
    with pytest.raises(ValueError):
        board.mem_write(liveboard.PAGES[1], [1])


def test_what_goes_wrong_is_said(clock):
    link = Link(4, 0.5)
    clock.append(link)
    board = LiveBoard(link)
    link.regs[hostlink.PVR_PASSED] += 1
    with pytest.raises(hostlink.HostLinkError, match="passed over"):
        board.draw_frame(np.zeros(400, np.uint16))
    link = Link(5, 1e9, quick=0)
    clock.append(link)
    board = LiveBoard(link)
    with pytest.raises(hostlink.HostLinkError, match="did not finish"):
        board.draw_frame(np.zeros(400, np.uint16))


def test_memory_has_a_place_for_everything():
    parts = sorted([(at, at + hostlink.PLAY_PAGE) for at in liveboard.PAGES] + [(at, at + hostlink.FRAME_WORDS_MAX) for at in liveboard.SLOTS]
                   + [(liveboard.END, liveboard.END), (gl.TEXTURES, hostlink.MEM_WORDS)])
    assert all(end <= begin for (_, end), (begin, _) in zip(parts, parts[1:]))


def test_the_display_s_clock_from_what_it_says():
    rng = random.Random(6)
    display, period, offset, now = DisplayClock(), REFRESH * 1.00005, 12.3456, 100.0
    off = []
    for n in range(3000):
        now += rng.uniform(0.0002, 0.02) if n != 1500 else 500.0
        asked, answered = now, now + rng.uniform(0.0003, 0.002)
        now = answered
        count = int((rng.uniform(asked, answered) - offset) / period)
        display.saw(asked, answered, count)
        off.append(abs(display.counted(count + 1) - (offset + (count + 1) * period)))
    assert max(off[50:1500] + off[1550:]) < 0.001
    # A counter that begins again (another bitstream): it is wrong for a moment, and then right.
    for n in range(200):
        now += 0.005
        count = int((now - 600.0) / REFRESH)
        display.saw(now - 0.001, now + 0.001, count)
    assert abs(display.counted(count) - (600.0 + count * REFRESH)) < 0.002


# ---- the program's loop --------------------------------------------------------------
class Room:
    """What quake.View does, for a level that is one wall."""

    models = left_out = 0

    def __init__(self, board):
        self.gl, self.eyes, self.board, self.overlaps, self.filters, self.times = gl.GL(board), [], board, [], [], []

    def filter(self, name):
        self.filters.append((len(self.eyes), name))

    def draw(self, eye, yaw, pitch=0.0):
        self.eyes.append((*eye, yaw, pitch))
        self.times.append(self.seconds)
        self.overlaps.append(self.board.overlap)
        self.gl.multi_draw_arrays([4], np.array([(-1, 1, 0), (1, 1, 0), (1, -1, 0), (-1, -1, 0)], float))
        if len(self.eyes) == 5:
            raise_large = self.gl.calls * 2100            # one frame that is beyond the limits
            self.gl.calls = raise_large
        return self.gl.flush(), 0.001


def test_flying_by_the_keys(clock, monkeypatch, capsys):
    monkeypatch.setitem(os.environ, "SDL_VIDEODRIVER", "dummy")
    pygame = pytest.importorskip("pygame")
    link = Link(7, 0.5)
    clock.append(link)
    monkeypatch.setattr(quake, "time", liveboard.time)
    board = LiveBoard(link)
    room = Room(board)
    held = set()
    monkeypatch.setattr(pygame.key, "get_pressed", lambda: {key: key in held for key in range(-1, 2000)} | {
        key: key in held for key in (pygame.K_LEFT, pygame.K_RIGHT, pygame.K_UP, pygame.K_DOWN, pygame.K_LSHIFT)})
    monkeypatch.setattr(pygame.mouse, "get_rel", lambda: (0, 0))

    def events():
        n = len(room.eyes)
        held.clear()
        held.update({pygame.K_w} if 10 <= n < 30 else {pygame.K_LEFT} if 40 <= n < 60 else set())
        if n in (70, 80, 90):
            return [pygame.event.Event(pygame.KEYDOWN, key=pygame.K_o)] if len(turns) < n // 10 - 6 and not turns.append(n) else []
        return [pygame.event.Event(pygame.KEYDOWN, key=pygame.K_ESCAPE)] if n >= 100 else []
    turns = []
    monkeypatch.setattr(pygame.event, "get", events)
    quake.fly(room, board, quake.Flyer((10, 20, 30), 90))
    eyes = np.array(room.eyes)
    assert np.allclose(eyes[:10], (10, 20, 30, 90, 0))
    assert (np.diff(eyes[10:30, 1]) > 0).all() and np.allclose(eyes[:, [0, 2]], (10, 30), atol=1e-6)       # yaw 90: along y
    assert (np.diff(eyes[41:60, 3]) > 0).all() and eyes[-1, 1] == eyes[31, 1]
    assert sum(room.overlaps) == 21 and all(room.overlaps[70:80] + room.overlaps[90:])
    assert board.drawing is None and len(link.pictures) == len(link.drawn) == 100         # (101 were asked for, one was too large)
    # The level's time is the clock's, from 0 on.
    assert room.times[0] < 0.1 and (np.diff(room.times) > 0).all() and 50 * REFRESH < room.times[-1] < 300 * REFRESH
    said = capsys.readouterr().out
    assert "not drawn" in said and "4200 triangles" in said and "keys to screen" in said


# ---- the program as it is started, on a board that draws ---------------------------------
class DrawsAsTheModel(test_hostlink.Board):
    """Behind the bytes of the FT232H: registers, memory, and the reference model where the renderer is."""

    def __init__(self):
        super().__init__()
        self.regs |= {hostlink.PVR_ID: 0x5056 << 16 | hostlink.PVR_FRAME_FORMAT, hostlink.FB_STRIDE: 1024, hostlink.PVR_CLOCKS: 1_000_000}
        self.words = np.zeros(1 << 24, np.uint16)
        self.mem, self.began, self.taken, self.drawn = self, time.perf_counter(), 0, 0
        self.wrong_pixel = False
        self.batches = []             # of the picture that is drawn, so far

    def get(self, at, _none):
        return int(self.words[at])

    def __setitem__(self, at, value):
        self.words[at] = value

    def take(self, data):
        self.taken += len(data)
        super().take(data)

    def access(self, addr, value=None):
        if value is None:
            if addr == hostlink.FT_TAKEN:
                return self.taken - len(self.fifo) + 3
            if addr == hostlink.FRAMES:
                return int((time.perf_counter() - self.began) / REFRESH)
            if addr == hostlink.PVR_CTRL:
                return 0
        elif addr == hostlink.PVR_CTRL:
            self.draw(value & 4)
        elif addr == hostlink.FB_STATUS:
            return None
        return super().access(addr, value)

    def draw(self, some):
        model, at = refmodel.ModelBoard(), self.regs[hostlink.PVR_FRAME_BASE]
        model.mem_write(gl.TEXTURES, self.words[gl.TEXTURES:gl.TEXTURES + (1 << 18)])
        vertices, triangles, materials, entries = map(int, self.words[at:at + 4])
        count = 305 + (vertices & 0x7FFF) * (12 if vertices >> 15 else 9) + 3 * triangles + 8 * materials + entries
        run = self.regs[hostlink.PVR_TILES]
        tile = lambda place: 20 * (place >> 8 & 15) + (place & 31)  # noqa: E731
        self.batches.append((tile(run), tile(run >> 16), run >> 31, self.words[at:at + count].copy()) if some else (0, 299, 0, self.words[at:at + count]))
        if self.batches[-1][1] != 299:
            return
        self.most_batches = max(getattr(self, "most_batches", 0), len(self.batches))
        model.draw_batches(self.batches, self.regs[hostlink.PVR_BACKGROUND])
        self.batches = []
        red, green, blue = np.moveaxis(model.image.astype(int), 2, 0)
        picture = red >> 3 << 11 | green >> 2 << 5 | blue >> 3
        if self.wrong_pixel:
            picture[300, 400] ^= 1
        page = self.regs[hostlink.PVR_FB_BASE]
        self.words[page:page + 480 * 1024].reshape(480, 1024)[:, :640] = picture
        self.drawn += 1


def test_the_key_f_takes_the_next_filter(clock, monkeypatch, capsys):
    monkeypatch.setitem(os.environ, "SDL_VIDEODRIVER", "dummy")
    pygame = pytest.importorskip("pygame")
    link = Link(11, 0.5)
    clock.append(link)
    monkeypatch.setattr(quake, "time", liveboard.time)
    board = LiveBoard(link)
    room = Room(board)
    keys = {10: pygame.K_f, 20: pygame.K_f, 30: pygame.K_f, 40: pygame.K_f, 50: pygame.K_ESCAPE}
    monkeypatch.setattr(pygame.event, "get", lambda: [pygame.event.Event(pygame.KEYDOWN, key=keys.pop(len(room.eyes)))] if len(room.eyes) in keys else [])
    quake.fly(room, board, quake.Flyer((0, 0, 0), 0), filter="game")
    assert room.filters == [(0, "game"), (10, "sharper"), (20, "trilinear"), (30, "squares"), (40, "game")]
    said = capsys.readouterr().out
    assert all(f"textures {name}: {count} frames" in said for name, count in (("squares", 10), ("trilinear", 10), ("sharper", 10), ("game", 20)))


def test_flying_ends_by_itself_and_takes_the_mouse_only_when_clicked(clock, monkeypatch, capsys):
    monkeypatch.setitem(os.environ, "SDL_VIDEODRIVER", "dummy")
    pygame = pytest.importorskip("pygame")
    link = Link(9, 0.5)
    clock.append(link)
    monkeypatch.setattr(quake, "time", liveboard.time)
    board = LiveBoard(link)
    room = Room(board)
    grabs = []
    monkeypatch.setattr(pygame.event, "set_grab", grabs.append)
    monkeypatch.setattr(pygame.mouse, "get_rel", lambda: (-10, 0))
    monkeypatch.setattr(pygame.event, "get", lambda: [pygame.event.Event(pygame.MOUSEBUTTONDOWN, button=1, pos=(5, 5))] if len(room.eyes) in (50, 60) else [])
    began = link.time
    quake.fly(room, board, quake.Flyer((10, 20, 30), 90), minutes=0.05)
    assert 3 <= (link.time - began) * REFRESH < 3.1
    yaws = np.array(room.eyes)[:, 3]
    assert (yaws[:50] == 90).all() and (np.diff(yaws[49:]) != 0).all() and grabs == [True]
    assert board.drawing is None and link.pictures == link.drawn and "0.05 minutes are over" in capsys.readouterr().out


def test_a_picture_that_stands_still_is_said_in_the_window(clock, monkeypatch, capsys):
    monkeypatch.setitem(os.environ, "SDL_VIDEODRIVER", "dummy")
    pygame = pytest.importorskip("pygame")
    link = Link(10, 0.5)
    clock.append(link)
    monkeypatch.setattr(quake, "time", liveboard.time)
    board, written = LiveBoard(link), []

    class Font:
        def render(self, text, *_):
            written.append((len(room.eyes), text))
            return pygame.Surface((8, 8))

    class TooMuch(Room):
        def draw(self, eye, yaw, pitch=0.0):
            self.eyes.append(eye)
            count = 2100 if 40 < len(self.eyes) <= 90 else 1
            self.gl.multi_draw_arrays([4] * count, np.array([(-1, 1, 0), (1, 1, 0), (1, -1, 0), (-1, -1, 0)] * count, float) / 100)
            return self.gl.flush(), 0.001
    room = TooMuch(board)
    monkeypatch.setattr(pygame.font, "SysFont", lambda *_: Font())
    monkeypatch.setattr(pygame.event, "get", lambda: [pygame.event.Event(pygame.QUIT)] if len(room.eyes) == 150 else [])
    quake.fly(room, board, quake.Flyer((0, 0, 0), 0))
    still = {n for n, text in written if "NOT DRAWN" in text}
    assert room.filters == [(0, "game")] and still == {45, 60, 75, 90} and any("triangles (at most 4095)" in text for _, text in written)
    said = capsys.readouterr().out
    assert said.count("not drawn") == 1 and "101 frames; models left out, the farthest, in 0 of 101\n" in said and len(link.drawn) == 101


def test_inside_is_what_the_level_s_own_lookup_says():
    """In a tree of planes at random."""
    rng = np.random.default_rng(12)
    count = 200
    children = np.zeros((count, 2), int)
    waiting, leaf = [(0, side) for side in (0, 1)], 0
    for node in range(1, count):                                         # each node below an earlier one,
        children[waiting[k := rng.integers(len(waiting))]] = node
        del waiting[k]
        waiting += [(node, 0), (node, 1)]
    for leaf, place in enumerate(waiting):                               # and leaves where none is
        children[place] = -1 - leaf
    normals = rng.normal(size=(count, 3))
    nodes, planes, leaves = np.zeros(count, [("plane", int), ("children", int, 2)]), np.zeros(count, [("normal", "f4", 3), ("dist", "f4")]), np.zeros(count + 1, [("cluster", int)])
    nodes["plane"], nodes["children"] = rng.permutation(count), children
    planes["normal"], planes["dist"], leaves["cluster"] = normals / np.linalg.norm(normals, axis=1)[:, None], rng.uniform(-50, 50, count), rng.integers(-1, 2, count + 1)
    level = types.SimpleNamespace(nodes=nodes, planes=planes, leaves=leaves)
    level.leaf = lambda place: bsp.Level.leaf(level, place)
    inside, places = quake.inside_of(level), rng.uniform(-100, 100, (2000, 3))
    right = [bsp.Level.cluster(level, place) >= 0 for place in places]
    assert [inside(*place) for place in places] == right and 200 < sum(right) < 1800


class Box:
    """A level that is a room of 100 x 100 x 50, with a corridor of 40 x 20 beyond x = 100 behind a wall of 8."""

    def inside(self, x, y, z):
        return self.cluster((x, y, z)) >= 0

    def cluster(self, place):
        x, y, z = place
        return 0 if 0 <= z < 50 and 0 <= y < 100 and 0 <= x < 100 else 1 if 0 <= z < 50 and 40 <= y < 60 and 108 <= x < 148 else -1


@pytest.mark.parametrize("seconds", [0.017, 0.1])
@pytest.mark.parametrize("fast", [False, True])
def test_a_flyer_stops_at_walls_and_slides_along_them(seconds, fast):
    flyer = quake.Flyer((50, 50, 25), 0, inside=Box().inside)
    for _ in range(100):
        flyer.move(seconds, forward=1, fast=fast)                        # along x, against the thin wall
    assert 88 <= flyer.eye[0] < 92 and np.allclose(flyer.eye[1:], (50, 25))
    for _ in range(100):
        flyer.move(seconds, up=1, fast=fast)                             # what the user did: up, through the ceiling
    assert 38 <= flyer.eye[2] < 42
    flyer.turn(45, 0)
    for _ in range(100):
        flyer.move(seconds, forward=1, fast=fast)                        # askew into the wall: along it, into the corner
    assert 88 <= flyer.eye[1] < 92 and 88 <= flyer.eye[0] < 92
    rng = np.random.default_rng(3)
    for _ in range(2000):
        flyer.turn(*rng.uniform(-90, 90, 2))
        flyer.move(seconds, *rng.integers(-1, 2, 3), fast=fast)
        assert all(Box().cluster(flyer.eye + side) == 0 for side in 7.99 * np.array([*np.eye(3), *-np.eye(3)]))


def test_a_flyer_close_to_a_wall_or_outside_is_not_stuck():
    flyer = quake.Flyer((2, 50, 25), 0, inside=Box().inside)
    flyer.move(0.017, forward=-1)
    assert 0 <= flyer.eye[0] <= 2
    flyer.move(0.1, forward=1)
    assert np.isclose(flyer.eye[0], 32, atol=4)
    flyer = quake.Flyer((-40, 50, 25), 0, inside=Box().inside)
    flyer.move(0.05, forward=1)
    assert np.isclose(flyer.eye[0], -24)


class StillLevel:
    entities = [{"classname": "monster_x", "origin": "0 0 0"}, {"classname": "item_y", "origin": "10 0 0"}]
    counts = kind = np.zeros(1, int)
    made = []

    def __init__(self, _pak, _name, *tolerance):
        self.made.append((type(self).__name__, *tolerance))

    def start(self):
        return np.zeros(3), 0.0

    def cluster(self, _place):
        return 0


class MovingLevel(StillLevel):
    pass


class SmallView:
    """A picture on the wall, larger or smaller with the direction; and with the time a corner of it is another."""

    times, with_things, models, left_out = [], [], 3, 0

    def __init__(self, context, level, gamma=1.0, things=None):
        self.gl, self.level, self.pages, self.seconds, self.things = context, level, [], 0.0, things
        self.with_things.append(things)
        self.textures = {0: context.tex_image_2d(np.random.default_rng(8).random((64, 64, 3)))}
        self.corner = context.tex_image_2d(np.zeros((16, 16, 3)), mipmap=False)
        self.times.append([])

    def filter(self, name):
        self.gl.texture_mode, self.gl.lod_bias = quake.FILTERS[name]

    def draw(self, eye, yaw, pitch=0.0):
        self.gl.bind_texture(0, self.textures[0])
        size = 0.3 + (yaw % 360) / 720
        square, st = np.array([(-1, 1, 0), (1, 1, 0), (1, -1, 0), (-1, -1, 0)]), np.array([(0, 0), (1, 0), (1, 1), (0, 1)], float)
        self.times[-1].append(self.seconds)
        self.gl.tex_sub_image_2d(self.corner, 0, 0, np.random.default_rng(int(10 * self.seconds + 0.5)).random((16, 16, 3)))
        self.gl.multi_draw_arrays([4], square * size, st)
        self.gl.bind_texture(0, self.corner)
        self.gl.multi_draw_arrays([4], square * 0.1 - (0.9, 0.9, 0), st)
        return self.gl.flush(), 0.001


class SomeThings:
    things, skins, unknown, counts = [1, 2], ["a"], {"misc_z": 3}, {"sent": 2, "reached": 1}

    def __init__(self, _pak, level, skill, gun):
        self.level, self.skill, self.gun = level, skill, gun


@pytest.fixture
def started(monkeypatch):
    test_hostlink.Chip.board = board = DrawsAsTheModel()
    real = ft232h.Ft232hPort
    monkeypatch.setattr(ft232h, "Ft232hPort", lambda: real(chip=test_hostlink.Chip))
    monkeypatch.setattr(hostlink, "QUIET_S", 0)
    monkeypatch.setattr(hostlink, "ask_for_the_board", lambda port: None)
    monkeypatch.setattr(quake, "AnimatedLevel", MovingLevel)
    monkeypatch.setattr(quake, "JoinedLevel", StillLevel)
    monkeypatch.setattr(quake, "View", SmallView)
    monkeypatch.setattr(quake, "Things", SomeThings)
    monkeypatch.setattr(quake, "Pak", lambda path: ["maps/demo1.bsp"])

    def start(*args):
        monkeypatch.setattr(sys, "argv", ["quake.py", "some.pak", *args])
        return quake.main()
    return board, start


def test_compare_finds_the_model_s_picture_and_a_wrong_pixel(started, capsys, tmp_path):
    board, start = started
    assert start("--compare", "--yaw", "200", "--out", str(tmp_path / "it.png")) == 0
    said = capsys.readouterr().out
    assert "every pixel" in said and "every byte sent over the FT232H was taken" in said and (tmp_path / "it.png").exists()
    assert len(np.unique(board.words[liveboard.PAGES[0]:][:480 * 1024])) > 1000             # (not a black one)
    board.wrong_pixel = True
    assert start("--compare", "--yaw", "200") == 1
    assert "1 of 307200 pixels DIFFER" in capsys.readouterr().out


def test_compare_with_a_picture_in_batches(started, capsys, monkeypatch):
    board, start = started
    monkeypatch.setitem(gl.MAX, "entries", 40)
    assert start("--compare", "--yaw", "200") == 0
    assert "every pixel" in capsys.readouterr().out and board.most_batches >= 2


def test_compare_draws_the_moments_before_on_the_board_only(started, capsys):
    """So that what the model has from the start was changed on the board, and changed again."""
    _board, start = started
    del SmallView.times[:]
    assert start("--compare", "--time", "2.5") == 0
    on_board, on_model = SmallView.times
    assert np.allclose(on_board, [2.1, 2.2, 2.3, 2.4, 2.5]) and on_model == [2.5]
    assert start("--compare", "--time", "0.2") == 0 and np.allclose(SmallView.times[2], [0, 0, 0, 0.1, 0.2])
    assert start("--compare") == 0 and SmallView.times[4][-1] == 1
    assert start("--model", "--time", "7") == 0 and SmallView.times[-1] == [7]


@pytest.mark.parametrize("args, want", [((), ("MovingLevel", 4)), (("--join", "0"), ("MovingLevel", 0)), (("--join", "255"), ("MovingLevel", 255)), (("--join", "-1"), ("MovingLevel", -1)),
                                        (("--still",), ("StillLevel", 4))])
def test_which_level_it_is_and_which_faces_are_joined(started, args, want):
    _board, start = started
    assert start("--survey", *args) == 0 and StillLevel.made[-1] == want


def test_who_is_there_and_the_same_on_both_sides_of_compare(started, capsys):
    _board, start = started
    for args, want in (((), "medium"), (("--skill", "hard", "--gun"), "hard"), (("--empty",), None)):
        del SmallView.with_things[:]
        assert start("--compare", *args) == 0
        on_board, on_model = SmallView.with_things
        assert on_board is on_model and (on_board and on_board.skill) == want and (not on_board or (on_board.gun is not None) == ("--gun" in args))
        assert ("2 monsters and things" in capsys.readouterr().out) == (want is not None)
    assert start("--model") == 0 and "2 sent, 1 reached; 3 drawn, 0 left out" in capsys.readouterr().out


@pytest.mark.parametrize("name", quake.FILTERS)
def test_a_filter_is_the_same_on_both_sides_of_compare(started, capsys, name):
    board, start = started
    assert start("--compare", "--yaw", "100", "--filter", name) == 0
    at = board.regs[hostlink.PVR_FRAME_BASE]
    vertices, triangles = int(board.words[at]), int(board.words[at + 1])
    material = board.words[at + 4 + (vertices & 0x7FFF) * (12 if vertices >> 15 else 9) + 3 * triangles:][:8]
    assert [int(material[0]) & 0x12F, int(material[1])] == {"trilinear": [0x12F, 0], "sharper": [0x12F, 0xFFF9], "game": [0x127, 0], "squares": [0x125, 0]}[name]


def test_bench_counts_each_frame_once_with_its_own_numbers(started, capsys):
    board, start = started
    assert start("--bench", "1") == 0
    said = capsys.readouterr().out
    assert (np.diff(SmallView.times[-1]) > 0).all() and 0 <= SmallView.times[-1][0] < 0.5
    assert said.count("kB of light maps") == 2 and all(re.search(r"kB of light maps +0\.[0-5] +0\.5 +0\.5\n", half) for half in said.split("overlapped, "))
    assert board.drawn == 16 and said.count("6 frames") == 2 and "overlapped, 6" in said and "one at a time, 6" in said


def test_an_older_bitstream_and_lost_bytes_are_said(started, capsys):
    board, start = started
    board.taken = 0
    board.take_all, seen = board.take, []

    def loses_one(data):
        board.take_all(data)
        if len(data) > 10000 and not seen:
            seen.append(1)
            board.taken -= 1
    board.take = loses_one
    assert start("--compare") == 1
    assert "not taken: 1" in capsys.readouterr().out
    board.regs[hostlink.PVR_ID] = 0x5056 << 16 | 9
    assert start("--compare") == 1
    assert "form" in capsys.readouterr().out


@pytest.mark.parametrize("overlap", [False, True, "by turns"])
def test_a_row_is_of_one_frame(clock, overlap):
    link = Link(8, 0.8)
    clock.append(link)
    board = LiveBoard(link, overlap=overlap is True)

    class Walls:
        """As many walls as `yaw` says."""

        def __init__(self):
            self.models = self.left_out = 0
            self.gl = gl.GL(board)

        def draw(self, eye, yaw, pitch=0.0):
            self.gl.multi_draw_arrays([4] * yaw, np.array([(-1, 1, 0), (1, 1, 0), (1, -1, 0), (-1, -1, 0)] * yaw, float))
            self.models, self.left_out = yaw + 5, yaw + 7
            return self.gl.flush(), 0.001
    frames, rows = quake.Frames(Walls(), board), {}
    for n in range(20):
        if overlap == "by turns" and n % 3 == 0:
            board.overlap = not board.overlap
        rows |= frames.draw(None, n + 1)
    board.finish()
    rows |= frames.finished()
    assert [(rows[n].triangles, rows[n].models, rows[n].left_out) for n in range(20)] == [(2 * (n + 1), n + 6, n + 8) for n in range(20)] and not frames.made
    assert all(np.isclose(2 * timing.words / 1000, rows[timing.number].kB) for timing in board.timings)


def test_a_flyer_goes_no_faster_askew():
    for keys in ({"forward": 1}, {"forward": 1, "right": 1}, {"forward": -1, "right": 1, "up": 1}):
        flyer = quake.Flyer((0, 0, 0), 30, 40)
        flyer.move(0.5, **keys)
        assert np.isclose(np.linalg.norm(flyer.eye), 160)
    flyer.turn(0, 500)
    assert flyer.pitch == 89
