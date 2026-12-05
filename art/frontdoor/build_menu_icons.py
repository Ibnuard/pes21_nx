"""Rasterize the original main-menu outline icons into a five-sprite PNG."""

from math import cos, pi, sin
from pathlib import Path

from PIL import Image, ImageDraw


SCALE = 4
SIZE = 32
CELL = 64


def point(radius, angle, center=(16, 16)):
    return center[0] + radius * cos(angle), center[1] + radius * sin(angle)


class Icon:
    def __init__(self):
        self.mask = Image.new("L", (SIZE * SCALE, SIZE * SCALE))
        self.draw = ImageDraw.Draw(self.mask)

    def line(self, points, width=2.1):
        self.draw.line([(round(x * SCALE), round(y * SCALE)) for x, y in points],
                       fill=255, width=round(width * SCALE), joint="curve")

    def polygon(self, points):
        self.draw.polygon([(round(x * SCALE), round(y * SCALE)) for x, y in points],
                          fill=255)

    def ellipse(self, box):
        self.draw.ellipse(tuple(round(n * SCALE) for n in box),
                          outline=255, width=round(2.1 * SCALE))

    def rectangle(self, box, radius=1):
        self.draw.rounded_rectangle(tuple(round(n * SCALE) for n in box),
                                    radius=radius * SCALE, outline=255,
                                    width=round(2.1 * SCALE))


def ball(icon):
    icon.ellipse((3.2, 3.2, 28.8, 28.8))
    angles = [-pi / 2 + i * 2 * pi / 5 for i in range(5)]
    icon.polygon([point(5.5, a) for a in angles])
    for angle in angles:
        icon.line((point(5.3, angle), point(11.5, angle)), width=1.45)
        icon.polygon([point(12.5, angle - .29), point(9.6, angle - .30),
                      point(8.6, angle), point(9.6, angle + .30),
                      point(12.5, angle + .29)])


def clapperboard(icon):
    icon.rectangle((3.8, 12.7, 28.2, 28.1), radius=1.7)
    icon.line([(4, 12), (3.2, 7.2), (27.2, 2.7), (28.1, 7.5), (4, 12)])
    icon.line([(8.5, 6.4), (11.2, 10.6)])
    icon.line([(17.2, 4.9), (19.9, 9)])
    icon.polygon([(13, 16.3), (13, 24.3), (21, 20.3)])


def trophy(icon):
    icon.line([(7.8, 4.5), (24.2, 4.5), (23.8, 11.2), (22, 15.8),
               (19, 18.5), (16, 19.3), (13, 18.5), (10, 15.8),
               (8.2, 11.2), (7.8, 4.5)])
    for direction in (1, -1):
        handle = [(8.1, 7.2), (3.3, 7.2), (4.3, 11.6),
                  (7, 14.6), (10.3, 15.7)]
        icon.line([(16 + direction * (x - 16), y) for x, y in handle])
    icon.line([(16, 19.3), (16, 24), (13.6, 24), (10.5, 27.7),
               (21.5, 27.7), (18.4, 24), (16, 24)])


def gear(icon):
    outline = []
    for i in range(8):
        angle = -pi / 2 + i * pi / 4
        outline.extend(point(radius, angle + offset) for radius, offset in
                       [(10.8, -.37), (11, -.23), (13.4, -.15),
                        (13.4, .15), (11, .23), (10.8, .37)])
    icon.line(outline + outline[:1])
    icon.ellipse((10.3, 10.3, 21.7, 21.7))


def pitch(icon):
    icon.rectangle((1.8, 6.5, 30.2, 25.5))
    icon.line([(16, 6.5), (16, 25.5)])
    icon.ellipse((11.7, 11.7, 20.3, 20.3))
    icon.line([(2.8, 12), (7.2, 12), (7.2, 20), (2.8, 20)])
    icon.line([(29.2, 12), (24.8, 12), (24.8, 20), (29.2, 20)])


def two_players(icon):
    icon.ellipse((5, 5, 13, 13))
    icon.ellipse((19, 5, 27, 13))
    for x in (9, 23):
        icon.line([(x-5, 27), (x-5, 20), (x-2, 18), (x+2, 18), (x+5, 20), (x+5, 27)])


def calendar(icon):
    icon.rectangle((4, 7, 28, 28))
    icon.line([(4, 13), (28, 13)])
    icon.line([(10, 3), (10, 9)])
    icon.line([(22, 3), (22, 9)])
    icon.line([(10, 21), (13, 24), (21, 17)])


def flag(icon):
    icon.line([(7, 29), (7, 5), (14, 4), (21, 7), (27, 5),
               (27, 19), (21, 21), (14, 18), (7, 19)])


def footballer(icon):
    icon.ellipse((11, 4, 21, 14))
    icon.line([(7, 28), (7, 23), (11, 19), (21, 19), (25, 23), (25, 28), (7, 28)])


def new_game(icon):
    icon.rectangle((4, 4, 28, 28), radius=3)
    icon.line([(9, 16), (23, 16)])
    icon.line([(16, 9), (16, 23)])


def continue_game(icon):
    icon.line([(4, 26), (4, 7), (13, 7), (16, 11), (28, 11), (28, 26), (4, 26)])
    icon.polygon([(13, 14), (13, 24), (22, 19)])


if __name__ == "__main__":
    symbols = [ball, clapperboard, trophy, gear, pitch, two_players, calendar,
               flag, footballer, new_game, continue_game]
    atlas = Image.new("RGBA", (len(symbols) * CELL, CELL))
    for slot, draw_symbol in enumerate(symbols):
        icon = Icon()
        draw_symbol(icon)
        cell = Image.new("RGBA", (CELL, CELL), (255, 255, 255))
        cell.putalpha(icon.mask.resize((CELL, CELL), Image.Resampling.LANCZOS))
        atlas.paste(cell, (slot * CELL, 0))
    root = Path(__file__).resolve().parents[2]
    atlas.save(root / "data/frontdoor_menu_icons.bin", format="PNG", optimize=True)
