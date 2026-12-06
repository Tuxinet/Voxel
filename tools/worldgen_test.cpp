// WorldGenTest: determinism and chunk-border consistency of the world generator.
//
//   ./WorldGenTest [seed=1337]
//
// For a grid of chunks: generating twice must give identical blocks, and every column two
// neighbouring chunks both contain (the one-block border) must be identical in both, so
// terrain and features line up across chunk edges. Exits non-zero on failure.

#include "world/world_generator.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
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
