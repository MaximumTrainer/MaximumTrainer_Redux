#!/usr/bin/env python3
"""Paint the race view's tree pictures: a few broadleaf trees, a Paris plane
tree and conifers, lit from the upper left like the rest of the scene. Each
picture stands on the middle of its bottom edge. Output:
resources/images/trees/<name>.png

Usage:
    python3 tools/courses/make_tree_sprites.py
"""
import math
import random
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter

OUT_DIR = Path(__file__).resolve().parents[2] / "resources" / "images" / "trees"
SCALE = 2                      # painted at twice the size, then smoothed down
WIDTH, HEIGHT = 200, 280       # final size; the tree's foot is at the bottom middle
LIGHT = (-0.6, -0.8)           # towards the sun, on screen (x right, y down)


def shade(rgb, factor):
    return tuple(max(0, min(255, int(c * factor))) for c in rgb)


def trunk(draw, foot_x, foot_y, top_y, width, bark, rng, branches):
    """A tapering trunk and a few branches into the crown."""
    draw.polygon([(foot_x - width, foot_y), (foot_x + width, foot_y),
                  (foot_x + width * 0.45, top_y), (foot_x - width * 0.45, top_y)], fill=bark)
    draw.polygon([(foot_x + width * 0.1, foot_y), (foot_x + width, foot_y),
                  (foot_x + width * 0.45, top_y), (foot_x + width * 0.05, top_y)], fill=shade(bark, 0.72))
    for _ in range(branches):
        start_y = rng.uniform(top_y, top_y + (foot_y - top_y) * 0.35)
        side = rng.choice((-1, 1))
        end = (foot_x + side * rng.uniform(width * 2, width * 5), start_y - rng.uniform(width * 2, width * 5))
        draw.line([(foot_x, start_y), end], fill=shade(bark, 0.85), width=max(2, int(width * 0.45)))


def crown(draw, centre, radii, leaves, rng, clusters, cluster_size):
    """Leaf clusters filling an ellipse; the sunny upper left drawn last."""
    cx, cy = centre
    rx, ry = radii
    blobs = []
    for _ in range(clusters):
        angle = rng.uniform(0, 2 * math.pi)
        reach = math.sqrt(rng.uniform(0, 1))
        x = cx + math.cos(angle) * rx * reach
        y = cy + math.sin(angle) * ry * reach
        r = rng.uniform(*cluster_size) * (1.0 - 0.35 * reach)
        lit = -((x - cx) / rx * LIGHT[0] + (y - cy) / ry * LIGHT[1])   # -1 shaded .. 1 sunny
        blobs.append((-lit, x, y, r, lit))
    blobs.sort()
    for _, x, y, r, lit in blobs:
        base = leaves[rng.randrange(len(leaves))]
        colour = shade(base, 0.72 + 0.32 * (lit + 1) / 2 + rng.uniform(-0.05, 0.05))
        draw.ellipse([x - r, y - r, x + r, y + r], fill=colour)
        # A brighter rim on the sunny side of each cluster.
        hx, hy = x + LIGHT[0] * r * 0.35, y + LIGHT[1] * r * 0.35
        hr = r * 0.55
        draw.ellipse([hx - hr, hy - hr, hx + hr, hy + hr], fill=shade(colour, 1.12))
    # Speckles of light and gaps of shade, so it reads as leaves.
    for _ in range(clusters * 2):
        angle = rng.uniform(0, 2 * math.pi)
        reach = math.sqrt(rng.uniform(0, 1)) * 0.9
        x = cx + math.cos(angle) * rx * reach
        y = cy + math.sin(angle) * ry * reach
        r = rng.uniform(1.5, 3.5) * SCALE
        lit = -((x - cx) / rx * LIGHT[0] + (y - cy) / ry * LIGHT[1])
        sunny = rng.random() < 0.5 + 0.4 * lit
        factor = (1.18 if sunny else 0.86) * (0.9 + 0.12 * lit)
        draw.ellipse([x - r, y - r, x + r, y + r], fill=shade(leaves[0], factor))


def broadleaf(seed, leaves, bark=(0x5a, 0x45, 0x33), squat=1.0):
    rng = random.Random(seed)
    w, h = WIDTH * SCALE, HEIGHT * SCALE
    image = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    foot = (w / 2, h - 2)
    trunk(draw, foot[0], foot[1], h * 0.45, w * 0.035, bark, rng, branches=5)
    crown(draw, (w / 2, h * 0.38), (w * 0.44 * squat, h * 0.33), leaves, rng, clusters=70,
          cluster_size=(w * 0.07, w * 0.13))
    return image


def plane_tree(seed):
    """A London plane as on Paris avenues: mottled pale bark, high wide crown."""
    rng = random.Random(seed)
    w, h = WIDTH * SCALE, HEIGHT * SCALE
    image = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    foot_x, foot_y = w / 2, h - 2
    trunk(draw, foot_x, foot_y, h * 0.4, w * 0.04, (0x9a, 0x8f, 0x78), rng, branches=6)
    for _ in range(40):   # the plane's patchy bark
        y = rng.uniform(h * 0.45, foot_y - 4)
        x = foot_x + rng.uniform(-w * 0.03, w * 0.03)
        r = rng.uniform(3, 7)
        draw.ellipse([x - r, y - r * 1.6, x + r, y + r * 1.6],
                     fill=rng.choice([(0xc8, 0xc0, 0x9a), (0x7d, 0x75, 0x60), (0xb4, 0xb8, 0x96)]))
    crown(draw, (w / 2, h * 0.32), (w * 0.47, h * 0.28),
          [(0x6a, 0x8f, 0x3c), (0x5c, 0x82, 0x36), (0x78, 0x99, 0x44)], rng, clusters=80,
          cluster_size=(w * 0.07, w * 0.12))
    return image


def conifer(seed, needles):
    rng = random.Random(seed)
    w, h = WIDTH * SCALE, HEIGHT * SCALE
    image = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    foot_x, foot_y = w / 2, h - 2
    draw.rectangle([foot_x - w * 0.025, h * 0.8, foot_x + w * 0.025, foot_y], fill=(0x4a, 0x38, 0x2a))
    tiers = 7
    top = h * 0.03
    bottom = h * 0.86
    for tier in range(tiers):
        share = (tier + 1) / tiers
        y_bottom = top + (bottom - top) * share
        y_top = top + (bottom - top) * max(0.0, share - 0.36)
        half = w * (0.08 + 0.36 * share)
        points = [(foot_x, y_top)]
        steps = 9
        for k in range(steps + 1):   # a ragged lower edge of branch tips
            x = foot_x + half - 2 * half * k / steps
            y = y_bottom - (rng.uniform(0, h * 0.035) if k % 2 else 0)
            points.append((x, y))
        draw.polygon(points, fill=shade(needles, 0.78))
        lit = [(foot_x, y_top)] + [(x, y) for x, y in points[1:] if x <= foot_x + half * 0.1]
        draw.polygon(lit + [(foot_x + half * 0.1, y_bottom)], fill=shade(needles, 1.05))
        for _ in range(25):
            x = foot_x + rng.uniform(-half, half) * 0.8
            y = rng.uniform(y_top + (y_bottom - y_top) * 0.3, y_bottom)
            if abs(x - foot_x) < half * (y - y_top) / (y_bottom - y_top + 1e-6):
                r = rng.uniform(2, 4) * SCALE
                f = 1.2 if x < foot_x else 0.7
                draw.ellipse([x - r, y - r, x + r, y + r], fill=shade(needles, f))
    return image


def finish(image):
    small = image.resize((WIDTH, HEIGHT), Image.LANCZOS)
    # A soft dark edge keeps the crown readable against grass and sky.
    alpha = small.getchannel("A")
    edge = alpha.filter(ImageFilter.MaxFilter(3))
    outline = Image.new("RGBA", small.size, (0x1f, 0x33, 0x1a, 0))
    outline.putalpha(edge.point(lambda v: v // 3))
    return Image.alpha_composite(outline, small)


def main():
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    trees = {
        "broadleaf-a": broadleaf(1, [(0x3d, 0x7d, 0x2e), (0x36, 0x70, 0x2a), (0x48, 0x86, 0x33)]),
        "broadleaf-b": broadleaf(2, [(0x2f, 0x6b, 0x34), (0x2a, 0x60, 0x30), (0x3a, 0x78, 0x3a)], squat=0.85),
        "plane": plane_tree(3),
        "conifer-a": conifer(4, (0x2d, 0x5c, 0x35)),
        "conifer-b": conifer(5, (0x23, 0x4f, 0x2e)),
    }
    for name, image in trees.items():
        finish(image).save(OUT_DIR / f"{name}.png", optimize=True)
        print(f"wrote {name}.png")


if __name__ == "__main__":
    main()
