"""Generate the alpha-tested tree atlas from deterministic branch and leaf geometry."""

from math import cos, pi, sin
from pathlib import Path
from random import Random

from PIL import Image, ImageDraw

dest = Path(__file__).resolve().parents[2] / ".forgemind-tmp/flight-kit"
dest.mkdir(exist_ok=True)
rng = Random(127)
random = rng.uniform
atlas = Image.new("RGBA", (2048, 2048), (25, 42, 19, 0))


def tint(rgb, factor):
    return tuple(int(min(255, x * factor)) for x in rgb) + (255,)


def line(a, b, c, width=1):
    pen.line((a, b), c, width)


def tuft(x, y, r, light):
    # Foliage clumps have a shaded core, irregular margins and lit tips.
    w = r * random(0.68, 1.3)
    h = r * random(0.69, 1.2)
    for k in range(50):
        angle = random(0, 2 * pi)
        s = random(0, 1.12)
        a, b = x + w * s * cos(angle), y + h * s * sin(angle)
        d = r * random(0.11, 0.35)
        c = tint(leaf, light * random(0.55, 1.26) * (1.12 - 0.31 * s * sin(angle)))
        pen.ellipse((a - d, b - d, a + d, b + d), c)
        if k % 4 == 0:
            line((x, y), (a, b), c, 3)


def frond(x, y, dx, dy, shade):
    length = max(8, abs(dx))
    for j in range(18):
        t = (j + random(0.1, 0.8)) / 18
        a = x + dx * t
        b = y + dy * t + sin(t * pi) * length * 0.16
        end = (
            x + dx * (t + 0.075),
            y + dy * (t + 0.075) + sin((t + 0.075) * pi) * length * 0.16,
        )
        line((a, b), end, tint(wood, 0.76), max(1, int((1 - t) * 5)))
        for k in (-1, 1):
            u = random(0.09, 0.34) * (1 - t * 0.58)
            vx = dx * 0.13
            vy = k * u * length + 0.08 * length
            line((a, b), (a + vx, b + vy), tint(leaf, shade), 3)
            for i in range(12):
                f = i / 12
                c = tint(leaf, shade * random(0.76, 1.26) * (1 + 0.36 * f))
                px, py = a + vx * f, b + vy * f
                off = random(3, 14)
                line(
                    (px, py),
                    (px + random(-off, off), py + k * off),
                    c,
                    rng.randint(1, 4),
                )


for species in range(4):
    leaf = [(38, 71, 41), (46, 76, 45), (66, 98, 37), (37, 68, 34)][species]
    wood = (139, 128, 105) if species == 2 else (74, 53, 36)
    tile = Image.new("RGBA", (512, 1536), (*leaf, 0))
    pen = ImageDraw.Draw(tile)
    if species < 3:
        for i in range(950):
            t = i / 950
            x = 256 + sin(t * 12) * 3
            line(
                (x, 1536 - 1470 * t),
                (x, 1533 - 1470 * t),
                tint(wood, random(0.5, 1.22)),
                int(21 * (1 - t) + 2),
            )
    if species == 0:
        for i in range(167):
            t = i / 167
            y = 1355 - 1240 * t + random(-16, 16)
            dx = (-1) ** i * (1 - t * 0.88) * random(80, 214)
            frond(
                256,
                y,
                dx,
                random(-58, 61) - t * 75,
                0.44 + 0.41 * t + random(0.0, 0.32),
            )
            tuft(256 + dx * 0.27, y, 23 + 25 * (1 - t), 0.62 + 0.53 * t)
        frond(256, 126, 3, -95, 1.1)
    elif species in (1, 2):
        for j in range(59):
            t = j / 59
            y = (
                1536
                - (640 if species == 1 else 340)
                - (760 if species == 1 else 1020) * t
            )
            dx = (-1) ** j * random(61, 188) * (1 - 0.66 * t**4)
            end = (256 + dx, y - random(27, 152) * (1 - 0.5 * t))
            mid = (256 + dx * 0.5, y - 37)
            line((256, y), mid, tint(wood, 0.84), int(10 - 6 * t))
            line(mid, end, tint(wood, 0.72), 4)
            for k in range(11):
                u = random(0.2, 1.14)
                a = 256 + dx * u + random(-25, 25)
                b = y + (end[1] - y) * u + random(-39, 24)
                line(mid, (a, b), tint(wood, 0.8), 2)
                tuft(a, b, random(14, 32), random(0.6, 0.91) + 0.26 * t)
                if species == 2:
                    for m in range(5):
                        tuft(a + random(-8, 8), b + m * 11, 8, 0.72 + 0.26 * t)
    else:
        for j in range(42):
            t = j / 42
            frond(
                256,
                1500 - t * 1360,
                (-1) ** j * random(70, 208) * (1 - 0.74 * t),
                -134,
                0.8 + random(0, 0.35),
            )
    atlas.paste(tile, (species * 512, 0))
    tile = Image.new("RGBA", (512, 512), (*leaf, 0))
    pen = ImageDraw.Draw(tile)
    for j in range(92):
        angle = j * 2.399
        radius = random(98, 202) * (1 - 0.79 * j / 92)
        dx, dy = radius * cos(angle), radius * sin(angle)
        line((256, 256), (256 + dx, 256 + dy), tint(leaf, 0.71), 6)
        for k in range(8):
            tuft(
                256 + dx * k / 8,
                256 + dy * k / 8,
                random(12, 27),
                0.53 + j * 0.004 + k * 0.05,
            )
    atlas.paste(tile, (species * 512, 1536))
atlas.save(dest / "T_Woodland.png")
