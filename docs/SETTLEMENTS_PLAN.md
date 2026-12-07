# Settlements: villages, cities, villagers, trading, transit

Plan and progress log for this feature, so work can resume in a new session. Read this first,
then `AGENTS.md` (the "World generation → Settlements" section documents what's built).

## Goal (the user's request)

- **Villages**: Minecraft-like but more realistic.
- **Cities**: extremely rare, huge, with districts (residential, shops, downtown...), monuments,
  parks, bridges over rivers, an airport, train stations with intercity trains, and a subway.
- **Villagers**: a daily schedule, commuting from home to work (by subway in cities).
- **Shops** where the player trades.

## Decisions (made with the user)

- **Barter only**: item for item, no currency.
- **Cities extremely rare and huge**: at most one per 16384² region, about 2000 blocks across with
  the airport.
- **Players can ride** the subway, intercity trains and planes.
- **Every building fully furnished**: cities are furnished procedurally per floor.
- **Block ids widened** to 16 bits.
- **Screenshots**: only take in-game screenshots when the game window is focused on the active
  workspace. The scratch `shot.sh` checks this (one shot once captured another window). Prefer
  headless checks: `WorldPreview` maps, scratch tools linking `build/libvoxel_core.a`, tests.

## Core design

1. **Planned globally, stamped per chunk.** A settlement layout is a pure function of
   (seed, region), planned from natural-terrain samples and cached in `SettlementIndex` (owned by
   `WorldGenerator`). `generate()` stamps whatever overlaps the chunk.
2. **Terrain grading in `shapeAt`.** `shapeAt` = `naturalShapeAt` + `SettlementIndex::gradeAt`.
   `TerrainShape::settled` (1 village, 2 city) keeps out trees, plants, waterfalls, ravines and
   shallow caves.
3. **Vehicles are timetables.** A vehicle's pose is a pure function of (route, vehicle, transit
   clock), so server and clients compute the same positions and only boarding state is networked.
4. **Villagers.** A resident is a deterministic record. Their state at any time comes from today's
   plan, a pure function of the clock. Only residents near players are materialised as mobs.
5. **Barter.** A data-driven trade registry per `ShopKind`, with daily stock.

## Progress

### Done and committed (branch `Voxel`)

| Commit | What |
|---|---|
| `f8de0df` | **Phase 0**: 16-bit `BlockState` (cap 2048). The block id's 11 bits are split across the vertex's `normalUv` and the G-buffer's `.x`. Palette-compressed `ChunkData`, protocol v2, save format v4 (v1-v3 still load). |
| `1213a7f` | **Phase 1a**: 30 new tiles, 27 city cube blocks, `BlockShape::Boxes` furniture (30 kinds × 4 facings, `furniture_defs.hpp`). |
| `45cb6a3` | **Phases 1b + 2**: settlement framework (`settlement.hpp/.cpp`, `settlement_stamp.cpp`) and furnished villages. |
| `1228a45` | **Phase 3**: cities (`settlement_city.cpp` plans, `settlement_city_stamp.cpp` stamps): districts, procedural per-floor interiors (`cityInterior`), subway, intercity rail with stations, airports. Fixes for cave decorations and an RT NaN. |
| `a8dd253` | **Phase 4 core** (headless): `src/game/transit.*` (timetables for subway, trains and planes; six subway lines per city) and `src/game/population.*` (residents, jobs, street-graph routing, daily plans, subway commutes). Tests: `tests/test_transit.cpp`, `tests/test_population.cpp`. |

Verified with `./build/VoxelTests` (all pass) and `./build/WorldGenTest`: 0 chunk-border
mismatches, including across a village and a city.

### Completed (all phases implemented and verified)

- **Phase 4 (Server/Client/Rendering integration)**:
  - `GameServer` owns `TransitNetwork` and `VillagerSim` in the Overworld `DimensionState`
    (rebuilt on load/reset), tracks `dayCount`, persists `dayCount`, dead residents, and shop stock
    in save format v5 (v1–v4 still load), sends `tickCount` + `dayCount` in `S2C_WorldTime`,
    sends each player the nearest 150 mobs + villagers within 128 blocks (priority distance +
    4 × height difference + 48 if indoors in a building the player isn't in) as unreliable packets
    of 18 (the client drops a mob unseen for 0.4 s), handles villager door edits and
    `C2S_AttackMob`.
  - `GameClient` extrapolates `transitSeconds()` and `dayCount()`, and carries `variant`/`pose`
    through mob interpolation.
  - `EntityRenderer` builds white villager part meshes tinted with `villagerColours(variant)`,
    renders `Stand`/`Sit`/`Lie` poses, pose-aware raycasting, and RT instances (`plRestPose`).
- **Phase 5 (Barter trading)**:
  - `src/game/trade_registry.*`: item-for-item barter pools for all 12 `ShopKind`s (with village
    `Bakery`/`GeneralStore`/`Smithy` mapping), deterministic 4–8 offers per shop, atomic inventory
    swaps, and daily morning restocking persisted in v5 saves.
  - Protocol: `C2S_InteractMob`, `C2S_Trade`, `S2C_TradeOffers`, `OpenContainerKind::Trade`.
  - Right-click shopkeeper at counter (`first_app.cpp`) opens the barter trade window in `GameHud`
    (`src/ui/game_hud.cpp`) with live multiplayer stock sync.
- **Phase 6 (Rideable vehicles)**:
  - `TransitNetwork` shared pose/transform/raycast helpers (`toChunkLocalFeet`, `carTransform`,
    `riderWorldFeet`, `raycastVehicles`).
  - `EntityRenderer` renders hollow subway cars (3×9×3), intercity trains (4×12 lead+coaches), and
    planes (22-long fuselage + swept wings/engines/tail) with interiors, RT instances, and motion
    vectors.
  - Protocol: `C2S_VehicleBoard`, `C2S_VehicleLeave`, `S2C_RiderState`. Right-clicking a stopped
    vehicle boards; Shift exits onto the platform when dwelling at a stop/gate (mid-transit/mid-air
    exits are rejected).
- **Polish & tests**:
  - F1 debug buttons "Find nearest village" and "Find nearest city" in `src/ui/lve_debug_ui.cpp`.
  - Ballefars no longer spawn inside city underground zones (subway tunnels/stations).
  - End-to-end Catch2 tests in `tests/test_settlements_e2e.cpp` covering villagers, barter trading,
    v5 persistence, daily restock, and subway boarding/riding/leaving sync.

### Quality pass (after the first complete version)

| Commit | What |
|---|---|
| `a03cc76` | Interior level of detail (indoor furniture only meshed within 160 blocks), furniture faces culled against walls, GPU allocation failures recoverable. Compile time: block table, furniture defs and miniaudio moved out of headers. |
| `7a012da` | City crowds: plans anchored to their own timeline (paused/drifting time no longer re-plans everyone every scan), per-player mob snapshots. Test: `tests/test_city_crowds.cpp`. |
| `bd101a9` | Villagers navigate indoors: an occupancy grid per storey from the layout, a BFS around furniture, stairs flight by flight (`buildingStairClimb`). Spots placed in front of furniture. |
| `c1e44f5` | Items, recipes and hardware-store trades for all city blocks and furniture; furniture placed facing the player; beds take two cells. |
| `d148677`, `53cad0e` | Stairs/slabs (opaque to light), fences, window boxes, awnings, street furniture. Villages: stair gable roofs, chimneys, front yards with paths/fences/flowers, door canopies, shop awnings. |
| `7380026` | City: street trees, traffic lights, bus shelters, bins, hydrants (after the buildings, never in front of doors); storey bands, cornices, balconies, shop awnings, entrance canopies, rooftop units, tower penthouses, townhouse gable roofs. Day plans: lunch breaks (café/park/plaza near work), errands (customers stand across shop counters), spread evenings. Apartment unit doorways were blocked by a chair (every route out went through walls). |
| `165efb1` | Intercity lines leaving a city through the same side get their own lane (tracks 9 blocks across, island platform); each flight its own gate; per-route timetable phases. |

Measured (seed 1337, city at 27663,3378): villagers inside solid blocks 0.01% (stair steps);
on a commercial avenue ~140 people walking at noon (was 0), 350-400 in the evening.

## Notes and gotchas found along the way

- **Coordinates.**
  - Settlement and population heights are *upward* (`height = 256 - chunkLocalY`).
  - Mob and player feet are chunk-local with −Y up; standing on block H means
    `feet.y = 256 - H - 0.5`.
  - Population "feet height" h is the air cell, so `feet.y = 256 - h + 0.5`.
- **Facings** everywhere: 0 N (−Z), 1 S (+Z), 2 W (−X), 3 E (+X). Model forward is +Z, and
  `yaw = atan2(dir.x, dir.z)`.
- **Time scale.**
  - At a 20-minute day, one game hour is 50 real seconds. Walking about 2.3 b/s covers roughly
    115 blocks per game hour.
  - So: jobs go nearest-first within 256 blocks, or to subway commuters near stations on the same
    line. Wake time adapts to the commute (earliest about 3:30), and commutes over 35% of a day
    mean working from home. Downtown towers draw commuters from all over, so the morning rush
    is downtown (subway exits), while residential streets empty early.
  - Day plan (`Population::buildPlan`): sleep → home → commute → work, with a lunch outing on
    ~70% of days (`Resident::lunch`, within 140 blocks of work) → commute home → optional
    evening outing (18:12-19:48 start) → home → bed. Non-workers: errands to a shop
    (`Resident::errand`, standing across a counter, `visitSpot`) on ~70% of days. All outings go
    through `addVisit`.
  - Result in a 23k-resident city: about 9k at work at 11:00, about 400 on the subway at 8 AM.
    Tools: scratch `popstats` / `popwhy` (see below).
- **Furniture.** Solid-layer `Boxes` vertices must go into `solidSections` (section buckets), not
  `layerVertices[Solid]`. Flat boxes (zero size on an axis) are skipped, because they gave NaN
  normals that blacked out a whole RT denoiser tile.
- **Cave decorations** only attach to natural rock, and stay out of settled columns down to the
  settlement's cave clearance (city: 40 blocks, because of the subway).
- **City subway lines.** Line i runs along x when i is even, at offset `(i/2 - 1) * 256`. Rails
  are at level−14 (x lines) or level−24 (z lines). Station k of line i is `stations[5i+k]`; its
  stairs are at across 5..7 on both platforms. Outbound stops are 0..4; inbound stops are
  `5 + (4-k)`.
- **Useful tools.** The scratch tools were in the session's scratchpad and may be gone; they are
  easy to rewrite. Each is a ~30-line `main` that links `-Lbuild -lvoxel_core -lpthread` with
  `-Isrc -Iexternal`:
  - list city sites (`settlements().citySite(rx, rz)` for rx, rz in −3..3)
  - population stats at given hours (`Population::stateAt`)
  - landmark finder (scan `generate()` output for block types)
- **`WorldPreview`.** `WorldPreview <seed> <size> <blocks/px> <out.ppm> [cx cz]` centres anywhere
  and draws villages, cities and rail lines.
