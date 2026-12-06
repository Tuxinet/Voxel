#!/usr/bin/env python3
"""Procedural 16x16 pixel-art texture generator for Voxel.

Generates:
  textures/blocks.png           16x16 block tile sheet (8 columns, row-major)
  src/world/block_textures.hpp  generated block tile constants (lve::tex::*)
  textures/items.png            16x16 item icon atlas (16 columns, row-major)
  src/game/item_textures.hpp    generated item icon constants (lve::item_tex::*)

Deterministic (seeded): running again reproduces bit-identical PNGs.
License: CC0 / public domain (original procedural art).
"""

import math
import random
from pathlib import Path
from PIL import Image

REPO = Path(__file__).resolve().parent.parent

TILE_SIZE = 16
BLOCK_COLUMNS = 8
ITEM_COLUMNS = 16


def clamp(v: int) -> int:
    return max(0, min(255, int(v)))


def shade(rgb, factor: float, delta: int = 0):
    return (
        clamp(rgb[0] * factor + delta),
        clamp(rgb[1] * factor + delta),
        clamp(rgb[2] * factor + delta),
        255,
    )


def mix(a, b, t: float):
    return (
        clamp(a[0] + (b[0] - a[0]) * t),
        clamp(a[1] + (b[1] - a[1]) * t),
        clamp(a[2] + (b[2] - a[2]) * t),
        255,
    )


def make_rng(name: str) -> random.Random:
    h = 2166136261
    for ch in name.encode("utf-8"):
        h = ((h ^ ch) * 16777619) & 0xFFFFFFFF
    return random.Random(h)


def new_tile(bg=(0, 0, 0, 0)) -> Image.Image:
    return Image.new("RGBA", (TILE_SIZE, TILE_SIZE), bg)


def noisy_fill(base, variance=14, name="noise", horiz_bias=0.0, vert_bias=0.0, speckles=None):
    rng = make_rng(name)
    img = new_tile()
    px = img.load()
    row_shift = [rng.randint(-variance // 2, variance // 2) for _ in range(TILE_SIZE)]
    col_shift = [rng.randint(-variance // 2, variance // 2) for _ in range(TILE_SIZE)]
    for y in range(TILE_SIZE):
        for x in range(TILE_SIZE):
            d = rng.randint(-variance, variance)
            d += int(row_shift[y] * horiz_bias + col_shift[x] * vert_bias)
            px[x, y] = shade(base, 1.0, d)
    if speckles:
        for col, prob in speckles:
            for y in range(TILE_SIZE):
                for x in range(TILE_SIZE):
                    if rng.random() < prob:
                        px[x, y] = (*col, 255)
    return img


def make_stone(base=(126, 128, 132), name="stone", var=14):
    rng = make_rng(name)
    img = noisy_fill(base, var, name, horiz_bias=0.55)
    px = img.load()
    # Subtle horizontal strata cracks
    for _ in range(5):
        y = rng.randint(1, 14)
        x0 = rng.randint(0, 10)
        length = rng.randint(3, 6)
        dark = rng.random() < 0.65
        for x in range(x0, min(16, x0 + length)):
            c = px[x, y]
            px[x, y] = shade(c, 0.84 if dark else 1.12)
    return img


def make_ore(host_base, ore_main, ore_hi, name, count=9):
    rng = make_rng(name)
    img = make_stone(host_base, name + "_host", var=13)
    px = img.load()
    for _ in range(count):
        cx = rng.randint(2, 13)
        cy = rng.randint(2, 13)
        px[cx, cy] = (*ore_main, 255)
        for dx, dy in ((1, 0), (0, 1), (-1, 0), (0, -1)):
            if rng.random() < 0.45 and 1 <= cx + dx < 15 and 1 <= cy + dy < 15:
                px[cx + dx, cy + dy] = (*ore_hi, 255) if rng.random() < 0.4 else (*ore_main, 255)
        if 1 <= cx - 1 and 1 <= cy - 1:
            px[cx - 1, cy] = shade(px[cx - 1, cy], 0.82)
    return img


def make_dirt(base=(134, 96, 67), name="dirt"):
    return noisy_fill(
        base,
        15,
        name,
        speckles=[((102, 72, 48), 0.14), ((162, 122, 88), 0.08), ((148, 144, 138), 0.04)],
    )


def make_grass_top():
    # Neutral bright greyscale-green so biomeTint multiplies into lush greens cleanly
    return noisy_fill(
        (214, 224, 212),
        16,
        "grass_top",
        speckles=[((188, 198, 186), 0.15), ((236, 244, 234), 0.12)],
    )


def make_side_overlay(base_img, top_color, top_hi, name, depth_min=3, depth_max=6):
    rng = make_rng(name)
    img = base_img.copy()
    px = img.load()
    for x in range(TILE_SIZE):
        depth = rng.randint(depth_min, depth_max)
        for y in range(depth):
            d = rng.randint(-12, 12)
            col = top_hi if y == 0 else top_color
            px[x, y] = shade(col, 1.0, d)
        if depth < TILE_SIZE:
            px[x, depth] = shade(px[x, depth], 0.82)
    return img


def make_leaves(base=(215, 226, 212), name="leaves", cutout=True, tint_var=22):
    rng = make_rng(name)
    img = new_tile()
    px = img.load()
    for y in range(TILE_SIZE):
        for x in range(TILE_SIZE):
            if cutout and rng.random() < 0.24 and not ((x + y) % 3 == 0):
                px[x, y] = (0, 0, 0, 0)
            else:
                d = rng.randint(-tint_var, tint_var)
                px[x, y] = shade(base, 1.0, d)
    # Leaf clusters
    for _ in range(18):
        cx, cy = rng.randint(0, 15), rng.randint(0, 15)
        col = shade(base, 1.08, rng.randint(-10, 10))
        px[cx, cy] = col
        if cx + 1 < 16 and px[cx + 1, cy][3] > 0:
            px[cx + 1, cy] = shade(base, 0.86)
    return img


def make_log_side(bark, ridge, name, birch=False):
    rng = make_rng(name)
    img = noisy_fill(bark, 10, name, vert_bias=0.85)
    px = img.load()
    if birch:
        for _ in range(10):
            y = rng.randint(1, 14)
            x0 = rng.randint(0, 12)
            w = rng.randint(2, 5)
            for x in range(x0, min(16, x0 + w)):
                px[x, y] = shade((44, 42, 40), 1.0, rng.randint(-8, 8))
    else:
        for x in range(0, 16, 3):
            for y in range(16):
                if rng.random() < 0.72:
                    px[x, y] = shade(ridge, 1.0, rng.randint(-10, 10))
    return img


def make_log_top(bark, heart, ring, name):
    rng = make_rng(name)
    img = new_tile()
    px = img.load()
    for y in range(16):
        for x in range(16):
            dist = max(abs(x - 7.5), abs(y - 7.5))
            d = rng.randint(-8, 8)
            if dist >= 6.4:
                px[x, y] = shade(bark, 1.0, d)
            elif int(dist) % 2 == 0:
                px[x, y] = shade(ring, 1.0, d)
            else:
                px[x, y] = shade(heart, 1.0, d)
    return img


def make_planks(base, name):
    rng = make_rng(name)
    img = noisy_fill(base, 9, name, horiz_bias=0.75)
    px = img.load()
    for y in (0, 4, 8, 12):
        for x in range(16):
            px[x, y] = shade(base, 0.65)
            if y + 1 < 16:
                px[x, y + 1] = shade(base, 1.08)
    joints = [(7, 1, 4), (13, 5, 8), (4, 9, 12), (11, 13, 16)]
    for jx, y0, y1 in joints:
        for y in range(y0, y1):
            px[jx, y] = shade(base, 0.68)
    return img


def make_cobble(base=(122, 124, 128), moss=False, name="cobble"):
    rng = make_rng(name)
    img = new_tile(shade(base, 0.55))
    px = img.load()
    # Grid of jittered stone blocks with dark mortar seams
    rects = [
        (0, 0, 7, 5), (7, 0, 16, 4),
        (0, 5, 5, 10), (5, 4, 12, 9), (12, 4, 16, 10),
        (0, 10, 8, 16), (8, 9, 16, 15),
    ]
    for (x0, y0, x1, y1) in rects:
        tone = rng.uniform(0.86, 1.14)
        for y in range(y0, min(16, y1)):
            for x in range(x0, min(16, x1)):
                if x == x0 or y == y0:
                    px[x, y] = shade(base, 0.58, rng.randint(-6, 6))
                elif x == x0 + 1 or y == y0 + 1:
                    px[x, y] = shade(base, tone * 1.12, rng.randint(-6, 6))
                else:
                    px[x, y] = shade(base, tone, rng.randint(-10, 10))
    if moss:
        for y in range(16):
            for x in range(16):
                if px[x, y][0] < 90 and rng.random() < 0.65:
                    px[x, y] = shade((74, 118, 52), 1.0, rng.randint(-14, 14))
                elif rng.random() < 0.14:
                    px[x, y] = shade((82, 128, 58), 1.0, rng.randint(-12, 12))
    return img


def make_bricks(brick_col, mortar_col, name, tall=False):
    rng = make_rng(name)
    img = new_tile((*mortar_col, 255))
    px = img.load()
    row_h = 8 if tall else 4
    brick_w = 8
    for row in range(16 // row_h):
        y0 = row * row_h
        offset = (brick_w // 2) if (row % 2 == 1) else 0
        for y in range(y0 + 1, min(16, y0 + row_h)):
            for x in range(16):
                bx = (x + offset) % 16
                if bx == 0 or bx == brick_w:
                    px[x, y] = shade(mortar_col, 1.0, rng.randint(-6, 6))
                else:
                    d = rng.randint(-12, 12)
                    top_hi = 1.08 if y == y0 + 1 else 1.0
                    px[x, y] = shade(brick_col, top_hi, d)
    return img


def make_glass(frame_col=(215, 238, 245), glint=True):
    img = new_tile((0, 0, 0, 0))
    px = img.load()
    for i in range(16):
        px[i, 0] = (*frame_col, 255)
        px[i, 15] = (*frame_col, 255)
        px[0, i] = (*frame_col, 255)
        px[15, i] = (*frame_col, 255)
    for i in range(1, 15):
        c = (*shade(frame_col, 0.82)[:3], 180)
        px[i, 1] = c
        px[1, i] = c
    if glint:
        for (gx, gy) in ((3, 4), (4, 3), (5, 3), (3, 5), (11, 12), (12, 11)):
            px[gx, gy] = (240, 250, 255, 220)
    return img


def make_metal_block(base, hi, lo, name):
    rng = make_rng(name)
    img = new_tile((*base, 255))
    px = img.load()
    for y in range(16):
        for x in range(16):
            if x == 0 or y == 0:
                px[x, y] = (*hi, 255)
            elif x == 15 or y == 15:
                px[x, y] = (*lo, 255)
            elif x == 1 or y == 1:
                px[x, y] = mix(base, hi, 0.45)
            elif x == 14 or y == 14:
                px[x, y] = mix(base, lo, 0.45)
            else:
                diag = (x + y) / 30.0
                c = mix(hi, base, 0.55 + 0.35 * diag)
                px[x, y] = shade(c, 1.0, rng.randint(-6, 6))
    # Corner rivets
    for rx, ry in ((3, 3), (12, 3), (3, 12), (12, 12)):
        px[rx, ry] = (*lo, 255)
    return img


def make_crafting_table_top():
    img = make_planks((168, 126, 76), "ct_top")
    px = img.load()
    # Dark border + 3x3 inlaid crafting grid
    for i in range(16):
        px[i, 0] = px[i, 15] = px[0, i] = px[15, i] = (92, 60, 32, 255)
    for y in range(2, 14):
        for x in range(2, 14):
            px[x, y] = (196, 152, 96, 255) if ((x + y) % 2 == 0) else (186, 142, 88, 255)
    for g in (2, 6, 10, 14):
        for i in range(2, 15):
            if g < 15 and i < 15:
                px[i, g] = (76, 48, 24, 255)
                px[g, i] = (76, 48, 24, 255)
    return img


def make_crafting_table_side(front=True):
    img = make_planks((152, 110, 64), "ct_front" if front else "ct_side")
    px = img.load()
    # Top overhang band
    for y in range(0, 3):
        for x in range(16):
            px[x, y] = (118, 80, 42, 255) if y < 2 else (78, 50, 26, 255)
    # Dark side trim
    for y in range(3, 16):
        px[0, y] = px[15, y] = (96, 64, 34, 255)
    if front:
        # Saw & hammer hanging on front
        for y in range(5, 13):
            px[4, y] = (176, 182, 190, 255)
            px[5, y] = (140, 146, 154, 255)
        px[4, 4] = px[5, 4] = (104, 62, 30, 255)
        # Hammer
        for y in range(6, 13):
            px[10, y] = (108, 66, 32, 255)
        for x in range(8, 13):
            px[x, 5] = px[x, 6] = (80, 84, 90, 255)
    else:
        # Tool rack
        for x in range(3, 13):
            px[x, 6] = (78, 50, 26, 255)
        for y in range(7, 12):
            px[5, y] = (160, 166, 174, 255)
            px[10, y] = (160, 166, 174, 255)
    return img


def make_furnace_top():
    img = make_stone((118, 120, 124), "furnace_top", var=10)
    px = img.load()
    for i in range(16):
        px[i, 0] = px[i, 15] = px[0, i] = px[15, i] = (74, 76, 80, 255)
        if 1 <= i <= 14:
            px[i, 1] = px[1, i] = (150, 152, 156, 255)
    return img


def make_furnace_front(lit=False):
    img = make_cobble((116, 118, 122), False, "furnace_front")
    px = img.load()
    # Top cooking slot
    for y in range(3, 6):
        for x in range(3, 13):
            px[x, y] = (34, 34, 38, 255)
    # Stone divider
    for x in range(2, 14):
        px[x, 7] = (132, 134, 138, 255)
        px[x, 8] = (92, 94, 98, 255)
    # Bottom firebox
    for y in range(10, 14):
        for x in range(4, 12):
            if lit:
                dist = abs(x - 7.5) + (13 - y) * 0.6
                if dist < 2.2:
                    px[x, y] = (255, 245, 160, 255)
                elif dist < 3.6:
                    px[x, y] = (255, 150, 32, 255)
                else:
                    px[x, y] = (205, 62, 18, 255)
            else:
                px[x, y] = (26, 26, 30, 255)
    if lit:
        # Warm glow rim
        for x in range(3, 13):
            px[x, 9] = (165, 92, 54, 255)
            px[x, 14] = (155, 84, 46, 255)
    return img


def make_chest(face="front"):
    img = make_planks((162, 112, 54), "chest_" + face)
    px = img.load()
    # Iron/dark wood frame
    for i in range(16):
        px[i, 0] = px[i, 15] = px[0, i] = px[15, i] = (72, 46, 20, 255)
        px[i, 1] = px[1, i] = (104, 68, 30, 255)
        px[i, 14] = px[14, i] = (92, 58, 24, 255)
    if face != "top":
        # Lid seam
        for x in range(1, 15):
            px[x, 5] = (54, 34, 16, 255)
    if face == "front":
        # Bright metallic latch
        for y in range(4, 8):
            for x in range(6, 10):
                px[x, y] = (232, 206, 112, 255) if y < 6 else (188, 158, 72, 255)
        px[7, 6] = px[8, 6] = (92, 74, 34, 255)
    return img


def make_plant_tuft(kind, color=None):
    rng = make_rng("tuft_" + kind)
    img = new_tile((0, 0, 0, 0))
    px = img.load()
    base = color if color else (232, 236, 232)
    blades = [(4, 11), (6, 8), (8, 6), (10, 9), (12, 11)] if kind != "fern" else [(3, 9), (5, 6), (8, 4), (11, 6), (13, 9)]
    for bx, top_y in blades:
        for y in range(top_y, 16):
            shift = int(math.sin((16 - y) * 0.35 + bx) * 0.9)
            x = max(1, min(14, bx + shift))
            px[x, y] = shade(base, 0.85 + 0.2 * (16 - y) / 16.0, rng.randint(-10, 10))
            if kind == "fern" and y % 2 == 0:
                if x - 1 >= 1:
                    px[x - 1, y] = shade(base, 0.9)
                if x + 1 <= 14:
                    px[x + 1, y] = shade(base, 0.9)
    return img


def make_flower(petal, center=(250, 224, 90), stem=(64, 142, 52), tall=False):
    img = new_tile((0, 0, 0, 0))
    px = img.load()
    top = 4 if tall else 6
    for y in range(top + 3, 16):
        px[7, y] = px[8, y] = (*stem, 255)
    px[6, 12] = px[5, 11] = (*shade(stem, 1.1)[:3], 255)
    px[9, 13] = px[10, 12] = (*shade(stem, 0.9)[:3], 255)
    # Blossom
    for dy in range(-2, 3):
        for dx in range(-2, 3):
            if abs(dx) + abs(dy) <= 3:
                px[7 + dx, top + dy] = (*petal, 255) if (abs(dx) + abs(dy) > 1) else (*center, 255)
    return img


def make_mushroom(cap, spots=None):
    img = new_tile((0, 0, 0, 0))
    px = img.load()
    for y in range(10, 16):
        px[7, y] = (224, 214, 196, 255)
        px[8, y] = (202, 190, 172, 255)
    for y in range(6, 11):
        w = 4 if y >= 8 else (3 if y == 7 else 2)
        for x in range(8 - w, 8 + w):
            px[x, y] = shade(cap, 1.05 if y < 8 else 0.9)
    if spots:
        for sx, sy in spots:
            px[sx, sy] = (242, 240, 236, 255)
    return img


def make_wheat():
    img = new_tile((0, 0, 0, 0))
    px = img.load()
    for sx in (3, 6, 9, 12):
        for y in range(8, 16):
            px[sx, y] = (158, 142, 56, 255)
        for y in range(3, 9):
            px[sx, y] = (226, 194, 72, 255)
            if sx + 1 < 16 and y % 2 == 0:
                px[sx + 1, y] = (206, 172, 58, 255)
    return img


def make_pebbles(mossy=False):
    img = new_tile((0, 0, 0, 0))
    px = img.load()
    stones = [(3, 12, 6, 15, (124, 126, 130)), (8, 11, 13, 15, (108, 110, 116)), (6, 13, 9, 15, (142, 144, 148))]
    for x0, y0, x1, y1, col in stones:
        for y in range(y0, y1 + 1):
            for x in range(x0, x1 + 1):
                px[x, y] = shade(col, 1.08 if y == y0 else 0.92)
    if mossy:
        for mx, my in ((4, 12), (5, 12), (9, 11), (10, 11), (11, 12)):
            px[mx, my] = (86, 142, 58, 255)
    return img


def make_lava():
    rng = make_rng("lava")
    img = new_tile()
    px = img.load()
    for y in range(16):
        for x in range(16):
            w = math.sin(x * 0.55 + y * 0.35) + math.cos(y * 0.65 - x * 0.25)
            if w > 0.85:
                px[x, y] = shade((255, 224, 94), 1.0, rng.randint(-10, 10))
            elif w > 0.0:
                px[x, y] = shade((242, 118, 26), 1.0, rng.randint(-12, 12))
            else:
                px[x, y] = shade((184, 44, 14), 1.0, rng.randint(-10, 10))
    return img


def make_fire(frame: int):
    """Flame silhouette for crossed quads: transparent background, hot core, flickering tongues."""
    rng = make_rng(f"fire{frame}")
    img = new_tile()
    px = img.load()
    for x in range(16):
        # Tongue height per column: a few peaks that move between frames.
        h = 7 + 4.5 * math.sin(x * 0.9 + frame * 1.7) + 3.0 * math.sin(x * 2.3 - frame * 2.9) + rng.uniform(-1.2, 1.2)
        h = max(3.0, min(15.5, h + 3.0 - abs(x - 7.5) * 0.35))
        for y in range(16):
            up = 15 - y  # 0 at the bottom
            if up > h:
                continue
            t = up / max(h, 1.0)  # 0 bottom .. 1 tip
            if t < 0.35:
                col = (255, 236, 150)
            elif t < 0.7:
                col = (255, 160, 40)
            else:
                col = (222, 72, 18)
            if t < 0.92 or rng.random() < 0.6:
                px[x, y] = shade(col, 1.0, rng.randint(-10, 10))
    return img


def make_water():
    rng = make_rng("water")
    img = new_tile()
    px = img.load()
    for y in range(16):
        for x in range(16):
            w = math.sin(x * 0.6 + y * 0.25)
            base = (182, 214, 240) if w > 0.45 else (152, 192, 226)
            px[x, y] = (*shade(base, 1.0, rng.randint(-6, 6))[:3], 220)
    return img


def make_cactus(top=False):
    rng = make_rng("cactus_top" if top else "cactus_side")
    img = noisy_fill((74, 134, 58), 10, "cact_" + str(top), vert_bias=0.7)
    px = img.load()
    if top:
        for i in range(16):
            px[i, 0] = px[i, 15] = px[0, i] = px[15, i] = (52, 102, 42, 255)
        for y in range(3, 13):
            for x in range(3, 13):
                if (x + y) % 4 == 0:
                    px[x, y] = (102, 162, 78, 255)
    else:
        for x in (0, 4, 8, 12, 15):
            for y in range(16):
                px[x, y] = shade((52, 100, 40), 1.0, rng.randint(-6, 6))
        for y in (2, 7, 12):
            for x in (2, 6, 10, 14):
                px[x, y] = (32, 54, 26, 255)
    return img


def make_hay_side():
    rng = make_rng("hay_side")
    img = noisy_fill((214, 182, 68), 14, "hay_s", vert_bias=0.8)
    px = img.load()
    for y in (4, 5, 11, 12):
        for x in range(16):
            px[x, y] = shade((176, 48, 38), 1.0, rng.randint(-8, 8))
    return img


def make_campfire_top():
    img = make_lava()
    px = img.load()
    # Crossed dark logs over glowing coals
    for x in range(16):
        for y in (2, 3, 4, 11, 12, 13):
            px[x, y] = shade((96, 62, 34), 1.0 if y in (3, 12) else 0.78)
    for y in range(16):
        for x in (1, 2, 13, 14):
            px[x, y] = shade((86, 54, 28), 0.9)
    return img


def make_door_tile(is_top: bool):
    img = new_tile((0, 0, 0, 0))
    px = img.load()
    r = make_rng("door_top" if is_top else "door_bot")
    frame = (158, 118, 70)
    frame_hi = (178, 136, 84)
    frame_lo = (116, 82, 46)
    panel = (146, 108, 62)
    panel_lo = (128, 92, 50)
    iron = (78, 82, 90)
    iron_hi = (128, 134, 144)
    knob = (212, 182, 86)
    knob_lo = (154, 124, 46)

    for y in range(16):
        for x in range(16):
            grain = r.randint(-7, 7)
            col = shade(frame, 1.0, grain)
            # Outer dark bevel border
            if x == 0 or x == 15 or (is_top and y == 0) or (not is_top and y == 15):
                col = shade(frame_lo, 1.0, grain // 2)
            elif x == 1 or x == 14 or (is_top and y == 1) or (not is_top and y == 14):
                col = shade(frame_hi, 1.0, grain // 2)
            elif not is_top:
                # Bottom half: two recessed vertical oak panels with center mullion
                if 3 <= x <= 12 and (1 <= y <= 6 or 9 <= y <= 13):
                    if x == 7 or x == 8:
                        col = shade(frame, 1.0, grain // 2)
                    elif x in (3, 9) or y in (1, 9):
                        col = shade(frame_lo, 1.0, grain // 2)
                    elif x in (6, 12) or y in (6, 13):
                        col = shade(frame_hi, 1.0, grain // 2)
                    else:
                        col = shade(panel if (x + y) % 3 != 0 else panel_lo, 1.0, grain)
            else:
                # Top half: 2x2 alpha-transparent cutout window panes (y=2..10, x=3..12)
                in_win_x = (3 <= x <= 6) or (9 <= x <= 12)
                in_win_y = (2 <= y <= 5) or (7 <= y <= 10)
                if in_win_x and in_win_y:
                    px[x, y] = (0, 0, 0, 0)
                    continue
                # Window frame shading around panes
                if 2 <= x <= 13 and 1 <= y <= 11:
                    if x in (2, 7, 8, 13) or y in (6, 11):
                        col = shade(frame_lo if (x in (7, 13) or y == 11) else frame_hi, 1.0, grain // 2)
            px[x, y] = col

    # Iron hinge strap on left edge
    hy = 3 if is_top else 11
    for x in range(0, 3):
        px[x, hy] = (*iron_hi, 255)
        px[x, hy + 1] = (*iron, 255)
    # Brass door handle on bottom of top half (right side)
    if is_top:
        for y in (13, 14):
            px[12, y] = (*knob, 255)
            px[13, y] = (*knob_lo, 255)
    return img


def make_garage_concrete():
    img = noisy_fill((142, 144, 140), 10, "garage_concrete", horiz_bias=0.35, speckles=[((112, 114, 110), 0.08)])
    px = img.load()
    for x in range(16):
        px[x, 0] = shade(px[x, 0], 0.86)
        px[x, 15] = shade(px[x, 15], 0.90)
    for y in range(16):
        px[0, y] = shade(px[0, y], 0.90)
    return img


def make_garage_floor():
    img = noisy_fill(
        (106, 108, 106),
        12,
        "garage_floor",
        speckles=[((76, 78, 76), 0.14), ((128, 130, 126), 0.08), ((64, 62, 58), 0.05)],
    )
    px = img.load()
    # Subtle expansion joint seam along one edge
    for i in range(16):
        px[i, 0] = shade(px[i, 0], 0.78)
        px[0, i] = shade(px[0, i], 0.82)
    return img


def make_corrugated_metal():
    r = make_rng("corrugated_metal")
    img = new_tile()
    px = img.load()
    base = (146, 154, 162)
    for y in range(16):
        for x in range(16):
            wave = [1.14, 1.0, 0.82, 0.94][x % 4]
            grain = r.randint(-5, 5)
            col = shade(base, wave, grain)
            if y in (1, 14):
                col = shade(col, 0.86)
            if y in (2, 13) and (x % 4 == 0):
                col = shade(base, 1.25)  # rivets
            px[x, y] = col
    return img


def make_cardboard_box(is_top: bool):
    r = make_rng("cardboard_top" if is_top else "cardboard_side")
    base = (182, 140, 92)
    tape = (212, 184, 128)
    img = noisy_fill(base, 9, "cb_t" if is_top else "cb_s", horiz_bias=0.4)
    px = img.load()
    for i in range(16):
        px[i, 0] = shade(base, 0.72)
        px[i, 15] = shade(base, 0.72)
        px[0, i] = shade(base, 0.78)
        px[15, i] = shade(base, 0.78)
    if is_top:
        # Center flap seam + packing tape strip across top
        for x in range(1, 15):
            for y in (6, 7, 8, 9):
                px[x, y] = shade(tape, 1.0, r.randint(-5, 5))
            px[x, 7] = shade(tape, 0.88)
    else:
        # Packing tape lip along top + small white shipping label on right
        for x in range(6, 10):
            for y in range(1, 4):
                px[x, y] = shade(tape, 1.0, r.randint(-4, 4))
        for y in range(6, 11):
            for x in range(9, 14):
                px[x, y] = (232, 228, 218, 255)
        for x in range(10, 13):
            px[x, 7] = (58, 60, 66, 255)
            px[x, 9] = (92, 96, 104, 255)
    return img


def make_fluorescent_light():
    img = new_tile((120, 126, 124, 255))
    px = img.load()
    for y in range(16):
        for x in range(16):
            if x == 0 or x == 15 or y == 0 or y == 15:
                px[x, y] = (78, 84, 84, 255)
            elif x in (1, 14) or y in (1, 14):
                px[x, y] = (150, 158, 156, 255)
            elif y in (4, 5, 6, 9, 10, 11):
                # Twin glowing cool-mint fluorescent tubes
                core = y in (5, 10)
                px[x, y] = (242, 255, 244, 255) if core else (198, 242, 206, 255)
            else:
                px[x, y] = (182, 198, 188, 255)
    return img


def make_washing_machine(is_front: bool):
    img = noisy_fill((224, 226, 222), 5, "wm_f" if is_front else "wm_s")
    px = img.load()
    for i in range(16):
        px[i, 0] = (176, 180, 178, 255)
        px[i, 15] = (162, 166, 164, 255)
        px[0, i] = (182, 186, 184, 255)
        px[15, i] = (182, 186, 184, 255)
    if not is_front:
        for x in range(1, 15):
            px[x, 3] = (186, 190, 188, 255)
        return img
    # Control panel strip at top (y=1..3)
    for y in range(1, 4):
        for x in range(1, 15):
            px[x, y] = (206, 210, 208, 255)
    for x in range(1, 15):
        px[x, 4] = (146, 150, 152, 255)
    # Detergent drawer left, dials center-right, green LED
    for x in range(2, 6):
        px[x, 2] = (166, 170, 174, 255)
    px[8, 2] = (54, 58, 64, 255)
    px[10, 2] = (54, 58, 64, 255)
    px[13, 2] = (46, 218, 76, 255)
    # Circular porthole drum centered at (7.5, 9.5)
    for y in range(5, 15):
        for x in range(3, 13):
            dx = x - 7.5
            dy = y - 9.5
            d2 = dx * dx + dy * dy
            if d2 <= 21.0:
                if d2 >= 12.5:
                    px[x, y] = (164, 170, 178, 255)  # chrome bezel
                else:
                    # Dark tinted glass with subtle diagonal reflection
                    glint = (x - y) in (-2, -1) and y < 10
                    px[x, y] = (92, 114, 132, 255) if glint else (34, 42, 52, 255)
    return img


def make_oil_drum(is_top: bool):
    base = (176, 44, 38)
    dark = (118, 26, 24)
    hi = (212, 74, 62)
    img = noisy_fill(base, 8, "drum_t" if is_top else "drum_s")
    px = img.load()
    if is_top:
        for i in range(16):
            px[i, 0] = (*dark, 255)
            px[i, 15] = (*dark, 255)
            px[0, i] = (*dark, 255)
            px[15, i] = (*dark, 255)
        for i in range(1, 15):
            px[i, 1] = (*hi, 255)
            px[1, i] = (*hi, 255)
        # Bung cap
        for y in range(4, 7):
            for x in range(10, 13):
                px[x, y] = (182, 186, 194, 255)
        px[11, 5] = (92, 96, 104, 255)
    else:
        for y in (0, 5, 10, 15):
            for x in range(16):
                px[x, y] = (*dark, 255)
        for y in (1, 6, 11):
            for x in range(16):
                px[x, y] = (*hi, 255)
        # Yellow hazard stripe in middle
        for y in (7, 8, 9):
            for x in range(16):
                if (x + y) % 4 < 2:
                    px[x, y] = (232, 188, 42, 255)
                else:
                    px[x, y] = (42, 42, 46, 255)
    return img


def make_garage_portal():
    img = new_tile((0, 0, 0, 0))
    px = img.load()
    for y in range(16):
        for x in range(16):
            dx = (x - 7.5) / 7.5
            dy = (y - 7.5) / 7.5
            r = math.hypot(dx, dy)
            ang = math.atan2(dy, dx)
            swirl = 0.5 + 0.5 * math.sin(r * 9.0 - ang * 2.0)
            core = max(0.0, 1.0 - r * 0.72)
            v = min(1.0, 0.35 * swirl + 0.75 * core)
            col = mix((192, 58, 12), (255, 224, 112), v)
            alpha = clamp(150 + 95 * v)
            px[x, y] = (col[0], col[1], col[2], alpha)
    return img



# --- City & furniture tiles (settlements) ---

def make_asphalt(name="asphalt"):
    return noisy_fill((58, 60, 64), 9, name, speckles=[((40, 42, 46), 0.16), ((84, 86, 90), 0.10)])


def make_road_line(color, dashed=True, name="road_line"):
    img = make_asphalt(name)
    px = img.load()
    for y in range(TILE_SIZE):
        if dashed and y >= 12:
            continue
        for x in (7, 8):
            px[x, y] = shade(color, 0.96 + 0.04 * ((x + y) % 2))
    return img


def make_crosswalk():
    img = make_asphalt("crosswalk")
    px = img.load()
    for y in range(TILE_SIZE):
        for x in range(TILE_SIZE):
            if (x // 4) % 2 == 0:
                px[x, y] = shade((236, 236, 232), 0.95 + 0.05 * ((x * 7 + y * 3) % 3) / 2)
    return img


def make_slabs(base, line, cell=8, name="slabs"):
    img = noisy_fill(base, 6, name)
    px = img.load()
    for i in range(TILE_SIZE):
        for k in range(0, TILE_SIZE, cell):
            px[k, i] = shade(line, 1.0)
            px[i, k] = shade(line, 1.0)
    return img


def make_concrete_panel():
    img = noisy_fill((196, 194, 188), 5, "concrete_panel")
    px = img.load()
    for i in range(TILE_SIZE):
        px[i, 0] = shade((150, 148, 144), 1.0)
        px[0, i] = shade((150, 148, 144), 1.0)
        px[i, 15] = shade((214, 212, 206), 1.0)
    return img


def make_office_window():
    # Dark reflective curtain wall: 2x2 panes with mullions and a sky glint.
    img = new_tile((0, 0, 0, 255))
    px = img.load()
    rng = make_rng("office_window")
    for y in range(TILE_SIZE):
        for x in range(TILE_SIZE):
            mullion = x in (0, 8) or y in (0, 8)
            if mullion:
                px[x, y] = (150, 156, 164, 255)
            else:
                t = (y % 8) / 8.0
                base = mix((70, 104, 140), (30, 46, 70), t)
                if (x % 8) + (y % 8) in (5, 6) and rng.random() < 0.8:
                    base = mix(base, (190, 214, 236), 0.45)
                px[x, y] = base
    return img


def make_roof_tiles(base, name):
    img = noisy_fill(base, 8, name)
    px = img.load()
    for y in range(TILE_SIZE):
        for x in range(TILE_SIZE):
            if y % 4 == 3:
                px[x, y] = shade(base, 0.62)
            elif (x + (4 if (y // 4) % 2 else 0)) % 8 == 0:
                px[x, y] = shade(base, 0.75)
            elif y % 4 == 0:
                px[x, y] = shade(base, 1.12)
    return img


def make_parquet():
    img = new_tile((0, 0, 0, 255))
    px = img.load()
    for y in range(TILE_SIZE):
        for x in range(TILE_SIZE):
            block = ((x // 4) + (y // 4)) % 2
            grain = ((y if block else x) % 4 == 0)
            base = (176, 128, 80) if block else (160, 114, 70)
            px[x, y] = shade(base, 0.8 if grain else 1.0 + 0.04 * ((x * 13 + y * 7) % 3 - 1))
    return img


def make_metro_tile():
    img = new_tile((0, 0, 0, 255))
    px = img.load()
    for y in range(TILE_SIZE):
        for x in range(TILE_SIZE):
            row = y // 4
            off = 4 if row % 2 else 0
            joint = y % 4 == 3 or (x + off) % 8 == 7
            px[x, y] = (178, 180, 176, 255) if joint else shade((240, 242, 238), 1.0 - 0.06 * ((y % 4) == 0))
    return img


def make_rail():
    # Two steel rails over wooden sleepers and ballast (rails run along v).
    img = noisy_fill((122, 118, 112), 22, "ballast", speckles=[((88, 86, 82), 0.2), ((156, 150, 142), 0.14)])
    px = img.load()
    for y in range(TILE_SIZE):
        if y % 4 in (1, 2):
            for x in range(1, 15):
                px[x, y] = shade((96, 68, 44), 1.0 - 0.08 * (x % 2))
        for x in (3, 12):
            px[x, y] = (186, 190, 196, 255)
            px[x + 1, y] = (120, 124, 130, 255)
    return img


def make_bookshelf():
    img = new_tile((0, 0, 0, 255))
    px = img.load()
    rng = make_rng("bookshelf")
    colours = [(150, 40, 36), (44, 82, 140), (54, 120, 64), (196, 160, 70), (110, 60, 120), (220, 214, 200)]
    for y in range(TILE_SIZE):
        for x in range(TILE_SIZE):
            px[x, y] = (110, 78, 46, 255)
    for shelf in (1, 9):
        x = 1
        while x < 15:
            w = 1 + (rng.random() < 0.4)
            c = colours[rng.randrange(len(colours))]
            h = 5 + rng.randrange(2)
            for xx in range(x, min(15, x + w)):
                for yy in range(shelf + 6 - h, shelf + 6):
                    px[xx, yy] = shade(c, 0.9 + 0.2 * (xx == x))
            x += w
    return img


def make_screen():
    img = new_tile((0, 0, 0, 255))
    px = img.load()
    for y in range(TILE_SIZE):
        for x in range(TILE_SIZE):
            edge = x in (0, 15) or y in (0, 15)
            px[x, y] = (26, 28, 32, 255) if edge else mix((40, 90, 160), (110, 190, 240), (x + y) / 30.0)
    return img


def make_stove_top():
    img = noisy_fill((44, 44, 48), 4, "stove_top")
    px = img.load()
    for cx, cy in ((4, 4), (11, 4), (4, 11), (11, 11)):
        for y in range(TILE_SIZE):
            for x in range(TILE_SIZE):
                d = math.hypot(x + 0.5 - cx, y + 0.5 - cy)
                if 1.5 < d < 3.2:
                    px[x, y] = (96, 96, 102, 255)
    return img


def make_goods_shelf():
    img = new_tile((0, 0, 0, 255))
    px = img.load()
    rng = make_rng("goods")
    colours = [(222, 62, 52), (246, 196, 52), (64, 150, 220), (90, 180, 90), (238, 238, 232), (200, 120, 60)]
    for y in range(TILE_SIZE):
        for x in range(TILE_SIZE):
            px[x, y] = (196, 198, 202, 255) if y % 8 in (6, 7) else (226, 228, 230, 255)
    for row in (0, 8):
        x = 1
        while x < 15:
            c = colours[rng.randrange(len(colours))]
            w = 2 + rng.randrange(2)
            h = 3 + rng.randrange(3)
            for xx in range(x, min(15, x + w)):
                for yy in range(row + 6 - h, row + 6):
                    px[xx, yy] = shade(c, 0.88 + 0.2 * (xx == x))
            x += w + 1
    return img


def make_lamp_glow():
    img = noisy_fill((255, 236, 186), 6, "lamp")
    px = img.load()
    for y in range(TILE_SIZE):
        for x in range(TILE_SIZE):
            d = math.hypot(x - 7.5, y - 7.5) / 10.6
            px[x, y] = mix((255, 250, 228), (240, 200, 130), d)
    return img


def make_marble(base=(232, 230, 224), vein=(168, 164, 160), name="marble"):
    img = noisy_fill(base, 4, name)
    px = img.load()
    rng = make_rng(name + "_veins")
    for _ in range(3):
        x, y = rng.randrange(16), 0
        while y < 16:
            px[x % 16, y] = shade(vein, 1.0)
            x += rng.choice((-1, 0, 1))
            y += 1
    return img

def build_blocks():
    dirt = make_dirt()
    stone = make_stone()
    red_rock = make_stone((154, 84, 62), "red_rock", var=14)
    greystone = make_stone((86, 88, 94), "greystone", var=13)
    sand = noisy_fill((224, 206, 152), 11, "sand", speckles=[((202, 182, 128), 0.14)])
    red_sand = noisy_fill((196, 108, 62), 12, "red_sand", speckles=[((172, 88, 48), 0.14)])

    tiles = [
        ("STONE", stone),
        ("DIRT", dirt),
        ("GRASS_TOP", make_grass_top()),
        ("GRASS_SIDE", make_side_overlay(dirt, (88, 150, 62), (112, 174, 78), "grass_side", 3, 6)),
        ("SAND", sand),
        ("WATER", make_water()),
        ("GLASS", make_glass()),
        ("ICE", noisy_fill((164, 212, 248), 10, "ice", horiz_bias=0.4, speckles=[((222, 242, 255), 0.12)])),
        ("LEAVES", make_leaves((218, 228, 216), "leaves", cutout=True)),
        ("LOG_SIDE", make_log_side((108, 80, 50), (78, 56, 34), "oak_log")),
        ("LOG_TOP", make_log_top((92, 66, 40), (186, 152, 104), (156, 122, 78), "oak_top")),
        ("BIRCH_SIDE", make_log_side((222, 218, 210), (190, 186, 178), "birch_log", birch=True)),
        ("BIRCH_TOP", make_log_top((214, 210, 202), (218, 198, 152), (192, 168, 124), "birch_top")),
        ("AUTUMN_LEAVES", make_leaves((214, 118, 42), "autumn_leaves", cutout=True, tint_var=26)),
        # Keep SNOW bright and smooth: mobs reuse SNOW tinted for clean character colours!
        ("SNOW", noisy_fill((246, 248, 252), 5, "snow")),
        ("SNOW_DIRT_SIDE", make_side_overlay(dirt, (240, 245, 252), (252, 254, 255), "snow_dirt", 3, 6)),
        ("SNOW_STONE_SIDE", make_side_overlay(stone, (240, 245, 252), (252, 254, 255), "snow_stone", 3, 6)),
        ("GRAVEL", noisy_fill((130, 126, 124), 24, "gravel", speckles=[((90, 88, 88), 0.18), ((166, 164, 162), 0.14)])),
        ("RED_SAND", red_sand),
        ("RED_ROCK", red_rock),
        ("RED_SAND_SIDE", make_side_overlay(red_rock, (196, 108, 62), (212, 122, 74), "red_sand_side", 3, 5)),
        ("GREYSTONE", greystone),
        ("CACTUS_SIDE", make_cactus(False)),
        ("CACTUS_TOP", make_cactus(True)),
        ("MUSHROOM_CAP_RED", noisy_fill((188, 44, 40), 10, "mcap_r", speckles=[((242, 238, 232), 0.14)])),
        ("MUSHROOM_CAP_TAN", noisy_fill((158, 118, 82), 12, "mcap_t", speckles=[((132, 94, 64), 0.15)])),
        ("LAVA", make_lava()),
        ("COAL_ORE", make_ore((126, 128, 132), (34, 34, 38), (58, 58, 64), "coal_ore", 11)),
        ("IRON_ORE", make_ore((126, 128, 132), (204, 168, 140), (234, 206, 180), "iron_ore", 9)),
        ("GOLD_ORE", make_ore((126, 128, 132), (238, 198, 52), (255, 238, 128), "gold_ore", 8)),
        ("DIAMOND_ORE", make_ore((126, 128, 132), (62, 224, 220), (168, 255, 252), "diamond_ore", 8)),
        ("EMERALD_ORE", make_ore((154, 84, 62), (46, 208, 88), (146, 252, 168), "emerald_ore", 7)),
        ("RUBY_ORE", make_ore((86, 88, 94), (218, 36, 62), (255, 118, 138), "ruby_ore", 7)),
        ("DRY_GRASS", make_plant_tuft("dry", (184, 162, 86))),
        ("DEAD_BUSH", make_plant_tuft("dead", (128, 88, 48))),
        ("MUSHROOM_RED", make_mushroom((196, 44, 40), [(6, 7), (9, 8), (7, 9)])),
        ("MUSHROOM_BROWN", make_mushroom((150, 108, 74))),
        ("PEBBLES", make_pebbles(False)),
        ("MOSSY_PEBBLES", make_pebbles(True)),
        ("WHEAT", make_wheat()),
        ("TUFT_A", make_plant_tuft("short")),
        ("TUFT_B", make_plant_tuft("tall")),
        ("TUFT_C", make_plant_tuft("fern")),
        ("FLOWER_RED", make_flower((224, 48, 52))),
        ("FLOWER_YELLOW", make_flower((246, 210, 48), center=(214, 136, 28))),
        ("FLOWER_BLUE", make_flower((72, 132, 242), center=(216, 234, 255))),
        ("FLOWER_WHITE", make_flower((244, 244, 240), center=(242, 208, 56))),
        ("LAVENDER", make_flower((156, 92, 226), center=(198, 152, 248), tall=True)),
        ("PLANKS", make_planks((168, 132, 82), "oak_planks")),
        ("PLANKS_RED", make_planks((156, 82, 62), "red_planks")),
        ("GLASS_FRAME", make_glass((230, 238, 244), glint=False)),
        # --- New survival blocks ---
        ("BEDROCK", noisy_fill((46, 46, 50), 28, "bedrock", speckles=[((20, 20, 24), 0.28), ((86, 86, 92), 0.16)])),
        ("COBBLESTONE", make_cobble((122, 124, 128), False, "cobble")),
        ("MOSSY_COBBLESTONE", make_cobble((118, 122, 124), True, "mossy_cobble")),
        ("STONE_BRICKS", make_bricks((124, 126, 130), (78, 80, 84), "stone_bricks", tall=True)),
        ("SANDSTONE_TOP", noisy_fill((220, 204, 152), 8, "sandstone_top")),
        ("SANDSTONE_SIDE", make_side_overlay(noisy_fill((214, 196, 142), 10, "ss_base", horiz_bias=0.7), (228, 212, 162), (236, 222, 174), "ss_side", 3, 4)),
        ("CLAY", noisy_fill((154, 162, 176), 9, "clay", horiz_bias=0.35)),
        ("BRICKS", make_bricks((156, 74, 58), (202, 196, 186), "bricks", tall=False)),
        ("OBSIDIAN", noisy_fill((28, 20, 42), 14, "obsidian", speckles=[((62, 36, 94), 0.18), ((14, 10, 22), 0.22)])),
        ("COPPER_ORE", make_ore((126, 128, 132), (206, 118, 72), (88, 178, 146), "copper_ore", 10)),
        ("SPRUCE_LOG_SIDE", make_log_side((68, 46, 28), (46, 30, 18), "spruce_log")),
        ("SPRUCE_LOG_TOP", make_log_top((58, 38, 22), (132, 98, 64), (104, 74, 46), "spruce_top")),
        ("SPRUCE_LEAVES", make_leaves((62, 106, 68), "spruce_leaves", cutout=True, tint_var=18)),
        ("BIRCH_PLANKS", make_planks((208, 194, 148), "birch_planks")),
        ("SPRUCE_PLANKS", make_planks((116, 82, 50), "spruce_planks")),
        ("CRAFTING_TABLE_TOP", make_crafting_table_top()),
        ("CRAFTING_TABLE_FRONT", make_crafting_table_side(True)),
        ("CRAFTING_TABLE_SIDE", make_crafting_table_side(False)),
        ("FURNACE_TOP", make_furnace_top()),
        ("FURNACE_SIDE", make_cobble((116, 118, 122), False, "furnace_side")),
        ("FURNACE_FRONT", make_furnace_front(False)),
        ("FURNACE_FRONT_LIT", make_furnace_front(True)),
        ("CHEST_TOP", make_chest("top")),
        ("CHEST_SIDE", make_chest("side")),
        ("CHEST_FRONT", make_chest("front")),
        ("COAL_BLOCK", make_metal_block((34, 34, 38), (58, 58, 66), (18, 18, 22), "coal_block")),
        ("COPPER_BLOCK", make_metal_block((196, 112, 74), (232, 152, 108), (134, 72, 46), "copper_block")),
        ("IRON_BLOCK", make_metal_block((214, 218, 222), (244, 246, 250), (156, 162, 170), "iron_block")),
        ("GOLD_BLOCK", make_metal_block((242, 202, 58), (255, 240, 134), (184, 136, 24), "gold_block")),
        ("DIAMOND_BLOCK", make_metal_block((82, 226, 222), (168, 255, 252), (42, 162, 166), "diamond_block")),
        ("HAY_BALE_TOP", noisy_fill((212, 178, 66), 16, "hay_top", speckles=[((176, 142, 44), 0.16)])),
        ("HAY_BALE_SIDE", make_hay_side()),
        ("WOOL_WHITE", noisy_fill((236, 234, 228), 10, "wool", horiz_bias=0.3, vert_bias=0.3)),
        ("CAMPFIRE_TOP", make_campfire_top()),
        ("DOOR_OAK_BOTTOM", make_door_tile(False)),
        ("DOOR_OAK_TOP", make_door_tile(True)),
        # --- Ballefars Garasje dimension blocks ---
        ("GARAGE_CONCRETE", make_garage_concrete()),
        ("GARAGE_FLOOR", make_garage_floor()),
        ("CORRUGATED_METAL", make_corrugated_metal()),
        ("CARDBOARD_BOX_TOP", make_cardboard_box(True)),
        ("CARDBOARD_BOX_SIDE", make_cardboard_box(False)),
        ("FLUORESCENT_LIGHT", make_fluorescent_light()),
        ("WASHING_MACHINE_SIDE", make_washing_machine(False)),
        ("WASHING_MACHINE_FRONT", make_washing_machine(True)),
        ("OIL_DRUM_TOP", make_oil_drum(True)),
        ("OIL_DRUM_SIDE", make_oil_drum(False)),
        ("GARAGE_PORTAL", make_garage_portal()),
        # Lightning fire, animated (4 consecutive frames)
        ("FIRE_0", make_fire(0)),
        ("FIRE_1", make_fire(1)),
        ("FIRE_2", make_fire(2)),
        ("FIRE_3", make_fire(3)),
        # --- Settlements: streets, buildings, interiors, transit ---
        ("ASPHALT", make_asphalt()),
        ("ROAD_LINE_WHITE", make_road_line((236, 236, 230), True, "line_white")),
        ("ROAD_LINE_WHITE_X", make_road_line((236, 236, 230), True, "line_white").rotate(90)),
        ("ROAD_LINE_YELLOW", make_road_line((236, 196, 52), False, "line_yellow")),
        ("ROAD_LINE_YELLOW_X", make_road_line((236, 196, 52), False, "line_yellow").rotate(90)),
        ("CROSSWALK", make_crosswalk()),
        ("CROSSWALK_X", make_crosswalk().rotate(90)),
        ("SIDEWALK", make_slabs((176, 176, 172), (140, 140, 138), 8, "sidewalk")),
        ("CONCRETE", noisy_fill((206, 206, 202), 4, "concrete")),
        ("CONCRETE_PANEL", make_concrete_panel()),
        ("OFFICE_WINDOW", make_office_window()),
        ("ROOF_TILES_RED", make_roof_tiles((168, 76, 56), "roof_red")),
        ("ROOF_TILES_GREY", make_roof_tiles((92, 96, 104), "roof_grey")),
        ("PLASTER", noisy_fill((234, 228, 214), 4, "plaster")),
        ("TILE_FLOOR", make_slabs((236, 236, 232), (196, 198, 200), 4, "tile_floor")),
        ("PARQUET", make_parquet()),
        ("METRO_TILE", make_metro_tile()),
        ("RAIL", make_rail()),
        ("RAIL_X", make_rail().rotate(90)),
        ("STEEL", make_metal_block((112, 118, 126), (150, 156, 164), (78, 82, 90), "steel")),
        ("MARBLE", make_marble()),
        ("BRONZE", make_metal_block((150, 104, 56), (196, 150, 90), (104, 70, 36), "bronze")),
        ("BOOKSHELF", make_bookshelf()),
        ("SCREEN", make_screen()),
        ("APPLIANCE", noisy_fill((238, 240, 242), 3, "appliance")),
        ("STOVE_TOP", make_stove_top()),
        ("FABRIC", noisy_fill((236, 234, 230), 7, "fabric", horiz_bias=0.5, vert_bias=0.5)),
        ("DARK_WOOD", make_planks((96, 64, 40), "dark_wood")),
        ("GOODS_SHELF", make_goods_shelf()),
        ("LAMP_GLOW", make_lamp_glow()),
    ]
    return tiles


# --- Item icon helpers (16x16 pixel-art masks) ---

def draw_mask(mask, palette):
    img = new_tile((0, 0, 0, 0))
    px = img.load()
    for y, row in enumerate(mask):
        for x, ch in enumerate(row):
            if ch in palette:
                px[x, y] = (*palette[ch], 255)
    return img


def outline_icon(img, outline_col=(22, 20, 24, 255)):
    src = img.load()
    out = img.copy()
    dst = out.load()
    for y in range(16):
        for x in range(16):
            if src[x, y][3] == 0:
                for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                    nx, ny = x + dx, y + dy
                    if 0 <= nx < 16 and 0 <= ny < 16 and src[nx, ny][3] > 0:
                        dst[x, y] = outline_col
                        break
    return out


PICKAXE_MASK = [
    "................",
    "......HHHHH.....",
    "....HHhhhHHH....",
    "...HH.....hHH...",
    "...........SH...",
    "..........S.HH..",
    ".........S...H..",
    "........S.......",
    ".......S........",
    "......S.........",
    ".....S..........",
    "....S...........",
    "...S............",
    "..S.............",
    "................",
    "................",
]

AXE_MASK = [
    "................",
    ".......HHH......",
    "......HhhHH.....",
    ".....HhhHSH.....",
    ".....HHhSHH.....",
    "......HHSH......",
    "........S.......",
    ".......S........",
    "......S.........",
    ".....S..........",
    "....S...........",
    "...S............",
    "..S.............",
    "................",
    "................",
    "................",
]

SHOVEL_MASK = [
    "................",
    "..........HHH...",
    ".........HhhHH..",
    ".........HhhHH..",
    ".........HHH....",
    "........S.......",
    ".......S........",
    "......S.........",
    ".....S..........",
    "....S...........",
    "...S............",
    "..S.............",
    "................",
    "................",
    "................",
    "................",
]

HOE_MASK = [
    "................",
    "......HHHHH.....",
    ".....HhhhHHH....",
    ".....HH...SH....",
    ".........S......",
    "........S.......",
    ".......S........",
    "......S.........",
    ".....S..........",
    "....S...........",
    "...S............",
    "..S.............",
    "................",
    "................",
    "................",
    "................",
]

SWORD_MASK = [
    "................",
    "............HH..",
    "...........HhH..",
    "..........HhH...",
    ".........HhH....",
    "........HhH.....",
    ".......HhH......",
    "....G.HhH.......",
    ".....GHH........",
    ".....SG.........",
    "....S..G........",
    "...S............",
    "..P.............",
    "................",
    "................",
    "................",
]

HELMET_MASK = [
    "................",
    "................",
    ".....HHHHHH.....",
    "....HhhhhhhH....",
    "...HhHHHHHHhH...",
    "...HHHHHHHHHH...",
    "...HH.HHHH.HH...",
    "...HH.H..H.HH...",
    "...HH......HH...",
    "...DD......DD...",
    "................",
    "................",
    "................",
    "................",
    "................",
    "................",
]

CHESTPLATE_MASK = [
    "................",
    "................",
    "..HHH......HHH..",
    ".HhhHH....HHhhH.",
    ".HhhhHHHHHHhhhH.",
    ".HHHHHHHHHHHHHH.",
    "..DDHHHHHHHHDD..",
    "....HHHHHHHH....",
    "....HhhhhhhH....",
    "....HHHHHHHH....",
    "....HHHHHHHH....",
    "....HDDDDDDH....",
    "....DDDDDDDD....",
    "................",
    "................",
    "................",
]

LEGGINGS_MASK = [
    "................",
    "................",
    "....HHHHHHHH....",
    "....HhhhhhhH....",
    "....HHHHHHHH....",
    "....HHHHHHHH....",
    "....HHH..HHH....",
    "....HHH..HHH....",
    "....HHH..HHH....",
    "....HHH..HHH....",
    "....HHH..HHH....",
    "....DDD..DDD....",
    "....DDD..DDD....",
    "................",
    "................",
    "................",
]

BOOTS_MASK = [
    "................",
    "................",
    "................",
    "................",
    "................",
    "................",
    "................",
    "...HHH....HHH...",
    "...HhH....HhH...",
    "...HHH....HHH...",
    "..HHHH....HHHH..",
    "..DDDD....DDDD..",
    "..DDDD....DDDD..",
    "................",
    "................",
    "................",
]

INGOT_MASK = [
    "................",
    "................",
    "................",
    "................",
    ".....HHHHHH.....",
    "....HhhhhhhH....",
    "...HhhhhhhhhH...",
    "..HHHHHHHHHHHH..",
    "..HDDDDDDDDDDH..",
    "...DDDDDDDDDD...",
    "................",
    "................",
    "................",
    "................",
    "................",
    "................",
]

GEM_MASK = [
    "................",
    "................",
    "......HHHH......",
    ".....HhhhhH.....",
    "....HhhHHhhH....",
    "...HhHHHHHHhH...",
    "...HHHHHHHHHH...",
    "....HDDDDDDH....",
    ".....HDDDDH.....",
    "......HDDH......",
    ".......DD.......",
    "................",
    "................",
    "................",
    "................",
    "................",
]

CHUNK_MASK = [
    "................",
    "................",
    "................",
    "......HHHH......",
    "....HHhhhhHH....",
    "...HhhHHHHhhH...",
    "...HHHHDDHHHH...",
    "...HHDDDDDDHH...",
    "....HDDDDDDH....",
    ".....DDDDDD.....",
    "......DDDD......",
    "................",
    "................",
    "................",
    "................",
    "................",
]

STICK_MASK = [
    "................",
    "................",
    "............h...",
    "...........Hh...",
    "..........Hh....",
    ".........Hh.....",
    "........Hh......",
    ".......Hh.......",
    "......Hh........",
    ".....Hh.........",
    "....Hh..........",
    "...Hh...........",
    "..DD............",
    "................",
    "................",
    "................",
]

APPLE_MASK = [
    "................",
    "........S.......",
    ".......S.LL.....",
    ".....HHHHHH.....",
    "....HhhHHHHH....",
    "...HhhHHHHHHH...",
    "...HHHHHHHHHH...",
    "...HHHHHHHHDD...",
    "...HHHHHHHDDD...",
    "....HHHHHDDD....",
    ".....HHDDDD.....",
    "......DDDD......",
    "................",
    "................",
    "................",
    "................",
]

BREAD_MASK = [
    "................",
    "................",
    "................",
    "................",
    ".....HHHHHH.....",
    "...HHhhhhhhHH...",
    "..HhhHhhHhhHhH..",
    "..HHHHHHHHHHHH..",
    "..DDDDDDDDDDDD..",
    "...DDDDDDDDDD...",
    "................",
    "................",
    "................",
    "................",
    "................",
    "................",
]

MEAT_MASK = [
    "................",
    "................",
    "................",
    ".....HHHHHH.....",
    "...HHhhhhhhHH...",
    "..HhhHBBBBHhhH..",
    "..HHHHBBBBHHHH..",
    "..HHHHBBBBDDDD..",
    "...HHDDDDDDDD...",
    "....DDDDDDDD....",
    "................",
    "................",
    "................",
    "................",
    "................",
    "................",
]

STEW_MASK = [
    "................",
    "................",
    "................",
    "................",
    "....SSSSSSSS....",
    "...SssssssssS...",
    "..SSssssssssSS..",
    "..BBBBBBBBBBBB..",
    "..BBbbbbbbbbBB..",
    "...BBBBBBBBBB...",
    "....BBBBBBBB....",
    ".....DDDDDD.....",
    "................",
    "................",
    "................",
    "................",
]

DYE_MASK = [
    "................",
    "................",
    "................",
    "......HHHH......",
    "....HHhhhhHH....",
    "...HhhhhhhhhH...",
    "...HHHHHHHHHH...",
    "....HDDDDDDH....",
    ".....DDDDDD.....",
    "................",
    "................",
    "................",
    "................",
    "................",
    "................",
    "................",
]

TORCH_ICON_MASK = [
    "................",
    ".......YY.......",
    "......YOOY......",
    "......OOOO......",
    ".......OO.......",
    ".......SS.......",
    ".......SS.......",
    ".......SS.......",
    ".......SS.......",
    ".......SS.......",
    ".......SS.......",
    ".......SS.......",
    ".......DD.......",
    "................",
    "................",
    "................",
]


def build_items():
    stick_pal = {"h": (166, 124, 72), "H": (126, 88, 46), "D": (86, 56, 28)}
    items = []

    def add(name, img):
        items.append((name, outline_icon(img)))

    add("STICK", draw_mask(STICK_MASK, stick_pal))
    add("COAL", draw_mask(CHUNK_MASK, {"h": (74, 76, 84), "H": (44, 46, 52), "D": (24, 24, 28)}))
    add("CHARCOAL", draw_mask(CHUNK_MASK, {"h": (94, 80, 68), "H": (56, 48, 42), "D": (30, 26, 22)}))
    add("RAW_COPPER", draw_mask(CHUNK_MASK, {"h": (98, 192, 158), "H": (212, 118, 72), "D": (146, 76, 46)}))
    add("RAW_IRON", draw_mask(CHUNK_MASK, {"h": (236, 210, 184), "H": (196, 158, 128), "D": (132, 102, 82)}))
    add("RAW_GOLD", draw_mask(CHUNK_MASK, {"h": (255, 242, 140), "H": (238, 194, 46), "D": (176, 124, 22)}))
    add("COPPER_INGOT", draw_mask(INGOT_MASK, {"h": (242, 162, 114), "H": (206, 116, 74), "D": (144, 74, 44)}))
    add("IRON_INGOT", draw_mask(INGOT_MASK, {"h": (248, 250, 254), "H": (208, 214, 220), "D": (142, 148, 158)}))
    add("GOLD_INGOT", draw_mask(INGOT_MASK, {"h": (255, 246, 146), "H": (244, 202, 52), "D": (182, 132, 22)}))
    add("DIAMOND", draw_mask(GEM_MASK, {"h": (192, 255, 252), "H": (72, 228, 224), "D": (32, 156, 166)}))
    add("EMERALD", draw_mask(GEM_MASK, {"h": (164, 255, 178), "H": (44, 208, 86), "D": (20, 134, 52)}))
    add("RUBY", draw_mask(GEM_MASK, {"h": (255, 146, 162), "H": (222, 34, 60), "D": (142, 16, 36)}))
    add("FLINT", draw_mask(GEM_MASK, {"h": (118, 120, 126), "H": (66, 68, 74), "D": (34, 34, 40)}))
    add("CLAY_BALL", draw_mask(CHUNK_MASK, {"h": (186, 194, 208), "H": (152, 160, 176), "D": (114, 122, 138)}))
    add("BRICK", draw_mask(INGOT_MASK, {"h": (196, 102, 82), "H": (162, 72, 54), "D": (114, 46, 34)}))
    add("LEATHER", draw_mask(CHESTPLATE_MASK, {"h": (192, 124, 72), "H": (152, 90, 48), "D": (106, 60, 30)}))
    add("FEATHER", draw_mask(STICK_MASK, {"h": (252, 252, 252), "H": (226, 226, 232), "D": (176, 176, 184)}))
    add("BONE", draw_mask(STICK_MASK, {"h": (248, 244, 232), "H": (228, 222, 204), "D": (188, 180, 162)}))
    add("STRING", draw_mask(DYE_MASK, {"h": (250, 250, 250), "H": (226, 226, 232), "D": (186, 186, 194)}))
    add("WHEAT_ITEM", make_wheat())
    add("GLOW_SHARD", draw_mask(GEM_MASK, {"h": (232, 196, 255), "H": (166, 86, 255), "D": (104, 42, 196)}))
    add("BOWL", draw_mask(STEW_MASK, {"S": (0, 0, 0), "s": (0, 0, 0), "B": (154, 108, 62), "b": (126, 84, 46), "D": (92, 58, 28)}))
    # Clear empty top of bowl
    bimg = items[-1][1]
    bpx = bimg.load()
    for y in range(0, 7):
        for x in range(16):
            bpx[x, y] = (0, 0, 0, 0)
    items[-1] = ("BOWL", outline_icon(bimg))

    dyes = [
        ("DYE_RED", (246, 98, 98), (218, 42, 46), (146, 20, 26)),
        ("DYE_YELLOW", (255, 240, 122), (244, 204, 42), (178, 138, 18)),
        ("DYE_GREEN", (112, 224, 96), (54, 168, 48), (32, 112, 28)),
        ("DYE_BLUE", (118, 168, 255), (48, 102, 228), (26, 62, 158)),
        ("DYE_PURPLE", (202, 132, 252), (146, 62, 218), (94, 34, 152)),
        ("DYE_WHITE", (252, 252, 252), (228, 228, 232), (182, 182, 190)),
    ]
    for dname, h, m, d in dyes:
        add(dname, draw_mask(DYE_MASK, {"h": h, "H": m, "D": d}))

    add("TORCH_ITEM", draw_mask(TORCH_ICON_MASK, {"Y": (255, 244, 146), "O": (255, 146, 36), "S": (146, 104, 58), "D": (96, 64, 34)}))

    # 6 Tool & Weapon Tiers
    tiers = [
        ("WOOD", (196, 154, 96), (154, 114, 64), (108, 76, 40)),
        ("STONE", (174, 176, 182), (128, 130, 136), (86, 88, 94)),
        ("COPPER", (242, 162, 114), (206, 116, 74), (138, 72, 42)),
        ("IRON", (248, 250, 254), (208, 214, 220), (136, 142, 152)),
        ("GOLD", (255, 246, 146), (244, 202, 52), (178, 128, 22)),
        ("DIAMOND", (184, 255, 252), (68, 226, 222), (32, 152, 162)),
    ]
    for tname, hi, main, dark in tiers:
        pal = {"h": hi, "H": main, "D": dark, "S": (132, 92, 48), "G": dark, "P": hi}
        add(f"{tname}_PICKAXE", draw_mask(PICKAXE_MASK, pal))
        add(f"{tname}_AXE", draw_mask(AXE_MASK, pal))
        add(f"{tname}_SHOVEL", draw_mask(SHOVEL_MASK, pal))
        add(f"{tname}_HOE", draw_mask(HOE_MASK, pal))
        add(f"{tname}_SWORD", draw_mask(SWORD_MASK, pal))

    # 5 Armor Tiers
    armor_tiers = [
        ("LEATHER", (196, 128, 74), (156, 92, 48), (106, 60, 30)),
        ("COPPER", (242, 162, 114), (206, 116, 74), (138, 72, 42)),
        ("IRON", (248, 250, 254), (208, 214, 220), (136, 142, 152)),
        ("GOLD", (255, 246, 146), (244, 202, 52), (178, 128, 22)),
        ("DIAMOND", (184, 255, 252), (68, 226, 222), (32, 152, 162)),
    ]
    for tname, hi, main, dark in armor_tiers:
        pal = {"h": hi, "H": main, "D": dark}
        add(f"{tname}_HELMET", draw_mask(HELMET_MASK, pal))
        add(f"{tname}_CHESTPLATE", draw_mask(CHESTPLATE_MASK, pal))
        add(f"{tname}_LEGGINGS", draw_mask(LEGGINGS_MASK, pal))
        add(f"{tname}_BOOTS", draw_mask(BOOTS_MASK, pal))

    # Foods
    add("APPLE", draw_mask(APPLE_MASK, {"h": (255, 114, 108), "H": (218, 38, 42), "D": (146, 20, 26), "S": (118, 76, 40), "L": (72, 176, 56)}))
    add("BREAD", draw_mask(BREAD_MASK, {"h": (236, 190, 106), "H": (204, 148, 66), "D": (148, 96, 36)}))
    add("RAW_MEAT", draw_mask(MEAT_MASK, {"h": (246, 158, 156), "H": (216, 104, 102), "D": (168, 64, 64), "B": (244, 238, 226)}))
    add("COOKED_MEAT", draw_mask(MEAT_MASK, {"h": (196, 124, 78), "H": (152, 82, 44), "D": (102, 50, 24), "B": (238, 224, 198)}))
    add("MUSHROOM_STEW", draw_mask(STEW_MASK, {"S": (196, 144, 96), "s": (168, 112, 68), "B": (154, 108, 62), "b": (126, 84, 46), "D": (92, 58, 28)}))
    add("ROASTED_MUSHROOM", make_mushroom((176, 114, 58)))
    add("WILD_BERRY", draw_mask(APPLE_MASK, {"h": (166, 112, 246), "H": (116, 48, 204), "D": (72, 24, 138), "S": (72, 132, 52), "L": (78, 168, 58)}))
    add("GOLDEN_APPLE", draw_mask(APPLE_MASK, {"h": (255, 250, 172), "H": (246, 204, 46), "D": (184, 134, 18), "S": (132, 92, 42), "L": (118, 224, 88)}))

    # Vehicles
    boat_mask = [
        "................",
        "................",
        "....S......S....",
        ".....S....S.....",
        "......S..S......",
        "..hh...SS...hh..",
        ".hHHh......hHHh.",
        ".hHHHhhhhhhHHHh.",
        ".hHHddddddddHHh.",
        "..hHHHHHHHHHHh..",
        "..hHHDDDDDDHHh..",
        "...hDDDDDDDDh...",
        "....DDDDDDDD....",
        "................",
        "................",
        "................",
    ]
    add("OAK_BOAT", draw_mask(boat_mask, {
        "h": (204, 162, 104),
        "H": (168, 126, 74),
        "d": (116, 82, 44),
        "D": (92, 62, 32),
        "S": (222, 186, 126),
    }))

    # Buckets
    bucket_mask = [
        "................",
        "................",
        "....HHHHHHHH....",
        "...HhhhhhhhhH...",
        "..HHFFffffFFHH..",
        "..HFFFFFFFFFFH..",
        "..HhhhhhhhhhhH..",
        "...HHHHHHHHHH...",
        "...HhhHHHHDDH...",
        "...HhhHHHHDDH...",
        "....HhHHHHDD....",
        "....HhHHHHDD....",
        ".....HHDDDD.....",
        "......DDDD......",
        "................",
        "................",
    ]
    iron_b = {"h": (244, 246, 250), "H": (196, 202, 210), "D": (122, 128, 138)}
    add("BUCKET", draw_mask(bucket_mask, {**iron_b, "F": (96, 100, 108), "f": (72, 76, 84)}))
    add("WATER_BUCKET", draw_mask(bucket_mask, {**iron_b, "F": (48, 132, 232), "f": (118, 192, 252)}))
    add("LAVA_BUCKET", draw_mask(bucket_mask, {**iron_b, "F": (242, 112, 24), "f": (255, 224, 92)}))

    # Oak Door item icon
    door_mask = [
        "....DDDDDDDD....",
        "....DhhhhhhD....",
        "....Dh.hh.hD....",
        "....Dh.hh.hD....",
        "....DhhhhhhD....",
        "....Dh.hh.hD....",
        "....Dh.hh.hD....",
        "....DHHHHHHD....",
        "....DHHHHKHD....",
        "....DHhHHhHD....",
        "....DHdHHdHD....",
        "....DHdHHdHD....",
        "....DHhHHhHD....",
        "....DHHHHHHD....",
        "....DDDDDDDD....",
        "................",
    ]
    add("OAK_DOOR", draw_mask(door_mask, {
        "h": (192, 150, 94),
        "H": (158, 118, 70),
        "d": (124, 88, 48),
        "D": (92, 62, 32),
        "K": (228, 196, 88),
    }))

    # Ballefars Red Lighter (ignites Garage Portals)
    lighter_mask = [
        "................",
        ".......F........",
        "......FfF.......",
        "......Fff.......",
        ".......O........",
        ".....SSSSS......",
        ".....SssSS......",
        ".....SSSSS......",
        ".....RrrRR......",
        ".....RrrRR......",
        ".....RrrRR......",
        ".....RrrRR......",
        ".....RrrRR......",
        ".....RrrRR......",
        ".....DDDDD......",
        "................",
    ]
    add("RED_LIGHTER", draw_mask(lighter_mask, {
        "F": (255, 138, 28),
        "f": (255, 238, 132),
        "O": (232, 92, 22),
        "S": (184, 190, 200),
        "s": (236, 240, 246),
        "R": (198, 28, 24),
        "r": (238, 56, 46),
        "D": (128, 16, 16),
    }))

    # Garage Wrench (Skiftenøkkel)
    wrench_mask = [
        "................",
        "..........hh....",
        ".........hHHh...",
        "........hH..h...",
        "........hH......",
        "........hHHh....",
        ".......hHHh.....",
        "......hHHd......",
        ".....hHHd.......",
        "....hHHd........",
        "...hHHd.........",
        "..hHHd..........",
        "..hHd...........",
        "...dd...........",
        "................",
        "................",
    ]
    add("GARAGE_WRENCH", draw_mask(wrench_mask, {
        "h": (236, 240, 246),
        "H": (176, 184, 194),
        "d": (106, 114, 124),
    }))

    return items


def save_sheet(tiles, columns, png_path: Path, header_path: Path, ns: str):
    rows = (len(tiles) + columns - 1) // columns
    sheet = Image.new("RGBA", (columns * TILE_SIZE, rows * TILE_SIZE), (0, 0, 0, 0))
    for i, (_, img) in enumerate(tiles):
        assert img.size == (TILE_SIZE, TILE_SIZE)
        sheet.paste(img, ((i % columns) * TILE_SIZE, (i // columns) * TILE_SIZE))
    png_path.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(png_path, optimize=True)

    header_path.parent.mkdir(parents=True, exist_ok=True)
    lines = [
        "// GENERATED by tools/generate_textures.py - do not edit by hand.",
        "#pragma once",
        "",
        "#include <cstdint>",
        "",
        f"namespace {ns} {{",
        f"constexpr uint32_t TILE_SIZE = {TILE_SIZE};",
        f"constexpr uint32_t SHEET_COLUMNS = {columns};",
        f"constexpr uint32_t SHEET_ROWS = {rows};",
        f"constexpr uint32_t TILE_COUNT = {len(tiles)};",
        "",
    ]
    lines += [f"constexpr uint32_t {name} = {i};" for i, (name, _) in enumerate(tiles)]
    lines += [f"}} // namespace {ns}", ""]
    header_path.write_text("\n".join(lines))
    print(f"Wrote {png_path.relative_to(REPO)} ({sheet.size[0]}x{sheet.size[1]}, {len(tiles)} tiles) -> {header_path.relative_to(REPO)}")


def main():
    blocks = build_blocks()
    items = build_items()
    save_sheet(blocks, BLOCK_COLUMNS, REPO / "textures" / "blocks.png", REPO / "src" / "world" / "block_textures.hpp", "lve::tex")
    save_sheet(items, ITEM_COLUMNS, REPO / "textures" / "items.png", REPO / "src" / "game" / "item_textures.hpp", "lve::item_tex")


if __name__ == "__main__":
    main()
