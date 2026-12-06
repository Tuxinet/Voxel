# Voxel → Survival & Multiplayer Game: Architecture & Implementation Plan

## Goal

Transform **Voxel** from a graphics/voxel sandbox into a modular, expandable Minecraft-inspired survival game with seamless singleplayer and multiplayer:

1. **Clean Engine / Game / Simulation Split (`voxel_core`)**: Extract a Vulkan-free static library (`voxel_core`) containing world data, gameplay systems, persistence, and networking so the graphical client (`LveEngine`) and a standalone headless server (`VoxelServer`) share the exact same authoritative 20 TPS simulation.
2. **Unified Procedural Pixel-Art Texture Set**: Deterministic 16×16 pixel-art generator (`tools/generate_textures.py`) producing `textures/blocks.png` (~75 block tiles) and `textures/items.png` (~80 non-block item icons), with crisp `VK_FILTER_NEAREST` magnification + linear mipmaps + 16× anisotropy.
3. **Rich Item, Inventory & Workstation Systems**: Separate `BlockState` (voxels) from `ItemId` (~125+ items: blocks, raw ores, ingots, gems, 6 tiers of tools & swords, 5 tiers of armor, food, dyes, materials). Full Minecraft-style inventory (9 hotbar + 27 backpack + 4 armor + 2×2 crafting + cursor stack), **Crafting Table** (3×3 shaped w/ trimming & mirroring + shapeless + tags + recipe book), **Furnace** (smelting/cooking + fuel burn + lit emissive block state), and **Chest** (27-slot shared storage).
4. **Full Survival Gameplay Loop**: Classic Minecraft **Health + Hunger + Saturation + Exhaustion** (sprinting requires hunger > 6, natural regen at ≥ 18, starvation at 0, underwater breath/drowning, fall damage, lava damage, armor reduction, death drops & respawn), **timed block mining** with hardness/tool-tier harvest rules, **3D dropped item entities** on the ground with merging and pickup magnet, surface passive wildlife (**Wild Boar**) alongside underground **BALLEFAR**, and **world persistence** to disk.
5. **Multiplayer (Dedicated + In-Client Listen Server, Zero Manual Port Forwarding)**: Authoritative 20 TPS `GameServer` used identically for Singleplayer (in-process `LocalTransport`), Listen Server (client opens world to network), and Standalone `VoxelServer` CLI executable. Dual-stack IPv4/IPv6 reliable UDP transport + automatic **UPnP IGD (`miniupnpc`) & NAT-PMP** port mapping with public IP discovery, CGNAT detection, remote player avatars with nameplates, and chat.

---

## Architecture

```
┌───────────────────────────────────────────────────────────────────────────┐
│                         voxel_core (Static Library)                       │
│                   ZERO Vulkan, ZERO GLFW, ZERO ImGui                      │
├───────────────────────────────────────────────────────────────────────────┤
│ src/world/       BlockState, BlockProperties (hardness, tool req, drops,  │
│                  6-face tiles), ChunkData, WorldGenerator, LveWorldEdits, │
│                  ServerWorld (headless chunk cache + edits + raycast)     │
├───────────────────────────────────────────────────────────────────────────┤
│ src/game/        ItemId & ItemRegistry (125+ items: blocks, tools,        │
│                  weapons, armor, food, ores, ingots, materials, dyes),    │
│                  ItemStack, Inventory (36 slots + 4 armor + cursor),      │
│                  RecipeRegistry (Minecraft 2x2 / 3x3 shaped w/ trim +     │
│                  mirror + shapeless + smelting + fuel registries),        │
│                  BlockEntity (Furnace state + ticking, Chest 27-slot),    │
│                  PlayerVitals (Health, Hunger, Saturation, Exhaustion,    │
│                  Breath, Armor defense, Fall/Lava/Drowning/Starvation),   │
│                  MiningSystem (hardness, tool tier/type speed & harvest), │
│                  DroppedItem (physics, merging, pickup magnet, despawn),  │
│                  MobSim (headless mob AI/physics/combat/loot drops),      │
│                  WorldPersistence (binary save/load: meta, edits,         │
│                  block entities, dropped items, player state)             │
├───────────────────────────────────────────────────────────────────────────┤
│ src/net/         BinaryCodec (endian-safe reader/writer),                 │
│                  Protocol (versioned packet IDs & structs),               │
│                  UdpTransport (IPv4/IPv6 dual-stack UDP + reliable        │
│                  ordered channel + unreliable state channel + heartbeat), │
│                  LocalTransport (in-process queue for SP/listen host),    │
│                  NatMapper (UPnP IGD via miniupnpc + raw NAT-PMP +        │
│                  external IP & CGNAT detection, clean unmap on shutdown), │
│                  GameServer (authoritative 20 TPS sim loop, multi-player  │
│                  session mgr, edit/entity/container/inventory sync),      │
│                  GameClient (local loopback or remote UDP replica)        │
└───────────────────────────────┬───────────────────────┬───────────────────┘
                                │                       │
            ┌───────────────────▼──────────┐ ┌──────────▼──────────────────┐
            │   VoxelServer (Executable)   │ │    LveEngine (Executable)   │
            │  Headless Dedicated Server   │ │  Vulkan + GLFW + ImGui App  │
            │  CLI: --port --seed --world  │ │  Singleplayer / Host / Join │
            │       --no-upnp --max-players│ │  HUD, Inventory, Crafting,  │
            └──────────────────────────────┘ │  Furnace, Chest, Remote     │
                                             │  Player Avatars, 3D Drops   │
                                             └─────────────────────────────┘
```

---

## Milestones

### Milestone 1: Build System & `voxel_core` Separation
- Create static library `voxel_core` in `CMakeLists.txt` (zero Vulkan/GLFW/ImGui).
- Add `ServerWorld` (`src/world/server_world.*`) and bulk snapshot/load helpers on `LveWorldEdits`.
- Wire `miniupnpc` and `Catch2` (`VoxelTests`) into `CMakeLists.txt`.

### Milestone 2: Blocks, Worldgen Additions & Unified Procedural Texture Pack
- `tools/generate_textures.py` → generates `textures/blocks.png` (16×16 tiles) + `src/world/block_textures.hpp` and `textures/items.png` (16×16 icons) + `src/game/item_textures.hpp`.
- Switch `LveTextureArray` `magFilter` to `VK_FILTER_NEAREST` and add `LveTexture2D` for single-descriptor ImGui item icon atlas.
- Extend `BlockState` & `BlockProperties` with new blocks (`BEDROCK`, `COBBLESTONE`, `MOSSY_COBBLESTONE`, `STONE_BRICKS`, `SANDSTONE`, `CLAY`, `BRICKS`, `OBSIDIAN`, `COPPER_ORE`, `SPRUCE_LOG`, `SPRUCE_LEAVES`, `BIRCH_PLANKS`, `SPRUCE_PLANKS`, `CRAFTING_TABLE`, `FURNACE`, `FURNACE_LIT`, `CHEST`, mineral blocks, `HAY_BALE`, `WOOL_WHITE`, `CAMPFIRE`), front-face texture support, hardness, tool category, harvest tier, and interactability.
- Update `WorldGenerator` (bedrock floor, copper ore, riverbed clay, desert sandstone, spruce trees) and verify with `WorldGenTest`.

### Milestone 3: Item Registry, Inventory, Crafting, Smelting & Block Entities
- `ItemRegistry` (~125+ items across blocks, materials, 6 tool tiers, 6 swords, 5 armor tiers, 8 foods, dyes) + block drop tables.
- `Inventory` (9 hotbar + 27 backpack + 4 armor + cursor click/split/merge/shift-transfer + durability).
- `RecipeRegistry` (Minecraft 2×2 & 3×3 shaped with bounding-box trim & horizontal mirror, tag ingredients, shapeless recipes, smelting recipes, fuel values).
- `BlockEntityMap` (`FurnaceState` with ticking & lit-block toggling, `ChestState` 27-slot container).

### Milestone 4: Survival Vitals, Mining, Combat, 3D Dropped Items & Headless Mobs
- `PlayerVitals` (20 HP, 20 Hunger + Saturation + Exhaustion, 20 Breath, sprint gate, regen, starvation, fall/lava/drowning damage, armor defense, death/respawn).
- `MiningSystem` (hardness, preferred tool speedup, harvest tier penalty/drop gate).
- `DroppedItemSim` (gravity, voxel collision, stack merging, player pickup magnet, despawn).
- `MobSim` (headless BALLEFAR + surface Wild Boar with AI, physics, combat, loot drops).

### Milestone 5: World Persistence
- `WorldPersistence` (`world.vxw` atomic binary save/load: header, seed, time, block edits, block entities, dropped items, per-username player state).

### Milestone 6: Multiplayer Networking, UPnP/NAT-PMP & Standalone `VoxelServer`
- `BinaryCodec` & `Protocol` (versioned C2S / S2C packets).
- `LocalTransport` (in-process) & `UdpTransport` (dual-stack IPv4/IPv6 UDP, reliable-ordered channel with 32-bit ACK bitfield & fragmentation, unreliable snapshot channel, heartbeat/timeout).
- `NatMapper` (async UPnP IGD via `miniupnpc` + raw NAT-PMP fallback + LAN/IPv6 discovery + CGNAT detection + clean unmap).
- `GameServer` (authoritative 20 TPS sim, runtime `openToNetwork`/`closeNetwork` for listen-server hosting) & `GameClient`.
- Standalone `VoxelServer` CLI executable (`src/server_main.cpp`).

### Milestone 7: Client Integration, Gameplay HUD, Inventory UI & Entity Rendering
- `EntityRenderer` (BALLEFAR, Wild Boar, Remote Player avatars, 3D Dropped Items via existing `EntityDraw` + `RtScene` pipeline).
- `GameHud` (Survival vitals HUD, Hotbar w/ counts & durability, Mining crack overlay, Inventory + 2×2/3×3 Crafting + Recipe Book, Furnace UI, Chest UI, Creative Item Palette, Death Screen, Chat, Pause & Multiplayer Host/Join menu).
- `PlayerController` updates (hunger-gated sprint, FOV kick, timed mining, Shift+RightClick vs Interact/Eat/Place, Q drop, E inventory, T chat).
- Wire `FirstApp` to `GameServer` / `GameClient` / `EntityRenderer` / `GameHud`; clean up unused tutorial `.obj` loading; update `AGENTS.md`.

---

## Verification Strategy
- `VoxelTests` (Catch2): unit & integration tests for crafting, smelting, inventory, vitals, mining, persistence, codec, reliable UDP loopback, and multi-client `GameServer` synchronization.
- `WorldGenTest`: determinism & chunk-border consistency.
- `LveEngine` + `VoxelServer`: clean build, zero Vulkan validation errors, survival loop & multiplayer smoke verification.
