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

### In progress (committed as WIP; compiles, all tests pass, but nothing calls VillagerSim yet)

Phase 4, server and client integration. See "Next steps" for the remaining items.

- `src/game/villager_sim.hpp/.cpp` (new; compiles, not wired into the server yet). It materialises residents within 64
  blocks of players, follows their plans each tick, opens and closes doors, handles hits and
  death (dead for 3 days), and provides snapshots, raycast and `info()` (for trading).
  - Villager mob ids have the top bit set (`VillagerSim::ID_FLAG`).
  - Position conversion: population heights are upward feet heights, so chunk-local
    `feet.y = 256 - h + 0.5`. Ground points (negative height) use `ServerWorld::surfaceY - 0.5`.
- `MobKind::Villager = 4`. `MobSnapshot` gains `variant` (look + role, `villager_look.hpp`) and
  `pose` (`VillagerPose`). The codec writes both. `PROTOCOL_VERSION` is now 3.

### Next steps (in order)

1. **Make Phase 4 compile and work end to end.**
   - **Build.** `villager_sim.cpp` already compiles into `voxel_core` (`src/game/*.cpp` is
     globbed; re-run `cmake` after adding files).
   - **Server (`src/net/game_server.*`).**
     - `DimensionState` gets `std::unique_ptr<TransitNetwork> transit` and
       `std::unique_ptr<VillagerSim> villagers` (overworld only). Build them from
       `ds.world.getGenerator()` and recreate them on world reset or seed change.
     - Add a day counter `dayCount`: increment it when `timeOfDay` wraps, near
       `timeOfDay = std::fmod(...)` around line 1422. Persist it in the save (format v5:
       `WorldSaveData::dayCount`; v4 saves load with 0). Persist dead residents from
       `VillagerSim::deadResidents()` too.
     - Transit clock: `now = tickCount / 20.0`. Day start:
       `dayStart = now - timeOfDay / 24 * dayLengthMinutes * 60`.
     - In the per-dimension update after `ds.mobs.update`, call `villagers->update(...)` with the
       dimension's player feet, then send each edit through `broadcastBlockUpdate`.
     - `broadcastSnapshots`: append `villagers->snapshots()` to the mob snapshots and raise the cap
       from 64 to about 160.
     - `C2S_AttackMob`: if `id & VillagerSim::ID_FLAG`, call
       `villagers->hit(id, p.feet, dmg, dayCount)`.
     - `worldTimePacket`: also send `tickCount` as `writeU64`, plus `dayCount`.
   - **Client (`src/net/game_client.*`).** Read `tickCount` from `S2C_WorldTime` and extrapolate
     `transitSeconds` in `poll(dt)`; expose `transitSeconds()` and `dayCount()`. Mob interpolation
     must carry `variant` and `pose`. It copies `target` first, so it already does.
   - **Rendering (`src/gameplay/entity_renderer.*`).** Add a villager model: white meshes tinted
     per part with `villagerColours(variant)`. Parts: body (shirt), legs (trousers), arms (shirt),
     head (skin; dark eyes survive the tint), hair, and an optional hat.
     - **Poses.** Sit: legs rotated forward about 1.45 rad, root lowered about 0.13. Lie: root
       rotated +90° about X (face up, head towards −forward), lifted 0.56, feet moved 0.4 forward.
     - **Ray tracing.** Use an `EntityInstance` with the player rest pose (`plRestPose`).
   - **Test.** A `tests/` case: a `GameServer` with a player standing in a village at 11:00 gets
     villager snapshots. Then run the game at a village (`WorldPreview` prints poses) and in the
     city near (27663, 3378) for seed 1337.

2. **Phase 5: barter trading.**
   - **Trade tables.** New `src/game/trade_registry.*`: offers per `ShopKind`
     (`settlement.hpp`; villages: bakery, general store and smithy map onto
     Bakery / GeneralStore / Toolsmith). Each offer is "give A (+B) → get C" over existing
     `ItemId`s. Each shop gets a deterministic 4–8 offers from (settlement seed, building), with a
     daily stock that restocks each morning.
   - **Protocol.** `C2S_InteractMob(id)`, `S2C_TradeOffers`, `C2S_Trade(offer)`, and
     `OpenContainerKind::Trade`.
   - **Server.** Use `VillagerSim::info(id)`: require `atCounter`, the shop kind, and the player
     within 4 blocks. Apply the trade atomically to the `Inventory`. Keep stock per (settlement
     seed, building) and persist it in the save.
   - **UI.** A trade window in `src/ui/game_hud.cpp` like the furnace/chest windows: offer list,
     cost → result, out of stock greyed out.
   - **Client.** Right-clicking a villager under the crosshair (`EntityRenderer::raycastMobs`)
     sends `C2S_InteractMob`. Hook it next to `PlayerController::takeAttack` /
     `rightClickRequest`.
   - **Tests.** Trade success and failure, restock, and the multiplayer test pattern in
     `tests/test_networking.cpp`.

3. **Phase 6: rideable vehicles.**
   - **Rendering.** The client owns a `TransitNetwork` built from `LveWorld::getGenerator()`. Each
     frame, take `vehiclesNear(player, 400, client.transitSeconds())` and render box models with
     interiors:
     - subway cars: 3 × 9 long, 3 wide
     - trains: 4 × 12
     - planes: about 22 long with wings
     Use `VehiclePose::carPosition`. Positions are upward heights, so convert to chunk-local y.
     Add RT instances and motion vectors.
   - **Riding.**
     - **Board.** `C2S_VehicleBoard(routeKey, vehicle, car)` when the player right-clicks a
       stopped vehicle (`pose.stop >= 0`) within reach. The server keeps
       `PlayerSession::riding {routeKey, vehicle, car, seatOffset}`.
     - **Ride.** Each tick the server sets `p.feet` from the timetable and the client places the
       camera locally (`PlayerController` gets a riding mode that ignores movement input).
     - **Leave.** Sneak (Left Shift) sends `C2S_VehicleLeave`. It's only allowed while the vehicle
       dwells at a stop; the server teleports the player onto the platform beside the car.
     - **Planes.** Leaving is only possible at gates.
     - **State.** Sent with `S2C_RiderState`. Follow the boat pattern (`BoatSim`,
       `C2S_BoatInteract`).
   - **Villagers.** Riders already sit inside trains (population ride segments). VillagerSim
     materialises them when the train is near a player.
   - **Tests.** Board → ride → leave in a headless `GameServer` test; client and server poses
     agree.

4. **Polish and docs.**
   - Update `AGENTS.md`: Mobs → Villagers, transit, trading, riding.
   - Add an F1 debug button "Find nearest village / city" (spiral over
     `settlements().citySite` / `villageInRegion`) next to "Find biome" in `src/ui/lve_debug_ui.cpp`.
   - Possibly: stop Ballefars spawning in subway tunnels (they count as underground).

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
    mean working from home.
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
