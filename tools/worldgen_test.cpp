// WorldGenTest: determinism and chunk-border consistency of the world generator.
//
//   ./WorldGenTest [seed=1337]
//
// For a grid of chunks: generating twice must give identical blocks, and every column two
// neighbouring chunks both contain (the one-block border) must be identical in both, so
// terrain and features line up across chunk edges. Exits non-zero on failure.

#include "world/world_generator.hpp"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <optional>
using namespace lve;
int main(int argc, char **argv) {
  const WorldGenerator g(argc > 1 ? std::atoi(argv[1]) : 1337);
  long mismatches = 0, compared = 0, featureBlocks = 0; int pairs = 0;
  double ms = 0; int gens = 0;
  for (int cx = -40; cx <= 40; cx += 8) for (int cz = -40; cz <= 40; cz += 8) {
    auto t0 = std::chrono::steady_clock::now();
    auto a = g.generate(cx, cz);
    ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); gens++;
    auto a2 = g.generate(cx, cz);
    if (a->decoded() != a2->decoded()) { std::printf("NONDETERMINISTIC chunk %d,%d\n", cx, cz); return 1; }
    // neighbours in +x and +z: compare every column both chunks have (their overlap incl. padding)
    for (auto [dx, dz] : {std::pair{1, 0}, std::pair{0, 1}, std::pair{1, 1}}) {
      auto b = g.generate(cx + dx, cz + dz); pairs++;
      for (int x = a->originX(); x < a->originX() + ChunkData::SIZE_X; x++)
        for (int z = a->originZ(); z < a->originZ() + ChunkData::SIZE_Z; z++) {
          if (!b->contains(x, z)) continue;
          for (int y = 0; y < CHUNK_SIZE_Y; y++) {
            compared++;
            if (a->get(x, y, z) != b->get(x, y, z) && mismatches++ < 5)
              std::printf("mismatch at %d,%d,%d: %d vs %d\n", x, y, z, static_cast<int>(a->get(x, y, z)),
                          static_cast<int>(b->get(x, y, z)));
            { auto s = a->get(x, y, z); if (s == BlockState::LOG || s == BlockState::BIRCH_LOG || s == BlockState::LEAVES || s == BlockState::AUTUMN_LEAVES || s == BlockState::MUSHROOM_CAP_RED || s == BlockState::MUSHROOM_CAP_TAN || s == BlockState::CACTUS) featureBlocks++; }
          }
        }
    }
  }
  std::printf("%d chunk pairs, %ld overlapping blocks compared, %ld mismatches; generate avg %.2f ms (1 thread)\n",
              pairs, compared, mismatches, ms / gens);
  std::printf("feature blocks in compared overlap: %ld\n", featureBlocks);
  if (mismatches)
    return 1;

  // Settlements: every chunk pair across the nearest village (buildings and streets cross chunk
  // borders all the time, and the layout must be stamped identically on both sides).
  {
    std::vector<std::shared_ptr<const Settlement>> villages;
    g.settlements().overlapping({-3000, -3000, 3000, 3000}, villages);
    std::shared_ptr<const Settlement> nearest;
    for (const auto &v : villages)
      if (!nearest || glm::length(glm::vec2(v->centre)) < glm::length(glm::vec2(nearest->centre)))
        nearest = v;
    if (!nearest) {
      std::printf("no village within 3000 blocks to test\n");
    } else {
      long vMismatches = 0, vCompared = 0, built = 0;
      int vPairs = 0;
      const int cx0 = static_cast<int>(std::floor(nearest->bounds.x0 / 32.0)), cx1 = static_cast<int>(std::floor(nearest->bounds.x1 / 32.0));
      const int cz0 = static_cast<int>(std::floor(nearest->bounds.z0 / 32.0)), cz1 = static_cast<int>(std::floor(nearest->bounds.z1 / 32.0));
      for (int cx = cx0; cx <= cx1; cx++)
        for (int cz = cz0; cz <= cz1; cz++) {
          auto a = g.generate(cx, cz);
          for (auto [dx, dz] : {std::pair{1, 0}, std::pair{0, 1}, std::pair{1, 1}}) {
            auto b = g.generate(cx + dx, cz + dz);
            vPairs++;
            for (int x = a->originX(); x < a->originX() + ChunkData::SIZE_X; x++)
              for (int z = a->originZ(); z < a->originZ() + ChunkData::SIZE_Z; z++) {
                if (!b->contains(x, z))
                  continue;
                for (int y = 0; y < CHUNK_SIZE_Y; y++) {
                  vCompared++;
                  const BlockState s = a->get(x, y, z);
                  if (isFurniture(s) || isDoor(s) || s == BlockState::ROOF_TILES_RED || s == BlockState::ROOF_TILES_GREY)
                    built++;
                  if (s != b->get(x, y, z) && vMismatches++ < 5)
                    std::printf("village mismatch at %d,%d,%d: %d vs %d\n", x, y, z, static_cast<int>(s),
                                static_cast<int>(b->get(x, y, z)));
                }
              }
          }
        }
      std::printf("village at %d,%d (%zu buildings): %d chunk pairs, %ld blocks compared, %ld mismatches "
                  "(roof/door/furniture blocks in overlaps: %ld)\n",
                  nearest->centre.x, nearest->centre.y, nearest->buildings.size(), vPairs, vCompared, vMismatches, built);
      if (vMismatches)
        return 1;
    }
  }

  // Cities: chunk pairs at the centre (plaza, towers, both subway lines), a subway station with
  // stairs, the intercity station / track start, and the airport terminal.
  {
    std::shared_ptr<const Settlement> city;
    for (int rx = -2; rx <= 2 && !city; rx++)
      for (int rz = -2; rz <= 2 && !city; rz++)
        city = g.settlements().cityInRegion(rx, rz);
    if (!city) {
      std::printf("no city within 2 regions to test\n");
    } else {
      std::vector<glm::ivec2> spots = {city->centre, city->centre + glm::ivec2{256 + 25, 0}};
      for (const auto &t : city->terminals)
        spots.push_back(t.trackStart);
      for (const Building &b : city->buildings)
        if (b.type == BuildingType::Terminal)
          spots.push_back({b.plot.x0, b.plot.z0});
      long cMismatches = 0, cCompared = 0;
      int cPairs = 0;
      for (const glm::ivec2 spot : spots) {
        const int scx = static_cast<int>(std::floor(spot.x / 32.0)), scz = static_cast<int>(std::floor(spot.y / 32.0));
        for (int cx = scx - 2; cx <= scx + 1; cx++)
          for (int cz = scz - 2; cz <= scz + 1; cz++) {
            auto a = g.generate(cx, cz);
            for (auto [dx, dz] : {std::pair{1, 0}, std::pair{0, 1}, std::pair{1, 1}}) {
              auto b = g.generate(cx + dx, cz + dz);
              cPairs++;
              for (int x = a->originX(); x < a->originX() + ChunkData::SIZE_X; x++)
                for (int z = a->originZ(); z < a->originZ() + ChunkData::SIZE_Z; z++) {
                  if (!b->contains(x, z))
                    continue;
                  for (int y = 0; y < CHUNK_SIZE_Y; y++) {
                    cCompared++;
                    if (a->get(x, y, z) != b->get(x, y, z) && cMismatches++ < 5)
                      std::printf("city mismatch at %d,%d,%d: %d vs %d\n", x, y, z, static_cast<int>(a->get(x, y, z)),
                                  static_cast<int>(b->get(x, y, z)));
                  }
                }
            }
          }
      }
      std::printf("city at %d,%d (%zu buildings): %d chunk pairs, %ld blocks compared, %ld mismatches\n",
                  city->centre.x, city->centre.y, city->buildings.size(), cPairs, cCompared, cMismatches);
      if (cMismatches)
        return 1;
    }
  }

  // Trollgeir's caves: how many mountain regions got one, and every chunk pair across the nearest
  // cave (room, tunnel and ramp cross chunk borders).
  {
    const auto t0 = std::chrono::steady_clock::now();
    int caves = 0, mountainRegions = 0;
    std::optional<TrollCave> nearest;
    constexpr int RADIUS = 12; // regions
    for (int rx = -RADIUS; rx < RADIUS; rx++)
      for (int rz = -RADIUS; rz < RADIUS; rz++) {
        const int mx = rx * TrollCave::REGION + TrollCave::REGION / 2, mz = rz * TrollCave::REGION + TrollCave::REGION / 2;
        if (g.describeColumn(mx, mz).biome == Biome::Mountains)
          mountainRegions++;
        if (auto c = g.trollCaveInRegion(rx, rz)) {
          caves++;
          if (!nearest || glm::length(glm::vec2(c->centre)) < glm::length(glm::vec2(nearest->centre)))
            nearest = c;
        }
      }
    std::printf("troll caves: %d in %d regions (%d with mountains in the middle), planned in %.0f ms\n", caves,
                4 * RADIUS * RADIUS, mountainRegions,
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    if (nearest) {
      const TrollCave &c = *nearest;
      const glm::ivec2 mouth = c.cell(c.mouth + 8, 0);
      std::printf("nearest troll cave: room %d,%d floor %d, tunnel dir %d,%d, mouth at %d (outside %d,%d), troll %.1f "
                  "blocks\n",
                  c.centre.x, c.centre.y, c.floor, c.dir.x, c.dir.y, c.mouth, mouth.x, mouth.y, c.trollHeight);
      const int far = TrollCave::ROOM_RU + c.mouth + c.ramp + 1;
      long tMismatches = 0, tCompared = 0, furnished = 0;
      int tPairs = 0;
      for (int cx = static_cast<int>(std::floor((c.centre.x - far) / 32.0)); cx <= static_cast<int>(std::floor((c.centre.x + far) / 32.0)); cx++)
        for (int cz = static_cast<int>(std::floor((c.centre.y - far) / 32.0)); cz <= static_cast<int>(std::floor((c.centre.y + far) / 32.0)); cz++) {
          auto a = g.generate(cx, cz);
          for (auto [dx, dz] : {std::pair{1, 0}, std::pair{0, 1}, std::pair{1, 1}}) {
            auto b = g.generate(cx + dx, cz + dz);
            tPairs++;
            for (int x = a->originX(); x < a->originX() + ChunkData::SIZE_X; x++)
              for (int z = a->originZ(); z < a->originZ() + ChunkData::SIZE_Z; z++) {
                if (!b->contains(x, z))
                  continue;
                for (int y = 0; y < CHUNK_SIZE_Y; y++) {
                  tCompared++;
                  const BlockState s = a->get(x, y, z);
                  if (s == BlockState::HAY_BALE || s == BlockState::CAMPFIRE || isFurniture(s))
                    furnished++;
                  if (s != b->get(x, y, z) && tMismatches++ < 5)
                    std::printf("troll cave mismatch at %d,%d,%d: %d vs %d\n", x, y, z, static_cast<int>(s),
                                static_cast<int>(b->get(x, y, z)));
                }
              }
          }
        }
      std::printf("troll cave: %d chunk pairs, %ld blocks compared, %ld mismatches (%ld furnishing blocks in overlaps)\n",
                  tPairs, tCompared, tMismatches, furnished);
      if (tMismatches)
        return 1;
    } else {
      std::printf("no troll cave within %d regions to test\n", RADIUS);
    }
  }

  // Also verify Ballefars Garasje dimension determinism & chunk-border consistency.
  const WorldGenerator gg(argc > 1 ? std::atoi(argv[1]) : 1337, Dimension::BallefarGarage);
  long gMismatches = 0, gCompared = 0, garageLights = 0, garageBoxes = 0;
  int gPairs = 0;
  for (int cx = -6; cx <= 6; cx += 2) for (int cz = -6; cz <= 6; cz += 2) {
    auto a = gg.generate(cx, cz);
    auto a2 = gg.generate(cx, cz);
    if (a->decoded() != a2->decoded()) { std::printf("NONDETERMINISTIC garage chunk %d,%d\n", cx, cz); return 1; }
    for (const BlockState s : a->decoded()) {
      if (s == BlockState::FLUORESCENT_LIGHT) garageLights++;
      if (s == BlockState::CARDBOARD_BOX) garageBoxes++;
    }
    for (auto [dx, dz] : {std::pair{1, 0}, std::pair{0, 1}, std::pair{1, 1}}) {
      auto b = gg.generate(cx + dx, cz + dz); gPairs++;
      for (int x = a->originX(); x < a->originX() + ChunkData::SIZE_X; x++)
        for (int z = a->originZ(); z < a->originZ() + ChunkData::SIZE_Z; z++) {
          if (!b->contains(x, z)) continue;
          for (int y = 0; y < CHUNK_SIZE_Y; y++) {
            gCompared++;
            const auto s = a->get(x, y, z);
            if (s != b->get(x, y, z) && gMismatches++ < 5)
              std::printf("garage mismatch at %d,%d,%d: %d vs %d\n", x, y, z, static_cast<int>(s),
                          static_cast<int>(b->get(x, y, z)));
          }
        }
    }
  }
  std::printf("Ballefars Garasje: %d chunk pairs, %ld blocks compared, %ld mismatches (lights=%ld, boxes=%ld)\n",
              gPairs, gCompared, gMismatches, garageLights, garageBoxes);
  return (gMismatches || garageLights == 0 || garageBoxes == 0) ? 1 : 0;
}
