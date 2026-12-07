#pragma once

#include "game/block_entity.hpp"
#include "game/boat_sim.hpp"
#include "game/dropped_items.hpp"
#include "game/inventory.hpp"
#include "game/mob_sim.hpp"
#include "game/player_vitals.hpp"
#include "game/trade_registry.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace lve {

// Compact little-endian binary writer/reader for network packets.
class ByteWriter {
public:
  std::vector<uint8_t> buf;

  void reserve(size_t n) { buf.reserve(n); }

  void writeU8(uint8_t v) { buf.push_back(v); }
  void writeBool(bool v) { buf.push_back(v ? 1u : 0u); }
  void writeU16(uint16_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
  }
  void writeU32(uint32_t v) {
    for (int i = 0; i < 4; i++)
      buf.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
  }
  void writeI32(int32_t v) { writeU32(static_cast<uint32_t>(v)); }
  void writeU64(uint64_t v) {
    for (int i = 0; i < 8; i++)
      buf.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
  }
  void writeF32(float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    writeU32(bits);
  }
  void writeVec3(glm::vec3 v) {
    writeF32(v.x);
    writeF32(v.y);
    writeF32(v.z);
  }
  void writeIVec3(glm::ivec3 v) {
    writeI32(v.x);
    writeI32(v.y);
    writeI32(v.z);
  }
  void writeString(const std::string &s) {
    const uint16_t len = static_cast<uint16_t>(std::min<size_t>(s.size(), 1024));
    writeU16(len);
    buf.insert(buf.end(), s.begin(), s.begin() + len);
  }
  void writeStack(const ItemStack &s) {
    writeU16(static_cast<uint16_t>(s.id));
    writeU16(s.count);
    writeU16(s.durability);
  }
  void writeInventory(const Inventory &inv) {
    writeU8(inv.selectedHotbar);
    writeStack(inv.cursor);
    for (const auto &s : inv.main)
      writeStack(s);
    for (const auto &s : inv.armor)
      writeStack(s);
  }
  void writeVitals(const PlayerVitals &v) {
    writeF32(v.health);
    writeF32(v.hunger);
    writeF32(v.saturation);
    writeF32(v.breath);
    writeF32(v.hurtFlashTimer);
    writeBool(v.dead);
    writeU8(static_cast<uint8_t>(v.lastDamageSource));
  }
  void writeFurnace(const FurnaceState &f) {
    writeStack(f.input);
    writeStack(f.fuel);
    writeStack(f.output);
    writeF32(f.burnTime);
    writeF32(f.burnDuration);
    writeF32(f.cookTime);
    writeF32(f.cookDuration);
  }
  void writeChest(const ChestState &c) {
    for (const auto &s : c.slots)
      writeStack(s);
  }
  void writeMob(const MobSnapshot &m) {
    writeU32(m.id);
    writeU8(static_cast<uint8_t>(m.kind));
    writeVec3(m.feet);
    writeF32(m.yaw);
    writeF32(m.headYaw);
    writeF32(m.walkPhase);
    writeF32(m.hurtTimer);
    writeF32(m.deathTimer);
    writeF32(m.lighterRaise);
    writeF32(m.lean);
    writeF32(m.health);
    writeU32(m.variant);
    writeU8(m.pose);
  }
  void writeDroppedItem(const DroppedItem &d) {
    writeU32(d.id);
    writeStack(d.stack);
    writeVec3(d.pos);
    writeF32(d.age);
  }
  void writeBoat(const BoatSnapshot &b) {
    writeU32(b.id);
    writeVec3(b.pos);
    writeF32(b.yaw);
    writeF32(b.paddlePhase);
    writeF32(b.hurtTimer);
    writeU32(b.riderPlayerId);
  }
  void writeTradeOffer(const TradeOffer &o) {
    writeStack(o.costA);
    writeStack(o.costB);
    writeStack(o.result);
    writeU16(o.maxStock);
    writeU16(o.remaining);
  }
};

class ByteReader {
public:
  ByteReader(const uint8_t *data, size_t size) : ptr{data}, end{data + size} {}
  explicit ByteReader(const std::vector<uint8_t> &v) : ptr{v.data()}, end{v.data() + v.size()} {}

  size_t remaining() const { return static_cast<size_t>(end - ptr); }
  bool ok() const { return !failed; }

  uint8_t readU8() {
    if (remaining() < 1) {
      failed = true;
      return 0;
    }
    return *ptr++;
  }
  bool readBool() { return readU8() != 0; }
  uint16_t readU16() {
    if (remaining() < 2) {
      failed = true;
      return 0;
    }
    const uint16_t v = static_cast<uint16_t>(ptr[0]) | (static_cast<uint16_t>(ptr[1]) << 8);
    ptr += 2;
    return v;
  }
  uint32_t readU32() {
    if (remaining() < 4) {
      failed = true;
      return 0;
    }
    uint32_t v = 0;
    for (int i = 0; i < 4; i++)
      v |= static_cast<uint32_t>(ptr[i]) << (i * 8);
    ptr += 4;
    return v;
  }
  int32_t readI32() { return static_cast<int32_t>(readU32()); }
  uint64_t readU64() {
    if (remaining() < 8) {
      failed = true;
      return 0;
    }
    uint64_t v = 0;
    for (int i = 0; i < 8; i++)
      v |= static_cast<uint64_t>(ptr[i]) << (i * 8);
    ptr += 8;
    return v;
  }
  float readF32() {
    const uint32_t bits = readU32();
    float v = 0.f;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
  }
  glm::vec3 readVec3() {
    const float x = readF32(), y = readF32(), z = readF32();
    return {x, y, z};
  }
  glm::ivec3 readIVec3() {
    const int32_t x = readI32(), y = readI32(), z = readI32();
    return {x, y, z};
  }
  std::string readString() {
    const uint16_t len = readU16();
    if (remaining() < len) {
      failed = true;
      return {};
    }
    std::string s(reinterpret_cast<const char *>(ptr), len);
    ptr += len;
    return s;
  }
  ItemStack readStack() {
    ItemStack s{};
    const uint16_t id = readU16();
    s.count = readU16();
    s.durability = readU16();
    if (id >= static_cast<uint16_t>(ItemId::ITEM_COUNT) || s.count == 0)
      s.clear();
    else
      s.id = static_cast<ItemId>(id);
    return s;
  }
  Inventory readInventory() {
    Inventory inv{};
    inv.selectedHotbar = readU8() % Inventory::HOTBAR_SIZE;
    inv.cursor = readStack();
    for (auto &s : inv.main)
      s = readStack();
    for (auto &s : inv.armor)
      s = readStack();
    return inv;
  }
  PlayerVitals readVitals() {
    PlayerVitals v{};
    v.health = readF32();
    v.hunger = readF32();
    v.saturation = readF32();
    v.breath = readF32();
    v.hurtFlashTimer = readF32();
    v.dead = readBool();
    v.lastDamageSource = static_cast<DamageSource>(readU8());
    return v;
  }
  FurnaceState readFurnace() {
    FurnaceState f{};
    f.input = readStack();
    f.fuel = readStack();
    f.output = readStack();
    f.burnTime = readF32();
    f.burnDuration = readF32();
    f.cookTime = readF32();
    f.cookDuration = readF32();
    return f;
  }
  ChestState readChest() {
    ChestState c{};
    for (auto &s : c.slots)
      s = readStack();
    return c;
  }
  MobSnapshot readMob() {
    MobSnapshot m{};
    m.id = readU32();
    m.kind = static_cast<MobKind>(readU8());
    m.feet = readVec3();
    m.yaw = readF32();
    m.headYaw = readF32();
    m.walkPhase = readF32();
    m.hurtTimer = readF32();
    m.deathTimer = readF32();
    m.lighterRaise = readF32();
    m.lean = readF32();
    m.health = readF32();
    m.variant = readU32();
    m.pose = readU8();
    return m;
  }
  DroppedItem readDroppedItem() {
    DroppedItem d{};
    d.id = readU32();
    d.stack = readStack();
    d.pos = readVec3();
    d.age = readF32();
    return d;
  }
  BoatSnapshot readBoat() {
    BoatSnapshot b{};
    b.id = readU32();
    b.pos = readVec3();
    b.yaw = readF32();
    b.paddlePhase = readF32();
    b.hurtTimer = readF32();
    b.riderPlayerId = readU32();
    return b;
  }
  TradeOffer readTradeOffer() {
    TradeOffer o{};
    o.costA = readStack();
    o.costB = readStack();
    o.result = readStack();
    o.maxStock = readU16();
    o.remaining = readU16();
    return o;
  }

private:
  const uint8_t *ptr = nullptr;
  const uint8_t *end = nullptr;
  bool failed = false;
};

} // namespace lve
