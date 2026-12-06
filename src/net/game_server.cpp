#include "game_server.hpp"

#include "binary_codec.hpp"
#include "game/recipe_registry.hpp"
#include "render/lve_sky.hpp"

// std
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>

namespace lve {

namespace {
constexpr float MAX_INTERACT_REACH = 6.5f;
constexpr float EYE_HEIGHT = 1.62f;

uint32_t nextRng(uint32_t &s) {
  s = s * 1664525u + 1013904223u;
  return s;
}
float randRange(uint32_t &s, float lo, float hi) {
  return lo + (static_cast<float>((nextRng(s) >> 8) & 0xFFFFu) / 65536.f) * (hi - lo);
}

glm::vec3 spawnFeetFor(ServerWorld &world, glm::ivec2 col) {
  const int32_t y = world.surfaceY(col.x, col.y);
  return {static_cast<float>(col.x), y - 0.5f - 1e-3f, static_cast<float>(col.y)};
}
} // namespace

GameServer::GameServer(ServerConfig config) : cfg{std::move(config)}, world{cfg.seed}, timeOfDay{cfg.initialTimeOfDay} {
  loadWorldIfPresent();
  if (cfg.openNetworkOnStart)
    openToNetwork(cfg.port, cfg.enableUpnp);
}

GameServer::~GameServer() { stop(); }

std::shared_ptr<LocalTransportPair> GameServer::attachLocalClient() {
  std::lock_guard<std::mutex> lock(stateMutex);
  if (!localTransport)
    localTransport = std::make_shared<LocalTransportPair>();
  return localTransport;
}

void GameServer::loadWorldIfPresent() {
  if (cfg.worldDir.empty())
    return;
  WorldSaveData loaded;
  if (!loadWorldFromDirectory(cfg.worldDir, loaded))
    return;
  world.reset(loaded.seed);
  world.editsMut().applyBatch(loaded.edits);
  timeOfDay = loaded.timeOfDay;
  tickCount = loaded.tickCount;
  blockEntities = std::move(loaded.blockEntities);
  droppedItems.clear();
  uint32_t maxDropId = 1;
  for (auto &d : loaded.droppedItems) {
    d.id = maxDropId++;
    droppedItems.allMut().push_back(d);
  }
  droppedItems.setNextId(maxDropId);
  boats.restoreFromSnapshots(loaded.boats);
  savedPlayers = std::move(loaded.players);
  std::cout << "[Server] Loaded world from " << cfg.worldDir << " (seed=" << loaded.seed
            << ", edits=" << loaded.edits.size() << ", blockEntities=" << blockEntities.size()
            << ", players=" << savedPlayers.size() << ")" << std::endl;
}

bool GameServer::saveWorldLocked() {
  if (cfg.worldDir.empty())
    return false;
  for (const auto &[peer, p] : sessions) {
    if (!p.authenticated)
      continue;
    SavedPlayerRecord rec{};
    rec.feet = p.feet;
    rec.rotation = p.rotation;
    rec.creative = p.creative;
    rec.vitals = p.vitals;
    rec.inventory = p.inventory;
    rec.inventory.cursor.clear();
    savedPlayers[p.name] = std::move(rec);
  }
  WorldSaveData data;
  data.seed = world.getSeed();
  data.timeOfDay = timeOfDay;
  data.tickCount = tickCount;
  data.edits = world.getEdits().snapshotAll();
  data.blockEntities = blockEntities;
  data.droppedItems = droppedItems.all();
  data.boats = boats.snapshots();
  data.players = savedPlayers;
  return saveWorldToDirectory(cfg.worldDir, data);
}

bool GameServer::saveWorldNow() {
  std::lock_guard<std::mutex> lock(stateMutex);
  return saveWorldLocked();
}

bool GameServer::openToNetwork(uint16_t port, bool enableUpnp) {
  std::lock_guard<std::mutex> lock(stateMutex);
  if (udp.isOpen()) {
    udp.close();
    natMapper.stop();
  }
  if (!udp.listen(port)) {
    networkOpen = false;
    networkPort = 0;
    std::cerr << "[Server] Failed to bind UDP port " << port << std::endl;
    return false;
  }
  const uint16_t actualPort = udp.boundPort();
  networkPort = actualPort;
  networkOpen = true;
  if (enableUpnp)
    natMapper.startAsync(actualPort);
  std::cout << "[Server] Listening on UDP port " << actualPort << " (IPv4 + IPv6)" << std::endl;
  return true;
}

void GameServer::closeNetwork() {
  std::lock_guard<std::mutex> lock(stateMutex);
  natMapper.stop();
  // Disconnect remote UDP peers while preserving the local peer.
  for (auto it = sessions.begin(); it != sessions.end();) {
    if (!it->second.isLocal) {
      if (it->second.authenticated) {
        SavedPlayerRecord rec{it->second.feet, it->second.rotation, it->second.creative, it->second.vitals,
                              it->second.inventory};
        savedPlayers[it->second.name] = std::move(rec);
      }
      it = sessions.erase(it);
    } else {
      ++it;
    }
  }
  udp.close();
  networkOpen = false;
  networkPort = 0;
}

void GameServer::startBackground() {
  if (running.exchange(true))
    return;
  serverThread = std::thread(&GameServer::threadMain, this);
}

void GameServer::stop() {
  running.exchange(false);
  if (serverThread.joinable())
    serverThread.join();
  std::lock_guard<std::mutex> lock(stateMutex);
  if (tickCount > 0 && !cfg.worldDir.empty())
    saveWorldLocked();
  natMapper.stop();
  udp.close();
  networkOpen = false;
  networkPort = 0;
}

void GameServer::threadMain() {
  using Clock = std::chrono::steady_clock;
  auto nextTick = Clock::now();
  while (running) {
    tickOnce(TICK_DT);
    nextTick += std::chrono::milliseconds(50);
    const auto now = Clock::now();
    if (nextTick > now)
      std::this_thread::sleep_until(nextTick);
    else
      nextTick = now;
  }
}

void GameServer::kickPlayer(const std::string &username) {
  std::lock_guard<std::mutex> lock(stateMutex);
  for (auto &[peer, p] : sessions) {
    if (!p.isLocal && p.authenticated && p.name == username) {
      ByteWriter w;
      w.writeU8(static_cast<uint8_t>(PacketType::S2C_Reject));
      w.writeString("Kicked by host");
      sendToPeer(peer, false, Channel::Reliable, w.buf);
      udp.disconnectPeer(peer);
      handleDisconnect(peer);
      return;
    }
  }
}

std::vector<std::string> GameServer::connectedPlayerNames() const {
  std::lock_guard<std::mutex> lock(stateMutex);
  std::vector<std::string> out;
  for (const auto &[peer, p] : sessions) {
    if (p.authenticated)
      out.push_back(p.name);
  }
  return out;
}

size_t GameServer::connectedPlayerCountLocked() const {
  size_t n = 0;
  for (const auto &[peer, p] : sessions) {
    if (p.authenticated)
      n++;
  }
  return n;
}

size_t GameServer::connectedPlayerCount() const {
  std::lock_guard<std::mutex> lock(stateMutex);
  return connectedPlayerCountLocked();
}

void GameServer::spawnTestBallefars() {
  std::lock_guard<std::mutex> lock(stateMutex);
  for (int i = 0; i < 3; i++)
    mobs.spawnAt(MobKind::Ballefar, {43.f + 2.f * i, 140.5f - 0.001f, 44.f + i}, 3.6f + 0.4f * i);
}

void GameServer::sendToPeer(PeerId peer, bool isLocal, Channel channel, const std::vector<uint8_t> &payload) {
  if (isLocal) {
    if (localTransport)
      localTransport->sendToClient(payload);
  } else if (udp.isOpen()) {
    udp.send(peer, channel, payload);
  }
}

void GameServer::broadcast(Channel channel, const std::vector<uint8_t> &payload, PeerId exclude) {
  for (const auto &[peer, p] : sessions) {
    if (!p.authenticated || peer == exclude)
      continue;
    sendToPeer(peer, p.isLocal, channel, payload);
  }
}

void GameServer::broadcastChat(const std::string &sender, const std::string &text) {
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::S2C_Chat));
  w.writeString(sender);
  w.writeString(text);
  broadcast(Channel::Reliable, w.buf);
}

void GameServer::broadcastBlockUpdate(glm::ivec3 pos, BlockState state) {
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::S2C_BlockUpdate));
  w.writeIVec3(pos);
  w.writeU8(static_cast<uint8_t>(state));
  broadcast(Channel::Reliable, w.buf);
}

void GameServer::sendSelfState(const PlayerSession &p) {
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::S2C_SelfState));
  w.writeBool(p.creative);
  w.writeVitals(p.vitals);
  w.writeInventory(p.inventory);
  sendToPeer(p.peer, p.isLocal, Channel::Reliable, w.buf);
}

void GameServer::sendTeleport(const PlayerSession &p, glm::vec3 feet, glm::vec3 rot) {
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::S2C_TeleportSelf));
  w.writeVec3(feet);
  w.writeVec3(rot);
  sendToPeer(p.peer, p.isLocal, Channel::Reliable, w.buf);
}

void GameServer::sendContainerState(const PlayerSession &p) {
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::S2C_ContainerState));
  w.writeU8(static_cast<uint8_t>(p.openContainer));
  w.writeIVec3(p.containerPos);
  for (const auto &s : p.craftGrid)
    w.writeStack(s);
  if (p.openContainer == OpenContainerKind::Furnace) {
    const auto *be = blockEntities.find(p.containerPos);
    w.writeFurnace(be ? be->furnace : FurnaceState{});
  } else if (p.openContainer == OpenContainerKind::Chest) {
    const auto *be = blockEntities.find(p.containerPos);
    w.writeChest(be ? be->chest : ChestState{});
  }
  sendToPeer(p.peer, p.isLocal, Channel::Reliable, w.buf);
}

void GameServer::syncContainerViewers(glm::ivec3 pos) {
  for (const auto &[peer, p] : sessions) {
    if (!p.authenticated)
      continue;
    if ((p.openContainer == OpenContainerKind::Furnace || p.openContainer == OpenContainerKind::Chest) &&
        p.containerPos == pos) {
      sendContainerState(p);
    }
  }
}

void GameServer::returnCraftingGridToPlayer(PlayerSession &p) {
  for (auto &s : p.craftGrid) {
    if (!s.empty()) {
      ItemStack rem = p.inventory.addItem(s);
      if (!rem.empty())
        droppedItems.spawn(rem, p.feet - glm::vec3{0.f, 1.f, 0.f}, {randRange(rngState, -1.f, 1.f), -2.f, randRange(rngState, -1.f, 1.f)}, 0.5f);
      s.clear();
    }
  }
  if (!p.inventory.cursor.empty()) {
    ItemStack rem = p.inventory.addItem(p.inventory.cursor);
    if (!rem.empty())
      droppedItems.spawn(rem, p.feet - glm::vec3{0.f, 1.f, 0.f}, {randRange(rngState, -1.f, 1.f), -2.f, randRange(rngState, -1.f, 1.f)}, 0.5f);
    p.inventory.cursor.clear();
  }
}

void GameServer::handleDisconnect(PeerId peer) {
  auto it = sessions.find(peer);
  if (it == sessions.end())
    return;
  PlayerSession &p = it->second;
  if (p.authenticated) {
    boats.dismount(p.id);
    returnCraftingGridToPlayer(p);
    SavedPlayerRecord rec{p.feet, p.rotation, p.creative, p.vitals, p.inventory};
    savedPlayers[p.name] = std::move(rec);
    const std::string name = p.name;
    sessions.erase(it);
    broadcastChat("Server", name + " left the game");
    std::cout << "[Server] Player disconnected: " << name << std::endl;
  } else {
    sessions.erase(it);
  }
}

void GameServer::handleSlotClick(PlayerSession &p, SlotRegion region, uint8_t index, ClickAction action) {
  bool changed = false;
  bool containerDirty = false;

  if (region == SlotRegion::Main && index < Inventory::MAIN_SIZE) {
    if (action == ClickAction::ShiftLeft) {
      // If a Chest or Furnace is open, shift-click moves player slot into container first!
      ItemStack &src = p.inventory.main[index];
      if (!src.empty() && p.openContainer == OpenContainerKind::Chest) {
        auto &be = blockEntities.getOrCreate(p.containerPos, BlockEntity::Kind::Chest);
        for (auto &dst : be.chest.slots) {
          if (src.empty())
            break;
          if (dst.canStackWith(src)) {
            const uint16_t move = std::min<uint16_t>(dst.maxStack() - dst.count, src.count);
            dst.count += move;
            src.count -= move;
            if (src.count == 0)
              src.clear();
            changed = containerDirty = true;
          }
        }
        for (auto &dst : be.chest.slots) {
          if (src.empty())
            break;
          if (dst.empty()) {
            dst = src;
            src.clear();
            changed = containerDirty = true;
          }
        }
      } else if (!src.empty() && p.openContainer == OpenContainerKind::Furnace) {
        auto &be = blockEntities.getOrCreate(p.containerPos, BlockEntity::Kind::Furnace);
        ItemStack *target = nullptr;
        if (RecipeRegistry::instance().matchSmelt(src.id).has_value())
          target = &be.furnace.input;
        else if (RecipeRegistry::instance().fuelSeconds(src.id) > 0.f)
          target = &be.furnace.fuel;
        if (target) {
          if (target->empty()) {
            *target = src;
            src.clear();
            changed = containerDirty = true;
          } else if (target->canStackWith(src)) {
            const uint16_t move = std::min<uint16_t>(target->maxStack() - target->count, src.count);
            target->count += move;
            src.count -= move;
            if (src.count == 0)
              src.clear();
            changed = containerDirty = true;
          }
        }
      }
      if (!changed)
        changed = p.inventory.shiftClickMainSlot(index);
    } else {
      changed = Inventory::interactSlot(p.inventory.main[index], p.inventory.cursor, action);
    }
  } else if (region == SlotRegion::Armor && index < Inventory::ARMOR_SIZE) {
    if (action == ClickAction::ShiftLeft) {
      changed = p.inventory.shiftTransferIntoPlayer(p.inventory.armor[index], false);
    } else {
      const ArmorSlot req = static_cast<ArmorSlot>(index + 1);
      changed = Inventory::interactSlot(p.inventory.armor[index], p.inventory.cursor, action, false, req);
    }
  } else if (region == SlotRegion::CraftGrid && index < 9) {
    const int gridMax = (p.openContainer == OpenContainerKind::CraftingTable) ? 9 : 4;
    if (index < gridMax) {
      if (action == ClickAction::ShiftLeft)
        changed = p.inventory.shiftTransferIntoPlayer(p.craftGrid[index], true);
      else
        changed = Inventory::interactSlot(p.craftGrid[index], p.inventory.cursor, action);
      containerDirty = changed;
    }
  } else if (p.openContainer == OpenContainerKind::Furnace &&
             (region == SlotRegion::FurnaceInput || region == SlotRegion::FurnaceFuel ||
              region == SlotRegion::FurnaceOutput)) {
    auto &be = blockEntities.getOrCreate(p.containerPos, BlockEntity::Kind::Furnace);
    ItemStack *slot = nullptr;
    bool outputOnly = false, fuelOnly = false;
    if (region == SlotRegion::FurnaceInput)
      slot = &be.furnace.input;
    else if (region == SlotRegion::FurnaceFuel) {
      slot = &be.furnace.fuel;
      fuelOnly = true;
    } else {
      slot = &be.furnace.output;
      outputOnly = true;
    }
    if (action == ClickAction::ShiftLeft)
      changed = p.inventory.shiftTransferIntoPlayer(*slot, true);
    else
      changed = Inventory::interactSlot(*slot, p.inventory.cursor, action, outputOnly, ArmorSlot::None, fuelOnly);
    containerDirty = changed;
  } else if (p.openContainer == OpenContainerKind::Chest && region == SlotRegion::Chest &&
             index < ChestState::SLOT_COUNT) {
    auto &be = blockEntities.getOrCreate(p.containerPos, BlockEntity::Kind::Chest);
    if (action == ClickAction::ShiftLeft)
      changed = p.inventory.shiftTransferIntoPlayer(be.chest.slots[index], true);
    else
      changed = Inventory::interactSlot(be.chest.slots[index], p.inventory.cursor, action);
    containerDirty = changed;
  }

  if (changed)
    sendSelfState(p);
  if (containerDirty) {
    if (p.openContainer == OpenContainerKind::Furnace || p.openContainer == OpenContainerKind::Chest)
      syncContainerViewers(p.containerPos);
    else
      sendContainerState(p);
  }
}

void GameServer::handleCraftTake(PlayerSession &p, bool shiftAll) {
  const int dim = (p.openContainer == OpenContainerKind::CraftingTable) ? 3 : 2;
  const auto &reg = RecipeRegistry::instance();
  bool craftedAny = false;

  if (shiftAll) {
    // Craft as many as fit into player inventory (up to 64 iterations safety cap).
    for (int iter = 0; iter < 64; iter++) {
      auto preview = reg.matchCrafting(p.craftGrid.data(), dim, dim);
      if (!preview)
        break;
      // Check inventory can accept full output without losing items.
      Inventory probe = p.inventory;
      if (!probe.addItem(*preview).empty())
        break;
      ItemStack produced{};
      if (!reg.craftOne(p.craftGrid.data(), dim, dim, produced))
        break;
      p.inventory.addItem(produced);
      craftedAny = true;
    }
  } else {
    auto preview = reg.matchCrafting(p.craftGrid.data(), dim, dim);
    if (!preview)
      return;
    const bool fitsCursor = p.inventory.cursor.empty() ||
                            (p.inventory.cursor.canStackWith(*preview) &&
                             p.inventory.cursor.count + preview->count <= p.inventory.cursor.maxStack());
    if (!fitsCursor)
      return;
    ItemStack produced{};
    if (!reg.craftOne(p.craftGrid.data(), dim, dim, produced))
      return;
    if (p.inventory.cursor.empty())
      p.inventory.cursor = produced;
    else
      p.inventory.cursor.count += produced.count;
    craftedAny = true;
  }

  if (craftedAny) {
    sendSelfState(p);
    sendContainerState(p);
  }
}

void GameServer::handlePacket(PeerId peer, bool isLocal, const std::vector<uint8_t> &payload) {
  if (payload.empty())
    return;
  ByteReader r(payload);
  const auto type = static_cast<PacketType>(r.readU8());

  auto sit = sessions.find(peer);
  if (sit == sessions.end()) {
    PlayerSession s{};
    s.peer = peer;
    s.isLocal = isLocal;
    sit = sessions.emplace(peer, std::move(s)).first;
  }
  PlayerSession &p = sit->second;

  if (type == PacketType::C2S_Hello) {
    const uint16_t ver = r.readU16();
    std::string username = r.readString();
    if (!r.ok() || ver != PROTOCOL_VERSION) {
      ByteWriter w;
      w.writeU8(static_cast<uint8_t>(PacketType::S2C_Reject));
      w.writeString("Protocol version mismatch");
      sendToPeer(peer, isLocal, Channel::Reliable, w.buf);
      if (!isLocal)
        udp.disconnectPeer(peer);
      return;
    }
    if (!isLocal && connectedPlayerCountLocked() >= cfg.maxPlayers) {
      ByteWriter w;
      w.writeU8(static_cast<uint8_t>(PacketType::S2C_Reject));
      w.writeString("Server is full");
      sendToPeer(peer, isLocal, Channel::Reliable, w.buf);
      udp.disconnectPeer(peer);
      return;
    }
    if (username.empty())
      username = "Player" + std::to_string(nextPlayerId);
    if (username.size() > 24)
      username.resize(24);

    p.id = nextPlayerId++;
    p.name = username;
    p.authenticated = true;

    if (auto savedIt = savedPlayers.find(username); savedIt != savedPlayers.end()) {
      p.feet = savedIt->second.feet;
      p.rotation = savedIt->second.rotation;
      p.creative = savedIt->second.creative;
      p.vitals = savedIt->second.vitals;
      p.inventory = savedIt->second.inventory;
    } else {
      p.feet = spawnFeetFor(world, world.findSpawnColumn());
      p.rotation = {-0.2f, 1.5707963f, 0.f};
      p.vitals.reset();
      p.inventory.clear();
    }
    p.lastFeet = p.feet;

    // Send Welcome.
    {
      ByteWriter w;
      w.writeU8(static_cast<uint8_t>(PacketType::S2C_Welcome));
      w.writeU32(p.id);
      w.writeI32(world.getSeed());
      w.writeF32(timeOfDay);
      w.writeVec3(p.feet);
      w.writeVec3(p.rotation);
      w.writeBool(p.creative);
      sendToPeer(peer, isLocal, Channel::Reliable, w.buf);
    }

    // Stream existing block edits in batches of 150.
    const auto allEdits = world.getEdits().snapshotAll();
    constexpr size_t BATCH = 150;
    for (size_t i = 0; i < allEdits.size(); i += BATCH) {
      const size_t cnt = std::min(BATCH, allEdits.size() - i);
      ByteWriter w;
      w.writeU8(static_cast<uint8_t>(PacketType::S2C_WorldEditsBatch));
      w.writeU16(static_cast<uint16_t>(cnt));
      for (size_t j = 0; j < cnt; j++) {
        w.writeIVec3(allEdits[i + j].first);
        w.writeU8(static_cast<uint8_t>(allEdits[i + j].second));
      }
      sendToPeer(peer, isLocal, Channel::Reliable, w.buf);
    }

    sendSelfState(p);
    broadcastChat("Server", p.name + " joined the game");
    std::cout << "[Server] Player joined: " << p.name << " (id=" << p.id << ", " << (isLocal ? "local" : udp.peerAddress(peer)) << ")" << std::endl;
    return;
  }

  if (!p.authenticated)
    return;

  switch (type) {
  case PacketType::C2S_PlayerMove: {
    const glm::vec3 feet = r.readVec3();
    const glm::vec3 rot = r.readVec3();
    const bool onGround = r.readBool();
    const bool inWater = r.readBool();
    const bool eyesUnder = r.readBool();
    const bool sprinting = r.readBool();
    const bool jumped = r.readBool();
    if (!r.ok() || p.vitals.dead)
      break;
    p.rotation = rot;
    if (boats.boatForRider(p.id) != nullptr)
      break; // while mounted in a boat, server drives feet position from boat physics
    const glm::vec2 dh{feet.x - p.feet.x, feet.z - p.feet.z};
    const float hDist = glm::length(dh);
    if (hDist > 0.01f)
      p.walkPhase += hDist * 3.2f;
    p.feet = feet;
    p.onGround = onGround;
    p.inWater = inWater;
    p.eyesUnderwater = eyesUnder;
    p.sprinting = sprinting && p.vitals.canSprint(p.creative);
    if (jumped && !p.creative)
      p.vitals.addExhaustion(p.sprinting ? 0.2f : 0.05f);
    break;
  }

  case PacketType::C2S_BreakBlock: {
    const glm::ivec3 pos = r.readIVec3();
    if (!r.ok() || p.vitals.dead)
      break;
    const glm::vec3 eye = p.feet - glm::vec3{0.f, EYE_HEIGHT, 0.f};
    if (!p.creative && glm::distance(eye, glm::vec3(pos)) > MAX_INTERACT_REACH)
      break;

    std::vector<BrokenBlock> broken;
    std::vector<std::pair<glm::ivec3, BlockState>> edits;
    if (!world.breakBlock(pos, &broken, &edits))
      break;

    for (const auto &[epos, estate] : edits) {
      broadcastBlockUpdate(epos, estate);
      blockPhysics.notifyAround(world, epos);
    }

    for (const auto &b : broken) {
      // Drop any contents stored in a Furnace or Chest at this position.
      for (const auto &stored : blockEntities.remove(b.pos)) {
        droppedItems.spawn(stored, glm::vec3(b.pos),
                           {randRange(rngState, -1.8f, 1.8f), -3.f, randRange(rngState, -1.8f, 1.8f)}, 0.3f);
      }
      // Close any player's open container at that block.
      for (auto &[op, other] : sessions) {
        if ((other.openContainer == OpenContainerKind::Furnace || other.openContainer == OpenContainerKind::Chest ||
             other.openContainer == OpenContainerKind::CraftingTable) &&
            other.containerPos == b.pos) {
          returnCraftingGridToPlayer(other);
          other.openContainer = OpenContainerKind::None;
          sendContainerState(other);
        }
      }

      if (!p.creative) {
        for (const auto &drop : computeBlockDrops(b.state, p.inventory.held(), rngState)) {
          droppedItems.spawn(drop, glm::vec3(b.pos),
                             {randRange(rngState, -1.5f, 1.5f), -3.f, randRange(rngState, -1.5f, 1.5f)}, 0.25f);
        }
      }
    }

    if (!p.creative) {
      p.vitals.addExhaustion(0.005f);
      if (p.inventory.damageHeld(1))
        sendSelfState(p);
      else if (itemDef(p.inventory.held().id).maxDurability > 0)
        sendSelfState(p);
    }
    break;
  }

  case PacketType::C2S_PlaceBlock: {
    const glm::ivec3 pos = r.readIVec3();
    const glm::ivec3 faceNormal = r.remaining() >= 12 ? r.readIVec3() : glm::ivec3{0, -1, 0};
    if (!r.ok() || p.vitals.dead)
      break;
    if (pos.y <= 0 || pos.y >= CHUNK_SIZE_Y - 1)
      break;
    const glm::vec3 eye = p.feet - glm::vec3{0.f, EYE_HEIGHT, 0.f};
    if (!p.creative && glm::distance(eye, glm::vec3(pos)) > MAX_INTERACT_REACH)
      break;

    const ItemStack &held = p.inventory.held();
    if (held.empty())
      break;
    BlockState placing = itemDef(held.id).placesBlock;
    if (placing == BlockState::AIR)
      break;
    const BlockState existing = world.getBlock(pos.x, pos.y, pos.z);
    if (existing != BlockState::AIR && !isLiquid(existing) && !isPlant(existing))
      break;

    // Attach torches to walls when placed on a horizontal face, or stand on solid floor (never on ceilings).
    if (placing == BlockState::TORCH) {
      if (faceNormal.y > 0)
        break; // cannot hang torch upside down on a ceiling
      if (faceNormal.x < 0)
        placing = BlockState::TORCH_WALL_PX; // clicked -X face of wall at +X
      else if (faceNormal.x > 0)
        placing = BlockState::TORCH_WALL_NX; // clicked +X face of wall at -X
      else if (faceNormal.z < 0)
        placing = BlockState::TORCH_WALL_PZ; // clicked -Z face of wall at +Z
      else if (faceNormal.z > 0)
        placing = BlockState::TORCH_WALL_NZ; // clicked +Z face of wall at -Z
      else if (!blockProperties(world.getBlock(pos.x, pos.y + 1, pos.z)).solid)
        break; // floor torch needs solid support underneath
    }

    // 2-block-tall Oak Door placement: requires solid floor + free cell above, oriented toward player.
    if (isDoorBottom(placing)) {
      if (pos.y <= 1)
        break;
      if (!blockProperties(world.getBlock(pos.x, pos.y + 1, pos.z)).solid)
        break;
      const glm::ivec3 above = pos + glm::ivec3{0, -1, 0};
      const BlockState aboveCur = world.getBlock(above.x, above.y, above.z);
      if (aboveCur != BlockState::AIR && !isLiquid(aboveCur) && !isPlant(aboveCur))
        break;
      const float fx = std::sin(p.rotation.y);
      const float fz = std::cos(p.rotation.y);
      int facing = 0;
      if (std::abs(fz) >= std::abs(fx))
        facing = (fz >= 0.f) ? 0 : 1; // N (-Z) or S (+Z)
      else
        facing = (fx >= 0.f) ? 2 : 3; // W (-X) or E (+X)
      const BlockState bot = doorState(false, facing, false);
      const BlockState top = doorState(true, facing, false);
      world.setBlock(pos, bot);
      world.setBlock(above, top);
      if (!p.creative) {
        p.inventory.consumeHeld(1);
        sendSelfState(p);
      }
      broadcastBlockUpdate(pos, bot);
      broadcastBlockUpdate(above, top);
      blockPhysics.notifyAround(world, pos);
      blockPhysics.notifyAround(world, above);
      break;
    }

    world.setBlock(pos, placing);
    if (placing == BlockState::FURNACE)
      blockEntities.getOrCreate(pos, BlockEntity::Kind::Furnace);
    else if (placing == BlockState::CHEST)
      blockEntities.getOrCreate(pos, BlockEntity::Kind::Chest);

    if (!p.creative) {
      p.inventory.consumeHeld(1);
      sendSelfState(p);
    }
    broadcastBlockUpdate(pos, placing);
    blockPhysics.notifyAround(world, pos);
    break;
  }

  case PacketType::C2S_InteractBlock: {
    const glm::ivec3 pos = r.readIVec3();
    if (!r.ok() || p.vitals.dead)
      break;
    const BlockState b = world.getBlock(pos.x, pos.y, pos.z);
    if (isDoor(b)) {
      const glm::vec3 eye = p.feet - glm::vec3{0.f, EYE_HEIGHT, 0.f};
      if (!p.creative && glm::distance(eye, glm::vec3(pos)) > MAX_INTERACT_REACH)
        break;
      const BlockState toggled = doorToggle(b);
      world.setBlock(pos, toggled);
      broadcastBlockUpdate(pos, toggled);
      blockPhysics.notifyAround(world, pos);
      const glm::ivec3 otherPos = pos + glm::ivec3{0, isDoorBottom(b) ? -1 : 1, 0};
      const BlockState other = world.getBlock(otherPos.x, otherPos.y, otherPos.z);
      if (isDoor(other)) {
        const BlockState otherToggled = doorToggle(other);
        world.setBlock(otherPos, otherToggled);
        broadcastBlockUpdate(otherPos, otherToggled);
        blockPhysics.notifyAround(world, otherPos);
      }
      break;
    }
    returnCraftingGridToPlayer(p);
    if (b == BlockState::CRAFTING_TABLE) {
      p.openContainer = OpenContainerKind::CraftingTable;
      p.containerPos = pos;
      sendContainerState(p);
    } else if (b == BlockState::FURNACE || b == BlockState::FURNACE_LIT) {
      blockEntities.getOrCreate(pos, BlockEntity::Kind::Furnace);
      p.openContainer = OpenContainerKind::Furnace;
      p.containerPos = pos;
      sendContainerState(p);
    } else if (b == BlockState::CHEST) {
      blockEntities.getOrCreate(pos, BlockEntity::Kind::Chest);
      p.openContainer = OpenContainerKind::Chest;
      p.containerPos = pos;
      sendContainerState(p);
    }
    break;
  }

  case PacketType::C2S_AttackMob: {
    const uint32_t mobId = r.readU32();
    if (!r.ok() || p.vitals.dead)
      break;
    const float dmg = std::max(1.f, itemDef(p.inventory.held().id).attackDamage);
    std::vector<ItemStack> loot;
    glm::vec3 deathPos{0.f};
    if (mobs.hit(mobId, p.feet, dmg, loot, deathPos)) {
      for (const auto &item : loot) {
        droppedItems.spawn(item, deathPos,
                           {randRange(rngState, -2.f, 2.f), -3.5f, randRange(rngState, -2.f, 2.f)}, 0.3f);
      }
      if (!p.creative) {
        p.vitals.addExhaustion(0.1f);
        p.inventory.damageHeld(1);
        sendSelfState(p);
      }
    }
    break;
  }

  case PacketType::C2S_EatHeld: {
    if (p.vitals.dead)
      break;
    const ItemStack &held = p.inventory.held();
    if (held.empty())
      break;
    const ItemDef &def = itemDef(held.id);
    if (p.vitals.eat(def)) {
      const bool returnsBowl = (held.id == ItemId::MUSHROOM_STEW);
      if (!p.creative)
        p.inventory.consumeHeld(1);
      if (returnsBowl)
        p.inventory.addItem(ItemStack::make(ItemId::BOWL, 1));
      sendSelfState(p);
    }
    break;
  }

  case PacketType::C2S_DropHeld: {
    const bool dropAll = r.readBool();
    if (!r.ok() || p.vitals.dead)
      break;
    ItemStack &held = p.inventory.held();
    if (held.empty())
      break;
    ItemStack dropped = held;
    if (dropAll) {
      held.clear();
    } else {
      dropped.count = 1;
      held.count -= 1;
      if (held.count == 0)
        held.clear();
    }
    const float c1 = std::cos(p.rotation.y), s1 = std::sin(p.rotation.y);
    const float c2 = std::cos(p.rotation.x), s2 = std::sin(p.rotation.x);
    const glm::vec3 dir{c2 * s1, -s2, c1 * c2};
    const glm::vec3 eye = p.feet - glm::vec3{0.f, EYE_HEIGHT - 0.2f, 0.f};
    droppedItems.spawn(dropped, eye + dir * 0.6f, dir * 5.5f + glm::vec3{0.f, -1.5f, 0.f}, 1.25f);
    sendSelfState(p);
    break;
  }

  case PacketType::C2S_SelectHotbar: {
    const uint8_t slot = r.readU8();
    if (r.ok() && slot < Inventory::HOTBAR_SIZE)
      p.inventory.selectedHotbar = slot;
    break;
  }

  case PacketType::C2S_SlotClick: {
    const auto region = static_cast<SlotRegion>(r.readU8());
    const uint8_t index = r.readU8();
    const auto action = static_cast<ClickAction>(r.readU8());
    if (!r.ok())
      break;
    if (p.openContainer == OpenContainerKind::None)
      p.openContainer = OpenContainerKind::PlayerInventory;
    handleSlotClick(p, region, index, action);
    break;
  }

  case PacketType::C2S_CraftTake: {
    const bool shiftAll = r.readBool();
    if (!r.ok())
      break;
    handleCraftTake(p, shiftAll);
    break;
  }

  case PacketType::C2S_CloseContainer: {
    returnCraftingGridToPlayer(p);
    p.openContainer = OpenContainerKind::None;
    sendSelfState(p);
    sendContainerState(p);
    break;
  }

  case PacketType::C2S_CreativeGive: {
    const auto itemId = static_cast<ItemId>(r.readU16());
    const uint16_t count = r.readU16();
    if (!r.ok() || !p.creative || itemId == ItemId::NONE || itemId >= ItemId::ITEM_COUNT)
      break;
    p.inventory.addItem(ItemStack::make(itemId, count));
    sendSelfState(p);
    break;
  }

  case PacketType::C2S_SetCreative: {
    const bool wantCreative = r.readBool();
    if (!r.ok())
      break;
    // Allow local host or singleplayer freely (and friends in hobby co-op).
    p.creative = wantCreative;
    if (p.creative) {
      p.vitals.health = PlayerVitals::MAX_HEALTH;
      p.vitals.hunger = PlayerVitals::MAX_HUNGER;
      p.vitals.dead = false;
    }
    sendSelfState(p);
    break;
  }

  case PacketType::C2S_Respawn: {
    boats.dismount(p.id);
    p.vitals.reset();
    p.feet = spawnFeetFor(world, world.findSpawnColumn());
    p.lastFeet = p.feet;
    sendTeleport(p, p.feet, p.rotation);
    sendSelfState(p);
    break;
  }

  case PacketType::C2S_Chat: {
    const std::string text = r.readString();
    if (r.ok() && !text.empty())
      broadcastChat(p.name, text.substr(0, 200));
    break;
  }

  case PacketType::C2S_AdminResetWorld: {
    if (!p.isLocal)
      break;
    const int32_t newSeed = r.readI32();
    if (!r.ok())
      break;
    world.reset(newSeed);
    blockEntities.clear();
    blockPhysics.clear();
    droppedItems.clear();
    mobs.clear();
    boats.clear();
    savedPlayers.clear();
    const glm::vec3 sp = spawnFeetFor(world, world.findSpawnColumn());
    for (auto &[op, other] : sessions) {
      if (!other.authenticated)
        continue;
      other.vitals.reset();
      other.inventory.clear();
      other.craftGrid.fill({});
      other.openContainer = OpenContainerKind::None;
      other.feet = sp;
      other.lastFeet = sp;
      ByteWriter w;
      w.writeU8(static_cast<uint8_t>(PacketType::S2C_WorldReset));
      w.writeI32(newSeed);
      w.writeVec3(sp);
      sendToPeer(other.peer, other.isLocal, Channel::Reliable, w.buf);
      sendSelfState(other);
    }
    break;
  }

  case PacketType::C2S_AdminSaveWorld: {
    if (p.isLocal && saveWorldLocked())
      broadcastChat("Server", "World saved.");
    break;
  }

  case PacketType::C2S_AdminTeleport: {
    if (!p.isLocal)
      break;
    const int32_t tx = r.readI32();
    const int32_t tz = r.readI32();
    if (!r.ok())
      break;
    p.feet = spawnFeetFor(world, {tx, tz});
    p.lastFeet = p.feet;
    p.vitals.trackingFall = false;
    sendTeleport(p, p.feet, p.rotation);
    break;
  }

  case PacketType::C2S_AdminSetTime: {
    if (!p.isLocal)
      break;
    const float tod = r.readF32();
    const bool paused = r.readBool();
    const float dayLen = r.readF32();
    if (!r.ok())
      break;
    timeOfDay = std::fmod(std::max(0.f, tod), 24.f);
    cfg.timePaused = paused;
    cfg.dayLengthMinutes = std::max(0.5f, dayLen);
    break;
  }

  case PacketType::C2S_PlaceBoat: {
    const glm::vec3 pos = r.readVec3();
    const float yaw = r.readF32();
    if (!r.ok() || p.vitals.dead)
      break;
    const ItemStack &held = p.inventory.held();
    if (held.empty() || held.id != ItemId::OAK_BOAT)
      break;
    const glm::vec3 eye = p.feet - glm::vec3{0.f, EYE_HEIGHT, 0.f};
    if (!p.creative && glm::distance(eye, pos) > MAX_INTERACT_REACH + 1.5f)
      break;
    boats.spawn(pos, yaw);
    if (!p.creative) {
      p.inventory.consumeHeld(1);
      sendSelfState(p);
    }
    break;
  }

  case PacketType::C2S_BoatInteract: {
    const uint32_t boatId = r.readU32();
    if (!r.ok() || p.vitals.dead)
      break;
    if (const BoatSnapshot *cur = boats.boatForRider(p.id); cur && cur->id == boatId) {
      if (auto exitFeet = boats.dismount(p.id)) {
        p.feet = *exitFeet;
        p.lastFeet = p.feet;
        sendTeleport(p, p.feet, p.rotation);
      }
    } else if (boats.mount(boatId, p.id)) {
      if (const BoatSnapshot *b = boats.boatForRider(p.id)) {
        p.feet = boats.riderSeatFeet(*b);
        p.lastFeet = p.feet;
        p.vitals.trackingFall = false;
      }
    }
    break;
  }

  case PacketType::C2S_BoatInput: {
    const float throttle = r.readF32();
    const float steer = r.readF32();
    const bool dismount = r.readBool();
    if (!r.ok())
      break;
    if (dismount) {
      if (auto exitFeet = boats.dismount(p.id)) {
        p.feet = *exitFeet;
        p.lastFeet = p.feet;
        p.vitals.trackingFall = false;
        sendTeleport(p, p.feet, p.rotation);
      }
    } else {
      boats.setRiderInput(p.id, throttle, steer);
    }
    break;
  }

  case PacketType::C2S_AttackBoat: {
    const uint32_t boatId = r.readU32();
    if (!r.ok() || p.vitals.dead)
      break;
    glm::vec3 dropPos{0.f};
    uint32_t ejected = 0;
    if (boats.hit(boatId, p.creative, dropPos, ejected)) {
      if (!p.creative) {
        droppedItems.spawn(ItemStack::make(ItemId::OAK_BOAT, 1), dropPos,
                           {randRange(rngState, -1.f, 1.f), -2.5f, randRange(rngState, -1.f, 1.f)}, 0.25f);
      }
      if (ejected != 0) {
        for (auto &[op, other] : sessions) {
          if (other.authenticated && other.id == ejected) {
            other.feet = dropPos + glm::vec3{0.f, -0.25f, 0.f};
            other.lastFeet = other.feet;
            sendTeleport(other, other.feet, other.rotation);
            break;
          }
        }
      }
    }
    break;
  }

  case PacketType::C2S_UseBucket: {
    const glm::ivec3 pos = r.readIVec3();
    if (!r.ok() || p.vitals.dead)
      break;
    if (pos.y <= 0 || pos.y >= CHUNK_SIZE_Y - 1)
      break;
    const glm::vec3 eye = p.feet - glm::vec3{0.f, EYE_HEIGHT, 0.f};
    if (!p.creative && glm::distance(eye, glm::vec3(pos)) > MAX_INTERACT_REACH + 1.f)
      break;

    ItemStack &held = p.inventory.held();
    if (held.empty())
      break;

    if (held.id == ItemId::BUCKET) {
      const BlockState cur = world.getBlock(pos.x, pos.y, pos.z);
      if (cur == BlockState::WATER || cur == BlockState::LAVA) {
        world.setBlock(pos, BlockState::AIR);
        broadcastBlockUpdate(pos, BlockState::AIR);
        blockPhysics.notifyAround(world, pos);
        if (!p.creative) {
          const ItemId filled = (cur == BlockState::WATER) ? ItemId::WATER_BUCKET : ItemId::LAVA_BUCKET;
          if (held.count == 1) {
            held = ItemStack::make(filled, 1);
          } else {
            p.inventory.consumeHeld(1);
            ItemStack rem = p.inventory.addItem(ItemStack::make(filled, 1));
            if (!rem.empty()) {
              droppedItems.spawn(rem, p.feet - glm::vec3{0.f, 0.9f, 0.f},
                                 {randRange(rngState, -1.f, 1.f), -2.f, randRange(rngState, -1.f, 1.f)}, 0.4f);
            }
          }
          sendSelfState(p);
        }
      }
    } else if (held.id == ItemId::WATER_BUCKET || held.id == ItemId::LAVA_BUCKET) {
      const BlockState cur = world.getBlock(pos.x, pos.y, pos.z);
      if (cur == BlockState::AIR || isLiquid(cur) || isPlant(cur) || isTorch(cur)) {
        if (!p.creative && (isTorch(cur) || isPlant(cur))) {
          const ItemId dropId = isTorch(cur) ? ItemId::TORCH : itemForBlock(cur);
          if (dropId != ItemId::NONE) {
            droppedItems.spawn(ItemStack::make(dropId, 1), glm::vec3(pos),
                               {randRange(rngState, -1.f, 1.f), -2.f, randRange(rngState, -1.f, 1.f)}, 0.25f);
          }
        }
        const BlockState placed = (held.id == ItemId::WATER_BUCKET) ? BlockState::WATER : BlockState::LAVA;
        world.setBlock(pos, placed);
        broadcastBlockUpdate(pos, placed);
        blockPhysics.notifyAround(world, pos);
        if (!p.creative) {
          held = ItemStack::make(ItemId::BUCKET, 1);
          sendSelfState(p);
        }
      }
    }
    break;
  }

  default:
    break;
  }
}

void GameServer::processEvents() {
  std::vector<TransportEvent> events;
  if (localTransport) {
    localTransport->pollServer(events);
    for (const auto &ev : events) {
      if (ev.type == TransportEvent::Type::Disconnected)
        handleDisconnect(ev.peer);
      else if (ev.type == TransportEvent::Type::Packet)
        handlePacket(ev.peer, true, ev.payload);
    }
    events.clear();
  }
  if (udp.isOpen()) {
    udp.poll(events);
    for (const auto &ev : events) {
      if (ev.type == TransportEvent::Type::Disconnected)
        handleDisconnect(ev.peer);
      else if (ev.type == TransportEvent::Type::Packet)
        handlePacket(ev.peer, false, ev.payload);
    }
  }
}

void GameServer::broadcastSnapshots() {
  // 1. Remote player snapshots (each player receives all OTHER players).
  std::vector<const PlayerSession *> active;
  for (const auto &[peer, p] : sessions) {
    if (p.authenticated)
      active.push_back(&p);
  }
  for (const auto *recipient : active) {
    ByteWriter w;
    w.writeU8(static_cast<uint8_t>(PacketType::S2C_RemotePlayers));
    w.writeU16(static_cast<uint16_t>(active.size() > 0 ? active.size() - 1 : 0));
    for (const auto *other : active) {
      if (other->id == recipient->id)
        continue;
      w.writeU32(other->id);
      w.writeString(other->name);
      w.writeVec3(other->feet);
      w.writeF32(other->rotation.y);
      w.writeF32(other->rotation.x);
      w.writeF32(other->walkPhase);
      w.writeF32(other->vitals.hurtFlashTimer);
      w.writeU16(static_cast<uint16_t>(other->inventory.held().id));
      w.writeBool(other->vitals.dead);
    }
    sendToPeer(recipient->peer, recipient->isLocal, Channel::Unreliable, w.buf);
  }

  // 2. Mob snapshots (every tick).
  {
    const auto snaps = mobs.snapshots();
    ByteWriter w;
    w.writeU8(static_cast<uint8_t>(PacketType::S2C_MobSnapshots));
    w.writeU16(static_cast<uint16_t>(std::min<size_t>(snaps.size(), 64)));
    for (size_t i = 0; i < std::min<size_t>(snaps.size(), 64); i++)
      w.writeMob(snaps[i]);
    broadcast(Channel::Unreliable, w.buf);
  }

  // 3. Dropped item snapshots.
  {
    const auto &drops = droppedItems.all();
    ByteWriter w;
    w.writeU8(static_cast<uint8_t>(PacketType::S2C_DroppedItems));
    w.writeU16(static_cast<uint16_t>(std::min<size_t>(drops.size(), 96)));
    for (size_t i = 0; i < std::min<size_t>(drops.size(), 96); i++)
      w.writeDroppedItem(drops[i]);
    broadcast(Channel::Unreliable, w.buf);
  }

  // 4. Boat snapshots.
  {
    const auto bSnaps = boats.snapshots();
    ByteWriter w;
    w.writeU8(static_cast<uint8_t>(PacketType::S2C_BoatSnapshots));
    w.writeU16(static_cast<uint16_t>(std::min<size_t>(bSnaps.size(), 64)));
    for (size_t i = 0; i < std::min<size_t>(bSnaps.size(), 64); i++)
      w.writeBoat(bSnaps[i]);
    broadcast(Channel::Unreliable, w.buf);
  }
}

void GameServer::tickOnce(float dt) {
  std::lock_guard<std::mutex> lock(stateMutex);
  processEvents();

  tickCount++;
  if (!cfg.timePaused && cfg.dayLengthMinutes > 0.f)
    timeOfDay = std::fmod(timeOfDay + dt * 24.f / (cfg.dayLengthMinutes * 60.f), 24.f);

  const float daylight = skyAt(timeOfDay).daylight;

  // Tick boats first so seated players inherit updated boat seat position this tick.
  boats.update(dt, world);

  // Tick player vitals & dropped item pickup.
  std::vector<glm::vec3> playerPositions;
  for (auto &[peer, p] : sessions) {
    if (!p.authenticated)
      continue;
    if (const BoatSnapshot *riding = boats.boatForRider(p.id)) {
      p.feet = boats.riderSeatFeet(*riding);
      p.lastFeet = p.feet;
      p.onGround = true;
      p.inWater = false;
      p.eyesUnderwater = false;
      p.sprinting = false;
      p.vitals.trackingFall = false;
    }
    if (!p.vitals.dead)
      playerPositions.push_back(p.feet);

    const glm::vec2 dh{p.feet.x - p.lastFeet.x, p.feet.z - p.lastFeet.z};
    const float moved = glm::length(dh);
    p.lastFeet = p.feet;

    const BlockState feetBlock = world.blockAtPosition(p.feet - glm::vec3{0.f, 0.3f, 0.f});
    const BlockState bodyBlock = world.blockAtPosition(p.feet - glm::vec3{0.f, 1.0f, 0.f});
    const bool inLava = isLava(feetBlock) || isLava(bodyBlock);

    const float prevHealth = p.vitals.health;
    const float prevHunger = p.vitals.hunger;
    const float prevBreath = p.vitals.breath;
    const auto res = p.vitals.tick(dt, p.creative, p.feet, p.onGround, p.inWater, p.eyesUnderwater, inLava, moved,
                                   p.sprinting, p.inventory.totalArmorPoints());
    if (res.armorDamaged)
      p.inventory.damageArmor(1);
    if (res.diedThisTick) {
      boats.dismount(p.id);
      returnCraftingGridToPlayer(p);
      p.openContainer = OpenContainerKind::None;
      for (const auto &item : p.inventory.takeAllItems()) {
        droppedItems.spawn(item, p.feet - glm::vec3{0.f, 0.8f, 0.f},
                           {randRange(rngState, -2.5f, 2.5f), -3.5f, randRange(rngState, -2.5f, 2.5f)}, 0.6f);
      }
      broadcastChat("Server", p.name + " " + damageCauseText(res.damageSource));
      sendContainerState(p);
      sendSelfState(p);
    } else if (res.damageDealt > 0.f || std::abs(p.vitals.health - prevHealth) > 0.01f ||
               std::abs(p.vitals.hunger - prevHunger) > 0.05f || std::abs(p.vitals.breath - prevBreath) > 0.2f ||
               (tickCount % 10 == 0)) {
      sendSelfState(p);
    }

    if (!p.vitals.dead) {
      const glm::vec3 centre = p.feet - glm::vec3{0.f, 0.9f, 0.f};
      if (droppedItems.collectForPlayer(dt, centre, p.inventory))
        sendSelfState(p);
    }
  }

  // Tick furnaces & broadcast lit transitions + viewer updates.
  blockEntities.tickAll(
      dt,
      [&](glm::ivec3 pos, bool nowLit) {
        const BlockState next = nowLit ? BlockState::FURNACE_LIT : BlockState::FURNACE;
        const BlockState cur = world.getBlock(pos.x, pos.y, pos.z);
        if (cur == BlockState::FURNACE || cur == BlockState::FURNACE_LIT) {
          world.setBlock(pos, next);
          broadcastBlockUpdate(pos, next);
        }
      },
      [&](glm::ivec3 pos) {
        if (tickCount % 4 == 0)
          syncContainerViewers(pos);
      });

  // Tick falling blocks (sand/gravel) and flowing water/lava + water-lava reactions.
  {
    std::vector<std::pair<glm::ivec3, BlockState>> physEdits;
    std::vector<std::pair<glm::vec3, ItemStack>> physDrops;
    blockPhysics.tick(dt, world, physEdits, physDrops);
    for (const auto &[epos, estate] : physEdits)
      broadcastBlockUpdate(epos, estate);
    for (const auto &[dpos, dstack] : physDrops) {
      droppedItems.spawn(dstack, dpos,
                         {randRange(rngState, -1.2f, 1.2f), -2.5f, randRange(rngState, -1.2f, 1.2f)}, 0.25f);
    }
  }

  droppedItems.update(dt, world);
  mobs.update(dt, world, playerPositions, daylight);

  broadcastSnapshots();

  // Periodic world time sync (every 2 seconds).
  timeSyncTimer += dt;
  if (timeSyncTimer >= 2.f) {
    timeSyncTimer = 0.f;
    ByteWriter w;
    w.writeU8(static_cast<uint8_t>(PacketType::S2C_WorldTime));
    w.writeF32(timeOfDay);
    broadcast(Channel::Unreliable, w.buf);
  }

  // Periodic autosave.
  if (cfg.autosaveSeconds > 0.f && !cfg.worldDir.empty()) {
    autosaveTimer += dt;
    if (autosaveTimer >= cfg.autosaveSeconds) {
      autosaveTimer = 0.f;
      saveWorldLocked();
    }
  }
}

} // namespace lve
