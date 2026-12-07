#include "server_world.hpp"

// std
#include <algorithm>
#include <cmath>

namespace lve {

ServerWorld::ServerWorld(int seed, size_t maxCachedChunks, Dimension dimension)
    : maxChunks{std::max<size_t>(maxCachedChunks, 16)},
      generator{std::make_shared<WorldGenerator>(seed, dimension)} {}

int32_t ServerWorld::chunkCoordX(int32_t x) {
  return static_cast<int32_t>(std::floor(static_cast<double>(x) / CHUNK_SIZE_X));
}

int32_t ServerWorld::chunkCoordZ(int32_t z) {
  return static_cast<int32_t>(std::floor(static_cast<double>(z) / CHUNK_SIZE_Z));
}

const ChunkData &ServerWorld::getOrGenerateChunk(int32_t cx, int32_t cz) {
  const ChunkKey key{cx, cz};
  if (auto it = cacheMap.find(key); it != cacheMap.end()) {
    lruList.splice(lruList.begin(), lruList, it->second);
    return *it->second->data;
  }

  auto data = generator->generate(cx, cz);
  lruList.push_front(CacheEntry{key, std::move(data)});
  cacheMap[key] = lruList.begin();

  while (cacheMap.size() > maxChunks) {
    const ChunkKey evicted = lruList.back().key;
    cacheMap.erase(evicted);
    lruList.pop_back();
  }
  return *lruList.front().data;
}

BlockState ServerWorld::getBlock(int32_t x, int32_t y, int32_t z) {
  if (y < 0 || y >= CHUNK_SIZE_Y)
    return BlockState::AIR;
  if (BlockState edited; edits.get({x, y, z}, edited))
    return edited;
  return getOrGenerateChunk(chunkCoordX(x), chunkCoordZ(z)).get(x, y, z);
}

BlockState ServerWorld::blockAtPosition(glm::vec3 position) {
  return getBlock(static_cast<int32_t>(std::round(position.x)), static_cast<int32_t>(std::round(position.y)),
                  static_cast<int32_t>(std::round(position.z)));
}

void ServerWorld::setBlock(glm::ivec3 pos, BlockState state) {
  if (pos.y < 0 || pos.y >= CHUNK_SIZE_Y)
    return;
  edits.set(pos, state);
}

bool ServerWorld::breakBlock(glm::ivec3 pos, std::vector<BrokenBlock> *brokenOut,
                             std::vector<std::pair<glm::ivec3, BlockState>> *editsOut) {
  if (pos.y < 0 || pos.y >= CHUNK_SIZE_Y - 1)
    return false;
  const BlockState current = getBlock(pos.x, pos.y, pos.z);
  if (!blockProperties(current).breakable)
    return false;

  if (brokenOut)
    brokenOut->push_back({pos, current});

  // BlockPhysics handles water/lava flowing into newly opened spaces naturally.
  setBlock(pos, BlockState::AIR);
  if (editsOut)
    editsOut->emplace_back(pos, BlockState::AIR);

  // Either half of a bed takes the other with it (one bed drops).
  if (isFurniture(current) &&
      (furnitureKind(current) == Furniture::BED_FOOT || furnitureKind(current) == Furniture::BED_HEAD)) {
    static constexpr int FX[4] = {0, 0, -1, 1}, FZ[4] = {-1, 1, 0, 0}; // front of each facing
    const int facing = furnitureFacing(current);
    const bool foot = furnitureKind(current) == Furniture::BED_FOOT;
    const glm::ivec3 other = pos + glm::ivec3{FX[facing], 0, FZ[facing]} * (foot ? -1 : 1);
    const BlockState otherState = getBlock(other.x, other.y, other.z);
    if (isFurniture(otherState) && furnitureFacing(otherState) == facing &&
        furnitureKind(otherState) == (foot ? Furniture::BED_HEAD : Furniture::BED_FOOT)) {
      setBlock(other, BlockState::AIR);
      if (editsOut)
        editsOut->emplace_back(other, BlockState::AIR);
    }
  }

  // If breaking either half of a 2-block-tall door, remove the paired half too (without double-dropping).
  if (isDoor(current)) {
    const glm::ivec3 paired = pos + glm::ivec3{0, isDoorBottom(current) ? -1 : 1, 0};
    if (isDoor(getBlock(paired.x, paired.y, paired.z))) {
      setBlock(paired, BlockState::AIR);
      if (editsOut)
        editsOut->emplace_back(paired, BlockState::AIR);
    }
  }

  const glm::ivec3 above = pos + glm::ivec3{0, -1, 0};
  const BlockState aboveState = getBlock(above.x, above.y, above.z);
  if (isPlant(aboveState) || aboveState == BlockState::TORCH) {
    if (brokenOut)
      brokenOut->push_back({above, aboveState});
    setBlock(above, BlockState::AIR);
    if (editsOut)
      editsOut->emplace_back(above, BlockState::AIR);
  } else if (isDoorBottom(aboveState)) {
    // Breaking the floor block beneath a door pops the entire door (1 drop).
    if (brokenOut)
      brokenOut->push_back({above, aboveState});
    setBlock(above, BlockState::AIR);
    if (editsOut)
      editsOut->emplace_back(above, BlockState::AIR);
    const glm::ivec3 doorTopPos = above + glm::ivec3{0, -1, 0};
    if (isDoorTop(getBlock(doorTopPos.x, doorTopPos.y, doorTopPos.z))) {
      setBlock(doorTopPos, BlockState::AIR);
      if (editsOut)
        editsOut->emplace_back(doorTopPos, BlockState::AIR);
    }
  }

  // Pop any wall-mounted torch attached to this broken block.
  struct WallCheck {
    glm::ivec3 offset;
    BlockState attachedState;
  };
  static constexpr WallCheck WALL_TORCHES[] = {
      {{1, 0, 0}, BlockState::TORCH_WALL_NX},
      {{-1, 0, 0}, BlockState::TORCH_WALL_PX},
      {{0, 0, 1}, BlockState::TORCH_WALL_NZ},
      {{0, 0, -1}, BlockState::TORCH_WALL_PZ},
  };
  for (const auto &wc : WALL_TORCHES) {
    const glm::ivec3 np = pos + wc.offset;
    if (getBlock(np.x, np.y, np.z) == wc.attachedState) {
      if (brokenOut)
        brokenOut->push_back({np, wc.attachedState});
      setBlock(np, BlockState::AIR);
      if (editsOut)
        editsOut->emplace_back(np, BlockState::AIR);
    }
  }
  return true;
}

void ServerWorld::reset(int seed, Dimension dimension) {
  cacheMap.clear();
  lruList.clear();
  edits.clear();
  generator = std::make_shared<WorldGenerator>(seed, dimension);
}

glm::ivec2 ServerWorld::findSpawnColumn() const {
  if (generator->getDimension() == Dimension::BallefarGarage)
    return {10, 10}; // center of origin garage bay (0, 0)
  for (int radius = 0; radius < 4096; radius += 16) {
    for (int i = 0; i < std::max(1, radius / 2); i++) {
      const float angle = static_cast<float>(i) / std::max(1, radius / 2) * 6.2831853f;
      const int x = static_cast<int>(std::round(std::cos(angle) * radius));
      const int z = static_cast<int>(std::round(std::sin(angle) * radius));
      const ColumnInfo info = generator->describeColumn(x, z);
      const bool land = info.biome != Biome::Ocean && info.biome != Biome::DeepOcean && info.biome != Biome::River &&
                        info.biome != Biome::Beach;
      if (land && info.shape.baseHeight > SEA_LEVEL + 3 && info.shape.baseHeight < 150.f &&
          info.shape.amplitude < 12.f && info.shape.islandMask <= 0.f)
        return {x, z};
    }
  }
  return {0, 0};
}

int32_t ServerWorld::surfaceY(int32_t x, int32_t z) {
  if (generator->getDimension() == Dimension::BallefarGarage) {
    // Scan downward inside the Main Garage bay (avoiding the enclosed concrete/bedrock roof).
    for (int32_t y = GARAGE_MAIN_FLOOR_Y - 10; y < CHUNK_SIZE_Y; y++) {
      const BlockState b = getBlock(x, y, z);
      if (b != BlockState::AIR && !isPlant(b) && b != BlockState::GARAGE_PORTAL)
        return y;
    }
    return GARAGE_MAIN_FLOOR_Y;
  }
  for (int32_t y = 0; y < CHUNK_SIZE_Y; y++) {
    const BlockState b = getBlock(x, y, z);
    if (b != BlockState::AIR && !isPlant(b))
      return y;
  }
  return CHUNK_SIZE_Y - 1;
}

} // namespace lve
