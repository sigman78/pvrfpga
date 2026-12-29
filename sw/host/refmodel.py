"""The reference model in the board's place, for a program that makes frames
(gl.py): it has a memory, and draws a frame out of it.

    board = ModelBoard()
    gl = GL(board)
    ...                       # textures, draw calls, gl.flush()
    board.image               # height x width x 3 bytes: the picture the board would show
    board.counts              # what the drawing took: quads, setups, blocks ...

Every frame's tile lists are compared with those the model makes itself. If
one is not the same, or the frame is none, that is an error.
"""

import struct
import subprocess
import tempfile
from pathlib import Path

import numpy as np

PVR_REF = Path(__file__).resolve().parents[2] / "build/ref/pvr_ref"        # make ref builds it
MEMORY = 1 << 24       # words


class ModelBoard:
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
        words = np.asarray(words, "<u2")
        first = min(self.first, self.end)
        with tempfile.TemporaryDirectory() as folder:
            frame, picture = Path(folder) / "frame", Path(folder) / "picture.ppm"
            frame.write_bytes(b"PVRF" + struct.pack("<5I", 1, background, first, self.end - first, len(words))
                              + self.memory[first:self.end].tobytes() + words.tobytes())
            done = subprocess.run([self.program, "draw", frame, "-o", picture], capture_output=True, text=True)
            self.counts = {name: int(value) for name, value in (line.split() for line in done.stdout.splitlines())}
            if done.returncode:
                raise RuntimeError(done.stderr.strip() or f"{self.counts['lists_wrong']} tiles' lists are not the model's")
            data = picture.read_bytes()
        size, _most, pixels = data.split(b"\n", 3)[1:]
        width, height = map(int, size.split())
        self.image = np.frombuffer(pixels, np.uint8).reshape(height, width, 3)
