#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Write the desktop's icon set: small RGBA PNGs drawn here, embedded in the kernel.

Every icon is drawn at 4x its final size with PIL and downscaled, which is what gives the
curves and edges their antialiasing. Nothing is copied from anywhere: the shapes below are
the whole design. PNGs are written with filter 0 rows; the kernel's own PNG decoder reads
them at boot (that decoder is tested against every filter, so filter 0 is well inside it).

Usage: mkicons.py OUTDIR
"""
import os
import struct
import sys
import zlib

from PIL import Image, ImageDraw

S = 4  # the supersample factor


def canvas(px):
    img = Image.new("RGBA", (px * S, px * S), (0, 0, 0, 0))
    return img, ImageDraw.Draw(img)


def finish(img, path, px):
    img = img.resize((px, px), Image.LANCZOS)
    img.save(path)  # PIL writes a straight RGBA PNG, which the kernel decoder reads


def rounded(draw, box, radius, fill=None, outline=None, width=1):
    draw.rounded_rectangle(box, radius=radius, fill=fill, outline=outline, width=width)


def icon_folder(px):
    img, d = canvas(px)
    u = px * S
    m = u // 16
    # the tab, then the body: two rounded pieces of manilla
    rounded(d, (1 * m, 3 * m, 7 * m, 6 * m), 1 * m, fill=(222, 170, 66, 255))
    rounded(d, (1 * m, 5 * m, 15 * m, 14 * m), 1.5 * m, fill=(242, 193, 78, 255))
    d.line([(2 * m, 6 * m), (14 * m, 6 * m)], fill=(247, 214, 124, 255), width=max(S // 2, 1))
    d.arc((1 * m, 5 * m, 15 * m, 15 * m), 0, 360, fill=(190, 140, 48, 255))
    return img


def icon_file(px):
    img, d = canvas(px)
    m = px * S // 16
    # a page with a folded corner and three lines of text
    d.polygon([(3 * m, 1 * m), (10 * m, 1 * m), (13 * m, 4 * m), (13 * m, 15 * m),
               (3 * m, 15 * m)], fill=(252, 252, 250, 255))
    d.polygon([(3 * m, 1 * m), (10 * m, 1 * m), (13 * m, 4 * m), (13 * m, 15 * m),
               (3 * m, 15 * m)], outline=(154, 164, 176, 255))
    d.polygon([(10 * m, 1 * m), (13 * m, 4 * m), (10 * m, 4 * m)], fill=(210, 214, 220, 255))
    for i, y in enumerate((6, 8, 10, 12)):
        w = 8 * m if i < 3 else 5 * m
        d.line([(5 * m, y * m), (5 * m + w, y * m)], fill=(122, 132, 148, 255),
               width=max(S // 2, 1))
    return img


def icon_picture(px):
    img, d = canvas(px)
    m = px * S // 16
    # a small landscape: sky, a sun, two hills
    rounded(d, (1 * m, 2 * m, 15 * m, 14 * m), 1 * m, fill=(127, 178, 229, 255),
            outline=(70, 110, 150, 255))
    d.ellipse((10 * m, 3 * m, 13 * m, 6 * m), fill=(247, 214, 124, 255))
    d.polygon([(1 * m, 14 * m), (5 * m, 8 * m), (9 * m, 14 * m)], fill=(78, 142, 78, 255))
    d.polygon([(6 * m, 14 * m), (10 * m, 6 * m), (15 * m, 14 * m)], fill=(58, 118, 62, 255))
    d.line([(1 * m, 13 * m), (15 * m, 13 * m)], fill=(70, 110, 150, 255),
           width=max(S // 2, 1))
    return img


def _window(d, m, title, body):
    rounded(d, (2 * m, 2 * m, 14 * m, 14 * m), 1 * m, fill=body, outline=(60, 66, 76, 255))
    rounded(d, (2 * m, 2 * m, 14 * m, 5 * m), 1 * m, fill=title)
    d.rectangle((2 * m, 4 * m, 14 * m, 5 * m), fill=title)


def icon_program(px):
    img, d = canvas(px)
    m = px * S // 16
    # a tiny application window
    _window(d, m, (60, 129, 243, 255), (236, 233, 216, 255))
    d.ellipse((3 * m, 2 * m + S, 4 * m + S, 3 * m + 2 * S), fill=(255, 255, 255, 255))
    d.rectangle((4 * m, 7 * m, 8 * m, 11 * m), fill=(154, 164, 176, 255))
    d.rectangle((9 * m, 7 * m, 12 * m, 11 * m), fill=(190, 196, 206, 255))
    return img


def icon_library(px):
    img, d = canvas(px)
    m = px * S // 16
    # a library: a window with two linked squares
    _window(d, m, (107, 92, 165, 255), (236, 233, 216, 255))
    d.rectangle((4 * m, 7 * m, 8 * m, 11 * m), fill=(107, 92, 165, 255))
    d.rectangle((8 * m, 9 * m, 12 * m, 13 * m), fill=(148, 134, 200, 255))
    d.line([(8 * m, 9 * m), (10 * m, 7 * m)], fill=(60, 50, 100, 255), width=max(S // 2, 1))
    return img


def icon_warning(px):
    img, d = canvas(px)
    m = px * S // 16
    # a yellow triangle with an exclamation mark
    d.polygon([(8 * m, 1 * m), (15 * m, 14 * m), (1 * m, 14 * m)],
              fill=(242, 193, 78, 255))
    d.polygon([(8 * m, 1 * m), (15 * m, 14 * m), (1 * m, 14 * m)],
              outline=(150, 110, 30, 255))
    d.line([(8 * m, 5 * m), (8 * m, 10 * m)], fill=(60, 45, 10, 255), width=max(S, 2))
    d.ellipse((8 * m - S // 2, 11 * m, 8 * m + S // 2 + 1, 11 * m + S),
              fill=(60, 45, 10, 255))
    return img


def icon_mark(px):
    img, d = canvas(px)
    m = px * S // 16
    # the Emberix mark: a rounded ember-orange tile with a bright core
    rounded(d, (1 * m, 1 * m, 15 * m, 15 * m), 3 * m, fill=(240, 124, 54, 255),
            outline=(150, 60, 16, 255))
    d.ellipse((5 * m, 3 * m, 11 * m, 9 * m), fill=(255, 214, 150, 255))
    d.ellipse((6 * m, 4 * m + S, 10 * m, 8 * m + S), fill=(255, 240, 220, 255))
    return img


def icon_volume(px):
    img, d = canvas(px)
    m = px * S // 16
    # a speaker, its cone lit on the right, and two sound waves
    body = [(2 * m, 6 * m), (5 * m, 6 * m), (9 * m, 2 * m), (9 * m, 14 * m),
            (5 * m, 10 * m), (2 * m, 10 * m)]
    d.polygon(body, fill=(226, 232, 240, 255), outline=(26, 38, 52, 255))
    d.polygon([(5 * m, 6 * m), (9 * m, 2 * m), (9 * m, 14 * m), (5 * m, 10 * m)],
              fill=(196, 206, 220, 255))
    d.line([(5 * m, 6 * m), (5 * m, 10 * m)], fill=(26, 38, 52, 255), width=max(S // 2, 1))
    for r in (3, 5):
        d.arc((11 * m - r * m, 8 * m - r * m, 11 * m + r * m, 8 * m + r * m),
              -55, 55, fill=(255, 255, 255, 255), width=max(S, 2))
    return img


def icon_network(px):
    img, d = canvas(px)
    m = px * S // 16
    # two monitors, the back one behind and above the front one, the way XP stacks them
    rounded(d, (1 * m, 1 * m, 9 * m, 8 * m), 1 * m, fill=(206, 214, 226, 255),
            outline=(26, 38, 52, 255))
    d.rectangle((2 * m, 2 * m, 8 * m, 6 * m), fill=(88, 132, 196, 255))
    d.rectangle((4 * m, 8 * m, 6 * m, 9 * m), fill=(26, 38, 52, 255))
    rounded(d, (6 * m, 6 * m, 15 * m, 13 * m), 1 * m, fill=(236, 240, 246, 255),
            outline=(26, 38, 52, 255))
    d.rectangle((7 * m, 7 * m, 14 * m, 11 * m), fill=(88, 132, 196, 255))
    d.rectangle((9 * m, 13 * m, 12 * m, 14 * m), fill=(26, 38, 52, 255))
    return img



def icon_mine(px):
    img, d = canvas(px)
    m = px * S // 16
    # a mine: a dark ball with eight spikes and a light catch on the upper left
    for dx, dy in ((-7, 0), (7, 0), (0, -7), (0, 7), (-5, -5), (5, 5), (-5, 5), (5, -5)):
        d.line([(8 * m, 8 * m), ((8 + dx) * m, (8 + dy) * m)], fill=(28, 32, 40, 255),
               width=max(m // 2, 1))
    d.ellipse((3 * m, 3 * m, 13 * m, 13 * m), fill=(54, 62, 76, 255),
              outline=(18, 22, 28, 255))
    d.ellipse((5 * m, 5 * m, 9 * m, 8 * m), fill=(150, 162, 178, 255))
    return img


def icon_snake(px):
    img, d = canvas(px)
    m = px * S // 16
    # a coiled body: three turns of a thick line, the head at the top with an eye
    d.arc((2 * m, 4 * m, 14 * m, 15 * m), 200, 520, fill=(74, 150, 62, 255), width=3 * m // 2)
    d.arc((4 * m, 7 * m, 12 * m, 13 * m), 20, 340, fill=(96, 176, 78, 255), width=m)
    d.ellipse((3 * m, 2 * m, 9 * m, 8 * m), fill=(96, 176, 78, 255),
              outline=(52, 108, 44, 255))
    d.ellipse((4 * m, 3 * m, 6 * m, 5 * m), fill=(250, 250, 250, 255))
    d.ellipse((4 * m + S, 4 * m, 5 * m + S, 5 * m), fill=(24, 28, 24, 255))
    return img


def icon_light(px):
    img, d = canvas(px)
    m = px * S // 16
    # a bulb: the glass lit, the base dark, and a glow inside the glass
    d.ellipse((4 * m, 1 * m, 12 * m, 10 * m), fill=(250, 214, 96, 255),
              outline=(150, 116, 24, 255))
    d.ellipse((6 * m, 3 * m, 10 * m, 7 * m), fill=(255, 246, 200, 255))
    rounded(d, (6 * m, 10 * m, 10 * m, 14 * m), m, fill=(176, 180, 188, 255),
            outline=(96, 100, 108, 255))
    d.line([(6 * m, 11 * m), (10 * m, 11 * m)], fill=(96, 100, 108, 255), width=max(S // 2, 1))
    d.line([(6 * m, 13 * m), (10 * m, 13 * m)], fill=(96, 100, 108, 255), width=max(S // 2, 1))
    return img


ICONS = {
    "folder.png": (icon_folder, 16),
    "file.png": (icon_file, 16),
    "picture.png": (icon_picture, 16),
    "program.png": (icon_program, 16),
    "library.png": (icon_library, 16),
    "warning.png": (icon_warning, 16),
    "mark16.png": (icon_mark, 16),
    "mark32.png": (icon_mark, 32),
    "folder24.png": (icon_folder, 24),
    "file24.png": (icon_file, 24),
    "picture24.png": (icon_picture, 24),
    "program24.png": (icon_program, 24),
    "library24.png": (icon_library, 24),
    "warning24.png": (icon_warning, 24),
    "mark24.png": (icon_mark, 24),
    "mine24.png": (icon_mine, 24),
    "snake24.png": (icon_snake, 24),
    "light24.png": (icon_light, 24),
    "mine.png": (icon_mine, 16),
    "snake.png": (icon_snake, 16),
    "light.png": (icon_light, 16),
    "volume.png": (icon_volume, 16),
    "network.png": (icon_network, 16),
}


def main(outdir):
    os.makedirs(outdir, exist_ok=True)
    for name, (fn, px) in ICONS.items():
        img = fn(px)
        path = os.path.join(outdir, name)
        finish(img, path, px)
        print("mkicons: %s (%dx%d)" % (path, px, px))


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "/tmp/icons")
