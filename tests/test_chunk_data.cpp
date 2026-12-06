#include <catch2/catch_test_macros.hpp>

#include "world/chunk_data.hpp"

using namespace lve;

TEST_CASE("ChunkData palette round-trips blocks, including chunks with more than 256 states", "[world]") {
  // Few kinds: palette path.
  std::vector<BlockState> blocks(ChunkData::BLOCK_COUNT, BlockState::AIR);
  for (size_t i = 0; i < blocks.size(); i += 7)
    blocks[i] = (i % 3) ? BlockState::STONE : BlockState::GRASS;
  blocks.back() = static_cast<BlockState>(BLOCK_STATE_COUNT - 1); // highest id
  ChunkData data;
  data.assign(blocks);
  REQUIRE(data.decoded() == blocks);

  // Every state plus synthetic ids beyond 255 (as 16-bit values): the full-array fallback.
  std::vector<BlockState> many(ChunkData::BLOCK_COUNT, BlockState::AIR);
  for (size_t i = 0; i < 400; i++)
    many[i * 13] = static_cast<BlockState>(i % BLOCK_STATE_COUNT == 0 ? i : i % BLOCK_STATE_COUNT);
  for (size_t i = 0; i < 300; i++)
    many[i * 17 + 5] = static_cast<BlockState>(300 + i); // > 256 distinct values in total
  ChunkData wide;
  wide.assign(many);
  REQUIRE(wide.decoded() == many);

  // get() uses world x/z and chunk-local y.
  data.chunkX = 2;
  data.chunkZ = -3;
  const int x = data.originX() + 5, z = data.originZ() + 9, y = 77;
  REQUIRE(data.get(x, y, z) == blocks[ChunkData::index(5, y, 9)]);
  REQUIRE(data.get(x, -1, z) == BlockState::AIR);
  REQUIRE(data.get(x, ChunkData::SIZE_Y, z) == BlockState::STONE);
}
