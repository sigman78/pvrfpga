"""The reference model in the board's place, for a program that makes frames
(gl.py): it has a memory, and draws a frame out of it.

    board = ModelBoard()
    gl = GL(board)
    ...                       # textures, draw calls, gl.flush()
    board.image               # height x width x 3 bytes: the picture the board would show
    board.counts              # what the drawing took: quads, setups, blocks ...

A picture may come in batches (gl.Batch), which are drawn one after the other. Every frame's tile lists are compared with those the
model makes itself. If one is not the same, or the frame is none, or a tile is in no batch or in two, that is an error.
"""

import struct
import subprocess
import tempfile
from pathlib import Path

import numpy as np

PVR_REF = Path(__file__).resolve().parents[2] / "build/ref/pvr_ref"        # make ref builds it
MEMORY = 1 << 24       # words
TILES = 300


class ModelBoard:
    batches = True         # there is draw_batches()

    def __init__(self, program=PVR_REF):
        self.program = Path(program)
        if not self.program.exists():
            raise FileNotFoundError(f"{self.program} is not there: `make ref` builds it")
        self.memory = np.zeros(MEMORY, "<u2")
        self.first, self.end = MEMORY, 0          # what of it was written
        self.image, self.counts = None, {}

    def mem_write(self, addr, words):
        words = np.asarray(words, "<u2")
        if addr < 0 or addr + len(words) > MEMORY:
            raise ValueError("beyond the memory")
        self.memory[addr:addr + len(words)] = words
        self.first, self.end = min(self.first, addr), max(self.end, addr + len(words))

    def draw_frame(self, words, background=0):
        """Draw the frame of these words, over a background of this RGB565 colour."""
        self.draw_batches([(0, TILES - 1, False, words)], background)

    def draw_batches(self, batches, background=0):
        """The same in batches: of each its first and its last tile, whether they are by columns, and the words of its frame."""
        first = min(self.first, self.end)
        with tempfile.TemporaryDirectory() as folder:
            frame, picture = Path(folder) / "frame", Path(folder) / "picture.ppm"
            parts = [b"PVRF" + struct.pack("<5I", 2, background, first, self.end - first, len(batches)), self.memory[first:self.end].tobytes()]
            for start, last, columns, words in batches:
                parts += [struct.pack("<4I", start, last, columns, len(words)), np.asarray(words, "<u2").tobytes()]
            frame.write_bytes(b"".join(parts))
            done = subprocess.run([self.program, "draw", frame, "-o", picture], capture_output=True, text=True)
            self.counts = {name: int(value) for name, value in (line.split() for line in done.stdout.splitlines())}
            if done.returncode:
                raise RuntimeError(done.stderr.strip() or f"{self.counts['lists_wrong']} tiles' lists are not the model's")
            data = picture.read_bytes()
        size, _most, pixels = data.split(b"\n", 3)[1:]
        width, height = map(int, size.split())
        self.image = np.frombuffer(pixels, np.uint8).reshape(height, width, 3)
