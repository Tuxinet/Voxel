# Voxel

A hobby voxel-terrain renderer in C++17 + Vulkan. The engine layer is Brendan Galea's
"Little Vulkan Engine" (LVE) tutorial code; the voxel parts (chunks, world, terrain
noise, chunk render system, thread pool) are built on top of it. Everything lives in
namespace `lve`.

## Build & run

Dependencies (system packages on Arch): `vulkan-devel`/Vulkan SDK, `glfw`, `glm`,
`glslang` (for `glslangValidator`), optional `miniupnpc` (for automatic UPnP IGD port mapping),
and optional `catch2` (for `VoxelTests`). Header-only libs are vendored in `external/`
(`tinyobjloader`, `FastNoiseLite`, `stb/stb_image.h` pinned to nothings/stb@013ac3be), plus
Dear ImGui v1.92.9b in `external/imgui` (core + GLFW/Vulkan backends only; compiled via an
explicit list in CMakeLists.txt), and VulkanMemoryAllocator v3.3.0 in `external/vma`
(implementation compiled in `src/engine/vma_impl.cpp`).

```sh
python3 tools/generate_textures.py   # regenerates textures/blocks.png + items.png + headers
cmake -S . -B build -DCMAKE_EXPORT_COMPILE_COMMANDS=1
make -C build -j && make -C build Shaders
./build/VoxelTests && ./build/WorldGenTest
cd build && ./LveEngine              # MUST run from build/ (see below)
./build/VoxelServer --port 25565     # standalone headless dedicated server (no Vulkan/GLFW)
```

`./unixBuild.sh` builds and runs a Release build in `build-release/` (no asserts or validation: much less CPU
time per frame); `./unixBuild.sh debug` uses `build/` with both on.

- **Working directory matters.** Shaders and models are loaded via `ENGINE_DIR "../"`
  (`lve_pipeline.cpp`, `lve_model.cpp`), so the binary must run from a directory one
  level below the repo root — i.e. `build/`.
- **Shaders are compiled separately**: `make Shaders` writes `shaders/*.spv` next to the
  sources (gitignored). Edit a `.vert`/`.frag` → rerun `make Shaders`. A *new* shader file
  needs `cmake` re-run first (the shader list is globbed at configure time).
- **Build type defaults to RelWithDebInfo** (`-O2 -g`), with `-DNDEBUG` stripped so asserts
  and Vulkan validation layers stay on. `-DCMAKE_BUILD_TYPE=Release` turns both off.
  Avoid Debug for normal use: unoptimized meshing is ~25× slower.
- Validation output goes to stderr and should be clean (a "Removing layer VK_LAYER_hdr_wsi"
  loader notice is a local system quirk, not ours).
- ThreadSanitizer builds hang in NVIDIA driver init on the dev machine; not usable for
  race checking here.
- Headless Catch2 test suite: `./build/VoxelTests` (crafting, smelting, inventory, vitals, mining,
  drops, mobs, persistence, dual-stack UDP, and multi-client `GameServer` sync), plus
  `./build/WorldGenTest` (determinism + chunk-border consistency).

Controls (`player_controller.hpp`, `game_hud.cpp`): WASD move, mouse look after **left-click**
into the window (Esc releases or opens Pause/Multiplayer menu when released), arrow keys also look,
Space jump / swim up, Left Ctrl sprint (requires hunger > 6 in survival), **left click mines the
targeted block** (timed by hardness + tool tier/speed in survival; instant in creative) or attacks
a mob if closer, **right click interacts** with Crafting Table / Furnace / Chest (Shift+RightClick
places against them), eats held food when hungry, or places the held block, **1–9 / mouse wheel**
pick hotbar slots, **E** toggles Inventory (armor + 2×2 crafting + Recipe Book + Creative Palette in
creative), **Q / Ctrl+Q** drops 1 / stack, **T** opens Chat, **F1** toggles Debug menu, **F2**
toggles Game & Multiplayer Host/Join menu, **C** toggles Creative mode.
`VOXEL_WORLD_DIR` overrides world save directory (`~/.local/share/voxel/worlds/default`),
`VOXEL_USERNAME` sets player name, `VOXEL_JOIN="host:port"` connects to a remote server on launch.
`VOXEL_CAMERA="x,y,z,pitch,yaw"` overrides the spawn (eye) pose and starts in creative so it
holds still. `VOXEL_AUTOFLY="vx,vz"` moves the
camera at a constant speed (blocks/s) and logs loaded-chunk/retired-model counts (streaming
test: steady at ~1100 chunks, ~365 MB RSS). Useful for reproducible
screenshots (Hyprland: `hyprctl clients -j` for the window geometry, then `grim -g`). The
window takes focus when it opens, so a user typing at that moment moves the camera.

## Layout

```
src/main.cpp, first_app.*    App: owns window/device/renderer/world/GameServer/GameClient/GameHud
src/server_main.cpp          Standalone headless VoxelServer CLI (links voxel_core only)
src/engine/                  Vulkan / LVE core plumbing (voxel-agnostic)
  lve_window/device/swap_chain/renderer/pipeline/buffer/descriptors   Core Vulkan wrappers
  lve_image, lve_texture     VMA images + nearest-mag 2D array texture (blocks) + 2D atlas (items)
  lve_model, lve_camera, lve_game_object   OBJ/mesh helpers, camera, transforms
  lve_deletion_queue.hpp, lve_upload_queue.hpp, lve_thread_pool.h, lve_utils.hpp
  gpu_profiler.hpp           Per-pass Vulkan GPU timestamp profiler (VOXEL_PROFILE=1)
  vma_impl.cpp               VulkanMemoryAllocator implementation unit
src/world/                   Voxel data, meshing, terrain generation, lighting, edits
  block_types.hpp, block_textures.hpp (GENERATED by tools/generate_textures.py), lve_block.hpp
  lve_chunk_size.hpp, chunk_data.hpp, lve_world_edits.hpp, lve_raycast.hpp
  chunk_mesh                 Packed 20-byte ChunkVertex + 8-section ChunkMesh GPU buffer
  lve_chunk                  Terrain sampling (getBlock) + per-layer & sectioned meshing
  lve_world                  unordered_map<(cx,cz), shared_ptr<LveChunk>>; cached circular list
  server_world               Vulkan-free LRU chunk cache + edits (in voxel_core)
  world_generator            Seeded terrain generation into ChunkData (Vulkan-free)
  voxel_light                LightVolume: sky + RGB block light propagation
src/game/                    Vulkan-free survival simulation (in voxel_core)
  item_types.hpp, item_registry.cpp, item_textures.hpp   141 items + block drop tables
  inventory.*                36-slot main + 4 armor + cursor click/split/shift-transfer + durability
  recipe_registry.*          Minecraft 2x2/3x3 shaped (trim+mirror), tags, shapeless, smelting, fuels
  block_entity.*             Furnace (burning/smelting/lit state) + Chest (27-slot) map
  player_vitals.*, mining_system.hpp   Health, Hunger, Saturation, Exhaustion, Breath, Armor, Mining
  dropped_items.*            3D dropped item physics, stack merging, player magnet pickup
  mob_sim.*                  Headless BALLEFAR + WildBoar + Trollgeir AI, combat, loot drops
  world_persistence.*        Atomic binary world.vxw save/load (edits, containers, drops, players)
src/net/                     Multiplayer & zero-port-forwarding NAT (in voxel_core)
  binary_codec.hpp, protocol.hpp, transport.hpp, local_transport.hpp
  udp_transport.*            Dual-stack IPv4/IPv6 UDP + reliable-ordered ACK/fragmentation
  nat_mapper.*               Async UPnP IGD (miniupnpc) + raw NAT-PMP + LAN/IPv6 + CGNAT check
  game_server.*, game_client.*   Authoritative 20 TPS server (SP/Listen/Dedicated) + client replica
src/render/                  Deferred, RT, DLSS, shadows, chunk drawing, atmosphere
  lve_frame_info.hpp         GlobalUbo (must match shader UBO layout) + FrameInfo
  distant_terrain            Simplified terrain beyond the chunks (quadtree of tiles from WorldGenerator)
  chunk_render_system        Draws chunks front-to-back with section/cave culling; enqueues meshing
  deferred_renderer          G-buffer/HDR targets, lighting/RT/DLSS/exposure/bloom/composite
  rt_scene                   Per-chunk BLAS (water-free), cached TLAS, emitter light grid
  dlss_rr                    Optional NVIDIA DLSS-SR & DLSS-RR wrapper (DLAA..UltraPerf; external/dlss)
  shadow_maps                Cascaded shadow maps (raster path)
  lve_sky.hpp                Day/night: sun/moon/sky/twilight colours for a time of day (CPU)
  valley_mist_map.hpp        128x128 terrain/river/valley affinity & flow map for morning mist
  simple_render_system, point_light_system   Tutorial leftovers, no longer used
src/gameplay/                Client movement & entity rendering
  player_controller, keyboard_movement_controller, entity_renderer, mob_system
src/ui/                      ImGui HUD, workstations, multiplayer menu, debug menu & settings
  game_hud, lve_debug_ui, lve_settings
tests/                       Catch2 headless unit & integration tests (VoxelTests)
docs/                        Architecture plan (GAMEPLAY_MULTIPLAYER_PLAN.md) & PROGRESS.md
shaders/                     chunk.vert + chunk_gbuffer/chunk_translucent.frag, lighting/exposure/
                             bloom_*.comp, fullscreen.vert + composite.frag; *.glsl includes
textures/                    blocks.png + items.png (16px procedural pixel art) + CREDITS.md
tools/generate_textures.py   Generates blocks.png, items.png, block_textures.hpp, item_textures.hpp
models/                      .obj files from the tutorial (loaded but unused)
```

## How a frame works

1. `beginFrame()` (waits on the oldest in-flight frame's fence), then
   `deletionQueue.nextFrame()` and `uploadQueue.record(cmd)`: pending worker uploads are
   copied in this frame's command buffer (before the render pass, with a barrier) and their
   `onReady` callbacks publish the new models. Only the main thread touches the queue.
2. Gets all chunks within circular radius `renderDistanceChunks` (default 15, ~749 chunks;
   env `VOXEL_RENDER_DISTANCE=<n>`) from `LveWorld` (cached `unordered_map` list rebuilt only when
   the camera crosses a chunk boundary, render distance changes, or the world resets), and unloads
   chunks beyond `radius + 2` (`LveWorld::unloadOutside`, also only on chunk change).
   An unloaded chunk's destructor retires its GPU buffers to the deletion queue (it can run
   on any thread), and its `unloaded` flag turns queued jobs into no-ops.
3. Rendering (`DeferredRenderer`, `deferred_renderer.*`; all targets single-buffered, passes
   separated by conservative full barriers, recreated on resize; per-pass GPU timestamps via
   `GpuProfiler` logged with `VOXEL_PROFILE=1`):
   G-buffer (dynamic rendering: albedo+AO, voxel light, normal index+block id, motion (uv now −
  last frame, last frame's view depth; from `previousViewProjection` × the push constant's
  `previousModelMatrix`, so mobs' limbs move correctly), D32 depth) ←
   `ChunkRenderSystem::renderChunks` (single frustum-cull pass, sorted front-to-back for Early-Z;
   Solid uses outward CCW winding + `VK_CULL_MODE_BACK_BIT` and draws 8 vertical 32-block sections
   with per-section frustum culling, buried-cave culling for `hasSkyLight == false` sections beyond
   72 blocks when above ground, and contiguous draw coalescing; then Cutout) → `lighting.comp` shades it into an
   RGBA16F HDR target (sky where depth = 1, distance fog) → forward pass into HDR with the
   G-buffer depth read-only: `renderTranslucent` → `postProcess`: auto exposure
   (`exposure.comp`, 64×64 log-average, clamped so nights stay dark) and bloom (6-level
   down/up chain) → swapchain render pass: `composite.frag` (bloom, exposure, ACES, dither),
   then ImGui. `renderChunks` also enqueues meshing: for each chunk, if `dirtyMesh` and no job
   running, enqueue `generateMeshes()` on the thread pool. Both chunk passes skip
   chunks outside the view frustum (`ChunkRenderSystem::isVisible`, planes from proj×view,
   box = chunk × the mesh's `meshMinY..meshMaxY`); typically ~1/3 of loaded chunks are drawn.
4. Worker threads build vertices, create device-local + filled staging buffers (device-level
   calls, thread-safe) and `submit()` an `UploadBatch` to `LveUploadQueue`
   (`lve_upload_queue.hpp`). Nothing on a worker waits for the GPU.
   Immediate uploads (`LveModel` with `batch == nullptr`, `LveTextureArray`) are blocking
   single-time submits for startup assets only. They take `LveModel::m_createBuffersMutex`.

Chunk threading contract (`lve_chunk.hpp`): chunks are always `shared_ptr` (non-copyable).
`hasStartedThread`/`dirtyMesh` are atomics; the per-layer models are behind `m_modelMutex` via
`getModel(layer)`/`setModels()`. To (re)mesh, set `dirtyMesh = true`; the render system
enqueues a job if none is running. The job clears `dirtyMesh` when it *starts* (so requests
made mid-job aren't lost); its upload's `onReady` (main thread) publishes the models and
clears `hasStartedThread`. Chunks keep
drawing their old models until the swap. Per-chunk noise cache is only touched by the
chunk's own job. At shutdown, `ChunkRenderSystem::stopMeshing()` drops queued jobs and joins
workers before `vkDeviceWaitIdle`.

**Deferred deletion** (`lve_deletion_queue.hpp`): replaced models go to
`LveDeletionQueue::retire()` (thread-safe) and are released `MAX_FRAMES_IN_FLIGHT` frames later
(`nextFrame()` runs right after `beginFrame()`'s fence wait) to a **reaper thread** that does the
actual `vkDestroyBuffer`/`vkFreeMemory` (they cost up to ~1 ms each and stalled frames by up to
100 ms while flying). `flush()` waits for the reaper (shutdown, after `vkDeviceWaitIdle`). Anything GPU-visible that gets
replaced at runtime should go through it, including anything an `onReady` callback drops
(its copy is still pending). `VOXEL_STRESS_REMESH=1` continuously remeshes the chunks around
the camera and logs retired/pending counts. With uploads async, skipping the queue makes
validation report `vkDestroyBuffer ... in use` within seconds under that stress test.

## Coordinate conventions (easy to trip on)

- LVE uses Vulkan-style **-Y up**. Camera "up" key moves along −Y.
- `LveChunk::getBlock(x, y, z)` takes **world** x/z and chunk y, then does
  `y = CHUNK_SIZE_Y - y` so terrain height is measured upward. Mesh vertices use the
  un-flipped `y` directly, so in world space larger y = lower.
- Face naming in `lve_block.hpp` follows that: `Face::Top` is at y = −0.5 with normal
  (0,−1,0); its neighbor is `getBlock(x, y-1, z)`. Side-face UVs have v = 0 at the top.
- Chunk world origin = `(cx * CHUNK_SIZE_X, 0, cz * CHUNK_SIZE_Z)` via the chunk transform;
  mesh vertices are chunk-local.
- Use floor division for world→chunk (`LveChunk::getChunkPositionX/Z`), not `/`.

## Block editing

- Generated terrain is deterministic (`WorldGenerator`); player changes are **edits** layered on top
  (`LveWorldEdits`, `lve_world_edits.hpp`): thread-safe, bucketed per chunk column, owned by
  `LveWorld`, kept when chunks unload (not saved to disk yet).
- Who sees edits: `LveWorld::getBlock` (main thread: collision, raycasts, fog) checks them
  first, then the chunk's generated data. A mesh job copies the edits of its chunk + 8
  neighbours at its start and applies them to a private copy of the chunk's `ChunkData`.
- `LveWorld::breakBlock`: air/fluids/the bottom layer can't be broken; a broken block next to
  water (above or beside) becomes water. `setBlock` marks every loaded chunk within one block
  dirty + `urgentMesh`, and urgent jobs go to the front of the pool (`enqueueFront`).
- Targeting: `raycastBlocks` (`lve_raycast.hpp`, Amanatides–Woo DDA on the +0.5-shifted grid),
  reach `PlayerTuning::reach` (+0.5 in creative), fluids are looked through.
- HUD: crosshair + target outline are drawn with ImGui's background draw list (no depth test,
  so only edges of exposed, camera-facing faces are drawn).
- Testing: `VOXEL_AUTOBREAK=<seconds>` breaks the target at that interval; `VOXEL_PLAYER_LOG`
  prints the target.

## Debug UI and settings

- **F1** toggles the debug menu (Dear ImGui, `lve_debug_ui.*`): camera FOV / mouse, player
  mode + tuning + respawn, render distance, fog, sky, sun, ambient, and debug toggles
  (stats overlay, translucent sorting, stress remesh, remesh all, ImGui demo window). The
  stats overlay (FPS + frame-time graph, position, chunk, queues) stays up when it's closed.
- Runtime-tweakable values live in `Settings` (`lve_settings.hpp`), owned by `FirstApp` and
  read every frame; `PlayerController` reads `Settings::player`. To expose something new,
  add a field there, use it instead of a constant, and add a widget in `buildMenu`.
- **Persistence** (`lve_settings.cpp`): `settings.ini` in `$VOXEL_CONFIG_DIR`, else
  `$XDG_CONFIG_HOME/voxel`, else `~/.config/voxel` (ImGui's `imgui.ini` goes there too). Plain
  `key = value`; one `visitSettings` list drives load and save, so a new persisted setting is
  one line there. Unknown keys are ignored, bad values keep defaults, loads are clamped
  (`sanitize`), and writes are atomic (tmp + rename). Order at startup: defaults → file → env
  switches (`applyEnvironmentOverrides`). It saves when the F1 menu closes (if changed), on
  "Save now", and on normal exit. `translucentSorting`/`stressRemesh` are deliberately not
  persisted. **Use `VOXEL_CONFIG_DIR=<scratch dir>` for test runs** so they never touch the
  user's real settings.
- While the menu is open the mouse is released, and keys go to ImGui instead of the player
  whenever an ImGui window has keyboard focus (click the world to move again).
- ImGui draws last inside the swapchain render pass. Its style colours are converted to
  linear at init because the swapchain is sRGB. Its backend submits to the graphics queue
  itself (font atlas), which is fine because only the main thread touches the queue.
- Automating it on Hyprland: `hyprctl dispatch 'hl.dsp.send_shortcut({ mods = "", key = "F1",
  window = "address:<addr from hyprctl clients -j>" })'`. The F1 toggle reads ImGui's event
  queue (`IsKeyPressed`), so even a synthetic press+release within one frame registers.

## Mobs

`MobSystem` (`mob_system.*`, owned by `FirstApp::run`, main thread). **BALLEFAR**: a bearded dad in
a red flannel shirt, jeans and a cap; passive, likes it dark: wanders towards the darkest of 8
directions 5 blocks out (`brightness`: open sky × daylight + emitters within 15 blocks), lingers
when already dark, and spawns in the darkest of up to 4 candidate spots. When the player comes
within 6 blocks he stops, turns (head too) and holds a lit **lighter** (red Bic in the fist,
two-part flame) at his mouth for 10–12 s (12 s cooldown), then wanders on. The right arm is upper
arm + forearm; `rightArmPose` solves two-bone IK from the shoulder to `FIST_TARGET` in front of the
chin (nearly centred; the arm's reach is 0.525), elbow out and in front of the chest, so the
forearm comes across roughly horizontally and clears the body; slerped from the walking swing by
the raise amount. The lighter stands straight up in the fist (model axes), its flame in front of
the mouth. The flame is a
dynamic point light (`MobSystem::lights` → `GlobalUbo::pointLights`; weak, 0.35, reaching
`DYNAMIC_LIGHT_RANGE` = 6 blocks: mostly lights his head): unshadowed in raster
(`pointLightIrradiance`), shadow-ray sampled in the RT paths (`dynamicLight`, via `localLight`);
the flame box uses the torch material (emissive). Walks (1.4 b/s for 2–7 s), hops
single blocks, won't walk off drops > 3 blocks, flees (4.2 b/s, 6 s) with knockback when hit,
dies after 3 hits (topples over). Left click hits the nearest mob under the crosshair if it's
closer than the targeted block (`PlayerController::takeAttack`, press edge). Spawns every 0.75 s
(max 12) 12–40 blocks away on a solid floor with 2 free blocks, **only underground** (something
opaque above within 64 blocks), day or night. Despawns beyond 96 blocks. The overlay shows the
mob count. Hitbox 0.6 × 1.8, own copy of the player's axis-separated collision.
- Model: boxes in `ChunkVertex` format (material `BlockState::ENTITY`, white SNOW tile tinted),
  one mesh per part, limbs rotated about hip/shoulder pivots (walk swing). Drawn by
  `ChunkRenderSystem::renderEntities` (`mob.vert` = `chunk_vertex.glsl` with `ENTITY`: rotated
  normals, voxel light + hurt tint from the spare `normalMatrix` columns) into the G-buffer, and
  into the raster shadow cascades. G-buffer normal index 7 = custom normal, octahedral in z/w
  (`gbufferNormal`). Raster light: open sky above the head + emitters within 15 blocks.
- RT: one rest-pose mesh per mob kind, BLAS cached by `RtScene::meshBlas`, one TLAS instance per
  mob with its transform, instance mask 0x02 (terrain 0x01) and layer bits 3 (`SurfaceHit::entity`).
  `MobSystem::draws` (once per frame) remembers each mob's part transforms by id for next frame's
  motion vectors.
  Shadow rays to carried lights from a point *on a mob* (G-buffer normal index 7, or a mob hit)
  use `MASK_TERRAIN`, so a mob doesn't shadow its own lighter (the beard sits in front of the
  face); from everything else they include mobs, so bodies cast lighter shadows on the world.
  Sun/emitter rays always include mobs (hit normals use the instance's object-to-world). 
- `VOXEL_DISABLE_BALLEFAR=1` (or `DISABLE_BALLEFAR=1`) at launch stops all natural Ballefar spawning
  (every variant, overworld and garage; checked in `MobSim::trySpawn`, so it works for `VoxelServer`
  too); wild boars still spawn. Mobs aren't saved, so none come back.
- **Trollgeir** (`MobKind::Trollgeir`, `MobSim::thinkTroll`, cave in `world/troll_cave.hpp`): a cave troll
  4–6 times a player's height (per cave, from its seed; `MobSnapshot::variant` = height in mm, the model
  is built 9 blocks tall and scaled; hitbox width 0.3 × height). One per troll cave: spawns when a
  player is within 120 blocks of the cave (asleep in bed at night, by the fire in the day), despawns
  beyond 170, and after being killed (60 hp, drops cooked meat, bones, leather, sticks) the cave stays
  empty for 10 minutes. Day: walks out of the cave along a fixed route (tunnel → around the fire on
  `PATH_V`) and roams within 52 blocks of the mouth; spots wild boars within 30 blocks, chases them
  (they bolt when he's within 14), kills one with a swing of **geirs grein** (his big branch), drags it
  home on a rope and grills it on the spit over the campfire for 45 s (flames, point light, smoke
  puffs, roast going from pink to brown), eats a drumstick, rests, and goes out again. Night: walks to
  his hay bed and sleeps on his back (no physics while lying; hitting him wakes him). Hit him and he
  fights back (7 damage, big knockback) for 20 s. A troll stuck on his route for 15 s is put on the
  next waypoint. `MobSnapshot::pose` carries `TrollPose` (bits 0-2), `TROLL_CARRYING` (bit 3) and the
  roast's doneness (bits 4-7); the spit and fire are drawn relative to him (he stands at `GRILL_U`).
  `VOXEL_TROLL_TEST=1` lets three boars loose outside the cave whenever a troll moves in.
  `TrollTest [seed]` (tool) runs his day headless at the nearest cave and fails unless he goes out,
  catches a boar, grills it at home and goes to bed at night.
  F1 → World generation → **Teleport to Trollgeir** lands outside the nearest cave's mouth.
- `VOXEL_MOB_TEST=1` (+ `VOXEL_TEST_STRUCTURES=1`) places three on the pavilion floor, standing still
  for 30 s (pose `41,138.6,41,-0.2,0.8`). Approach test: `VOXEL_CAMERA="44,138.6,28,-0.1,0"
  VOXEL_AUTOFLY="0,1.2"` walks the camera up to them, lighters come out ~8 s in.

## Player

`PlayerController` (`src/gameplay/player_controller.*`): Minecraft-like numbers (walk 4.3,
sprint 5.6 blocks/s, gravity 32, jump ~1.25 blocks). Hitbox 0.6 × 1.8 × 0.6, eyes at 1.62;
`feet` is the hitbox's bottom centre (−Y up, so the box spans `[feet.y − 1.8, feet.y]`).
- Physics runs in fixed 1/240 s steps (frame time capped at 0.1 s), resolving x, z, then y
  separately and snapping against the blocking face with a 0.001 `SKIN`; `onGround` comes
  from a probe just below the feet (a resting player never actually touches the floor). While
  resting there's no gravity step: it used to sink ~1 mm and snap back every frame, a camera
  jitter that also reset RT reference accumulation every frame (mobs do the same).
- Solid for collision: any block with a render layer that isn't a fluid (`absorption > 0`).
- Water: body centre in water → weak gravity + drag; feet in water + Space → swim up, or a
  full jump when pushing against a ledge (otherwise you bob at the surface forever).
- Collision queries go through `LveWorld::getBlock` (pure noise sampling, main thread).
- Testing without a keyboard: `VOXEL_MODE=survival|creative`, `VOXEL_AUTOWALK="vx,vz,jump"`
  (constant survival input), `VOXEL_PLAYER_LOG=1` (position/velocity/ground twice a second).
  Expected rest heights for a column are `256 − height − 0.5 − 0.001` (see Terrain).

## Blocks, render layers, textures

Minecraft-style. Each block type has an entry in `blockProperties()` (`block_types.hpp`), built
with helpers (`block_props::cube(...)`, `plant(...)`): render layer, top/side/bottom tile, RGBA
tint, `surfaceDrop`, `absorption` (fluids), `shape` (`Cube` or `Cross` = two crossed quads for
plants), `solid` (collision), `breakable`, `biomeTint`. Adding a block = enum value + table entry.
- **Boxes shape (furniture & fixtures)**: `BlockShape::Boxes` blocks are a few textured boxes, defined
  once facing north in sixteenths (y up) in `src/world/furniture_defs.hpp` (X-macro
  `VOXEL_FURNITURE` in `block_types.hpp` makes 4 facing states per kind: `KIND_N/_S/_W/_E`, same
  facing convention as doors; `furnitureState(kind, facing)`, `furnitureKind`, `furnitureFacing`).
  `blockBoxes(state)` gives the rotated boxes; each box has its own tile, tint and *material* (a block
  id used for shading, e.g. a street lamp's arm uses STEEL so only the head glows). The mesher emits
  all faces of every box (solid ones go into the section buckets like cube faces); selection and
  raycasts use the union of the boxes. Furniture is see-through for light (opacity 0), except kinds
  with `blocksLight` (stairs, slabs: opacity 15, lit by their brightest open neighbour, so stair
  roofs keep rooms dark). Faces on the cell boundary against an opaque full cube are culled. Chunk
  vertex UVs are 1 bit per axis, so every box face shows its whole tile: use plain tintable tiles
  (FABRIC, APPLIANCE, DARK_WOOD, STEEL...) for small parts. Furniture states are the last block
  states (append new kinds at the end of the X-macro so existing ids don't move). Every kind is an
  item (`ItemId::FURN_<KIND>`, from the same X-macro; `FURN_BED_HEAD` is hidden, a bed places both
  halves) with a recipe; placement faces the player (`game_server.cpp`), road markings follow the
  view direction. Indoor furniture (sky light < 12) is only meshed within
  `LveChunk::INTERIOR_DETAIL_RADIUS` (160) of the camera; chunks crossing it are remeshed.
- **Block ids are 16 bits** (`enum BlockState : uint16_t`), capped at `MAX_BLOCK_STATES` = 2048 (11 bits)
  because that's what the renderer carries: `ChunkVertex` stores bits 0-7 in `blockId` and bits 8-10
  in bits 5-7 of `normalUv` (`setNormalUvBlock`; shaders `chunk_vertex.glsl`,
  `rt_common.glsl::packedVertexBlock`), and the G-buffer normal target (RGBA8_UINT) stores bits 8-10
  in `.x` bits 3-5 (`chunk_common.glsl::gbufferBlock`; never read `.y` directly). The network sends
  states as u16 (`PROTOCOL_VERSION` 2) and saves since format v4 store u16 (v1-v3 load as u8).
Plants never hide neighbouring faces, aren't solid, and break along with the block under them.

- **Render layers**: Solid (opaque), Cutout (alpha-test: `chunk.frag` with specialization
  constant `ALPHA_TEST`, alpha boosted per mip level so cutouts don't thin out at distance;
  GLASS, LEAVES), Translucent (blended). One mesh per layer per chunk, one
  pipeline per layer. Translucent pipeline: alpha blending, depth test on, **depth write off**,
  drawn after all opaque geometry, chunks sorted far to near.
- Pipelines can take fragment specialization constants via
  `PipelineConfigInfo::fragmentSpecialization`.
- **Culling** (`shouldEmitFace`): faces next to air are drawn; next to Solid are hidden; next to a
  see-through block are drawn unless both blocks are the same type (no water-water faces).
- **Textures**: `textures/blocks.png` is a grid of 128px tiles sliced into a GPU texture
  array (`LveTextureArray`, sampler2DArray at set 1). Each tile is stored once; vertices carry
  `tex = (tile, frames, msPerFrame)`. Animated textures are consecutive tiles, and `chunk.vert`
  picks the frame from `GlobalUbo::time`. Filtering is linear + mipmaps + anisotropy, clamp
  to edge (the art is smooth, not pixel art). Final colour = texture × vertex tint; alpha
  comes from both.
- To add tiles: append to `TILES` in `tools/build_sheet.py` (keep existing order), extract the
  Kenney Voxel Pack + Foliage Sprites packs, run the script (usage in its docstring). It
  rewrites `blocks.png` and `block_textures.hpp`. Foliage sprites are white silhouettes: kept
  white for biome-tinted grass tufts, or recoloured into flowers (heads found by a
  morphological opening of the alpha mask).
- Liquids: `surfaceDrop` (water 0.125) sinks the top face when the block above differs.
- Fluids (`absorption > 0`, i.e. water): opacity isn't a constant. The mesher stores the
  depth of fluid behind each surface corner (`ChunkVertex::fluidDepth`, averaged over the 4
  columns around the corner, land = 0, so shores fade out), and `chunk.frag` uses
  `1 - exp(-absorption * depth / cosθ)` plus Schlick Fresnel towards `skyColor`. The absorption
  coefficient comes from the material SSBO. From below (underwater flag in
  `fogParams.z`) the surface shows the sky only inside Snell's window, else it's dark (total
  internal reflection). Vertical depth is exact for a flat sea; a depth-buffer read would
  handle arbitrary shapes (needs a second subpass / depth input attachment).

### Translucent sorting

Chunks are drawn far to near (by centre column), and within a chunk quads are drawn far to
near via a sorted index buffer:
- The translucent layer is stored separately from `m_models`: `TranslucentGeometry`
  (4-vertex quads, no index buffer, per-quad centres, unique `generation`) plus
  `TranslucentDraw` (current index buffer). See `lve_chunk.hpp`.
- `ChunkRenderSystem::scheduleSort` enqueues `LveChunk::sortTranslucent` on the worker pool for
  chunks within 3 chunks of the camera when the geometry is new or the camera moved > 1 block.
  `generateMeshes(camera)` already sorts for the camera at enqueue time, so a fresh mesh is
  never drawn unsorted (that used to flicker on every remesh).
  The job swaps in a new index buffer (old one → deletion queue) unless the chunk was remeshed
  meanwhile (geometry pointer changed → result dropped).
- Dev aids: `VOXEL_TEST_STRUCTURES=1` floats a 3D checkerboard of ice/water cubes near spawn
  (pose `16,124,28,-0.46,0` looks at it), a stained-glass-roofed pavilion with a torch at x/z 40..49
  (pose `41,138.6,41,-0.3,0.8`; coloured light in the RT paths), a sealed L-shaped stone tunnel with
  a torch around the corner at x 52..70 (pose `55,138.3,43,0,1.5708`; block light must not reach
  around the corner in the RT paths), a glass wall and a leaf block (pose
  `30,128,30,-0.3,0`), and a platform showing every block type in enum order 2 blocks apart
  at z = 61 (poses `34,135.5,45,-0.35,0` and `74,137.2,52,-0.3,0`); `VOXEL_NO_SORT=1` disables quad sorting to compare.
- Test poses depend on the seed: get coordinates from `WorldPreview` (it prints a camera y per
  biome).

## Rendering

Three render paths (F1 → Rendering, `Settings::renderPath`, env
`VOXEL_RENDER_PATH=raster|hybrid|pathtraced|reference`). All share the G-buffer, translucent
forward pass and post-processing (see "How a frame works"); they differ in how the G-buffer is lit.
Default is hybrid; without ray-query support (or `VOXEL_DISABLE_RT=1`) the path is forced to raster.
Rough frame rates at 1716×1375 on the RTX 3090: raster ~240 fps, hybrid ~140, path traced
(1 spp, 4 bounces) ~100.

- **Raster** (`lighting.comp`): `shadeDiffuse` (`lighting.glsl`) = albedo × (sky ambient ×
  voxel sky light × AO + sun/moon × shadow + voxel block light) + emission. Shadow = cascaded
  shadow maps (`ShadowMaps`: 4 × 2048² cascades over `shadowDistance`, bounding-sphere fit +
  texel snapping against shimmer, depth clamp + slope bias, rotated 12-tap Poisson PCF with a
  world-space radius, normal-offset lookup), fading to `skyShadowApprox` (sky light⁸) beyond.
  Casters: `ChunkRenderSystem::renderShadowCasters` (solid depth-only, cutout alpha-tested).
- **Ray tracing scene** (`RtScene`): one BLAS per chunk, geometry 0/1 = Solid (opaque) / Cutout
  (non-opaque; alpha test in the ray-query candidate loop, `rt_common.glsl::candidateOpaque`),
  built straight from the chunk vertex buffers (half-float xyz; `ChunkMesh` buffers get device
  address + AS-input usage when RT is supported). Built in the frame command buffer right after
  the upload copies, nearest first, ≤ 48 BLAS / 6M vertices per frame, whenever a chunk's
  `modelGeneration` changes; old BLAS + scratch via the deletion queue. TLAS of all render-radius
  chunks is cached per frame-in-flight slot and only rebuilt when a chunk BLAS, chunk set, or mob
  transform changes (0 ms steady state). Fluid quads (water) are stored after glass/ice and excluded
  from `TranslucentGeometry::blasIndices`, so rays over oceans/rivers never enter software candidate
  loops. Shaders read hit vertices via `GL_EXT_buffer_reference` (instance custom index →
  `instanceGeometry[]` addresses; 5 words per `ChunkVertex`). Set 3 in RT pipelines. Kept
  current in every path, so switching is instant.
- **Ray-traced block light** (`emitterLight`, `rt_common.glsl`): emitter blocks are point lights at
  their block centres. Mesh jobs record exposed emitters (`LveChunk::getEmitters`, a see-through
  neighbour of another kind, so buried lava doesn't count); `RtScene::buildLightGrid` bins those
  of the 5×5 chunks around the camera into 8³ cells listing emitters within `LIGHT_RANGE` = 16
  blocks (rebuilt only when those chunks' models or the camera chunk change; binding 3). A pixel
  picks one of ≤ 8 candidates from its cell by RIS (weight = unshadowed contribution, smooth window
  to 0 at 16 blocks) and casts one shadow ray. Unlike voxel light, it doesn't go around corners.
- **ReSTIR block light** (`restir.glsl`, `rt_restir_temporal.comp` → `rt_restir_spatial.comp`,
  before the trace): at primary surfaces each pixel's reservoir (light = emitter position + block
  id, weight sum, M, W; RGBA32F ping-pong + temp images) gets ≤ 8 fresh candidates from its grid
  cell, merges last frame's (motion vectors, depth/normal check, M capped at 20× fresh, dropped if
  the light is no longer in the cell list) and then 4 similar neighbours within 24 px. The trace
  shades the final reservoir with one shadow ray. Target = unshadowed luminance (visibility only
  at shading). Bounces still use `emitterLight`. Toggle: F1 "ReSTIR block light" /
  `VOXEL_NO_RESTIR=1`; `VOXEL_NO_DENOISE=1` turns the denoiser off (A/B tests). Measured in a
  glow-lit cave it only cut raw noise ~2%: the remaining grain is the indirect bounce.
- **Hybrid** (`rt_trace.comp` mode 0): per pixel one cone-sampled sun/moon shadow ray (`sunAngle`)
  + one block-light ray + one cosine diffuse ray (miss → sky; hit → albedo × (its own sun and
  block-light rays + voxel sky ambient standing in for further bounces)). Output is demodulated
  light (no albedo).
- **Path traced** (mode 1): `pathBounces` bounces, `pathSamples` per pixel, next-event estimation
  to the sun/moon and to emitters every bounce (so hitting an emitter's surface adds nothing:
  that would count it twice), unbiased Russian roulette starting after bounce 1, adaptive indirect
  ray length (256 blocks bounce 0, 96 blocks deeper) with hardware-opaque shadow rays on bounces ≥ 1
  and opaque closest-hit on bounces ≥ 2, luminance clamp against fireflies. No voxel light at all.
  **Reference**: same, never forgets history while the view, sun, settings and BLASes stay unchanged
  (`accumulatedFrames` in the UI).
- RT denoising (`DeferredRenderer::rayTracedLighting`): `rt_temporal.comp` reprojects through the
  G-buffer motion vectors (camera + mobs), rejects on view depth / normal mismatch, blends
  with `max(1/n, alphaMin)` (0.03 hybrid, 0.02 path traced, 0 reference) and accumulates
  luminance moments (ping-pong `moments` images): variance of the accumulated light = per-sample
  variance / effective sample count, or from the 3×3 neighbourhood while history < 4 frames →
  `rt_atrous.comp` 4 iterations (5×5 B3, steps 1–8, depth/normal stops, SVGF-style luminance stop
  σ = 4·√(3×3-blurred variance), variance filtered along in the filter images' alpha; off in
  reference) → `rt_resolve.comp`: albedo × light + emission, fog, sky, debug views.
  History images live in GENERAL and ping-pong by frame parity (two descriptor sets).
- **DLSS Super Resolution & Ray Reconstruction** (`dlss_rr.*`, `rr_prep.comp`, `dlss_motion.comp`,
  optional when `external/dlss` is present at CMake configure time): `LveDevice` queries NGX's
  required Vulkan instance/device extensions for both `SuperSampling` and `RayReconstruction` and
  initializes NGX after device creation. F1 → Rendering exposes **DLSS** (`Off`, `DLAA`, `Quality`,
  `Balanced`, `Performance`, `Ultra Performance`; `render.dlss_mode`, env `VOXEL_DLSS=<mode>`) and
  **DLSS Ray Reconstruction** (`render.dlss_rr`, env `VOXEL_DLSS_RR=0|1`, greyed out when
  unavailable or `VOXEL_DISABLE_DLSS=1`). When DLSS is active (disabled automatically in Reference
  mode and Debug views):
  - `DeferredRenderer::configure` queries NGX optimal render resolution and splits targets into
    **render-res** (G-buffer, RT/ReSTIR buffers, `dlssColor`, `rrMotion`, RR guides) and
    **display-res** (`hdr`, bloom, exposure via `textureSize(hdr, 0)`, composite).
  - Projection is jittered with a Halton(2, 3) pattern (`max(32, ceil(8 * scale^2))` phases;
    `+2*jitterPx/renderSize` in projection and `+jitterPx` to NGX; subtracted in
    `chunk_gbuffer.frag` so motion vectors stay jitter-free), and `GlobalUbo::dlssParams.x` applies
    `log2(renderWidth / displayWidth)` texture mip LOD bias in `chunk_gbuffer.frag` and
    `chunk_translucent.glsl`.
  - **DLSS-RR** (RT paths with RR checked; uses DLAA if DLSS is Off, else upscales at the chosen
    DLSS mode): skips `rt_temporal` and `rt_atrous`; `rr_prep.comp` writes noisy HDR colour
    (`dlssColor`), world-space normals + roughness (`rrNormalRoughness`, `1.0` diffuse / `0` sky),
    sky-aware `RG16F` motion (`rrMotion`), and `geometryCur` (keeping ReSTIR temporal reuse alive);
    translucent water/glass draws on top of `dlssColor`, then `DeferredRenderer::runDLSS` evaluates
    DLSS-RR into display-res `hdr` (sky albedo cleared to `(0.5, 0.5, 0.5)` in `beginGBuffer`,
    all-zero `rrSpecular`).
  - **DLSS-SR** (Raster or RT+SVGF when DLSS != Off and RR is off): shades + draws translucent into
    render-res `dlssColor`, `dlss_motion.comp` writes sky-aware `RG16F` motion into `rrMotion`, and
    `runDLSS` evaluates DLSS-SR (`IsHDR | MVLowRes | AutoExposure`) into display-res `hdr`.
  - `VOXEL_DLSS_DEV=1` loads `external/dlss/lib/Linux_x86_64/dev` (debug overlay);
    `VOXEL_DLSS_PRESET=D|E|F` (RR) or `J|K|L|M` (SR) overrides the render preset.
- Water in RT paths: `chunk_translucent_rt.frag` (same body, `#define RT_REFLECTIONS`) traces a
  mirror reflection ray, a sun shadow ray and 5 fixed short (24-block) sky-occlusion rays instead
  of the voxel sky light (which only looks straight up: the sea under a floating island went dark).
- **Glass in RT**: the Translucent layer is BLAS geometry 2 (quads, with a static unsorted index
  buffer `TranslucentGeometry::blasIndices` built when RT is supported). `classifyCandidate`:
  fluids are ignored, stained glass filters the ray by its tint (frame opaque), ice by
  `mix(1, colour, alpha)` per face, so shadows and bounce light through stained glass are coloured (`traceTransmittance`, and `traceClosest`'s
  `transmittance` out-param keeps only panes in front of the hit). Raster has no glass shadows.
- Shapes: `BlockShape::Torch` is a 2×10/16 stick (mesher), a Cutout-layer emitter; non-cube shapes
  never hide neighbour faces and RT origin snapping skips them (material `params.z`). Stained glass:
  `BlockProperties::stained` (material `params.w`), translucent layer: a colour filter (the pane
  passes its tint, nothing untinted) with an opaque frame (texture alpha).
- **Translucent blending is dual-source** (`dualSrcBlend` feature): `chunk_translucent.glsl`
  writes the surface's own light (`outColor`) and a per-channel transmittance (index 1);
  final = colour + background × transmittance. Water/ice: colour × alpha and 1 − alpha (same as
  alpha blending); stained glass: frame + Fresnel reflection, and tint × (1 − frame) × (1 − F).
  Fog is folded in via `fogColorAmount`.
- Debug views (F1, or `VOXEL_DEBUG_VIEW=<n>`): 1 albedo, 2 normals, 3 AO, 4 sky light, 5 block
  light, 6 shadows (raster), 7 light only, 8 accumulated samples (RT).
- **One main light**: `GlobalUbo::lightDirection/lightRadiance` = the brighter of sun and moon
  (around sunrise the sun can win while still just below the horizon). All paths shade and shadow
  with it; the sky shader still draws both discs.
- **Sky ambient** (`ambientIrradiance`): L2 spherical harmonics of the actual sky (+ a ground
  bounce below the horizon), projected each frame by `sky_sh.comp` into global set binding 2. It's
  directional (at dawn the sun side gets more), matching what RT rays see. Raster can only
  occlude it through the voxel sky light (straight-up visibility), so side faces in valleys stay
  brighter than in the RT paths.
- RT ray origins: G-buffer positions are snapped onto the block face plane along the normal
  (depth reconstruction is off by ~0.01 far away, which started rays inside blocks: black faces).
  Crossed-quad plants (`BlockShape::Cross`, flagged in `Material::light.w` / `isPlantBlock`)
  store an upward shading normal `(0,-1,0)` rather than their vertical quad normal, so RT
  (`rt_surface.glsl`, `rr_prep.comp`, `rt_common.glsl`) never flips their normal, nudges their
  origin slightly up (`-0.02` in Y), and skips crossed-quad plant hits on rays originating on
  plants so thin foliage never self-shadows across its vertical quads (while still casting
  shadows onto terrain and receiving shadows from terrain/trees/leaves/mobs).
- Exposure: `exposure.comp` adapts to a centre-weighted log average clamped to [0.075, 3] so nights
  and caves stay genuinely dark; key 0.11, plus `exposureCompensation` EV.

## Fog, sky, day/night

- **Raster performance** (measured on Iris Xe, where clouds + shadows were ~90% of the frame):
  - `atmosphere.comp` marches clouds and mist at 1/4 of the display size per axis, less above ~4 MP (`atmosphereDivisor`) (`cloudLow`, `mistLow`,
    `mistDistanceLow`); `lighting.comp` upsamples them. The mist jitter repeats every 3x3 texels and the
    upsampling box filter is exactly 3 texels wide, so it cancels: change both together or not at all.
    The RT paths still march per pixel.
  - `ShadowMaps` redraws cascade 0 every frame, 1 every 2nd, 2 and 3 every 8th (staggered), or as soon as the
    view leaves the cascade's margin or the light jumps. Call `invalidate()` on camera cuts.
  - **Distant terrain** (`distant_terrain.*`, `Settings::distantTerrainChunks`, default 64, 0 = off, env
    `VOXEL_DISTANT_TERRAIN`): a quadtree of 32x32-column tiles (columns of 4/8/16/32 blocks) out to 4096 blocks,
    faces grouped by direction then chunk, built in ~ms on its own 2 threads from `WorldGenerator::distantColumn` / `distantTree` /
    `distantBuildings`, no chunks involved. Keep those roughly in step with `generate()`'s surface rules and
    features. Faces are grouped per chunk, and chunks that have a real mesh are left out of the draw, so it also
    fills in for chunks still loading. Skirts hide gaps between levels. Not in it: player edits, caves, ravines,
    shadows, ray tracing. Fog ends at its distance. A short render distance (8) + this beats a long one.
  - Sea reflections: the sea is one plane, so `atmosphere.comp` also marches the clouds a camera mirrored below it
    would see (`cloudReflection`, global set binding 4) and `chunk_translucent.glsl` samples that by screen
    position. Water at other heights (lakes, falls) still marches per pixel. Water also reuses `mistLow` (binding 5).
  - `noise2`/`noise3` (`sky.glsl`) read a 256x256 lattice texture (`noise_texture.hpp`, global set binding 6).
  - Plants are last in the cutout mesh (`ChunkMesh::plantStart`): not drawn beyond 288 blocks or into cascades 2-3.
    Solid faces without sky light have their own groups, skipped beyond 72 blocks when above ground.
  - The G-buffer motion target is only written with ray tracing or on NVIDIA (`DeferredRenderer::writesMotion`).
  - Depth is **reversed** (1 = near, 0 = far/sky; `VK_COMPARE_OP_GREATER`, DLSS `DepthInverted`) for precision at
    those distances. Shadow maps keep normal depth.
  - Without ray tracing, solid/cutout chunk meshes are 4-vertex quads drawn with one shared index buffer
    (`ChunkMesh::createQuads`); vertex counts and ranges still count 6 per quad. Solid sections are grouped by
    face direction and directions facing away from the camera (or light, for shadows) are skipped.
  - Block textures go through `SAMPLE_BLOCK` (`chunk_common.glsl`), which keeps texels crisp: with anisotropic
    filtering on, Intel GPUs blur magnified texels despite `VK_FILTER_NEAREST`.
  - `VOXEL_PROFILE=1` prints average FPS, worst frame and average GPU ms per second; ignore the first seconds
    while chunks load.
  - `Settings::renderScale` (`render.scale`, env `VOXEL_RENDER_SCALE`, F1 -> Rendering; 0 = automatic): without
    DLSS, everything before the tonemap runs at this scale and `composite.frag` upscales (Catmull-Rom).
- Day/night: `Settings::timeOfDay` (hours; advances by `dayLengthMinutes`, `timePaused`; not
  persisted) → `skyAt()` (`lve_sky.hpp`): sun/moon direction + radiance (stronger green/blue air-mass
  extinction turns low sun golden-amber/crimson), zenith/horizon colours, vivid twilight palette
  (deep indigo-violet zenith, coral-amber horizon, magenta mid-sky bridge, and anti-solar rose Belt
  of Venus in `sky.glsl::skyRadiance`, with `twilight` packed in `GlobalUbo::sunsetGlow.w`), ambient
  up/down irradiance, star visibility. `VOXEL_TIME=<hours>` starts at that time, paused.
- **Volumetric clouds** (`sky.glsl::skyWithClouds`, `marchClouds`, `cloudShadowFactor`): a 3D
  cumulus slab from `y = -110` to `-230` (~130–250 blocks above mountain peaks; `-Y` up) driven by
  2D warped FBM coverage + 3-octave ridged 3D erosion, 28-step raymarching (with static
  Interleaved Gradient Noise ray-start jitter on sky pixels to eliminate grazing-angle step
  slicing without temporal flicker under DLSS-SR/RR), 2-step self-shadowing with dual-octave Beer
  + powder shading, and dual-lobe Henyey-Greenstein silver lining. Composited over sky/discs/stars
  in `lighting.comp`, `rt_resolve.comp`, and `rr_prep.comp` (for DLSS-RR, cloud pixels get motion vectors
  from their contribution-weighted march distance plus wind drift, `cloudMotion`, instead of camera rotation only); 12-step reflections/Snell's window in
  `chunk_translucent.glsl`; drifting cloud shadows (`cloudShadowFactor`, up to 86% direct sun/moon
  occlusion) on direct sun/moon light in `lighting.glsl`, `rt_common.glsl`, and RT water/reflections
  in `chunk_translucent.glsl`. Controlled via `GlobalUbo::cloudParams` and
  F1 → World (`world.clouds`, `world.cloud_coverage`, `world.cloud_speed`, `world.cloud_shadows`;
  env `VOXEL_NO_CLOUDS`, `VOXEL_CLOUDS=0|1`).
- **Morning valley & river mist** (`valley_mist_map.hpp`, `lighting.glsl::marchValleyMist`): a
  re-centering 128×128 RGBA8 world geography texture (1024×1024 blocks, 8 blocks/texel, global
  set 0 binding 3; rebuilds only when crossing a 64-block snap or seed change) computed from
  `WorldGenerator::describeColumn`. Stores local basin floor `floorY` (smoothed 3×3 minimum so mist
  pools horizontally across valleys/rivers without climbing steep cliffs and stays out of caves),
  cliff-masked mist `affinity` (high in rivers, mountain valleys detected by local height deficit,
  damp forests/lowlands/shores; low on steep cliff walls, peaks, dry deserts/badlands, and deep
  ocean), and contour-aligned wind `flow` so mist visibly blows through valleys and along
  riverbanks. Active around dawn/morning (`3.8..10.8h`, peaking `5.4..8.2h`, zero GPU cost outside
  that window unless **Morning only** is unchecked); 20-step non-linear volumetric march with two
  drifting 3D wisp layers, real sun occlusion (`mistSunVisibility`: hardware-opaque `rayQueryEXT`
  against `scene` TLAS in RT/DLSS-RR/translucent-RT for true volumetric god rays through mountain
  passes; cascaded `shadowMap` + 6-tap heightmap horizon march in raster), cool sky-only ambient in
  shadowed valleys, and Henyey-Greenstein golden forward scattering in sunlit shafts (temporal
  golden-ratio IGN in `rr_prep.comp` for smooth DLSS-RR accumulation). Controlled via
  `GlobalUbo::mistParams` / `mistMapBounds` and F1 → World (`world.morning_fog`,
  `world.morning_fog_only`, `world.morning_fog_density`, `world.morning_fog_speed`; env
  `VOXEL_NO_MORNING_FOG`, `VOXEL_MORNING_FOG=0|1|always`).
- **Weather & lightning** (`game/weather.hpp`, `gameplay/weather_fx.*`, `shaders/weather.comp`,
  `audio/lve_audio.*`): the server owns a `WeatherCycle` (Clear → Cloudy → Rain → Thunder with
  random durations, or forced by `WeatherMode`), sends `S2C_Weather` on join and with the 2 s time
  sync, and during Thunder strikes `S2C_Lightning` every 3–11 s near a random overworld player.
  Strikes are authoritative block edits: flammable blocks/air above solid → transient `FIRE` (not
  saved; burns out to air, spreads less in rain, cap `MAX_FIRES`), grass → dirt, sand → glass.
  The client `WeatherFx` eases levels (`clouds`, `storm`, `rain`, `thunder`), builds branching
  bolts, flashes and sheet lightning, plays thunder delayed by distance/343, and keeps a 64×64
  "highest rain-stopping face" map around the camera. Rendering: `applyWeather` greys/darkens the
  `SkyState`; `cloudParams.y` rises towards full overcast; `sky.glsl` darkens storm clouds and
  lights them around `lightningFlash`; a bolt brighter than the sun/moon becomes the main light
  (`weatherParams.w = 1`, cloud shadows off) so raster/RT shadows come from it; `weather.comp`
  draws rain streaks and bolt cores into the display-res HDR image after DLSS (never seen by the
  upscaler). Audio is synthesised at startup with miniaudio (`external/miniaudio`); `VOXEL_MUTE`
  disables it. F1 → World: Weather (`world.weather`, host only), "Lightning!", Volume
  (`audio.volume`); env `VOXEL_WEATHER=auto|clear|rain|thunder`.
- HDR units: noon sun ~3.35, night moon ~0.02; emissive = albedo × `emission` ×
  `Settings::emissiveIntensity`; block light × `blockLightIntensity`.
- `FirstApp` (`fogFor`) picks fog each frame: above water, linear distance fog towards the sky
  radiance in that direction, ending one chunk before the render-distance edge (hides chunk
  pop-in). Underwater (camera in water and below the lowered surface), exponential fog
  (`fogParams.w` density, ~50% at 14 blocks) whose colour darkens with depth and at night.
- Colours are linear; the swapchain is sRGB.
- `GlobalUbo` (one include, `shaders/global_ubo.glsl`, for the chunk/deferred shaders; the
  tutorial shaders declare a prefix of it). glm vec4s need `alignas(16)` to match std140, so keep
  that pattern and append at the end.
- Main-thread terrain queries go through `LveWorld::getBlock`/`blockAtPosition` (edits →
  `LveChunk::data()`).

## World generation

- **Pipeline**: `WorldGenerator::generate(cx, cz)` (`world_generator.*`, Vulkan-free, one shared
  const instance owned by `LveWorld`) fills a `ChunkData` (`chunk_data.hpp`): the chunk's
  32×256×32 blocks plus a one-block border of its neighbours, so the mesher culls faces at chunk
  edges with plain array reads. Blocks are palette-compressed (`ChunkData::assign`: 1 byte per block
  + a palette of ≤ 256 `BlockState`s, ≈ 300 KB; full u16 array if a chunk ever has more kinds); read
  them with `get()`/`at()`/`decoded()`. The generator builds a plain `std::vector<BlockState>` and
  calls `assign` at the end. Immutable once made and shared as `shared_ptr<const ChunkData>`.
- `LveChunk::data()` generates on first use, under a per-chunk mutex: by a mesh job normally, or
  by the main thread (`LveWorld::getBlock`) if collision/raycasts reach an ungenerated chunk.
  Remeshes reuse it.
- Block registry is split: `block_types.hpp` (enum, `BlockProperties`, layers, culling; no
  Vulkan) and `lve_block.hpp` (face geometry).
- Timing: overlay/autofly log show average generate and mesh ms per chunk (`averageGenerateMs`,
  `averageMeshMs`). Baseline before the array refactor was ~17.9 ms combined; after, ~0.6 + ~3.2 ms.
- **Terrain model** (`world_generator.cpp`), heights measured upward, `SEA_LEVEL` = 100:
  1. `climateAt`: domain-warped 2D noises: continentalness (continents ~3000 blocks), erosion, peaks
     (ridged), hills, river (|noise|), vegetation (clearings/thickets), and on a separate, much larger
     climate warp: temperature, humidity, weirdness, mountains (range mask). Climate regions are a few
     thousand blocks across, so biomes are places you travel through, not confetti.
  2. **Biomes drive the landform.** `lowlandWeights` turns temperature × humidity (× weirdness) into
     soft weights summing to 1 (cold: tundra/ice spikes, taiga; cool: plains, birch, autumn; warm:
     plains, forest, swamp; hot: desert/badlands, savanna, jungle). `baseShapeAt` blends each biome's
     landform by these weights (flat plains/tundra, rolling forests, hilly autumn/taiga/jungle,
     savanna plateaus, desert dunes, terraced badlands mesas, swamps pulled to the water table with
     shallow pools) and `biomeAt` picks the largest weight, so biome and landform always match and
     borders blend. Mountain ranges come from the region mask (`mountainWeight` > 0.5 = Mountains):
     ridged peaks on low erosion, high rolling plateaus on high erosion, smooth `tanh` soft ceiling
     above 205 asymptoting at 234. Then river valleys carving a channel below sea level (~20-40
     blocks of water in a 50-110 block valley; width x0.7..1.3 by `riverWidthNoise`).
     Floating islands are off (fields kept, always 0).
  2b. **Lakes** (`shapeAt` on top of `baseShapeAt`): ≤ 1 per 160² cell (`lakeInCell`, cached per
     thread), chance by the centre's biome (oases in deserts, none in swamps/badlands), only on even
     ground away from rivers. Water level = just below the lowest of 8 probes around it; inside the
     wobbly shore a bowl, then a bank ≥ 2.5 above the water, no 3D noise near it. Columns with
     `lakeEdge < LAKE_WATER_EDGE` get water up to `lakeLevel` (frozen in the cold); no cave
     entrances or ravines near lakes.
  3. `density = baseHeight − h + amplitude·ceilingFade·noise3D` (+ islands) sampled on a
     world-aligned lattice (4×8×4) and trilinearly interpolated (`ceilingFade` tapers 3D noise to 0
     between heights 208 and `WORLD_CEILING` = 248 so peaks taper instead of flat-topping at 256).
     World-aligned nodes = identical results in neighbouring chunks.
  4. `biomeAt` picks the biome (surface + decoration only). `foliageTint` gives the
     grass/leaf colour multiplier stored per column in `ChunkData::tints`.
  5. Surface rules top-down per column (depth below air/water): grass/dirt, sand (desert,
     beaches, rivers, shores), red sand + rock bands (badlands), snow above a noisy snow line that
     follows temperature, snow on ice spikes, stone on steep slopes, gravel/sand under water
     (mud/clay in swamps), sand/gravel lake shores, grass around desert oases, greystone deep
     down, ice on cold seas and lakes.
  5b. Caves (before surface rules): cheese caverns (3D noise above a depth-dependent threshold)
     + spaghetti tunnels (two 3D noises both near 0) on a finer world-aligned 4×4×4 lattice;
     raw values interpolated, abs/thresholds per block. Kept ≥ 8 blocks under dry ground and
     ≥ 12 under water, except where entrance noise lets them open to the sky. Carved blocks are
     a temporary `CAVE_AIR` marker during surface rules (no grass on cave floors), then air,
     plus **big caverns** (4th lattice channel: low-frequency noise squashed vertically, heights
     12–70, fading at both ends),
     or lava at height ≤ 12. Ores: one vein candidate per world-aligned 8×8×8 cell (random walk
     within radius 2, host rock only): diamond ≤ 20, gold ≤ 50, coal ≥ 30, iron ≤ 140, emerald in
     badlands red rock, ruby in high mountains.
  5c. **Ravines** (2c in code, before surface rules): where `ravineMaskNoise` > 0.3, columns near the
     zero line of `ravineNoise` (|n| < 0.08: ~15-18 blocks wide at the top) are carved 35-55 blocks
     below the local surface (not below height 14), narrower near the bottom, wobbly walls; never
     under water, and they narrow away between surface heights 135 and 155, so they end at
     mountain slopes instead of slicing through peaks.
  5d. **Mineshafts** (3c, after ores): ≤ 1 per 160² region (45%), laid out from the region seed only
     (`mineshaftLayout`): hub room (7×7×4, dirt floor) at height 22–51 and up to 40 corridors, 3 wide ×
     3 tall, branching at right angles up to 3 deep within 80 blocks of the hub. Log posts + plank
     beam every 4 blocks, plank floor over gaps, occasional torches; columns within 5 blocks of the
     surface are skipped. Applied in global region/segment order (border-consistent).
  6. Plants per column (`choosePlant`: grass tufts, flowers in single-colour patches and meadows,
     ferns, mushrooms, wheat, dry grass, dead bushes, pebbles by biome/ground), then **waterfalls**
     (4a: a column at the foot of a ≥ 12-block cliff in mountains/jungle/taiga/savanna/autumn gets a
     spring in the cliff face, a `WATER_FALL` column and a one-block pool; worldgen water is static
     until disturbed), then features from a world-aligned 5×5 cell grid, one jittered candidate per
     cell (`chooseStructure` first, then `chooseFeature` / `stampFeature`): oak, big oak, birch,
     autumn, spruce, cactus, giant mushroom, boulders, swamp oak, acacia, jungle tree/bush, ice
     spike, and landmarks: giant oak/autumn/spruce, jungle giant (2×2 trunks), ruins (cobble floor,
     broken stone-brick walls, a crafting table) and desert wells. Structures require even ground,
     checked with `describeColumn` at their corners (not the work volume, which doesn't reach that
     far in every chunk). Tree density follows `Climate::vegetation` (clearings vs thickets, groves
     in the plains).
- **Trollgeir's caves** (`troll_cave.hpp`, `WorldGenerator::trollCaveInRegion` / `trollCavesNear`, stamped
  as step 3e in `generate()`): one roll per 448² region, 10% chance (`TrollCave::CHANCE_PERCENT`); on a
  hit, up to 12 random spots are tried until one is in the Mountains biome (away from rivers, lakes and
  settlements) with rock over the room and, in one of the 4 directions, a slope within 96 blocks where
  the ground drops to floor level (`solidTopAt` recomputes a column's exact pre-cave terrain height
  from the density lattice). Cached per region. Room: a dome over a 27×23 ellipse, up to 16 high;
  a winding tunnel (`TrollCave::tunnelV`, also the troll's route; 7–11 wide, 14–17 high) carved block by
  block as a rough vault whose walls bulge out halfway up, with rubble along the walls, flaring into a ragged arch where the rock stops covering it
  (`TrollCave::portal`), an open cut with leaning sides from there to the mouth, then a scree slope
  (gravel/stone/moss, falling off to the sides) stepping down one block per block until it meets the
  ground (`TrollCave::ramp`, ≤ 40), with torches on two boulders by the arch so it can be found. Below the ramp there must be dry hunting ground that doesn't climb
  back above the mouth (no gorges). Furnishing: campfire in a stone ring with two log posts for the spit,
  hay bed with fur rugs (`PELT` furniture), a rough cobblestone table with bones, a chest and a torch,
  log stool, mossy boulder, firewood, chests, `BONE_PILE`s, torches on log posts. Cave crystals,
  mushrooms and waterfalls stay out of its columns. `WorldGenTest` reports the caves within 12
  regions and compares every chunk pair across the nearest one (seed 1337: room at 1031,-677, mouth
  facing +z).
- **Settlements** (`settlement.hpp/.cpp`, `settlement_stamp.cpp`, owned by the generator as
  `SettlementIndex`, `WorldGenerator::settlements()`): layouts are planned globally and stamped per
  chunk (like mineshafts). A layout is a pure function of (seed, region), planned once from cheap 2D
  samples of the *natural* terrain (`describeNaturalColumn` / `naturalShapeAt`, never the graded one)
  and cached (mutex-guarded map + a per-thread memo of recent regions).
  - **Villages**: at most one per 640² region (80% chance, centre ≥ 165 from the region edge so a
    village stays in its region), in plains/forest/birch/autumn/taiga/tundra/savanna/desert, on
    mostly dry, gentle ground. A winding main street (2-4 segments with jogs) + side lanes; plots on
    both sides with the door towards the street, each on even dry ground: well, town hall, smithy,
    bakery, general store, chapel, farms, then houses (1-2 storeys). Styles by biome (oak, spruce,
    snowy, sandstone with flat roofs, savanna plaster). Street lamps every ~14 blocks.
  - **Interiors are planned with the layout** (`Building::interior` + `Building::spots`): beds per
    resident (upstairs in 2-storey houses, stairs along a wall), kitchen, table and chairs, sofa,
    wardrobe; shop counters with a register, shelves, ovens; town-hall desks; chapel benches facing
    an altar; smithy kit. `Spot`s (Bed/Work/Seat/Counter) are for the villager schedules.
  - **Terrain**: `shapeAt` = `naturalShapeAt` + `SettlementIndex::gradeAt`: plots are flattened to
    their floor (skirt blends back over 2-8 blocks, no 3D noise); streets follow the ground.
    `TerrainShape::settled` (within 6 of a plot / 2 of a street) keeps trees, plants, waterfalls,
    ravines, cave entrances, shallow caves (< 16 below) and cave decorations out.
  - **Stamping** (3d in `generate()`, after mineshafts, before plants/features): streets (gravel or
    sandstone, plank bridges over water), building shells (foundation down to the ground, floors,
    walls with windows, stained glass in chapels, door, ceiling lamps, a stair gable roof with
    overhang (snow stairs in snowy villages) or a flat roof), the planned interior, lamps. Outside:
    brick chimneys on a gable end, front yards (path to the door, fences, flower beds), window boxes,
    door canopies, shop awnings. Farms: wheat with a water channel.
  - **Cities** (`settlement_city.cpp` plans, `settlement_city_stamp.cpp` stamps): at most one per
    16384² region (60%, then site checks: ≥ 85% dry land within 700 blocks, ≤ 15% mountains, even
    enough), so they're extremely rare (6 in 49 regions for seed 1337). `citySite` (cheap, cached)
    gives centre + street level; `cityInRegion` plans the layout (~8 ms, cached). One street level
    `level` (the road/floor surface block). Core = avenue grid every 128 (13 wide: 9 road + 2+2
    sidewalk, yellow centre line) with two streets between (9 wide, white dashes), crosswalks at
    crossings, lamps every 16, bridges (deck + piers + parapets) where the ground is lower (rivers
    stay as canals with stone-brick quays, the sea as a waterfront). Blocks by distance from the
    centre: downtown office towers (up to ~27 storeys), a commercial ring of corner shops (ShopKind
    cycles through bakery, butcher, greengrocer, toolsmith, armorer, clothing, bookstore, florist,
    jeweler, hardware, cafe, general store) with apartments above, market halls and cinemas;
    residential apartment blocks then terraced houses; an industrial zone (warehouses, factories
    with chimneys) on the side opposite the airport; schools; pocket parks; the central park; the
    plaza with a monument (obelisk / bronze statue / clock tower); blocks on water become parks.
  - **City buildings are procedural per floor** (`cityInterior(settlement, building, storey, emit,
    spot)`, shared by the stamp and the planner's spot collection): office floors (desks, computers,
    chairs), lobbies, apartment floors (corridor + 6-wide units: beds, kitchen, table, wardrobe, TV),
    shop floors (counter + register + shelves, cafe tables), halls, classrooms, townhouses; a
    zigzag stairwell in a back corner and ceiling lamps on every floor. Storey heights:
    `cityStoreyBase` (5 for tall ground floors, 4 above, 9/16 for single-storey halls/hangars).
    Keep a free cell inside every doorway: villagers route through the rooms (below).
  - **City exteriors** (`stampBuildingShell`): storey bands and cornices on masonry facades
    (`bandFor`), balconies on most apartment blocks, shop awnings, entrance canopies, rooftop air
    conditioners, tower penthouses (and masts above 70 blocks), townhouse stair gable roofs.
    `stampStreetFurniture` runs after the buildings: trees on the − side curb (pedestrians use the
    + side), traffic lights before crossings, bus shelters on avenues, bins and hydrants, never in
    front of doors.
  - **Subway**: line A along x (rails at level-14), line B along z (level-24), each a loop of two
    tracks (+-2) in a tiled tunnel; stations every 256 (platforms 4..6 out, yellow edge, benches,
    lamps) with stair shafts at the +along end (across 5..7) up to the avenue sidewalk.
    `Settlement::subway` (TransitLine loops with stops) and `stations`.
  - **Intercity rail**: each city links to its 1-2 nearest neighbour cities (adjacent regions; a
    link exists if either picks the other); `railLines(area)` / `railLinesOfCity`. Route: Z-shaped
    (out along the shared axis, across, in) between the cities' `trackStart`s; height profile
    sampled every 16 blocks, smoothed, eased into the street levels, grade ≤ 1/24. Stamped
    (`stampRailLines`, 3d) as ballast + two tracks, viaducts with piers and parapets over low ground
    and water, embankments, cuttings, and lined tunnels with lamps. City side: a station hall
    (`TrainStation`) + covered platforms on the central axis just outside the core
    (`RailTerminal`). Lines leaving a city through the same side get their own lane (`railLane`,
    tracks shifted `RAIL_LANE_STEP` = −9 across, shared island platform; `RailTerminal::lanes`),
    so trains of different lines never share track near a city.
  - **Airport** on a side without a station: two parallel runways (markings, threshold bars),
    apron, terminal (`Terminal`, seats, counters, gates), three hangars, a control tower.
  - **Villagers** (`src/game/population.*`, `villager_look.hpp`, `villager_sim.*`): deterministic
    residents per settlement with daily schedules (sleep in bed, commute on the street graph or
    city subway, work at shop counters/desks/farms, lunch out near work, errands at shops (standing
    across the counter), evening outings, return home; weekends off; all outings via `addVisit`).
    Indoors they walk an occupancy grid per storey built from the layout (`indoorGrid`, BFS
    without corner cutting, `buildingStairClimb` flight by flight). Plans are built per day and
    evaluated on their own timeline (pausing the time doesn't re-plan). The server materialises
    residents within 110 blocks of players (`VillagerSim::ID_FLAG` in mob ids, up to 500 active,
    opens/closes doors, killed residents stay away 3 days, persisted with `dayCount` in save format
    v5) and sends each player the nearest 150 (indoor ones in other buildings rank lower) as small
    unreliable packets. Rendered in `EntityRenderer` with per-role/look tinted parts (`Stand`,
    `Sit`, `Lie` poses) and RT instances. Ballefars are excluded from city underground zones
    (subway tunnels/stations within 40 blocks below street level).
  - **Barter trading** (`src/game/trade_registry.*`): pure item-for-item barter per `ShopKind`
    (village Bakery/GeneralStore/Smithy map onto `Bakery`/`GeneralStore`/`Toolsmith`). Each shop
    generates 4–8 deterministic offers with daily stock that restocks every morning and persists in
    save format v5. Right-clicking a shopkeeper at their counter within 4 blocks sends
    `C2S_InteractMob` → `S2C_TradeOffers` and opens the Trade window in `GameHud` (`C2S_Trade`).
  - **Rideable transit** (`src/game/transit.*`): `TransitNetwork` computes deterministic timetables
    for city subways (3 × 9-block cars), intercity trains (4 × 12-block cars), and intercity planes
    (~22-block fuselage with wings, a gate per route) from the world seed, with a per-route
    timetable `phase` so routes sharing tracks or runways don't run in lockstep. Both server and
    client compute identical
    poses via the synced transit clock (`S2C_WorldTime` carries `tickCount` and `dayCount`).
    `EntityRenderer` renders hollow box models with interiors, motion vectors, and RT instances.
    Right-clicking a stopped vehicle sends `C2S_VehicleBoard` → `S2C_RiderState`; Left/Right Shift
    sends `C2S_VehicleLeave`, allowed only while dwelling at a station or airport gate (teleports
    onto the platform beside the car).
  - Cave decorations only attach to natural rock (not ballast, linings, floors, wood) and stay out
    of settled columns down to their cave clearance; flat furniture boxes are skipped (degenerate
    triangles gave NaN normals: a black tile in the RT denoiser).
  - `WorldPreview <seed> <size> <scale> <out> [cx cz]` can centre anywhere and draws villages,
    cities (district colours, airport, stations) and rail lines; `WorldGenTest` compares every chunk
    pair across the nearest village and around a city's centre, a subway station, its train
    station and the airport terminal. F1 → "World generation" also has **Find nearest village** and
    **Find nearest city** teleport buttons.
- **Feature consistency across chunks**: chunks are generated in a work volume with a 9-block
  margin; feature origins are only taken within 8 and have radius ≤ 7, so any feature that
  touches a chunk's border is generated by both chunks identically. Decisions read the
  terrain from before anything is placed, cells are stamped in global order, and
  `FeatureCanvas` priorities (wood/caps overwrite leaves/plants/air; leaves only fill air/plants)
  keep overlaps order-independent (structures `force` their blocks; still deterministic thanks to
  the global order). Generation is ~9 ms/chunk (was ~6.8 before biome landforms and the wider
  margin). `WorldGenTest` checks this (it also counts feature blocks in
  the compared overlaps, so you know trees actually crossed borders).
- **Voxel light** (`voxel_light.*`, run by each mesh job): Minecraft-style BFS over the chunk ±15
  blocks (`LightVolume`, filled from the 3×3 chunks' `ChunkData` + edits): sky light (15 straight
  down until blocked, then −1 per block sideways) and RGB block light from `lightEmission`.
  `lightOpacity` per block (15 opaque, 1 leaves/ice/cutout, 2 water, 0 air/plants/glass);
  the seeding scan starts just above the highest dimmed cell (above it everything is 15). The mesher
  stores smooth per-corner light (average of the open cells around the corner) and voxel AO
  (3-neighbour rule; quads split along the brighter diagonal). Chunks know their 8 neighbours
  (`LveChunk::setNeighbour`, linked by `LveWorld`; one extra ring of chunks is created without
  being drawn); edits remesh every chunk within 16 blocks. Mesh time ~10 ms/chunk with light.
- **Emissive blocks**: `emission` (shading: multiple of albedo added on top) + `lightEmission`
  (voxel light colour). Lava, GLOW_CRYSTAL (cave clusters, one candidate per 9×10×9 cell, radius ≤ 2)
  and GLOW_MUSHROOM (cave floors ≥ 8 below ground, mushroom fields).
- Tint colours in code (`BlockProperties::tint`, foliage tints) are **linear**: shading is linear
  and the swapchain encodes to sRGB, so sRGB-looking values come out washed out.
- Seed: `world.seed` setting (default 1337, `VOXEL_SEED` overrides). `LveWorld::reset(seed)`
  drops all chunks and edits; the generator is a `shared_ptr` so running jobs keep theirs.
  Spawn: `LveWorld::findSpawnColumn` spirals out for dry, gentle land (no island overhead).
- In game (F1 → "World generation"): seed field + "Generate with this seed" / "Random new
  world" (`LveWorld::reset`, respawn), teleport to x/z, "Find nearest <biome>" (spiral over
  `describeColumn`, teleports), and a **Biome map window** (128×128 cells × 8 blocks, computed
  with `std::async` when the player moves a quarter map away; hover for info, click to
  teleport). The stats overlay shows biome, climate values and terrain height at the player.
- Tools (no Vulkan, CMake targets): `WorldPreview <seed> [size] [blocks/px] [out.ppm]` renders a
  hillshaded biome map (lakes in light blue) and prints biome shares plus example coordinates and `VOXEL_CAMERA` heights per
  biome and for a floating island. `WorldGenTest [seed]` checks determinism and that
  neighbouring chunks agree on every shared column (run it after any generator change).
- Tuning workflow: change constants in `climateAt`/`shapeAt`/`biomeAt`, rebuild `WorldPreview`,
  look at the map for 2–3 seeds, then screenshot in game with poses from its output.
- Block color variation comes from a deterministic position hash (`blockNoise` in
  `lve_chunk.cpp`), so it's thread-safe and stable across remeshes.
- Above height: WATER below sea level (100), else AIR. Surface: GRASS, then DIRT to depth 3,
  then STONE. Columns at or below sea level + 1 get 3 layers of SAND (beaches, seabed).

## Known issues / tech debt

Not bugs to fix blindly — context for when touching nearby code.

- **Buffers are sub-allocated with VMA** (`LveDevice::allocator()`, used by `LveBuffer`).
  Per-buffer `vkAllocateMemory`/`vkFreeMemory` caused 30–40 ms submit/present stalls while
  streaming chunks. Images (texture array, depth) still use plain `vkAllocateMemory`; they're
  created rarely. Release build flying at 30 blocks/s: median 0.4 ms, p95 4.9, p99 9.5 ms.
- Chunk meshes are packed `ChunkVertex`es (20 bytes: half-float
  position + tile, normal index/uv bits, block id, fluid depth, AO, light, tint/2). Per-block data
  the shaders need (emission, fluid absorption, texture animation) is in a material SSBO (set 2,
  `ChunkRenderSystem::createMaterials`). Chunk shaders share `shaders/*.glsl` includes. Cull mode
  is NONE (needed for seeing the water surface from below).
- Sorting is per quad centre, so intersecting or very large translucent faces could still
  sort wrongly. Cubes are fine.
- Render-finished semaphores are per swapchain image (`lve_swap_chain.cpp`); keep it that
  way or validation complains about semaphore reuse.
- `lve_pipeline.cpp` does `throw new std::runtime_error(...)` (throws a pointer).
- `FirstApp::loadChunks` loads tutorial .obj models it never uses.
- Warnings with `-Wall -Wextra`: member init order (`-Wreorder`) in LVE classes.

## Style

- clang-format-ish LLVM style, 2-space indent, long lines (~120). Classes `LveXxx`,
  methods camelCase, some members `m_` prefixed (newer code) and some not (LVE code).
- `CHUNK_SIZE_*` are `#define`s in `lve_chunk.hpp`.
- `src/` is globbed by CMake — new `.cpp` files are picked up after re-running cmake.
