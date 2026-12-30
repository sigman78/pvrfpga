"""The board, for a program that makes its frames as it goes (gl.py), over the FT232H.

    with HostLink(link="ft245") as link, LiveBoard(link, overlap=True) as board:
        gl = GL(board)
        while ...:
            board.begin()          # waits until a new picture is of use
            ...                    # read keys and mouse; draw calls
            gl.flush()             # hands the picture over
            board.timings[-1]      # what the last one that is done took

Two ways to go about it (`overlap`):

  False   a picture is sent, drawn and shown before flush() returns. The times add up.
  True    a thread sends one picture and has it drawn while the program makes the next. A frame takes as long as the longest of the three: making, sending, drawing.

Everything that goes over the link while pictures are on their way is done by the thread, a step at a time (_step): the link has no room for two. Python runs one thread at a time, but
what waits for the USB does not count: neither slows the other (docs/hist/2026-12-30-sending-thread.md).

Three framebuffers: one on the screen, one that is shown next, one to draw into. Three places for frames: one is drawn, one waits for that, one is being
sent. A picture that is too much for one frame comes in batches (gl.Batch), each a frame of its own. The board does not begin the next frame by itself, nor swap:
whether a frame is done has to be asked for, and that costs about a millisecond.

A texture that is changed (mem_write) belongs to the next picture: it is written when everything before that is drawn.

The more pictures are on their way, the later is each of them seen. So begin() waits as long as nothing is lost by it: it works out from the last pictures when the link, the board and the
screen will be free for a new one.

The display counts a refresh (FRAMES) when the vertical sync begins, and takes FB_BASE 34 lines later (TAKES). A
picture that is handed over in between replaces the one before it, which is then never seen, though the count says
that it is on the screen. So the count alone does not do; DisplayClock knows when.
"""

import collections
import threading
import time

import numpy as np

import hostlink
from hostlink import (FB_BASE, FB_CTRL, FRAME_WORDS_MAX, FRAMES, PVR_BACKGROUND, PVR_CLOCKS, PVR_CTRL, PVR_FB_BASE, PVR_FRAME_BASE, PVR_PASSED,
                      PVR_TARGET, PVR_TILES, HostLinkError)

PAGES = [0x080000, 0x100000, 0x180000]       # framebuffers: 480 lines of 1,024 words
SLOTS = [0x200000, 0x220000, 0x240000]       # frames
END = 0x260000                               # from here on the memory is the program's (gl.TEXTURES is behind it)
assert FRAME_WORDS_MAX <= SLOTS[1] - SLOTS[0]
LINE = 800 / 25e6                            # seconds: rtl/video/video_timing.sv at 25 MHz
REFRESH = 525 * LINE
TAKES = 34 * LINE                            # after FRAMES has counted (line 490) the display takes FB_BASE (line 524, fb_display.sv),
TOP = 35 * LINE                              #   and the first line of the picture is on its way to the screen
TILES_X, TILES = 20, 300

Timing = collections.namedtuple("Timing", "number send draw frame lag words pc held link fpga screen idle")
Timing.__doc__ = """Of one picture, in ms. `number`: which, from 0. `send`: until its words had gone (of batches: the sum). `draw`: the board's time, by its own count (the sum). `frame`: since the one before was
handed over (the first: since input_at). `lag`: from input_at to when its first line went to the screen (the last one goes 16 ms later). `words`: of 16 bits.
Where the time of `frame` went, twice. For the program: `pc`, outside of here, and `held`, in here. On the link: `link`, sending and asking; `fpga`, nothing to do until something is drawn;
`screen`, nothing until the screen is refreshed; `idle`, nothing at all. Each time the parts are all of `frame`. (If pictures overlap, it is later ones that are made and sent in that time.)"""


class Picture:
    """One on its way. `batches`: (first tile, last tile, by columns, bytes) of each. `writes`: what is to be in the memory first. The times: when it was made, when its sending
    began and ended, when the board began it and was done. Seconds, of its batches so far: `send`; `draws`, each
    by the board's count; `drew`, until the PC knew that they were done."""

    def __init__(self, number, batches, background, input_at, made_at):
        self.number, self.batches, self.background, self.input_at, self.made_at = number, batches, background, input_at, made_at
        self.writes, self.send, self.draws, self.drew = [], 0.0, [], 0.0
        self.send_at = self.sent_at = self.draw_at = self.drawn_at = None

    def bytes(self):
        return sum(len(data) for *_, data in self.batches)


Sent = collections.namedtuple("Sent", "picture n slot")
Sent.__doc__ = "Batch number `n` of a picture, and where in the memory it is."


class Laps:
    """Where a thread's time goes: enter(what) says what it does from now on."""

    def __init__(self, *names):
        self.lock, self.names, self.now = threading.Lock(), names, names[0]
        self.begin(time.perf_counter())

    def begin(self, at):
        self.spent, self.since = dict.fromkeys(self.names, 0.0), at

    def enter(self, what):
        with self.lock:
            now = time.perf_counter()
            self.spent[self.now] += now - self.since
            self.now, self.since = what, now
        return now

    def take(self, now):
        """The seconds of each since this was last called, until `now`."""
        with self.lock:
            spent = self.spent
            spent[self.now] += now - self.since
            self.begin(now)
        return spent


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
    PIECE = 32768          # bytes that are sent at once while something else is waited for: after them it is looked at again
    MARGIN = 0.006         # seconds that begin() is early: with less, pictures are lost where two of the three take about as long; with more, each is seen later
    LAST = 8               # so many pictures say how long the next one takes

    def __init__(self, link, clock_mhz=500 / 6, overlap=False):
        self.link, self.clock_mhz, self.overlap = link, clock_mhz, overlap
        self.input_at = time.perf_counter()
        self.timings = collections.deque(maxlen=600)
        self.display, self.counted = DisplayClock(), 0
        self.count = 0                 # pictures so far
        self.writing = 0.0             # seconds in mem_write so far, on the link
        self.writes = []               # what was given to it for the next picture
        self.mine, self.its = Laps("pc", "held"), Laps("idle", "link", "fpga", "screen")
        # What both threads look at. Only the program adds to these, and only the thread takes from them.
        self.changed = threading.Condition()
        self.flight = collections.deque()      # the pictures that are not handed to the display yet
        self.unsent = collections.deque()      # those of them that are not all sent
        self.thread, self.closing, self.error = None, False, None
        # The thread's own.
        self.free, self.place = list(SLOTS), None       # places for frames; the one that is being sent to
        self.batch = self.offset = 0           # how far the first of `unsent` is sent
        self.sent = collections.deque()        # each a Sent: what the board can begin
        self.drawing = self.ask_at = None      # a Sent; and when to ask whether it is done, if there is something else to do
        self.draws = []                        # what the batches of the last picture took
        self.drawn = None                      # a picture that the display can have when it has taken the one before
        self.seen_in = None                    # the refresh in which the picture handed over last is, or will be, seen
        self.before = None                     # when the one before was handed over
        self.took = {name: collections.deque(maxlen=self.LAST) for name in ("make", "first", "send", "draw", "drew", "last")}
        self.link.write(PVR_TARGET, 0)
        # Whether the bitstream has batches: one from before 2026-12-30 has no such register, and reads 0 there.
        run = tiles_register(TILES - 1, 21, True)
        self.link.write(PVR_TILES, run)
        self.batches = self.link.read(PVR_TILES) == run
        self.passed = link.read(PVR_PASSED)
        first = self._frames()
        while self._frames() < first + 2:            # (for `display`)
            pass
        self.forget = True             # textures have changed: what the cache holds is old

    def __enter__(self):
        return self

    def __exit__(self, *_what):
        self.close()

    def close(self):
        """End the thread, between two steps: before the link is closed."""
        with self.changed:
            self.closing = True
            self.changed.notify_all()
        if self.thread:
            self.thread.join()

    # -- for the program
    def begin(self):
        """Wait until a new picture is of use, and note the time: keys and mouse are to be read now."""
        with self.changed:
            self.mine.enter("held")
            while self.overlap and (left := self._of_use_at() - time.perf_counter()) > 0:
                self._well()
                self.changed.wait(left)
            self._well()
        self.input_at = self.mine.enter("pc")

    def mem_write(self, addr, words):
        """Words for the memory, before the next picture. If nothing is on its way they are written now, else when all before it is drawn."""
        if addr < END:
            raise ValueError("the framebuffers and frames are there")
        data = np.asarray(words).astype("<u2").tobytes()             # (a copy: the program may change its own)
        if self.flight or self.writes:                                # (those that wait already come first: they may be for the same place)
            self.writes.append((addr, data))
            return
        self._well()
        began = self.mine.enter("held")
        self.its.enter("link")
        self.link.mem_write(addr, data)
        self.forget = True
        self.its.enter("idle")
        self.writing += self.mine.enter("pc") - began

    def draw_frame(self, words, background=0):
        """Send a frame and have it drawn."""
        self._draw([(0, TILES - 1, None, words)], background)

    def draw_batches(self, batches, background=0):
        """The same for a picture in batches: of each its first and its last tile, whether they are by columns, and the words of its frame."""
        if not self.batches:
            raise HostLinkError("this bitstream draws no batches of tiles")
        self._draw(batches, background)

    def _draw(self, batches, background):
        batches = [(first, last, columns, np.asarray(words).astype("<u2").tobytes()) for first, last, columns, words in batches]
        with self.changed:
            if not self.count:                              # (what was before the first picture, its textures for one, is not a part of it)
                self.mine.begin(self.input_at)
                self.its.begin(self.input_at)
            picture = Picture(self.count, batches, background, self.input_at, self.mine.enter("held"))
            while len(self.flight) > 2 or any(other.send_at is None for other in self.flight):
                self._well()
                self.changed.wait()
            self._well()
            picture.writes, self.writes = self.writes, []
            self.flight.append(picture)
            self.unsent.append(picture)
            self.count += 1
            if not self.thread:
                self.thread = threading.Thread(target=self._run, name="LiveBoard", daemon=True)
                self.thread.start()
            self.changed.notify_all()
        if not self.overlap:
            self._all_done()
            if time.perf_counter() - picture.input_at < REFRESH:       # it is early: begin the next when this one is on the screen, not before
                self._on_the_screen()
        self.mine.enter("pc")

    def finish(self):
        """Have the last picture on the screen."""
        self.mine.enter("held")
        self._all_done()
        self._on_the_screen()
        self.mine.enter("pc")

    def _well(self):
        if self.error:
            raise self.error

    def _all_done(self):
        """Wait until every picture is handed to the display. The link is the program's then."""
        with self.changed:
            while self.flight:
                self._well()
                self.changed.wait()
            self._well()

    def _on_the_screen(self):
        """Wait until the display has taken the picture handed over last."""
        self.its.enter("screen")
        while (left := self._until_shown()) > 0:
            time.sleep(min(left, REFRESH))
        self.its.enter("idle")

    def _of_use_at(self):
        """When to begin a new picture: the latest time by which nothing is lost. It is worked out for each of those on their way when it will be sent, drawn and
        on the screen, by what the last ones took."""
        if not all(self.took.values()):
            return 0.0
        # Those on their way may be as quick as the quickest of the last ones, and the new one as slow as the slowest: early is better than late.
        first, send, draw, last = (min(self.took[name]) for name in ("first", "send", "draw", "last"))
        now = link = board = time.perf_counter()
        screen = self.display.counted(self.seen_in) + TAKES if self.seen_in is not None else now       # when the display takes the last one handed over
        for picture in self.flight:
            began = picture.send_at or link
            link = picture.sent_at or max(began + send, now)
            drawn = picture.drawn_at or max((picture.draw_at or max(began + first, board)) + draw, link + last, now)
            board = max(drawn, screen)                                                   # (its framebuffer is handed over, and there is one for the next)
            screen += REFRESH * max(int(np.ceil((board - screen) / REFRESH)), 1)
        # The new one could be done at `done`, whichever of the three it has to wait for: the board, the link, or the screen, which wants one a refresh.
        soonest = now + min(self.took["make"])
        done = max(max(board, soonest + first) + draw, max(link, soonest) + send + last, screen + REFRESH)
        make, first, send, drew, last = (max(self.took[name]) for name in ("make", "first", "send", "drew", "last"))
        return done - make - max(first + drew, send + last) - self.MARGIN

    # -- the thread
    def _run(self):
        try:
            while True:
                left = self._step()
                with self.changed:
                    if self.closing:
                        return
                    if left is None and not self.unsent:
                        self.changed.wait()
                    elif left:
                        self.changed.wait(left)
        except BaseException as error:  # noqa: BLE001 (it is the program's to know)
            with self.changed:
                self.error = error
                self.changed.notify_all()

    def _step(self):
        """Do the next thing on the link. Returns 0; or if there is nothing to do now, for how many seconds, or None: until there is another picture."""
        shown = self._until_shown() if self.drawn else None
        if self.drawn and shown <= 0:
            self._hand_over()
            return 0
        sends = self.unsent and (self.place is not None or self.free)
        if self.drawing:
            left = self.ask_at - time.perf_counter()
            if left <= 0:
                self.its.enter("link" if sends else "fpga")
                self._ask()
                return 0
            if not sends:
                self.its.enter("fpga")
                return left
        if self.sent and not self.drawing and self.sent[0].picture.writes:
            self._write(self.sent[0].picture)
            return 0
        if self.sent and not self.drawing and not self.drawn:
            self.its.enter("link")
            self.link.write_many(self._start())
            self.link.flush()
            return 0
        if sends:
            self._send()
            return 0
        self.its.enter("screen" if self.drawn else "idle")
        return shown

    def _send(self):
        """A piece of the first batch that is not sent; all of it if nothing else is waited for."""
        began, picture = self.its.enter("link"), self.unsent[0]
        if picture.send_at is None:
            with self.changed:
                picture.send_at = began
                self.changed.notify_all()
        if self.place is None:
            self.place, self.offset = self.free.pop(0), 0
        data = picture.batches[self.batch][3]
        piece = memoryview(data)[self.offset:self.offset + self.PIECE if self.drawing or self.drawn else None]
        self.link.mem_write(self.place + self.offset // 2, piece)
        self.link.flush()
        now = time.perf_counter()
        picture.send += now - began
        self.offset += len(piece)
        if self.offset < len(data):
            return
        if not self.batch:
            self._took("first", now - picture.send_at)
        self.sent.append(Sent(picture, self.batch, self.place))
        self.place = None
        self.batch += 1
        if self.batch == len(picture.batches):
            self._took("send", now - picture.send_at)
            self._took("make", picture.made_at - picture.input_at)
            self.batch, picture.sent_at = 0, now
            self.unsent.popleft()

    def _took(self, what, seconds):
        with self.changed:
            self.took[what].append(seconds)

    def _write(self, picture):
        self.its.enter("link")
        for addr, data in picture.writes:
            self.link.mem_write(addr, data)
        self.link.flush()
        picture.writes, self.forget = [], True

    def _start(self):
        """The registers that have the board begin the next batch."""
        self.drawing = picture, n, slot = self.sent.popleft()
        now = time.perf_counter()
        picture.draw_at = picture.draw_at or now
        first, last, columns, _data = picture.batches[n]
        # Answers before it can be done would say nothing. The same batch of the picture before took about as long: its part of the words says less, as much of the time goes by tiles.
        self.ask_at = now + (0.95 * self.draws[n] if len(self.draws) == len(picture.batches) else 0.0)
        writes = [(PVR_BACKGROUND, picture.background), (PVR_FRAME_BASE, slot), (PVR_FB_BASE, PAGES[picture.number % 3])]
        some = 0
        if columns is not None:
            writes.append((PVR_TILES, tiles_register(first, last, columns)))
            some = 1 << 2
        writes.append((PVR_CTRL, some | (3 if self.forget else 1)))
        self.forget, self.started_at = False, now
        return writes

    def _ask(self):
        """Whether the board is done with what it draws."""
        before = time.perf_counter()
        busy, clocks, passed, count = self.link.read_many([PVR_CTRL, PVR_CLOCKS, PVR_PASSED, FRAMES])
        now = time.perf_counter()
        self._saw(before, now, count)
        if busy & 1:
            if now > self.started_at + self.TIMEOUT:
                raise HostLinkError(f"a frame did not finish in {self.TIMEOUT:.0f} s")
            self.ask_at = now + (0.0005 if self.unsent else 0)         # (a piece is sent in between, if there is one)
            return
        picture, n, slot = self.drawing
        self.drawing = None
        self.free.append(slot)
        if passed != self.passed:
            raise HostLinkError("the board passed over a list entry: the frame did not arrive as it was sent")
        picture.draws.append(clocks / self.clock_mhz / 1e6)
        picture.drew += now - self.started_at
        if n == len(picture.batches) - 1:
            picture.drawn_at, self.drawn = now, picture
            self.draws = picture.draws
            self._took("draw", sum(picture.draws))
            self._took("drew", picture.drew)
            self._took("last", now - self.started_at)

    def _hand_over(self):
        """The picture that is drawn to the display, and the board to the next one if that can begin.
        The one before is on the screen: else it would never be, and the one before that would still be there when it is drawn into."""
        self.its.enter("link")
        picture, self.drawn = self.drawn, None
        writes = [(FB_BASE, PAGES[picture.number % 3])] + ([(FB_CTRL, 1)] if self.seen_in is None else [])
        if self.sent and not self.sent[0].picture.writes:
            writes += self._start()
        self.link.write_many(writes)
        count = self._frames()
        now = time.perf_counter()
        # It is seen in the next refresh. Handed over within TAKES of the count (one time in fifteen, if at any time) it is seen in this one
        # already; but whether it was within cannot be told, as an answer takes as long as that. Then the lag is said a refresh too long.
        self.seen_in = count + 1
        with self.changed:
            self.timings.append(Timing(picture.number, 1000 * picture.send, 1000 * sum(picture.draws), 1000 * (now - (self.before or picture.input_at)),
                                       1000 * (self.display.counted(self.seen_in) + TOP - picture.input_at), picture.bytes() // 2,
                                       **{where: 1000 * spent for laps in (self.mine, self.its) for where, spent in laps.take(now).items()}))
            self.before = now
            self.flight.popleft()
            self.changed.notify_all()

    # -- the display
    def _frames(self):
        before = time.perf_counter()
        count = self.link.read(FRAMES)
        self._saw(before, time.perf_counter(), count)
        return count

    def _saw(self, before, after, count):
        self.display.saw(before, after, count)
        self.counted = count

    def _until_shown(self):
        """For how many seconds the display will not have taken the picture handed over last; 0: it has."""
        if self.seen_in is None:
            return 0.0
        now = time.perf_counter()
        if self.counted < self.seen_in:
            # Asked from when it can be counted until it is, though the time is known: only answers from just before and just after say more about it.
            early = self.display.counted(self.seen_in) - self.display.unsure() - now
            if early > 0:
                return early
            if self._frames() < self.seen_in:
                return 1e-5
            now = time.perf_counter()
        return max(self.display.counted(self.seen_in) + TAKES + self.display.unsure() - now, 0.0)

    def picture(self):
        """What is on the screen, height x width x 3 bytes as refmodel.ModelBoard.image."""
        self.finish()
        page, stride = PAGES[(self.count - 1) % 3], self.link.fb_stride()
        rows = np.array([self.link.mem_read(page + line * stride, hostlink.SCREEN_W) for line in range(hostlink.SCREEN_H)])
        red, green, blue = rows >> 11, rows >> 5 & 63, rows & 31
        return np.stack([red << 3 | red >> 2, green << 2 | green >> 4, blue << 3 | blue >> 2], axis=-1).astype(np.uint8)
