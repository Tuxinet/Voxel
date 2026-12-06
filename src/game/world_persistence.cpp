#include "world_persistence.hpp"

// std
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace lve {

namespace {

constexpr char MAGIC[4] = {'V', 'X', 'W', '1'};
constexpr uint32_t FORMAT_VERSION = 5; // 4: 16-bit block states, 5: dayCount + dead residents

template <typename T>
void writePod(std::ostream &os, const T &v) {
  os.write(reinterpret_cast<const char *>(&v), sizeof(T));
}

template <typename T>
bool readPod(std::istream &is, T &v) {
  return static_cast<bool>(is.read(reinterpret_cast<char *>(&v), sizeof(T)));
}

void writeString(std::ostream &os, const std::string &s) {
  const uint32_t len = static_cast<uint32_t>(s.size());
  writePod(os, len);
  if (len > 0)
    os.write(s.data(), len);
}

bool readString(std::istream &is, std::string &s) {
  uint32_t len = 0;
  if (!readPod(is, len) || len > 4096)
    return false;
  s.resize(len);
  if (len > 0 && !is.read(s.data(), len))
    return false;
  return true;
}

void writeStack(std::ostream &os, const ItemStack &s) {
  const uint16_t id = static_cast<uint16_t>(s.id);
  writePod(os, id);
  writePod(os, s.count);
  writePod(os, s.durability);
}

bool readStack(std::istream &is, ItemStack &s) {
  uint16_t id = 0;
  if (!readPod(is, id) || !readPod(is, s.count) || !readPod(is, s.durability))
    return false;
  if (id >= static_cast<uint16_t>(ItemId::ITEM_COUNT)) {
    s.clear();
    return true;
  }
  s.id = static_cast<ItemId>(id);
  if (s.count == 0)
    s.clear();
  return true;
}

} // namespace

std::string defaultWorldDirectory() {
  if (const char *env = std::getenv("VOXEL_WORLD_DIR"); env && *env)
    return env;
  if (const char *xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg)
    return std::string(xdg) + "/voxel/worlds/default";
  if (const char *home = std::getenv("HOME"); home && *home)
    return std::string(home) + "/.local/share/voxel/worlds/default";
  return "voxel_world";
}

bool saveWorldToDirectory(const std::string &worldDir, const WorldSaveData &data) {
  std::error_code ec;
  std::filesystem::create_directories(worldDir, ec);
  if (ec)
    return false;

  const std::filesystem::path finalPath = std::filesystem::path(worldDir) / "world.vxw";
  const std::filesystem::path tmpPath = std::filesystem::path(worldDir) / "world.vxw.tmp";

  std::ofstream os(tmpPath, std::ios::binary | std::ios::trunc);
  if (!os)
    return false;

  os.write(MAGIC, 4);
  writePod(os, FORMAT_VERSION);
  writePod(os, data.seed);
  writePod(os, data.timeOfDay);
  writePod(os, data.tickCount);

  // Block edits.
  const uint32_t editCount = static_cast<uint32_t>(data.edits.size());
  writePod(os, editCount);
  for (const auto &[pos, state] : data.edits) {
    writePod(os, pos.x);
    writePod(os, pos.y);
    writePod(os, pos.z);
    const uint16_t b = static_cast<uint16_t>(state);
    writePod(os, b);
  }

  // Block entities.
  const uint32_t beCount = static_cast<uint32_t>(data.blockEntities.size());
  writePod(os, beCount);
  for (const auto &[pos, ent] : data.blockEntities.all()) {
    writePod(os, pos.x);
    writePod(os, pos.y);
    writePod(os, pos.z);
    const uint8_t kind = static_cast<uint8_t>(ent.kind);
    writePod(os, kind);
    if (ent.kind == BlockEntity::Kind::Furnace) {
      writeStack(os, ent.furnace.input);
      writeStack(os, ent.furnace.fuel);
      writeStack(os, ent.furnace.output);
      writePod(os, ent.furnace.burnTime);
      writePod(os, ent.furnace.burnDuration);
      writePod(os, ent.furnace.cookTime);
      writePod(os, ent.furnace.cookDuration);
    } else {
      for (const auto &s : ent.chest.slots)
        writeStack(os, s);
    }
  }

  // Dropped items.
  const uint32_t dropCount = static_cast<uint32_t>(data.droppedItems.size());
  writePod(os, dropCount);
  for (const auto &d : data.droppedItems) {
    writeStack(os, d.stack);
    writePod(os, d.pos.x);
    writePod(os, d.pos.y);
    writePod(os, d.pos.z);
    writePod(os, d.age);
  }

  // Players.
  const uint32_t playerCount = static_cast<uint32_t>(data.players.size());
  writePod(os, playerCount);
  for (const auto &[name, rec] : data.players) {
    writeString(os, name);
    writePod(os, rec.feet.x);
    writePod(os, rec.feet.y);
    writePod(os, rec.feet.z);
    writePod(os, rec.rotation.x);
    writePod(os, rec.rotation.y);
    writePod(os, rec.rotation.z);
    const uint8_t creative = rec.creative ? 1 : 0;
    writePod(os, creative);
    writePod(os, rec.vitals.health);
    writePod(os, rec.vitals.hunger);
    writePod(os, rec.vitals.saturation);
    writePod(os, rec.vitals.exhaustion);
    writePod(os, rec.vitals.breath);
    const uint8_t dead = rec.vitals.dead ? 1 : 0;
    writePod(os, dead);
    writePod(os, rec.inventory.selectedHotbar);
    for (const auto &s : rec.inventory.main)
      writeStack(os, s);
    for (const auto &s : rec.inventory.armor)
      writeStack(os, s);
  }

  // Boats (v2).
  const uint32_t boatCount = static_cast<uint32_t>(data.boats.size());
  writePod(os, boatCount);
  for (const auto &b : data.boats) {
    writePod(os, b.pos.x);
    writePod(os, b.pos.y);
    writePod(os, b.pos.z);
    writePod(os, b.yaw);
  }

  // v3: per-player dimension + Ballefars Garasje dimension state.
  const uint32_t playerDimCount = static_cast<uint32_t>(data.players.size());
  writePod(os, playerDimCount);
  for (const auto &[name, rec] : data.players) {
    writeString(os, name);
    const uint8_t d = static_cast<uint8_t>(rec.dimension);
    writePod(os, d);
  }
  {
    const uint32_t gEdits = static_cast<uint32_t>(data.garage.edits.size());
    writePod(os, gEdits);
    for (const auto &[pos, state] : data.garage.edits) {
      writePod(os, pos.x);
      writePod(os, pos.y);
      writePod(os, pos.z);
      const uint16_t b = static_cast<uint16_t>(state);
      writePod(os, b);
    }
    const uint32_t gBe = static_cast<uint32_t>(data.garage.blockEntities.size());
    writePod(os, gBe);
    for (const auto &[pos, ent] : data.garage.blockEntities.all()) {
      writePod(os, pos.x);
      writePod(os, pos.y);
      writePod(os, pos.z);
      const uint8_t kind = static_cast<uint8_t>(ent.kind);
      writePod(os, kind);
      if (ent.kind == BlockEntity::Kind::Furnace) {
        writeStack(os, ent.furnace.input);
        writeStack(os, ent.furnace.fuel);
        writeStack(os, ent.furnace.output);
        writePod(os, ent.furnace.burnTime);
        writePod(os, ent.furnace.burnDuration);
        writePod(os, ent.furnace.cookTime);
        writePod(os, ent.furnace.cookDuration);
      } else {
        for (const auto &s : ent.chest.slots)
          writeStack(os, s);
      }
    }
    const uint32_t gDrops = static_cast<uint32_t>(data.garage.droppedItems.size());
    writePod(os, gDrops);
    for (const auto &d : data.garage.droppedItems) {
      writeStack(os, d.stack);
      writePod(os, d.pos.x);
      writePod(os, d.pos.y);
      writePod(os, d.pos.z);
      writePod(os, d.age);
    }
    const uint32_t gBoats = static_cast<uint32_t>(data.garage.boats.size());
    writePod(os, gBoats);
    for (const auto &b : data.garage.boats) {
      writePod(os, b.pos.x);
      writePod(os, b.pos.y);
      writePod(os, b.pos.z);
      writePod(os, b.yaw);
    }
  }

  // v5: dayCount + dead villagers + shop stock.
  writePod(os, data.dayCount);
  const uint32_t deadCount = static_cast<uint32_t>(data.deadResidents.size());
  writePod(os, deadCount);
  for (const auto &[key, deathDay] : data.deadResidents) {
    writePod(os, key);
    writePod(os, deathDay);
  }
  const uint32_t shopCount = static_cast<uint32_t>(data.shopStock.size());
  writePod(os, shopCount);
  for (const auto &[key, rec] : data.shopStock) {
    writePod(os, key);
    writePod(os, rec.lastRestockDay);
    const uint16_t offerCount = static_cast<uint16_t>(std::min<size_t>(rec.used.size(), 64));
    writePod(os, offerCount);
    for (uint16_t i = 0; i < offerCount; i++)
      writePod(os, rec.used[i]);
  }

  os.flush();
  if (!os.good())
    return false;
  os.close();

  std::filesystem::rename(tmpPath, finalPath, ec);
  return !ec;
}

bool loadWorldFromDirectory(const std::string &worldDir, WorldSaveData &out) {
  const std::filesystem::path path = std::filesystem::path(worldDir) / "world.vxw";
  std::ifstream is(path, std::ios::binary);
  if (!is)
    return false;

  char magic[4]{};
  if (!is.read(magic, 4) || std::memcmp(magic, MAGIC, 4) != 0)
    return false;

  uint32_t version = 0;
  if (!readPod(is, version) || version < 1 || version > FORMAT_VERSION)
    return false;

  // Block states: 1 byte before format 4, 2 bytes since.
  auto readState = [&](uint16_t &state) {
    if (version >= 4)
      return static_cast<bool>(readPod(is, state));
    uint8_t narrow = 0;
    if (!readPod(is, narrow))
      return false;
    state = narrow;
    return true;
  };

  out = WorldSaveData{};
  if (!readPod(is, out.seed) || !readPod(is, out.timeOfDay) || !readPod(is, out.tickCount))
    return false;

  uint32_t editCount = 0;
  if (!readPod(is, editCount) || editCount > 10'000'000u)
    return false;
  out.edits.reserve(editCount);
  for (uint32_t i = 0; i < editCount; i++) {
    glm::ivec3 pos{};
    uint16_t b = 0;
    if (!readPod(is, pos.x) || !readPod(is, pos.y) || !readPod(is, pos.z) || !readState(b))
      return false;
    if (b < static_cast<uint16_t>(BlockState::BLOCK_STATE_COUNT))
      out.edits.emplace_back(pos, static_cast<BlockState>(b));
  }

  uint32_t beCount = 0;
  if (!readPod(is, beCount) || beCount > 1'000'000u)
    return false;
  for (uint32_t i = 0; i < beCount; i++) {
    glm::ivec3 pos{};
    uint8_t kind = 0;
    if (!readPod(is, pos.x) || !readPod(is, pos.y) || !readPod(is, pos.z) || !readPod(is, kind))
      return false;
    auto &ent = out.blockEntities.getOrCreate(pos, static_cast<BlockEntity::Kind>(kind));
    if (ent.kind == BlockEntity::Kind::Furnace) {
      if (!readStack(is, ent.furnace.input) || !readStack(is, ent.furnace.fuel) || !readStack(is, ent.furnace.output) ||
          !readPod(is, ent.furnace.burnTime) || !readPod(is, ent.furnace.burnDuration) ||
          !readPod(is, ent.furnace.cookTime) || !readPod(is, ent.furnace.cookDuration))
        return false;
    } else {
      for (auto &s : ent.chest.slots) {
        if (!readStack(is, s))
          return false;
      }
    }
  }

  uint32_t dropCount = 0;
  if (!readPod(is, dropCount) || dropCount > 100'000u)
    return false;
  out.droppedItems.reserve(dropCount);
  for (uint32_t i = 0; i < dropCount; i++) {
    DroppedItem d{};
    if (!readStack(is, d.stack) || !readPod(is, d.pos.x) || !readPod(is, d.pos.y) || !readPod(is, d.pos.z) ||
        !readPod(is, d.age))
      return false;
    if (!d.stack.empty())
      out.droppedItems.push_back(d);
  }

  uint32_t playerCount = 0;
  if (!readPod(is, playerCount) || playerCount > 100'000u)
    return false;
  for (uint32_t i = 0; i < playerCount; i++) {
    std::string name;
    SavedPlayerRecord rec{};
    uint8_t creative = 0, dead = 0;
    if (!readString(is, name) || !readPod(is, rec.feet.x) || !readPod(is, rec.feet.y) || !readPod(is, rec.feet.z) ||
        !readPod(is, rec.rotation.x) || !readPod(is, rec.rotation.y) || !readPod(is, rec.rotation.z) ||
        !readPod(is, creative) || !readPod(is, rec.vitals.health) || !readPod(is, rec.vitals.hunger) ||
        !readPod(is, rec.vitals.saturation) || !readPod(is, rec.vitals.exhaustion) || !readPod(is, rec.vitals.breath) ||
        !readPod(is, dead) || !readPod(is, rec.inventory.selectedHotbar))
      return false;
    rec.creative = creative != 0;
    rec.vitals.dead = dead != 0;
    for (auto &s : rec.inventory.main) {
      if (!readStack(is, s))
        return false;
    }
    for (auto &s : rec.inventory.armor) {
      if (!readStack(is, s))
        return false;
    }
    out.players[name] = std::move(rec);
  }

  if (version >= 2) {
    uint32_t boatCount = 0;
    if (!readPod(is, boatCount) || boatCount > 10'000u)
      return false;
    out.boats.reserve(boatCount);
    for (uint32_t i = 0; i < boatCount; i++) {
      BoatSnapshot b{};
      if (!readPod(is, b.pos.x) || !readPod(is, b.pos.y) || !readPod(is, b.pos.z) || !readPod(is, b.yaw))
        return false;
      out.boats.push_back(b);
    }
  }

  if (version >= 3) {
    uint32_t playerDimCount = 0;
    if (!readPod(is, playerDimCount) || playerDimCount > 100'000u)
      return false;
    for (uint32_t i = 0; i < playerDimCount; i++) {
      std::string name;
      uint8_t d = 0;
      if (!readString(is, name) || !readPod(is, d))
        return false;
      if (auto it = out.players.find(name); it != out.players.end() && d < static_cast<uint8_t>(Dimension::Count))
        it->second.dimension = static_cast<Dimension>(d);
    }

    uint32_t gEdits = 0;
    if (!readPod(is, gEdits) || gEdits > 10'000'000u)
      return false;
    out.garage.edits.reserve(gEdits);
    for (uint32_t i = 0; i < gEdits; i++) {
      glm::ivec3 pos{};
      uint16_t b = 0;
      if (!readPod(is, pos.x) || !readPod(is, pos.y) || !readPod(is, pos.z) || !readState(b))
        return false;
      if (b < static_cast<uint16_t>(BlockState::BLOCK_STATE_COUNT))
        out.garage.edits.emplace_back(pos, static_cast<BlockState>(b));
    }

    uint32_t gBe = 0;
    if (!readPod(is, gBe) || gBe > 1'000'000u)
      return false;
    for (uint32_t i = 0; i < gBe; i++) {
      glm::ivec3 pos{};
      uint8_t kind = 0;
      if (!readPod(is, pos.x) || !readPod(is, pos.y) || !readPod(is, pos.z) || !readPod(is, kind))
        return false;
      auto &ent = out.garage.blockEntities.getOrCreate(pos, static_cast<BlockEntity::Kind>(kind));
      if (ent.kind == BlockEntity::Kind::Furnace) {
        if (!readStack(is, ent.furnace.input) || !readStack(is, ent.furnace.fuel) ||
            !readStack(is, ent.furnace.output) || !readPod(is, ent.furnace.burnTime) ||
            !readPod(is, ent.furnace.burnDuration) || !readPod(is, ent.furnace.cookTime) ||
            !readPod(is, ent.furnace.cookDuration))
          return false;
      } else {
        for (auto &s : ent.chest.slots) {
          if (!readStack(is, s))
            return false;
        }
      }
    }

    uint32_t gDrops = 0;
    if (!readPod(is, gDrops) || gDrops > 100'000u)
      return false;
    out.garage.droppedItems.reserve(gDrops);
    for (uint32_t i = 0; i < gDrops; i++) {
      DroppedItem d{};
      if (!readStack(is, d.stack) || !readPod(is, d.pos.x) || !readPod(is, d.pos.y) || !readPod(is, d.pos.z) ||
          !readPod(is, d.age))
        return false;
      if (!d.stack.empty())
        out.garage.droppedItems.push_back(d);
    }

    uint32_t gBoats = 0;
    if (!readPod(is, gBoats) || gBoats > 10'000u)
      return false;
    out.garage.boats.reserve(gBoats);
    for (uint32_t i = 0; i < gBoats; i++) {
      BoatSnapshot b{};
      if (!readPod(is, b.pos.x) || !readPod(is, b.pos.y) || !readPod(is, b.pos.z) || !readPod(is, b.yaw))
        return false;
      out.garage.boats.push_back(b);
    }
  }

  if (version >= 5) {
    if (!readPod(is, out.dayCount))
      return false;
    uint32_t deadCount = 0;
    if (!readPod(is, deadCount) || deadCount > 1'000'000u)
      return false;
    for (uint32_t i = 0; i < deadCount; i++) {
      uint32_t key = 0;
      int64_t deathDay = 0;
      if (!readPod(is, key) || !readPod(is, deathDay))
        return false;
      out.deadResidents[key] = deathDay;
    }
    uint32_t shopCount = 0;
    if (!readPod(is, shopCount) || shopCount > 1'000'000u)
      return false;
    for (uint32_t i = 0; i < shopCount; i++) {
      uint64_t key = 0;
      ShopStockRecord rec{};
      uint16_t offerCount = 0;
      if (!readPod(is, key) || !readPod(is, rec.lastRestockDay) || !readPod(is, offerCount) || offerCount > 64)
        return false;
      rec.used.resize(offerCount, 0);
      for (uint16_t j = 0; j < offerCount; j++) {
        if (!readPod(is, rec.used[j]))
          return false;
      }
      out.shopStock[key] = std::move(rec);
    }
  }

  return true;
}

} // namespace lve
