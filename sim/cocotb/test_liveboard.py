"""Tests for sw/host/liveboard.py and the loop of quake.py on it, without a board.

The board is test_hostlink.DrawingBoard: it refuses what the real one could not take (a frame written over while it is
drawn, a register of the renderer written then, a picture drawn into that is on the screen or next). Its time goes
on with every call, and here the program's clock is the same (World): made up, but shared by the program and the thread that sends.
"""

import collections
import os
import random
import re
import sys
import threading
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
import pad  # noqa: E402
import quake  # noqa: E402
import refmodel  # noqa: E402
import test_hostlink  # noqa: E402
import test_player  # noqa: E402
from liveboard import REFRESH, DisplayClock, LiveBoard  # noqa: E402
from player import Player  # noqa: E402
from test_hostlink import DrawingBoard  # noqa: E402


class World(list):
    """Threads on a clock that is made up. Each has a time of its own, which goes on when it sleeps or uses the link; and it is always the one that is
    earliest that runs, until it is no longer. So what would be at the same time is at the same time here, and every run is the same. It has what liveboard.py uses of
    `time` and `threading`. The list: the Links, the last one is in use."""

    class Task:
        def __init__(self, now):
            self.now, self.wake, self.event = now, now, threading.Event()       # wake: when it can run again

    def __init__(self):
        self.tasks, self.main, self.over = {}, World.Task(1000.0), False
        self.tasks[threading.get_ident()] = self.main
        self.owner = None                                                       # of the Condition: there is one

    def append(self, link):
        super().append(link)
        link.world, link.began = self, self.me().now

    def me(self):
        return self.tasks[threading.get_ident()]

    def perf_counter(self):
        return self.me().now
    monotonic = perf_counter

    def sleep(self, seconds):
        me = self.me()
        assert self.owner is not me, "the other thread is kept from going on for as long as this takes"
        me.now = me.wake = me.now + seconds
        self.switch(me)
        if self:
            self[-1]._until(self[-1].now())

    def switch(self, me, gone=False):
        if self.over:
            raise SystemExit
        following = min(self.tasks.values(), key=lambda task: task.wake)
        if following.wake == np.inf:
            following, self.over = self.main, "each waits for the other"
        following.now = max(following.now, following.wake) if not self.over else following.now
        if following is not me:
            following.event.set()
            if gone:
                return
            assert me.event.wait(20)
            me.event.clear()
        if self.over:
            raise AssertionError(self.over) if me is self.main else SystemExit

    def wakes(self, task, now):
        task.wake = min(task.wake, max(now, task.now))

    # -- as `threading`
    Lock = threading.Lock

    def Condition(self):  # noqa: N802
        world = self

        class Condition:
            waits = []

            def __enter__(self):
                assert world.over or world.owner is None
                world.owner = world.me()

            def __exit__(self, *_):
                world.owner = None

            def wait(self, seconds=None):
                me = world.me()
                assert world.owner is me and (seconds is None or seconds > 0)
                world.owner, me.wake = None, np.inf if seconds is None else me.now + seconds
                self.waits.append(me)
                world.switch(me)
                self.waits.remove(me)
                me.wake, world.owner = me.now, me

            def notify_all(self):
                assert world.over or world.owner is world.me()
                for task in self.waits:
                    world.wakes(task, world.me().now)
        return Condition()

    def Thread(self, target, name, daemon):  # noqa: N802
        world, task, joins = self, World.Task(self.me().now), []

        def run():
            world.tasks[threading.get_ident()] = task
            started.set()
            task.event.wait(20)
            task.event.clear()
            try:
                if not world.over:
                    target()
            finally:
                now, task.wake = task.now, np.inf
                del world.tasks[threading.get_ident()]
                for other in joins:
                    world.wakes(other, now)
                if not world.over:
                    world.switch(task, gone=True)

        class Thread:
            real, start = threading.Thread(target=run, name=name, daemon=daemon), lambda self: (self.real.start(), started.wait(20))

            def join(self):
                if task in world.tasks.values():
                    me = world.me()
                    joins.append(me)
                    me.wake = np.inf
                    world.switch(me)
                    me.wake = me.now
        started = threading.Event()
        world.threads = getattr(world, "threads", []) + [(Thread.real, task)]
        return Thread()

    def end(self):
        self.over = self.over or "the test is over"
        for thread, task in getattr(self, "threads", []):
            task.event.set()
            thread.join(20)
            assert not thread.is_alive()


class Link(DrawingBoard):
    """And as in rtl/video: the display takes FB_BASE a little after it has counted the refresh. A frame may come in pieces, but only to a place whose frame has been begun.
    And one thread at a time: what two say at once would be mixed up on the wire."""

    def __init__(self, seed, slow, quick=0.3):
        super().__init__(random.Random(seed), slow)
        self.quick, self.user = quick, None
        self.shown_at, self.waiting = {}, set()       # `waiting`: places with a frame that the board has not begun

    def _until(self, time):
        """The board's own way there, whoever watches."""
        takes = liveboard.TAKES / REFRESH
        while self.time < time:
            before = int(self.time - takes)
            self.time = min(time, self.time + 0.05)
            if int(self.time - takes) != before and self.regs[hostlink.FB_BASE] != self.shown:
                self.shown = self.regs[hostlink.FB_BASE]
                self.pictures.append(self.in_page[self.shown])
                self.shown_at[self.pictures[-1]] = int(self.time - takes) + liveboard.TOP / REFRESH
            if self.drawing and self.time >= self.done_at:
                self.drawing = None

    def now(self):
        """In refreshes, for who asks."""
        return (self.world.perf_counter() - self.began) / REFRESH

    def _pass(self, most=0.1):
        assert self.user is None, "two threads on the link"
        self.user = self.world.me()
        takes = self.rng.random() * most
        self._until(self.now())
        self.world.sleep(takes * REFRESH)
        self._until(self.now())
        self.user = None

    def mem_write(self, addr, words):
        slot = max((at for at in liveboard.SLOTS if at <= addr < liveboard.END), default=None)
        assert slot is None or addr != slot or slot not in self.waiting, "written over a frame that has not been drawn"
        super().mem_write(addr, words)
        if slot is not None:
            self.waiting.add(slot)
            if addr != slot:
                assert addr == slot + len(self.memory[slot]) // 2
                self.memory[slot] += self.memory.pop(addr)

    def write_many(self, pairs):
        super().write_many(pairs)
        if any(addr == hostlink.PVR_CTRL for addr, _ in pairs):
            self.waiting.remove(self.regs[hostlink.PVR_FRAME_BASE])
            if self.slow < self.quick:
                self.done_at = self.time + self.slow

    def fb_stride(self):
        return 1024


@pytest.fixture
def clock(monkeypatch):
    """The World: liveboard.py's clock and threads."""
    world = World()
    monkeypatch.setattr(liveboard, "time", world)
    monkeypatch.setattr(liveboard, "threading", world)
    yield world
    world.end()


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
        board.begin()
        began.append(link.now())
        clock.sleep(link.rng.random() * 0.3 * REFRESH)    # (the program thinks)
        board.draw_frame(words, background=n)
        assert board.overlap or not board.flight
    board.finish()
    sent = [words.astype("<u2").tobytes() for words in frames]
    assert link.drawn == sent and link.pictures == sent
    assert link.regs[hostlink.PVR_BACKGROUND] == 149 and link.regs[hostlink.FB_CTRL] == 1
    # The lag, against when the board says that each came on the screen: all but the first few, when little is known of its clock yet.
    lags = np.array([timing.lag for timing in board.timings])
    right = np.array([link.shown_at[data] - at for data, at in zip(sent, began)]) * REFRESH * 1000
    # (One that the display took at once is said to be one refresh later.)
    off = np.round((lags - right) / REFRESH / 1000)
    assert len(lags) == 150 and set(off) <= {0, 1} and (off == 1).mean() < 0.2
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
        board.begin()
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
    clock.sleep(30 * REFRESH)                             # (textures, a window: not the first frame's)
    for words in some_frames(np.random.default_rng(2), 60):
        board.begin()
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
    board.finish()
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
    level = test_player.Boxes([])

    def __init__(self, board):
        self.gl, self.eyes, self.board, self.overlaps, self.filters, self.times = gl.GL(board), [], board, [], [], []

    def follow(self, solids):
        self.solids = solids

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


def in_flight(room, eye, yaw):
    return quake.Visit(room, eye, yaw, flying=True)


class FakeController:
    """Stands in for pygame's module of gamepads, and for the one gamepad that it has (the sibling's, sim/cocotb/test_walk.py)."""

    def __init__(self):
        self.there, self.known, self.axes, self.buttons, self.name = False, True, {}, set(), "a pad"

    def init(self):
        pass

    def get_count(self):
        return int(self.there)

    def is_controller(self, n):
        return self.known

    def Controller(self, n):  # noqa: N802
        return self

    def attached(self):
        return self.there

    def get_axis(self, n):
        return self.axes.get(n, 0)

    def get_button(self, n):
        return n in self.buttons


@pytest.fixture
def gamepad(monkeypatch):
    pytest.importorskip("pygame")
    import pygame._sdl2

    fake = FakeController()
    monkeypatch.setitem(sys.modules, "pygame._sdl2.controller", fake)
    monkeypatch.setattr(pygame._sdl2, "controller", fake, raising=False)
    return fake


def test_a_stick():
    assert pad.stick(0.1, -0.1) == (0, 0)                                 # at rest it is never quite in the middle
    assert np.allclose(pad.stick(0, -0.96), (0, -1)) and np.allclose(pad.stick(1, 1), (0.5 ** 0.5,) * 2)
    x, y = pad.stick(0.3, 0.4)
    assert np.isclose(y / x, 4 / 3) and np.isclose(np.hypot(x, y), (0.5 - pad.DEAD) / (pad.FULL - pad.DEAD))
    assert np.isclose(np.hypot(*pad.stick(0.3, 0.4, power=2)), np.hypot(x, y) ** 2)
    assert np.hypot(*pad.stick(pad.DEAD + 0.001, 0)) < 0.01               # no jump where it begins


def test_flying_by_the_gamepad(clock, gamepad, monkeypatch, capsys):
    """It comes when the program runs already, does what the keys do, and when it goes nobody flies on."""
    monkeypatch.setitem(os.environ, "SDL_VIDEODRIVER", "dummy")
    pygame = pytest.importorskip("pygame")
    link = Link(7, 0.5)
    clock.append(link)
    monkeypatch.setattr(quake, "time", liveboard.time)
    board = LiveBoard(link)
    room = Room(board)
    monkeypatch.setattr(pygame.key, "get_pressed", lambda: collections.defaultdict(bool))
    monkeypatch.setattr(pygame.mouse, "get_rel", lambda: (0, 0))
    full, press = pad.FULL_SCALE, lambda button: pygame.event.Event(pygame.CONTROLLERBUTTONDOWN, button=button)
    came, went = (pygame.event.Event(kind) for kind in (pygame.CONTROLLERDEVICEADDED, pygame.CONTROLLERDEVICEREMOVED))
    once = {8: came, 70: press(pygame.CONTROLLER_BUTTON_START), 75: press(pygame.CONTROLLER_BUTTON_X), 80: press(pygame.CONTROLLER_BUTTON_BACK), 90: went,
            100: pygame.event.Event(pygame.KEYDOWN, key=pygame.K_ESCAPE)}

    def events():
        n = len(room.eyes)
        gamepad.there = 8 <= n < 90
        gamepad.axes = ({pygame.CONTROLLER_AXIS_LEFTY: -full} if n < 20 else {pygame.CONTROLLER_AXIS_LEFTY: -full // 2} if n < 30 else
                        {pygame.CONTROLLER_AXIS_LEFTY: -full, pygame.CONTROLLER_AXIS_TRIGGERRIGHT: full} if n < 40 else
                        {pygame.CONTROLLER_AXIS_RIGHTX: -full} if n < 50 else {pygame.CONTROLLER_AXIS_RIGHTY: -full} if n < 54 else
                        {pygame.CONTROLLER_AXIS_LEFTX: full} if n < 60 else
                        {pygame.CONTROLLER_AXIS_LEFTY: -full} if n >= 85 else {})
        gamepad.buttons = {pygame.CONTROLLER_BUTTON_A} if 60 <= n < 65 else {pygame.CONTROLLER_BUTTON_B} if 65 <= n < 68 else set()
        return [once.pop(n)] if n in once else []
    monkeypatch.setattr(pygame.event, "get", events)
    quake.fly(room, board, in_flight(room, (10, 20, 30), 90))
    eyes, seconds = np.array(room.eyes), np.diff(room.times)
    way = np.diff(eyes, axis=0) / seconds[:, None]                        # from picture n to n + 1, a second
    speed, (aside, up) = quake.Flyer.SPEED, quake.Flyer.STICK
    assert (eyes[:8] == eyes[0]).all() and eyes[8, 1] > eyes[0, 1]        # not there yet, and then at once
    assert np.allclose(way[10:18, 1], speed) and np.allclose(way[31:38, 1], 3 * speed)                 # yaw 90: along y
    assert np.allclose(way[21:28, 1], speed * (0.5 - pad.DEAD) / (pad.FULL - pad.DEAD), rtol=1e-3)     # half way out
    assert np.allclose(way[41:48, 3], aside) and np.allclose(way[51:52, 4], up)                        # to the left, and up
    yaw = np.radians(eyes[55, 3])
    assert np.allclose(way[54:58, :3], speed * np.array([np.sin(yaw), -np.cos(yaw), 0]))               # to the right, and level
    assert np.allclose(way[61:63, 2], speed) and np.allclose(way[66, 2], -speed)
    assert (eyes[91:] == eyes[91]).all() and (way[86:88, 1] != 0).all()                                # it is gone, though the stick was out
    assert not any(room.overlaps[:70]) and all(room.overlaps[70:]) and [name for _, name in room.filters] == ["game", list(quake.FILTERS)[1]]
    assert f"--yaw {eyes[80, 3]:.0f} --pitch {eyes[80, 4]:.0f}" in capsys.readouterr().out


def test_flying_by_the_keys(clock, gamepad, monkeypatch, capsys):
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
    quake.fly(room, board, in_flight(room, (10, 20, 30), 90))
    eyes = np.array(room.eyes)
    assert np.allclose(eyes[:10], (10, 20, 30, 90, 0))
    assert (np.diff(eyes[10:30, 1]) > 0).all() and np.allclose(eyes[:, [0, 2]], (10, 30), atol=1e-6)       # yaw 90: along y
    assert (np.diff(eyes[41:60, 3]) > 0).all() and eyes[-1, 1] == eyes[31, 1]
    assert sum(room.overlaps) == 21 and all(room.overlaps[70:80] + room.overlaps[90:])
    assert not board.flight and len(link.pictures) == len(link.drawn) == 100         # (101 were asked for, one was too large)
    # The level's time is the clock's, from 0 on.
    assert room.times[0] < 0.1 and (np.diff(room.times) > 0).all() and 50 * REFRESH < room.times[-1] < 300 * REFRESH
    said = capsys.readouterr().out
    assert "not drawn" in said and "4200 triangles" in said and "keys to screen" in said


# ---- on foot and in flight -----------------------------------------------------------
WALL, DOOR = test_player.box((-1000, 200, 0), (1000, 220, 200)), ({"classname": "func_door", "angle": "-1"}, (100, -50, 0), (108, 50, 100))


class Hall(Room):
    """A floor, a wall at y 200, and a door that goes up across x 100."""

    level = test_player.Boxes([test_player.FLOOR, WALL], [DOOR])


def test_walking_and_flying_go_on_from_each_other(clock):
    clock.append(Link(7, 0.5))
    room = Hall(LiveBoard(clock[-1]))
    somebody = quake.Visit(room, (-50, 0, 46.5), 0)
    assert not somebody.flying and np.allclose(somebody.eye, (-50, 0, 46.5))
    for _ in range(12):
        somebody.move(1 / 60, forward=1)
    walked = somebody.eye.copy()
    assert walked[0] > -30 and np.isclose(walked[2], 46, atol=0.6) and not room.solids.offsets.any()
    somebody.change()
    assert somebody.flying and np.allclose(somebody.eye, walked)
    for _ in range(12):
        somebody.move(1 / 60, forward=1, up=1)
    assert np.allclose(somebody.eye - walked, np.array([1, 0, 1]) / 2 ** 0.5 * 0.2 * quake.Flyer.SPEED)
    for _ in range(12):
        somebody.move(1 / 60, forward=1, fast=True)
    assert somebody.eye[0] > 100 and room.solids.offsets[0, 2] > 10          # the door opens for who flies, too, and the view has it
    somebody.change()
    flown = somebody.eye.copy()
    assert not somebody.flying and np.allclose(flown, somebody.flyer.eye)
    for _ in range(40):
        somebody.move(1 / 60)
    assert np.isclose(somebody.eye[2], 46, atol=0.6) and somebody.player.ground   # down on the floor again
    somebody.move(1 / 60, up=1)
    assert somebody.player.speed[2] > 200
    for _ in range(60):
        somebody.move(1 / 60, up=-1)
    assert somebody.player.crouched and somebody.eye[2] < 24


@pytest.mark.parametrize("eye, stands", [((0, 0, 5), True), ((0, 0, 60), True), ((0, 192, 60), True), ((0, 195, 3), True), ((0, 0, 100), False), ((-300, 0, 88), False)])
def test_landing_where_there_is_room(clock, eye, stands):
    """Close to the floor, a wall or the ceiling a body is put where it is in nothing, about the eye: it does not fall through. In a gap that is too low it crouches."""
    clock.append(Link(7, 0.5))
    room = Hall(LiveBoard(clock[-1]))
    room.level = test_player.Boxes([test_player.FLOOR, WALL, test_player.box((-100, -100, 98), (100, 100, 130)), test_player.box((-400, -100, 58), (-200, 100, 80)),
                                    test_player.box((-400, -100, 110), (-200, 100, 130))])
    somebody = quake.Visit(room, eye, 0, flying=True)
    somebody.change()
    if eye == (0, 0, 100):                                                      # in the rock itself: there is no room
        assert somebody.flying and np.allclose(somebody.eye, eye)
        return
    player = somebody.player
    near = somebody.solids.near(player.place - 300, player.place + 300)
    assert not somebody.flying and player.crouched == (not stands) and not len(near.touching(player.place, Player.LOW, player.high))
    assert (player.place + Player.LOW <= eye).all() and (player.place + player.high >= eye).all()
    assert np.linalg.norm(somebody.eye - eye) < 47
    for _ in range(60):
        somebody.move(1 / 60)
    assert somebody.player.ground and somebody.player.place[2] > 23.9


def test_who_begins_in_rock_begins_in_flight(clock):
    clock.append(Link(7, 0.5))
    room = Hall(LiveBoard(clock[-1]))
    room.level = test_player.Boxes([test_player.box((-500, -500, -500), (500, 500, 500))])
    somebody = quake.Visit(room, (0, 0, 0), 0)
    somebody.move(1 / 60, forward=1)
    assert somebody.flying and somebody.eye[0] > 0


def test_walking_by_the_gamepad_and_the_keys(clock, gamepad, monkeypatch, capsys):
    """On foot from the start; A jumps, B crouches, Y and N fly and walk again, and the place that Back prints says which."""
    monkeypatch.setitem(os.environ, "SDL_VIDEODRIVER", "dummy")
    pygame = pytest.importorskip("pygame")
    link = Link(7, 0.5)
    clock.append(link)
    monkeypatch.setattr(quake, "time", liveboard.time)
    board = LiveBoard(link)
    room = Hall(board)
    monkeypatch.setattr(pygame.key, "get_pressed", lambda: collections.defaultdict(bool))
    monkeypatch.setattr(pygame.mouse, "get_rel", lambda: (0, 0))
    full, press = pad.FULL_SCALE, lambda button: pygame.event.Event(pygame.CONTROLLERBUTTONDOWN, button=button)
    key = lambda name: pygame.event.Event(pygame.KEYDOWN, key=name)  # noqa: E731
    once = {0: pygame.event.Event(pygame.CONTROLLERDEVICEADDED), 139: press(pygame.CONTROLLER_BUTTON_BACK), 140: press(pygame.CONTROLLER_BUTTON_Y), 160: press(pygame.CONTROLLER_BUTTON_BACK),
            161: key(pygame.K_n), 230: key(pygame.K_ESCAPE)}
    gamepad.there = True

    def events():
        n = len(room.eyes)
        gamepad.axes = {pygame.CONTROLLER_AXIS_LEFTY: -full} if n < 60 else {}
        gamepad.buttons = {pygame.CONTROLLER_BUTTON_A} if 65 <= n < 70 or 140 <= n < 160 else {pygame.CONTROLLER_BUTTON_B} if 110 <= n < 125 else set()
        return [once.pop(n)] if n in once else []
    monkeypatch.setattr(pygame.event, "get", events)
    somebody = quake.Visit(room, (-50, 0, 46.03), 0)
    quake.fly(room, board, somebody)
    eyes = np.array(room.eyes)
    assert eyes[64, 0] > 120 and np.allclose(eyes[5:65, 2], 46, atol=0.1)                                    # through the door, on the floor
    assert 80 < eyes[65:105, 2].max() < 95 and np.isclose(eyes[109, 2], 46, atol=0.1)                        # a jump
    assert eyes[124, 2] < 25 and np.isclose(eyes[139, 2], 46, atol=1)                                        # down, and up again
    assert eyes[159, 2] > 130 and np.isclose(eyes[229, 2], 46, atol=0.1) and not somebody.flying             # up in flight, and it falls when that is over
    walked, flown = [line for line in capsys.readouterr().out.splitlines() if line.startswith("--at")]
    assert "--fly" not in walked and flown.endswith("--fly")


# ---- what the frame rate is limited by -----------------------------------------------
def a_row(**what):
    return quake.Row(*[0.0] * len(quake.Row._fields))._replace(**what)


@pytest.mark.parametrize("frame, pc, link, draw, want", [
    (16.8, 5, 5, 9, None), (17.2, 5, 11, 15, None), (17.6, 5, 11, 15, "FPGA"), (30, 28, 12, 14, "PC"), (30, 12, 28, 14, "LINK"), (17.6, 5, 15, 11, "LINK"),
    (20, 16, 15, 12, "PC + LINK"), (20, 15, 16, 12, "PC + LINK"), (20, 11, 16, 15, "LINK + FPGA"), (20, 16, 9, 15, "PC + FPGA"), (20, 16, 15, 14, "PC + LINK + FPGA"),
    (45, 16, 13, 12, "PC")])
def test_what_the_limit_is(frame, pc, link, draw, want):
    rows = [a_row(frame=frame + more, pc=pc - more, link=link, draw=draw) for more in (-1, 1)]
    limit = quake.limit(rows, 1 / REFRESH)
    assert limit.what == want and np.allclose(limit[1:], (frame, pc, link, draw))
    assert quake.limit(rows, 1000 / frame).what is None                 # a lower target is met


@pytest.mark.parametrize("overlap", [False, True])
@pytest.mark.parametrize("what, slow, thinks, kilobytes, says", [("FPGA", 3.0, 0.2, 1, "LIMIT: FPGA"), ("PC", 0.3, 2.0, 1, "LIMIT: PC"), ("LINK", 0.3, 0.2, 60, "LIMIT: LINK"),
                                                                 (None, 0.2, 0.2, 1, "ON TARGET")])
def test_the_sign_in_the_window(clock, monkeypatch, overlap, what, slow, thinks, kilobytes, says):
    """A board that is slow, a program that thinks long, much to send, and none of it: the sign names it, and the parts of each frame's time are all of it, the program's and the link's."""
    monkeypatch.setitem(os.environ, "SDL_VIDEODRIVER", "dummy")
    pygame = pytest.importorskip("pygame")

    class Quick(Link):
        """It answers at once, but takes 30 kB a refresh."""

        def _pass(self, most=0.01):
            super()._pass(most)

        def mem_write(self, addr, data):
            super().mem_write(addr, data)
            self.world.sleep(len(data) / 30000 * REFRESH)
    link = Quick(12, slow, quick=9)
    clock.append(link)
    monkeypatch.setattr(quake, "time", liveboard.time)
    board, written, drawn = LiveBoard(link, overlap=overlap), [], []

    class Font:
        def render(self, text, *_):
            written.append(text)
            return pygame.Surface((8, 8))

    class Slow(Room):
        def draw(self, eye, yaw, pitch=0.0):
            self.eyes.append(eye)
            liveboard.time.sleep(thinks * REFRESH)
            board.draw_frame(np.zeros(500 * kilobytes, np.uint16))
            return gl.Stats(*[0] * len(gl.Stats._fields)), 0.001
    room = Slow(board)
    monkeypatch.setattr(pygame.font, "SysFont", lambda *_: Font())
    rect = pygame.draw.rect
    monkeypatch.setattr(pygame.draw, "rect", lambda window, colour, place: (drawn.append((colour, place)), rect(window, colour, place)))
    monkeypatch.setattr(pygame.event, "get", lambda: [pygame.event.Event(pygame.QUIT)] if len(room.eyes) == 60 else [])
    monkeypatch.setattr(LiveBoard, "clock_mhz", property(lambda self: 1000 / (slow * REFRESH * 1e6), lambda self, _: None), raising=False)
    quake.fly(room, board, in_flight(room, (0, 0, 0), 0))
    signs = [text for text in written if text.startswith(("LIMIT", "ON"))]
    assert len(signs) == 4 and all(sign.startswith(says) for sign in signs)
    assert {colour for colour, place in drawn if place[:2] == (0, 0)} == {quake.SIGNS[what]}
    for timing in board.timings:
        assert np.isclose(timing.pc + timing.held, timing.frame) and np.isclose(timing.link + timing.fpga + timing.screen + timing.idle, timing.frame) and min(timing[6:]) >= -1e-9
    frame, *_, pc, held, sending, fpga, screen, idle = np.array([timing[3:] for timing in list(board.timings)[8:]]).mean(axis=0) / 1000 / REFRESH            # in refreshes
    assert np.isclose(pc, thinks, atol=0.05) and kilobytes / 30 < sending < kilobytes / 30 + 0.4        # (Link takes up to 0.4 to begin)
    longest = max(thinks, kilobytes / 30, slow)
    if overlap:
        assert max(longest, 1) - 0.02 < frame < max(longest + 0.45, 1.05)
    else:
        assert np.isclose(idle, thinks, atol=0.05) and longest + 0.2 < frame < thinks + kilobytes / 30 + max(slow, 1) + 0.6
    # The bars: where the FPGA's begins, and that all of it is in the window.
    ends = [(place[0], place[0] + place[2]) for colour, place in drawn if colour in quake.PARTS.values()]
    assert len(ends) == 12 and all(12 <= start <= end <= 549 for start, end in ends)
    of_fpga, of_link = ([place for colour, place in drawn if colour == quake.PARTS[name]][-1] for name in ("FPGA", "LINK"))
    assert of_fpga[0] == 12 if overlap else abs(of_fpga[0] - of_link[0] - of_link[2]) < 2.5


# ---- the thread that sends -----------------------------------------------------------
class Wire(Link):
    """A link that takes 100 kB a refresh, half as many as the FT232H, and is as quick as that to answer (0.8 ms, more or less) and to begin (less than 0.2 ms)."""

    def __init__(self, seed, slow, kilobytes=100, quick=9, whole=None):
        """`slow`: refreshes for a frame; with `whole`, for one of so many kB, and less for a smaller one."""
        super().__init__(seed, slow, quick)
        self.kilobytes, self.sending, self.whole = kilobytes, [], whole

    def _pass(self, most=0.1):
        super()._pass(0.01 if most == 0.4 else most)

    def write_many(self, pairs):
        super().write_many(pairs)
        if any(addr == hostlink.PVR_CTRL for addr, _ in pairs):
            size = len(self.memory[self.regs[hostlink.PVR_FRAME_BASE]]) / 1000
            self.done_at = self.time + self.rng.uniform(0.97, 1) * self.slow * (size / self.whole if self.whole else 1)
            self.regs[hostlink.PVR_CLOCKS] = (self.done_at - self.time) * REFRESH * 500e6 / 6

    def read_many(self, addrs):
        return [self.regs[hostlink.PVR_CLOCKS] if addr == hostlink.PVR_CLOCKS else value for addr, value in zip(addrs, super().read_many(addrs))]

    def mem_write(self, addr, data):
        began = self.now()
        super().mem_write(addr, data)
        self.world.sleep(len(data) / 1000 / self.kilobytes * REFRESH)
        self.sending.append((began, self.now(), len(data)))


def go(clock, link, thinks, kilobytes, count=60, begin=True, batches=1):
    """Pictures of so many kB, each thought about for so many refreshes. `batches`: how many, or the part of the words that each has. Returns the means of the Timings, the
    first ones left out, and the board."""
    parts = np.ones(batches) / batches if isinstance(batches, int) else np.array(batches)
    clock.append(link)
    with LiveBoard(link, overlap=True) as board:
        for n in range(count):
            if begin:
                board.begin()
            else:
                board.input_at = clock.perf_counter()
            clock.sleep(thinks * REFRESH)
            words = [np.full(int(500 * kilobytes * part), n, np.uint16) for part in parts]
            if batches == 1:
                board.draw_frame(words[0])
            else:
                cuts = np.linspace(0, 300, len(parts) + 1).astype(int)
                board.draw_batches([(int(gl.AT_PLACE[first]), int(gl.AT_PLACE[last - 1]), True, its) for first, last, its in zip(cuts, cuts[1:], words)])
        board.finish()
    assert len(link.pictures) == count == len(board.timings)
    rows = list(board.timings)[10:]
    return types.SimpleNamespace(**{name: np.mean([getattr(row, name) for row in rows]) / 1000 / REFRESH for name in liveboard.Timing._fields[1:]}), board


@pytest.mark.parametrize("thinks, kilobytes, slow, batches", [(1.5, 150, 1.4, 1), (1.4, 150, 0.75, 2), (0.9, 165, 0.7, 2), (0.5, 50, 2.0, 1), (0.5, 180, 0.6, 3), (2.0, 50, 0.5, 1),
                                                              (0.4, 40, 0.6, 1), (0.8, 75, 0.8, 1)])
def test_a_frame_takes_as_long_as_the_longest_of_the_three(clock, thinks, kilobytes, slow, batches):
    took, _ = go(clock, Wire(31, slow), thinks, kilobytes, batches=batches)
    assert max(thinks, kilobytes / 100, 0.97 * slow * batches, 1) - 0.02 < took.frame < max(thinks + 0.02, 1.1 * kilobytes / 100 + 0.15, slow * batches + 0.1, 1.03)


@pytest.mark.parametrize("thinks, kilobytes, slow, gains", [(0.3, 30, 2.5, 1.5), (0.2, 160, 0.5, 1.2), (0.2, 20, 0.3, 0.7), (2.0, 30, 0.5, 0)])
def test_begin_waits_as_long_as_nothing_is_lost(clock, thinks, kilobytes, slow, gains):
    """As many pictures a second as without it, and each is seen sooner, by so many refreshes."""
    without, _ = go(clock, Wire(32, slow), thinks, kilobytes, begin=False)
    took, _ = go(clock, Wire(32, slow), thinks, kilobytes)
    assert slow > 0.3 or without.screen > 0.4                           # (what is drawn at once waits for the screen)
    assert took.frame < 1.03 * without.frame and took.lag < without.lag - gains + 0.05
    # At the least: made, sent and drawn, and then the screen is waited for, one refresh at most; and it is begun a little early, and asked for.
    assert took.lag < thinks + kilobytes / 100 + slow + 1 + LiveBoard.MARGIN / REFRESH + 0.3


def test_a_large_batch_and_a_small_one(clock):
    """As the game's fullest views are: when both are sent, the next picture has a third place to go to while the large one is still drawn."""
    took, _ = go(clock, Wire(37, 1.2, whole=120), 0.5, 120, batches=(0.9, 0.1))
    assert took.frame < 1.55


def test_a_batch_is_drawn_while_the_next_is_sent(clock):
    link = Wire(33, 1.0)
    drawn, write = [], link.write_many
    link.write_many = lambda pairs: (write(pairs), drawn.append(link.now()) if any(addr == hostlink.PVR_CTRL for addr, _ in pairs) else None)
    took, _ = go(clock, link, 0.1, 200, count=20, batches=2)
    beside = sum(max(min(end, at + 1) - max(began, at), 0) for began, end, size in link.sending for at in drawn)
    assert beside > 0.7 * sum(end - began for began, end, _ in link.sending) and took.frame < 2.35


def test_the_last_words_for_a_place_are_the_ones_that_stay(clock):
    """Whether they have to wait for a drawing or not; a frame that was not drawn after all is no matter."""
    link = Wire(34, 1.5)
    clock.append(link)
    rng, right = np.random.default_rng(34), {}
    seen, write = [], link.write_many

    def begins(pairs):
        write(pairs)
        if any(addr == hostlink.PVR_CTRL for addr, _ in pairs):
            seen.append({at: words for at, words in link.memory.items() if at >= liveboard.END})
    link.write_many, wanted = begins, []
    with LiveBoard(link, overlap=True) as board:
        for n in range(80):
            for at in rng.integers(0, 3, rng.integers(0, 4)):
                words = np.array([n, at], np.uint16)
                board.mem_write(liveboard.END + 16 * int(at), words)
                right[liveboard.END + 16 * int(at)] = words.tobytes()
                words += 1                                          # (the program goes on with its array)
                clock.sleep(rng.random() * REFRESH)
            if rng.random() < 0.8:
                wanted.append(dict(right))
                board.draw_frame(np.zeros(400, np.uint16))
            clock.sleep(rng.random() * rng.choice([0.1, 4]) * REFRESH)
    assert len(seen) >= len(wanted) - 3 and seen == wanted[:len(seen)] and len(seen) > 50


@pytest.mark.parametrize("where", ["begin", "draw_frame", "mem_write", "finish"])
def test_what_goes_wrong_in_the_thread_is_the_program_s_to_know(clock, where):
    link = Wire(35, 0.5)
    clock.append(link)
    with LiveBoard(link, overlap=True) as board:
        for _ in range(12):
            board.begin()
            board.draw_frame(np.zeros(400, np.uint16))
        link.regs[hostlink.PVR_PASSED] += 1
        if where in ("begin", "draw_frame"):                        # (while it waits, with pictures on their way that will never be done)
            board.draw_frame(np.zeros(400, np.uint16))
        if where == "mem_write":
            clock.sleep(9 * REFRESH)
        with pytest.raises(hostlink.HostLinkError, match="passed over"):
            if where == "mem_write":
                board.mem_write(liveboard.END, [1])
                board.draw_frame(np.zeros(400, np.uint16))
            elif where == "draw_frame":
                for _ in range(4):
                    board.draw_frame(np.zeros(400, np.uint16))
            else:
                getattr(board, where)()
    assert not board.thread.real.is_alive()


def test_it_ends_between_two_commands(clock):
    """The program goes wrong while pictures are on their way: the thread is done with the link before that is closed."""
    link = Wire(36, 2.0)
    clock.append(link)
    with pytest.raises(ZeroDivisionError), LiveBoard(link, overlap=True) as board:
        for _ in range(3):
            board.draw_frame(np.zeros(100000, np.uint16))
        1 / 0
    said = len(link.sending), link.now()
    assert link.user is None and board.flight
    clock.sleep(20 * REFRESH)
    assert len(link.sending) == said[0]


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
    quake.fly(room, board, in_flight(room, (0, 0, 0), 0), filter="game")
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
    began = link.now()
    quake.fly(room, board, in_flight(room, (10, 20, 30), 90), minutes=0.05)
    assert 3 <= (link.now() - began) * REFRESH < 3.1
    yaws = np.array(room.eyes)[:, 3]
    assert (yaws[:50] == 90).all() and (np.diff(yaws[49:]) != 0).all() and grabs == [True]
    assert not board.flight and link.pictures == link.drawn and "0.05 minutes are over" in capsys.readouterr().out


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
    quake.fly(room, board, in_flight(room, (0, 0, 0), 0))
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


@pytest.mark.parametrize("args, overlap, flying, target", [((), True, False, 1 / REFRESH), (("--no-overlap", "--fly"), False, True, 1 / REFRESH), (("--overlap", "--target", "40"), True, False, 40),
                                                           (("--target", "100"), True, False, 1 / REFRESH)])
def test_how_it_begins(started, monkeypatch, args, overlap, flying, target):
    """On foot, and with pictures that overlap, if nothing else is said; and no target is higher than the screen's."""
    _board, start = started
    seen = []
    monkeypatch.setattr(quake, "Visit", lambda view, eye, yaw, pitch, flying, inside: flying)
    monkeypatch.setattr(quake, "inside_of", lambda level: None)
    monkeypatch.setattr(quake, "fly", lambda view, board, *how: seen.append((board.overlap, *how)))
    assert start(*args) == 0 and seen == [(overlap, flying, 5, "game", target)]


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


@pytest.mark.parametrize("overlap", [False, True])
def test_waiting_to_write_a_light_map_is_not_choosing(clock, overlap):
    """The PC thinks for a fifth of a refresh; that it has to wait for the drawing then, before it may write, is the FPGA's."""
    link = Link(8, 2.0, quick=9)
    clock.append(link)
    board = LiveBoard(link, overlap=overlap)

    class Flickers:
        models = left_out = 0

        def draw(self, eye, yaw, pitch=0.0):
            started = liveboard.time.perf_counter()
            liveboard.time.sleep(0.2 * REFRESH)
            board.mem_write(liveboard.END, np.zeros(100, np.uint16))
            choose = liveboard.time.perf_counter() - started
            board.draw_frame(np.zeros(500, np.uint16))
            return gl.Stats(*[0] * len(gl.Stats._fields)), choose
    frames, rows = quake.Frames(Flickers(), board), {}
    for _ in range(20):
        board.begin()
        rows |= frames.draw(None, 0)
    board.finish()
    rows |= frames.finished()
    assert len(rows) == 20 and np.allclose([row.choose for row in rows.values()], 200 * REFRESH, atol=20 * REFRESH)
    assert np.mean([row.fpga for row in rows.values()]) > 1500 * REFRESH


def test_a_flyer_goes_no_faster_askew():
    for keys in ({"forward": 1}, {"forward": 1, "right": 1}, {"forward": -1, "right": 1, "up": 1}):
        flyer = quake.Flyer((0, 0, 0), 30, 40)
        flyer.move(0.5, **keys)
        assert np.isclose(np.linalg.norm(flyer.eye), 160)
    flyer.turn(0, 500)
    assert flyer.pitch == 89
