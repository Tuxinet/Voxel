#!/usr/bin/env python3
"""Build the block texture sheet from Kenney's Voxel Pack (CC0).

Usage:
    python3 tools/build_sheet.py <Voxel Pack>/PNG/Tiles <Foliage Sprites>/PNG/Shaded

Writes:
    textures/blocks.png                  grid of TILE_SIZE tiles, row-major
    src/systems/block_textures.hpp       generated tile-index constants

The tile order below is the single source of truth: the C++ side only uses the generated
constants. Append new tiles at the end to keep existing indices stable. Animated textures
are consecutive tiles (frame 0 first).

Sources: https://www.kenney.nl/assets/voxel-pack and https://www.kenney.nl/assets/foliage-sprites
(both CC0, see textures/CREDITS.md)
"""

import sys
from pathlib import Path

from PIL import Image, ImageFilter

TILE_SIZE = 128
COLUMNS = 4

# (constant name, source) - source is a file in the Voxel Pack's PNG/Tiles (without .png), or
# a ("foliage", sprite number, recolour) tuple for Kenney's Foliage Sprites (white, shaded
# silhouettes: recolour None keeps them white so the game can tint them per biome).
TILES = [
    ("STONE", "stone"),
    ("DIRT", "dirt"),
    ("GRASS_TOP", "grass_top"),
    ("GRASS_SIDE", "dirt_grass"),
    ("SAND", "sand"),
    ("WATER", "water"),
    ("GLASS", "glass"),
    ("ICE", "ice"),
    ("LEAVES", "leaves_transparent"),
    # --- world generator blocks ---
    ("LOG_SIDE", "trunk_side"),
    ("LOG_TOP", "trunk_top"),
    ("BIRCH_SIDE", "trunk_white_side"),
    ("BIRCH_TOP", "trunk_white_top"),
    ("AUTUMN_LEAVES", "leaves_orange_transparent"),
    ("SNOW", "snow"),
    ("SNOW_DIRT_SIDE", "dirt_snow"),
    ("SNOW_STONE_SIDE", "stone_snow"),
    ("GRAVEL", "gravel_stone"),
    ("RED_SAND", "redsand"),
    ("RED_ROCK", "redstone"),
    ("RED_SAND_SIDE", "redstone_sand"),
    ("GREYSTONE", "greystone"),
    ("CACTUS_SIDE", "cactus_side"),
    ("CACTUS_TOP", "cactus_top"),
    ("MUSHROOM_CAP_RED", "cotton_red"),
    ("MUSHROOM_CAP_TAN", "cotton_tan"),
    ("LAVA", "lava"),
    ("COAL_ORE", "stone_coal"),
    ("IRON_ORE", "stone_iron"),
    ("GOLD_ORE", "stone_gold"),
    ("DIAMOND_ORE", "stone_diamond"),
    ("EMERALD_ORE", "redstone_emerald"),
    ("RUBY_ORE", "greystone_ruby"),
    # plants (drawn as crossed quads)
    ("DRY_GRASS", "grass_tan"),
    ("DEAD_BUSH", "grass_brown"),
    ("MUSHROOM_RED", "mushroom_red"),
    ("MUSHROOM_BROWN", "mushroom_brown"),
    ("PEBBLES", "rock"),
    ("MOSSY_PEBBLES", "rock_moss"),
    ("WHEAT", "wheat_stage4"),
    ("TUFT_A", ("foliage", 54, None)),
    ("TUFT_B", ("foliage", 62, None)),
    ("TUFT_C", ("foliage", 68, None)),
    ("FLOWER_RED", ("foliage", 71, (220, 50, 60))),
    ("FLOWER_YELLOW", ("foliage", 71, (245, 200, 40))),
    ("FLOWER_BLUE", ("foliage", 61, (80, 120, 240))),
    ("FLOWER_WHITE", ("foliage", 61, (245, 245, 245))),
    ("LAVENDER", ("foliage", 73, (150, 90, 220))),
    ("PLANKS", "wood"),
    ("PLANKS_RED", "wood_red"),
    ("GLASS_FRAME", "glass_frame"),
]

STEM_GREEN = (70, 160, 60)


def foliage_tile(foliage_dir: Path, number: int, colour) -> Image.Image:
    """A Foliage Sprites silhouette scaled to a tile. With a colour, flower heads take that
    colour and everything else becomes green. Heads = thick blobs (a morphological opening of
    the alpha mask, erode then dilate, removes thin stems) that aren't in the bottom 30% of
    the sprite (where stems widen into leaves). The sprite's own shading is kept by
    multiplying with its grey value."""
    sprite = Image.open(foliage_dir / f"sprite_{number:04d}.png").convert("RGBA")
    sprite = sprite.resize((TILE_SIZE, TILE_SIZE), Image.LANCZOS)
    if colour is None:
        return sprite
    alpha = sprite.getchannel("A").point(lambda a: 255 if a > 127 else 0)
    heads = alpha.filter(ImageFilter.MinFilter(7)).filter(ImageFilter.MaxFilter(9)).load()
    bbox = sprite.getbbox()
    lowest_head = bbox[1] + (bbox[3] - bbox[1]) * 0.7
    pixels = sprite.load()
    for y in range(TILE_SIZE):
        for x in range(TILE_SIZE):
            r, g, b, a = pixels[x, y]
            if a:
                base = colour if heads[x, y] and y < lowest_head else STEM_GREEN
                shade = r / 255.0
                pixels[x, y] = (int(base[0] * shade), int(base[1] * shade), int(base[2] * shade), a)
    return sprite

REPO = Path(__file__).resolve().parent.parent


def main() -> None:
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    tiles_dir = Path(sys.argv[1])
    foliage_dir = Path(sys.argv[2])

    rows = (len(TILES) + COLUMNS - 1) // COLUMNS
    sheet = Image.new("RGBA", (COLUMNS * TILE_SIZE, rows * TILE_SIZE), (0, 0, 0, 0))
    for i, (name, source) in enumerate(TILES):
        if isinstance(source, tuple):
            _, number, recolour = source
            tile = foliage_tile(foliage_dir, number, recolour)
        else:
            tile = Image.open(tiles_dir / f"{source}.png").convert("RGBA")
        if tile.size != (TILE_SIZE, TILE_SIZE):
            sys.exit(f"{name} is {tile.size}, expected {TILE_SIZE}x{TILE_SIZE}")
        sheet.paste(tile, ((i % COLUMNS) * TILE_SIZE, (i // COLUMNS) * TILE_SIZE))

    out_png = REPO / "textures" / "blocks.png"
    out_png.parent.mkdir(exist_ok=True)
    sheet.save(out_png, optimize=True)

    lines = [
        "// GENERATED by tools/build_sheet.py - do not edit by hand.",
        "#pragma once",
        "",
        "#include <cstdint>",
        "",
        "namespace lve::tex {",
        f"constexpr uint32_t TILE_SIZE = {TILE_SIZE};",
        f"constexpr uint32_t TILE_COUNT = {len(TILES)};",
        "",
    ]
    lines += [f"constexpr uint32_t {name} = {i};" for i, (name, _) in enumerate(TILES)]
    lines += ["} // namespace lve::tex", ""]
    (REPO / "src" / "systems" / "block_textures.hpp").write_text("\n".join(lines))

    print(f"Wrote {out_png.relative_to(REPO)} ({sheet.size[0]}x{sheet.size[1]}, {len(TILES)} tiles)")


if __name__ == "__main__":
    main()
