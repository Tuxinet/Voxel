# Texture credits

`blocks.png` and `items.png` are procedurally generated 16×16 pixel-art sheets produced by
`tools/generate_textures.py` (original procedural artwork, CC0 / public domain).

To regenerate both sheets and their C++ index headers (`src/world/block_textures.hpp` and
`src/game/item_textures.hpp`):

```sh
python3 tools/generate_textures.py
```

The legacy Kenney CC0 tile sheet builder remains in `tools/build_sheet.py` for reference.
