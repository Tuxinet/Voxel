# Voxel

A hobby voxel-terrain renderer in C++17 + Vulkan. The engine layer is Brendan Galea's
"Little Vulkan Engine" (LVE) tutorial code; the voxel parts (chunks, world, terrain
noise, chunk render system, thread pool) are built on top of it. Everything lives in
namespace `lve`.

## Build & run

Dependencies (system packages on Arch): `vulkan-devel`/Vulkan SDK, `glfw`, `glm`,
`glslang` (for `glslangValidator`). Header-only libs are vendored in `external/`
(`tinyobjloader`, `FastNoiseLite`).

```sh
cmake -S . -B build -DCMAKE_EXPORT_COMPILE_COMMANDS=1
make -C build -j && make -C build Shaders
cd build && ./LveEngine          # MUST run from build/ (see below)
```

`unixBuild.sh` does the same and launches under `mangohud`.

- **Working directory matters.** Shaders and models are loaded via `ENGINE_DIR "../"`
  (`lve_pipeline.cpp`, `lve_model.cpp`), so the binary must run from a directory one
  level below the repo root — i.e. `build/`.
- **Shaders are compiled separately**: `make Shaders` writes `shaders/*.spv` next to the
  sources (gitignored). Edit a `.vert`/`.frag` → rerun `make Shaders`.
- **Build type defaults to RelWithDebInfo** (`-O2 -g`), with `-DNDEBUG` stripped so asserts
  and Vulkan validation layers stay on. `-DCMAKE_BUILD_TYPE=Release` turns both off.
  Avoid Debug for normal use: unoptimized meshing is ~25× slower.
- Validation output goes to stderr and should be clean (a "Removing layer VK_LAYER_hdr_wsi"
  loader notice is a local system quirk, not ours).
- ThreadSanitizer builds hang in NVIDIA driver init on the dev machine; not usable for
  race checking here.
- No tests exist. Verify changes by building and running.

Controls: WASD move, E/Q up/down, arrow keys look (`keyboard_movement_controller.hpp`).

## Layout

```
src/main.cpp, first_app.*   App: owns window/device/renderer/world, main loop
src/systems/                 Everything else (engine + game, flat)
  lve_window/device/swap_chain/renderer/pipeline/buffer/descriptors   LVE tutorial plumbing
  lve_model        Vertex format (pos, color, normal, uv) + GPU buffer upload
  lve_game_object  TransformComponent (YXZ Tait-Bryan), point-light component
  lve_camera, keyboard_movement_controller
  lve_world        map<(cx,cz), shared_ptr<LveChunk>>; creates chunks lazily
  lve_chunk        Terrain sampling (getBlock) + face-culled mesh generation
  lve_block        BlockState enum, BlockInfo, per-face vertex tables
  lve_thread_pool.h  Simple std::thread pool (6 workers, used for meshing)
  chunk_render_system   Draws chunks; also kicks off meshing jobs (!)
  simple_render_system  Draws LveGameObjects with models (currently none)
  point_light_system    Billboard point lights + UBO light upload (currently none)
  lve_frame_info.hpp    GlobalUbo (must match shader UBO layout) + FrameInfo
shaders/                     simple_shader (lit geometry), point_light (billboards)
models/                      .obj files from the tutorial (loaded but unused)
```

## How a frame works

1. `FirstApp::run` locks `LveModel::m_createBuffersMutex` for the whole frame. This mutex
   guards the graphics queue and the (single) command pool, which both the frame and
   meshing workers use.
2. Gets all chunks within radius 15 of the camera's chunk from `LveWorld`
   (31×31 = 961 chunks), creating missing `LveChunk`s on the fly (cheap; no data yet).
3. `ChunkRenderSystem::renderChunks`: for each chunk, if `dirtyMesh` and no job running,
   enqueue `generateSolidMesh()` on the thread pool and skip; otherwise draw
   `getSolidModel()` (null = no visible faces).
4. Worker threads build vertices, then `LveModel` construction takes the mutex and
   uploads via a staging buffer + `vkQueueSubmit`/`vkQueueWaitIdle` on the graphics queue.

Chunk threading contract (`lve_chunk.hpp`): chunks are always `shared_ptr` (non-copyable).
`hasStartedThread`/`dirtyMesh` are atomics; the mesh is behind `m_modelMutex` via
`getSolidModel()`/`setSolidModel()`. A job publishes the model *before* clearing
`dirtyMesh`, then `hasStartedThread`. Per-chunk noise cache is only touched by the chunk's
own job. At shutdown, `ChunkRenderSystem::stopMeshing()` drops queued jobs and joins
workers before `vkDeviceWaitIdle`.

## Coordinate conventions (easy to trip on)

- LVE uses Vulkan-style **-Y up**. Camera "up" key moves along −Y.
- `LveChunk::getBlock(x, y, z)` takes **world** x/z and chunk y, then does
  `y = CHUNK_SIZE_Y - y` so terrain height is measured upward. Mesh vertices use the
  un-flipped `y` directly, so in world space larger y = lower.
- Face naming in `lve_block.hpp` follows that: `topFace` is at y = −0.5 with normal
  (0,−1,0) and is emitted when `getBlock(x, y-1, z)` is air.
- Chunk world origin = `(cx * CHUNK_SIZE_X, 0, cz * CHUNK_SIZE_Z)` via the chunk transform;
  mesh vertices are chunk-local.
- Use floor division for world→chunk (`LveChunk::getChunkPositionX/Z`), not `/`.

## Terrain

- Height = `100 + noise2D(x*0.2, z*0.2) * 50` (OpenSimplex2 FBm, 5 octaves, seed 1),
  cached per (x,z) in `LveChunk::noiseValues`. `val1`/`val3` are computed but unused.
- Block color variation comes from a deterministic position hash (`blockNoise` in
  `lve_chunk.cpp`), so it's thread-safe and stable across remeshes.
- Below height → STONE; above height but flipped-y < 100 → WATER; else AIR.
- Neighbor lookups across chunk borders just evaluate the global noise function (the
  out-of-chunk bounds check in `getBlock` is commented out on purpose), so borders
  mesh correctly without neighbor chunks.
- Faces are culled only against AIR, so water is meshed as opaque blue and hides stone
  faces beneath it. Transparency is the open TODO from the last commit.

## Known issues / tech debt

Not bugs to fix blindly — context for when touching nearby code.

- `generateTransparentMesh()` is a copy-paste of the solid version and writes
  `solidModel`; it's never called.
- `LveWorld::getBlock` divides z by `CHUNK_SIZE_Y` and uses truncating `/`; unused.
- `getChunkPositionX/Z` return `uint32_t` for possibly negative values (works by
  two's-complement round-trip into `int32_t`).
- Chunks are never unloaded; mesh regeneration (nothing triggers it yet) would free a
  model that may still be in use by an in-flight frame — needs deferred deletion first.
- Meshes are non-indexed (6 verts/face, 44-byte vertices) and cull mode is NONE.
- Render-finished semaphores are per swapchain image (`lve_swap_chain.cpp`); keep it that
  way or validation complains about semaphore reuse.
- `lve_pipeline.cpp` does `throw new std::runtime_error(...)` (throws a pointer).
- `FirstApp::loadChunks` loads tutorial .obj models it never uses.
- Warnings with `-Wall -Wextra`: member init order (`-Wreorder`) in LVE classes, unused vars
  in chunk code, missing `uv` initializers in `lve_block.hpp`.

## Style

- clang-format-ish LLVM style, 2-space indent, long lines (~120). Classes `LveXxx`,
  methods camelCase, some members `m_` prefixed (newer code) and some not (LVE code).
- `CHUNK_SIZE_*` are `#define`s in `lve_chunk.hpp`.
- `src/` is globbed by CMake — new `.cpp` files are picked up after re-running cmake.
