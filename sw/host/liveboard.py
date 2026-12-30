"""The board, for a program that makes its frames as it goes (gl.py), over the FT232H.

    with HostLink(link="ft245") as link:
        board = LiveBoard(link)
        gl = GL(board)
        while ...:
            board.input_at = time.perf_counter()     # keys and mouse are read now
            ...                                      # draw calls
            gl.flush()                               # returns when the next frame may begin
            board.timings[-1]                        # what the last picture took

Two ways to go about it (`overlap`):

  False   a frame is sent, drawn and shown before the next begins. Least lag; the times add up.
  True    the next frame is made and sent while this one is drawn. More frames a second if a frame takes longer
          than a refresh of the screen; and each is seen later, as it waits for the one before.

Three framebuffers: one on the screen, one that is shown next, one to draw into. Two places for frames, as the next
may be sent while one is drawn. A picture that is too much for one frame comes in batches (gl.Batch): they take turns with the two
places, so that one is sent while the one before is drawn, whether the pictures overlap or not. The board does not swap by itself: that a picture is done has to be asked for,
and that costs about a millisecond.

The display counts a refresh (FRAMES) when the vertical sync begins, and takes FB_BASE 34 lines later (TAKES). A
picture that is handed over in between replaces the one before it, which is then never seen, though the count says
that it is on the screen. So the count alone does not do; DisplayClock knows when.
"""

import collections
import time

import numpy as np

import hostlink
from hostlink import (FB_BASE, FB_CTRL, FRAME_WORDS_MAX, FRAMES, PVR_BACKGROUND, PVR_CLOCKS, PVR_CTRL, PVR_FB_BASE, PVR_FRAME_BASE, PVR_PASSED,
                      PVR_TARGET, PVR_TILES, HostLinkError)

PAGES = [0x080000, 0x100000, 0x180000]       # framebuffers: 480 lines of 1,024 words
SLOTS = [0x200000, 0x220000]                 # frames
END = 0x240000                               # from here on the memory is the program's (gl.TEXTURES is behind it)
assert FRAME_WORDS_MAX <= SLOTS[1] - SLOTS[0]
LINE = 800 / 25e6                            # seconds: rtl/video/video_timing.sv at 25 MHz
REFRESH = 525 * LINE
TAKES = 34 * LINE                            # after FRAMES has counted (line 490) the display takes FB_BASE (line 524, fb_display.sv),
TOP = 35 * LINE                              #   and the first line of the picture is on its way to the screen
TILES_X, TILES = 20, 300

Timing = collections.namedtuple("Timing", "number send draw frame lag words pc link fpga screen")
Timing.__doc__ = """Of one picture, in ms. `number`: which, from 0. `send`: until its words had gone (of batches: the sum). `draw`: the board's time, by its own count (the sum). `frame`: since the one before was
handed over (the first: since input_at). `lag`: from input_at to when its first line went to the screen (the last one goes 16 ms later). `words`: of 16 bits.
`pc`, `link`, `fpga`, `screen`: where the program was in the time of `frame`, which is their sum: outside of here; sending and asking; waiting for the drawing; waiting for a
refresh of the screen. (If pictures overlap it is the next one that is made and sent in that time.)"""


Drawing = collections.namedtuple("Drawing", "number page input_at send words last")
Drawing.__doc__ = """What the board draws now: of picture `number` a batch, and whether it is the `last`. `send` and `words`: of the picture's batches so far."""


def tiles_register(first, last, columns):
    """PVR_TILES for a run of tiles, which are counted by rows."""
    return bool(columns) << 31 | (last // TILES_X << 8 | last % TILES_X) << 16 | first // TILES_X << 8 | first % TILES_X


class DisplayClock:
    """When each refresh of the screen was counted, by the PC's clock: from what the board's counter said, and when it was asked and had answered."""

    DRIFT = 1e-4           # how far two crystals go apart, at most

    def __init__(self):
        self.low, self.high, self.at = -np.inf, np.inf, 0.0          # where the beginning of refresh 0 lies

    def saw(self, before, after, count):
        """Asked at `before`, answered by `after`: refresh number `count` had begun, and the next had not."""
        wider = self.DRIFT * (after - self.at)
        low, high = max(self.low - wider, before - (count + 1) * REFRESH), min(self.high + wider, after - count * REFRESH)
        if low > high:     # (a program that was stopped, a counter that ran over)
            low, high = before - (count + 1) * REFRESH, after - count * REFRESH
        self.low, self.high, self.at = low, high, after

    def counted(self, count):
        return (self.low + self.high) / 2 + count * REFRESH

    def unsure(self):
        return (self.high - self.low) / 2


class LiveBoard:
    TIMEOUT = 5.0          # seconds for a frame to be drawn

    def __init__(self, link, clock_mhz=500 / 6, overlap=False):
        self.link, self.clock_mhz, self.overlap = link, clock_mhz, overlap
        self.input_at = time.perf_counter()
        self.timings = collections.deque(maxlen=600)
        self.display = DisplayClock()
        self.count = 0                 # pictures so far
        self.sent = 0                  # frames so far: a picture's batches are one each
        self.clocks = 0                # what the batches took that are done of the picture that is drawn
        self.forget = True             # textures have changed: what the cache holds is old
        self.drawing = None            # a Drawing
        self.seen_in = None            # the refresh in which the picture handed over last is, or will be, seen
        self.before = None             # when the one before was handed over
        self.spent, self.since = dict.fromkeys(("pc", "link", "fpga", "screen"), 0.0), self.input_at      # Timing's last four, so far, and until when
        self.link.write(PVR_TARGET, 0)
        self.writing = 0.0             # seconds in mem_write so far, most of them often waiting for the drawing
        # Whether the bitstream has batches: one from before 2026-12-30 has no such register, and reads 0 there.
        run = tiles_register(TILES - 1, 21, True)
        self.link.write(PVR_TILES, run)
        self.batches = self.link.read(PVR_TILES) == run
        self.passed = link.read(PVR_PASSED)
        first = self._frames()
        while self._frames() < first + 2:            # (for `display`)
            pass

    def mem_write(self, addr, words):
        if addr < END:
            raise ValueError("the framebuffers and frames are there")
        began = self._was("pc")
        if self.drawing:
            self._complete()
        self.link.mem_write(addr, np.asarray(words).astype("<u2").tobytes())
        self.forget = True
        self.writing += self._was("link") - began

    def _was(self, where):
        """The time since this was last called went there. Returns the time now."""
        now = time.perf_counter()
        self.spent[where] += now - self.since
        self.since = now
        return now

    def draw_frame(self, words, background=0):
        """Send a frame and have it drawn; when this returns the next one may begin."""
        self._draw([(0, TILES - 1, None, words)], background)

    def draw_batches(self, batches, background=0):
        """The same for a picture in batches: of each its first and its last tile, whether they are by columns, and the words of its frame."""
        if not self.batches:
            raise HostLinkError("this bitstream draws no batches of tiles")
        self._draw(batches, background)

    def _draw(self, batches, background):
        input_at, page, send, sent = self.input_at, PAGES[self.count % 3], 0.0, 0
        if not self.count:                                  # (what was before the first picture, its textures for one, is not a part of it)
            self.spent, self.since = dict.fromkeys(self.spent, 0.0), input_at
        self._was("pc")
        for n, (first, last, columns, words) in enumerate(batches, 1):
            started = time.perf_counter()
            slot = SLOTS[self.sent % 2]
            self.link.mem_write(slot, np.asarray(words).astype("<u2").tobytes())
            self.link.flush()
            send += self._was("link") - started
            sent += len(words)
            if self.drawing:
                self._complete()
            writes = [(PVR_BACKGROUND, background), (PVR_FRAME_BASE, slot), (PVR_FB_BASE, page)]
            some = 0
            if columns is not None:
                writes.append((PVR_TILES, tiles_register(first, last, columns)))
                some = 1 << 2
            self.link.write_many(writes + [(PVR_CTRL, some | (3 if self.forget else 1))])
            self.link.flush()
            self._was("link")
            self.drawing, self.forget = Drawing(self.count, page, input_at, send, sent, n == len(batches)), False
            self.sent += 1
        self.count += 1
        if not self.overlap:
            self._complete()
            if time.perf_counter() - input_at < REFRESH:       # it is early: begin the next when this one is on the screen, not before
                self._wait_until_shown()

    def finish(self):
        """Have the last picture on the screen."""
        self._was("pc")
        if self.drawing:
            self._complete()
        self._wait_until_shown()

    def _frames(self):
        before = time.perf_counter()
        count = self.link.read(FRAMES)
        self.display.saw(before, time.perf_counter(), count)
        return count

    def _wait_until_shown(self):
        """Until the display has taken the picture handed over last."""
        if self.seen_in is None:
            return
        # Asked again and again until it is counted, though the time is known: only answers from just before and just after say more about it.
        while self._frames() < self.seen_in:
            pass
        while True:
            left = self.display.counted(self.seen_in) + TAKES + self.display.unsure() - time.perf_counter()
            if left <= 0:
                break
            time.sleep(min(left, REFRESH))
        self._was("screen")

    def _complete(self):
        """Wait for what is drawn, and if that is the end of a picture hand it to the display."""
        number, page, input_at, send, words, last = self.drawing
        until = time.monotonic() + self.TIMEOUT
        while True:
            busy, clocks, passed = self.link.read_many([PVR_CTRL, PVR_CLOCKS, PVR_PASSED])
            if not busy & 1:
                break
            if time.monotonic() > until:
                raise HostLinkError(f"a frame did not finish in {self.TIMEOUT:.0f} s")
        self._was("fpga")
        self.drawing = None
        if passed != self.passed:
            raise HostLinkError("the board passed over a list entry: the frame did not arrive as it was sent")
        self.clocks += clocks
        if not last:
            return
        clocks, self.clocks = self.clocks, 0
        # The one before has to be on the screen first: else it would never be, and the one before that would still be there when it is drawn into.
        self._wait_until_shown()
        self.link.write_many([(FB_BASE, page)] + ([(FB_CTRL, 1)] if self.seen_in is None else []))
        count = self._frames()
        now = self._was("link")
        # It is seen in the next refresh. Handed over within TAKES of the count (one time in fifteen, if at any time) it is seen in this one
        # already; but whether it was within cannot be told, as an answer takes as long as that. Then the lag is said a refresh too long.
        self.seen_in = count + 1
        self.timings.append(Timing(number, 1000 * send, clocks / self.clock_mhz / 1000, 1000 * (now - (self.before or input_at)),
                                   1000 * (self.display.counted(self.seen_in) + TOP - input_at), words, **{where: 1000 * spent for where, spent in self.spent.items()}))
        self.before, self.spent = now, dict.fromkeys(self.spent, 0.0)

    def picture(self):
        """What is on the screen, height x width x 3 bytes as refmodel.ModelBoard.image."""
        self.finish()
        page, stride = PAGES[(self.count - 1) % 3], self.link.fb_stride()
        rows = np.array([self.link.mem_read(page + line * stride, hostlink.SCREEN_W) for line in range(hostlink.SCREEN_H)])
        red, green, blue = rows >> 11, rows >> 5 & 63, rows & 31
        return np.stack([red << 3 | red >> 2, green << 2 | green >> 4, blue << 3 | blue >> 2], axis=-1).astype(np.uint8)
