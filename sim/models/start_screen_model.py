"""The picture that rtl/video/start_screen.sv puts on the screen, pixel by pixel: what its tests compare with.

    python sim/models/start_screen_model.py start.png       # to look at it

Written from what the picture is to be, not from the module: the letters are drawn here once more.
"""

import sys

import numpy as np

WIDTH, HEIGHT = 640, 480
LEFT, TOP = 100, 176        # of the block of letters and bar, which is 440 x 128 and in the middle of the screen
DOT = 8                     # a dot of the letters is so many pixels wide and high

LETTERS = {
    "p": """ ....... ....... ##.###. ###..## ##...## ##...## ##...## ###..## ##.###. ##..... ##..... ##.....""",
    "v": """ ....... ....... ##...## ##...## ##...## ##...## .##.##. .##.##. ..###.. ....... ....... .......""",
    "r": """ ....... ....... ##.###. ###..## ##..... ##..... ##..... ##..... ##..... ....... ....... .......""",
    "f": """ ..####. .##..## .##.... #####.. .##.... .##.... .##.... .##.... .##.... ....... ....... .......""",
    "g": """ ....... ....... .###.## ##..### ##...## ##...## ##...## ##..### .###.## .....## ##...## .#####.""",
    "a": """ ....... ....... .#####. .....## .###### ##...## ##...## ##..### .###.## ....... ....... .......""",
}
# The Spectrum's colours but black, in its order: (red, green, blue), one for each letter.
SECTIONS = [(0, 0, 1), (1, 0, 0), (1, 0, 1), (0, 1, 0), (0, 1, 1), (1, 1, 0), (1, 1, 1)]


def rgb565(red, green, blue):
    """Red and blue of 0 to 31, green of 0 to 63."""
    return red << 11 | green << 5 | blue


def picture():
    """HEIGHT x WIDTH words."""
    out = np.zeros((HEIGHT, WIDTH), np.uint16)
    # The border: every fourth pixel of the outermost ones, all the way round and evenly at the corners too.
    for y in range(HEIGHT):
        for x in range(WIDTH) if y in (0, HEIGHT - 1) else (0, WIDTH - 1):
            if (x + y) % 4 == 0:
                out[y, x] = rgb565(24, 48, 24)
    for n, letter in enumerate("pvrfpga"):
        left = LEFT + 8 * DOT * n
        # The letter: white at the top, a light blue at the bottom, in 24 steps of 4 lines.
        for row, dots in enumerate(LETTERS[letter].split()):
            for column, dot in enumerate(dots):
                if dot == "#":
                    for line in range(DOT):
                        step, at = (row * DOT + line) // 4, left + column * DOT
                        out[TOP + row * DOT + line, at:at + DOT] = rgb565(31 - 3 * step // 4, 63 - step // 2, 31)
        # Its section of the bar: seven steps from dark to full, the lower half three quarters as bright.
        red, green, blue = SECTIONS[n]
        for step in range(7):
            full = 4 * step + 7
            for lines, level in ((slice(TOP + 112, TOP + 120), full), (slice(TOP + 120, TOP + 128), full - full // 4)):
                at = left + step * DOT
                out[lines, at:at + DOT] = rgb565(level * red, (2 * level + level // 16) * green, level * blue)
    return out


def rgb888(words):
    """What the display makes of them (rtl/video/fb_display.sv)."""
    words = words.astype(int)
    red, green, blue = words >> 11, words >> 5 & 63, words & 31
    return np.stack([red << 3 | red >> 2, green << 2 | green >> 4, blue << 3 | blue >> 2], axis=-1).astype(np.uint8)


if __name__ == "__main__":
    from PIL import Image
    Image.fromarray(rgb888(picture())).save(sys.argv[1])
