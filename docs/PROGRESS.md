# Voxel Survival & Multiplayer — Implementation Progress

See [GAMEPLAY_MULTIPLAYER_PLAN.md](GAMEPLAY_MULTIPLAYER_PLAN.md) for the full design.

## Status Legend
- `[ ]` Not started
- `[~]` In progress
- `[x]` Done (built, verified, committed)

---

## Milestone 0: Planning & Documentation
- [x] Architecture & 7-milestone plan (`docs/GAMEPLAY_MULTIPLAYER_PLAN.md`)
- [x] Progress tracker (`docs/PROGRESS.md`)

## Milestone 1: Build System & `voxel_core` Separation
- [x] `LveWorldEdits` iteration/bulk snapshot helpers
- [x] Headless `ServerWorld` (`src/world/server_world.*`)
- [x] `CMakeLists.txt` refactored with `voxel_core` static lib, `miniupnpc`, `Catch2` (`VoxelTests`)

## Milestone 2: Blocks, Worldgen Additions & Unified Procedural Texture Pack
- [x] Procedural 16×16 pixel-art generator (`tools/generate_textures.py`) for `blocks.png` + `items.png`
- [x] `LveTextureArray` nearest magFilter + `LveTexture2D` atlas loader (`src/engine/lve_texture.*`)
- [x] Expanded `BlockState` & `BlockProperties` (hardness, tools, harvest tier, front face, workstations)
- [x] `lve_chunk.cpp` front-face texture support
- [x] `WorldGenerator` updates (bedrock, copper ore, clay, sandstone, spruce trees) + `WorldGenTest` pass

## Milestone 3: Item Registry, Inventory, Crafting, Smelting & Block Entities
- [ ] `ItemRegistry` (~125+ items + block drop tables) (`src/game/item_types.*`)
- [ ] `Inventory` (hotbar, backpack, armor, click/split/merge/shift-transfer, durability) (`src/game/inventory.*`)
- [ ] `RecipeRegistry` (2×2 & 3×3 shaped w/ trim & mirror, tags, shapeless, smelting, fuels) (`src/game/recipe_registry.*`)
- [ ] `BlockEntityMap` (Furnace ticking + Chest 27-slot) (`src/game/block_entity.*`)

## Milestone 4: Survival Vitals, Mining, Combat, 3D Dropped Items & Headless Mobs
- [ ] `PlayerVitals` (Health, Hunger, Saturation, Exhaustion, Breath, Fall/Lava/Drown, Armor) (`src/game/player_vitals.*`)
- [ ] `MiningSystem` (hardness, tool speedup, harvest rules) (`src/game/mining_system.hpp`)
- [ ] `DroppedItemSim` (physics, merging, pickup magnet) (`src/game/dropped_items.*`)
- [ ] `MobSim` (headless BALLEFAR + Wild Boar AI, combat, loot) (`src/game/mob_sim.*`)

## Milestone 5: World Persistence
- [ ] `WorldPersistence` atomic binary save/load (`src/game/world_persistence.*`)

## Milestone 6: Multiplayer Networking, UPnP/NAT-PMP & Standalone `VoxelServer`
- [ ] `BinaryCodec` & `Protocol` (`src/net/binary_codec.hpp`, `src/net/protocol.hpp`)
- [ ] `LocalTransport` & dual-stack reliable `UdpTransport` (`src/net/*transport*`)
- [ ] `NatMapper` (UPnP IGD via `miniupnpc` + raw NAT-PMP + LAN/IPv6 + CGNAT warning) (`src/net/nat_mapper.*`)
- [ ] Authoritative `GameServer` (20 TPS, runtime listen hosting) & `GameClient` (`src/net/game_server.*`, `src/net/game_client.*`)
- [ ] Standalone headless `VoxelServer` binary (`src/server_main.cpp`)

## Milestone 7: Client Integration, Gameplay HUD, Inventory UI & Entity Rendering
- [ ] `EntityRenderer` (BALLEFAR, Wild Boar, Remote Players, 3D Dropped Items) (`src/gameplay/entity_renderer.*`)
- [ ] `GameHud` (Vitals, Hotbar, Mining progress, Inventory, Crafting Table, Recipe Book, Furnace, Chest, Creative Palette, Death Screen, Chat, Multiplayer Host/Join Menu) (`src/ui/game_hud.*`)
- [ ] `PlayerController` survival/interaction updates (`src/gameplay/player_controller.*`)
- [ ] `FirstApp` wiring & cleanup (`src/first_app.*`, `src/ui/lve_debug_ui.*`)
- [ ] `AGENTS.md` updated to document new architecture

## Verification
- [ ] `VoxelTests` (Catch2) all passing
- [ ] `WorldGenTest` passing
- [ ] `LveEngine` & `VoxelServer` build and runtime verification (zero Vulkan validation errors)
