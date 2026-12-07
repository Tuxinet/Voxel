#include "game_server.hpp"

#include "binary_codec.hpp"
#include "game/portal_utils.hpp"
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

GameServer::GameServer(ServerConfig config) : cfg{std::move(config)}, timeOfDay{cfg.initialTimeOfDay} {
  weather.setMode(cfg.initialWeatherMode);
  dimensions[static_cast<size_t>(Dimension::Overworld)] =
      std::make_unique<DimensionState>(cfg.seed, Dimension::Overworld);
  dimensions[static_cast<size_t>(Dimension::BallefarGarage)] =
      std::make_unique<DimensionState>(cfg.seed, Dimension::BallefarGarage);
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

std::vector<uint8_t> GameServer::worldTimePacket() const {
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::S2C_WorldTime));
  w.writeF32(timeOfDay);
  w.writeBool(cfg.timePaused);
  w.writeF32(cfg.dayLengthMinutes);
  w.writeU64(tickCount);
  w.writeU64(static_cast<uint64_t>(dayCount));
  return w.buf;
}

std::vector<uint8_t> GameServer::weatherPacket() const {
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::S2C_Weather));
  w.writeU8(static_cast<uint8_t>(weather.kind()));
  w.writeU8(static_cast<uint8_t>(weather.mode()));
  return w.buf;
}

void GameServer::ignite(glm::ivec3 pos) {
  if (fires.size() >= MAX_FIRES)
    return;
  ServerWorld &world = overworld().world;
  world.setBlock(pos, BlockState::FIRE);
  broadcastBlockUpdate(Dimension::Overworld, pos, BlockState::FIRE);
  // Rain shortens fires (they're mostly started during thunderstorms).
  const float rain = weatherLevels(weather.kind()).rain;
  fires.push_back({pos, randRange(rngState, 3.f, 8.f) * (1.f - 0.45f * rain), randRange(rngState, 0.4f, 0.9f)});
}

void GameServer::strikeLightning(glm::vec3 nearFeet, bool close) {
  ServerWorld &world = overworld().world;
  const float angle = randRange(rngState, 0.f, 6.2831853f);
  const float u = randRange(rngState, 0.f, 1.f);
  const float distance = close ? 6.f + 22.f * u : 24.f + 170.f * std::pow(u, 1.4f);
  const int32_t x = static_cast<int32_t>(std::floor(nearFeet.x + std::cos(angle) * distance));
  const int32_t z = static_cast<int32_t>(std::floor(nearFeet.z + std::sin(angle) * distance));
  int32_t y = 0;
  BlockState hit = BlockState::AIR;
  for (; y < CHUNK_SIZE_Y; y++) {
    hit = world.getBlock(x, y, z);
    if (hit != BlockState::AIR)
      break;
  }
  if (y >= CHUNK_SIZE_Y)
    return;

  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::S2C_Lightning));
  w.writeVec3({static_cast<float>(x), y - 0.5f, static_cast<float>(z)});
  w.writeU32(static_cast<uint32_t>(randRange(rngState, 0.f, 16777215.f)));
  broadcastToDimension(Dimension::Overworld, Channel::Reliable, w.buf);

  // Effects: plants and leaves catch fire, otherwise a fire starts on top; grass is scorched to
  // dirt and sand sometimes fuses into glass. Water just takes it.
  if (isWater(hit) || isLava(hit))
    return;
  const glm::ivec3 pos{x, y, z};
  if (isFlammable(hit)) {
    ignite(pos);
    return;
  }
  if (hit == BlockState::GRASS || hit == BlockState::SNOWY_GRASS) {
    world.setBlock(pos, BlockState::DIRT);
    broadcastBlockUpdate(Dimension::Overworld, pos, BlockState::DIRT);
  } else if ((hit == BlockState::SAND || hit == BlockState::RED_SAND) && randRange(rngState, 0.f, 1.f) < 0.5f) {
    world.setBlock(pos, BlockState::GLASS);
    broadcastBlockUpdate(Dimension::Overworld, pos, BlockState::GLASS);
  }
  if (y > 0 && blockProperties(hit).solid && world.getBlock(x, y - 1, z) == BlockState::AIR)
    ignite({x, y - 1, z});
}

void GameServer::updateWeather(float dt) {
  if (weather.update(dt, [&] { return randRange(rngState, 0.f, 1.f); }))
    broadcast(Channel::Reliable, weatherPacket());

  // Lightning every few seconds during thunderstorms, near a random overworld player.
  if (weather.kind() == WeatherKind::Thunder) {
    lightningTimer -= dt;
    if (lightningTimer <= 0.f) {
      lightningTimer = randRange(rngState, 3.f, 11.f);
      std::vector<glm::vec3> players;
      for (const auto &[peer, p] : sessions)
        if (p.authenticated && p.dimension == Dimension::Overworld && !p.vitals.dead)
          players.push_back(p.feet);
      if (!players.empty()) {
        const size_t i = std::min(players.size() - 1, static_cast<size_t>(randRange(rngState, 0.f, 1.f) * players.size()));
        strikeLightning(players[i], randRange(rngState, 0.f, 1.f) < 0.15f);
      }
    }
  }

  // Fires: spread to flammable neighbours (less in rain), burn out to air, scorch grass below.
  if (fires.empty())
    return;
  ServerWorld &world = overworld().world;
  const float rain = weatherLevels(weather.kind()).rain;
  std::vector<glm::ivec3> spread;
  for (auto it = fires.begin(); it != fires.end();) {
    if (world.getBlock(it->pos.x, it->pos.y, it->pos.z) != BlockState::FIRE) { // put out (water, broken)
      it = fires.erase(it);
      continue;
    }
    it->spreadTimer -= dt;
    if (it->spreadTimer <= 0.f) {
      it->spreadTimer = randRange(rngState, 0.5f, 1.1f);
      static const glm::ivec3 NEIGHBOURS[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
      for (const glm::ivec3 &d : NEIGHBOURS) {
        const glm::ivec3 n = it->pos + d;
        if (isFlammable(world.getBlock(n.x, n.y, n.z)) && randRange(rngState, 0.f, 1.f) < 0.3f * (1.f - 0.6f * rain))
          spread.push_back(n);
      }
    }
    it->timeLeft -= dt;
    if (it->timeLeft <= 0.f) {
      world.setBlock(it->pos, BlockState::AIR);
      broadcastBlockUpdate(Dimension::Overworld, it->pos, BlockState::AIR);
      const glm::ivec3 below = it->pos + glm::ivec3{0, 1, 0}; // -Y is up: +1 is the block below
      const BlockState b = world.getBlock(below.x, below.y, below.z);
      if (b == BlockState::GRASS || b == BlockState::SNOWY_GRASS) {
        world.setBlock(below, BlockState::DIRT);
        broadcastBlockUpdate(Dimension::Overworld, below, BlockState::DIRT);
      }
      it = fires.erase(it);
      continue;
    }
    ++it;
  }
  for (const glm::ivec3 &n : spread)
    if (isFlammable(world.getBlock(n.x, n.y, n.z)))
      ignite(n);
}

void GameServer::loadWorldIfPresent() {
  if (cfg.worldDir.empty())
    return;
  WorldSaveData loaded;
  if (!loadWorldFromDirectory(cfg.worldDir, loaded))
    return;

  auto restoreDim = [&](DimensionState &ds, Dimension d,
                        const std::vector<std::pair<glm::ivec3, BlockState>> &edits,
                        BlockEntityMap &be, std::vector<DroppedItem> &drops,
                        const std::vector<BoatSnapshot> &bSnaps) {
    ds.villagers.reset();
    ds.transit.reset();
    ds.world.reset(loaded.seed, d);
    ds.rebuildSettlementSim(d);
    // Fires are transient (their timers aren't saved): a saved one is gone.
    auto withoutFire = edits;
    for (auto &[pos, state] : withoutFire)
      if (state == BlockState::FIRE)
        state = BlockState::AIR;
    ds.world.editsMut().applyBatch(withoutFire);
    ds.blockEntities = std::move(be);
    ds.droppedItems.clear();
    uint32_t maxDropId = 1;
    for (auto &dr : drops) {
      dr.id = maxDropId++;
      ds.droppedItems.allMut().push_back(dr);
    }
    ds.droppedItems.setNextId(maxDropId);
    ds.boats.restoreFromSnapshots(bSnaps);
  };

  restoreDim(dim(Dimension::Overworld), Dimension::Overworld, loaded.edits, loaded.blockEntities, loaded.droppedItems,
             loaded.boats);
  restoreDim(dim(Dimension::BallefarGarage), Dimension::BallefarGarage, loaded.garage.edits, loaded.garage.blockEntities,
             loaded.garage.droppedItems, loaded.garage.boats);

  if (!cfg.initialTimeOverridesSave)
    timeOfDay = loaded.timeOfDay;
  tickCount = loaded.tickCount;
  dayCount = loaded.dayCount;
  if (overworld().villagers)
    overworld().villagers->restoreDead(loaded.deadResidents);
  shopStock = std::move(loaded.shopStock);
  savedPlayers = std::move(loaded.players);
  std::cout << "[Server] Loaded world from " << cfg.worldDir << " (seed=" << loaded.seed
            << ", edits=" << loaded.edits.size() << ", garageEdits=" << loaded.garage.edits.size()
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
    rec.dimension = p.dimension;
    savedPlayers[p.name] = std::move(rec);
  }
  WorldSaveData data;
  data.seed = overworld().world.getSeed();
  data.timeOfDay = timeOfDay;
  data.tickCount = tickCount;
  data.dayCount = dayCount;
  data.edits = overworld().world.getEdits().snapshotAll();
  data.blockEntities = overworld().blockEntities;
  data.droppedItems = overworld().droppedItems.all();
  data.boats = overworld().boats.snapshots();
  data.players = savedPlayers;
  if (overworld().villagers)
    data.deadResidents = overworld().villagers->deadResidents();
  data.shopStock = shopStock;

  const auto &g = dim(Dimension::BallefarGarage);
  data.garage.edits = g.world.getEdits().snapshotAll();
  data.garage.blockEntities = g.blockEntities;
  data.garage.droppedItems = g.droppedItems.all();
  data.garage.boats = g.boats.snapshots();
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
                              it->second.inventory, it->second.dimension};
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
    overworld().mobs.spawnAt(MobKind::Ballefar, {43.f + 2.f * i, 140.5f - 0.001f, 44.f + i}, 3.6f + 0.4f * i);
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

void GameServer::broadcastToDimension(Dimension d, Channel channel, const std::vector<uint8_t> &payload,
                                      PeerId exclude) {
  for (const auto &[peer, p] : sessions) {
    if (!p.authenticated || p.dimension != d || peer == exclude)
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

void GameServer::broadcastBlockUpdate(Dimension d, glm::ivec3 pos, BlockState state) {
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::S2C_BlockUpdate));
  w.writeIVec3(pos);
  w.writeU16(static_cast<uint16_t>(state));
  broadcastToDimension(d, Channel::Reliable, w.buf);
}

void GameServer::sendEditsToPlayer(const PlayerSession &p, Dimension d) {
  const auto allEdits = dim(d).world.getEdits().snapshotAll();
  constexpr size_t BATCH = 150;
  for (size_t i = 0; i < allEdits.size(); i += BATCH) {
    const size_t cnt = std::min(BATCH, allEdits.size() - i);
    ByteWriter w;
    w.writeU8(static_cast<uint8_t>(PacketType::S2C_WorldEditsBatch));
    w.writeU16(static_cast<uint16_t>(cnt));
    for (size_t j = 0; j < cnt; j++) {
      w.writeIVec3(allEdits[i + j].first);
      w.writeU16(static_cast<uint16_t>(allEdits[i + j].second));
    }
    sendToPeer(p.peer, p.isLocal, Channel::Reliable, w.buf);
  }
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

void GameServer::sendKnockback(const PlayerSession &p, glm::vec3 velocityDelta) {
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::S2C_PlayerKnockback));
  w.writeVec3(velocityDelta);
  sendToPeer(p.peer, p.isLocal, Channel::Reliable, w.buf);
}

void GameServer::sendContainerState(const PlayerSession &p) {
  auto &ds = dim(p.dimension);
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::S2C_ContainerState));
  w.writeU8(static_cast<uint8_t>(p.openContainer));
  w.writeIVec3(p.containerPos);
  for (const auto &s : p.craftGrid)
    w.writeStack(s);
  if (p.openContainer == OpenContainerKind::Furnace) {
    const auto *be = ds.blockEntities.find(p.containerPos);
    w.writeFurnace(be ? be->furnace : FurnaceState{});
  } else if (p.openContainer == OpenContainerKind::Chest) {
    const auto *be = ds.blockEntities.find(p.containerPos);
    w.writeChest(be ? be->chest : ChestState{});
  }
  sendToPeer(p.peer, p.isLocal, Channel::Reliable, w.buf);
}

void GameServer::syncContainerViewers(Dimension d, glm::ivec3 pos) {
  for (const auto &[peer, p] : sessions) {
    if (!p.authenticated || p.dimension != d)
      continue;
    if ((p.openContainer == OpenContainerKind::Furnace || p.openContainer == OpenContainerKind::Chest) &&
        p.containerPos == pos) {
      sendContainerState(p);
    }
  }
}

void GameServer::sendTradeOffers(const PlayerSession &p) {
  if (p.openContainer != OpenContainerKind::Trade || p.tradeShopKind == ShopKind::None)
    return;
  std::vector<TradeOffer> offers = generateShopOffers(p.tradeShopKind, p.tradeSettlementSeed, p.tradeBuilding);
  auto &stock = shopStock[p.tradeShopKey];
  applyShopStock(offers, stock, dayCount);

  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::S2C_TradeOffers));
  w.writeU32(p.tradeMobId);
  w.writeU8(static_cast<uint8_t>(p.tradeShopKind));
  w.writeString(shopKindName(p.tradeShopKind));
  const uint8_t count = static_cast<uint8_t>(std::min<size_t>(offers.size(), 16));
  w.writeU8(count);
  for (uint8_t i = 0; i < count; i++)
    w.writeTradeOffer(offers[i]);
  sendToPeer(p.peer, p.isLocal, Channel::Reliable, w.buf);
}

void GameServer::sendRiderState(const PlayerSession &p) {
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::S2C_RiderState));
  w.writeBool(p.riding.riding);
  w.writeU64(p.riding.routeKey);
  w.writeI32(p.riding.vehicle);
  w.writeI32(p.riding.car);
  w.writeVec3(p.riding.seatOffset);
  sendToPeer(p.peer, p.isLocal, Channel::Reliable, w.buf);
}

void GameServer::returnCraftingGridToPlayer(PlayerSession &p) {
  auto &drops = dim(p.dimension).droppedItems;
  for (auto &s : p.craftGrid) {
    if (!s.empty()) {
      ItemStack rem = p.inventory.addItem(s);
      if (!rem.empty())
        drops.spawn(rem, p.feet - glm::vec3{0.f, 1.f, 0.f}, {randRange(rngState, -1.f, 1.f), -2.f, randRange(rngState, -1.f, 1.f)}, 0.5f);
      s.clear();
    }
  }
  if (!p.inventory.cursor.empty()) {
    ItemStack rem = p.inventory.addItem(p.inventory.cursor);
    if (!rem.empty())
      drops.spawn(rem, p.feet - glm::vec3{0.f, 1.f, 0.f}, {randRange(rngState, -1.f, 1.f), -2.f, randRange(rngState, -1.f, 1.f)}, 0.5f);
    p.inventory.cursor.clear();
  }
}

void GameServer::transferPlayerDimension(PlayerSession &p, Dimension targetDim, bool createReturnPortal) {
  if (p.dimension == targetDim)
    return;
  dim(p.dimension).boats.dismount(p.id);
  if (p.riding.riding) {
    p.riding = {};
    sendRiderState(p);
  }
  returnCraftingGridToPlayer(p);
  p.openContainer = OpenContainerKind::None;

  // 1:4 fast-travel ratio between Overworld and Ballefars Garasje.
  glm::ivec2 approxCol{0, 0};
  if (targetDim == Dimension::BallefarGarage) {
    approxCol = {static_cast<int32_t>(std::floor(p.feet.x / static_cast<float>(GARAGE_TRAVEL_SCALE))),
                 static_cast<int32_t>(std::floor(p.feet.z / static_cast<float>(GARAGE_TRAVEL_SCALE)))};
  } else {
    approxCol = {static_cast<int32_t>(std::round(p.feet.x)) * GARAGE_TRAVEL_SCALE,
                 static_cast<int32_t>(std::round(p.feet.z)) * GARAGE_TRAVEL_SCALE};
  }

  auto &dest = dim(targetDim);
  glm::vec3 destFeet{0.f};
  if (createReturnPortal) {
    std::vector<std::pair<glm::ivec3, BlockState>> portalEdits;
    destFeet = ensureReturnPortal(dest.world, approxCol, portalEdits);
    for (const auto &[epos, estate] : portalEdits)
      broadcastBlockUpdate(targetDim, epos, estate);
  } else {
    const glm::ivec2 col = (targetDim == Dimension::BallefarGarage) ? glm::ivec2{10, 10} : dest.world.findSpawnColumn();
    destFeet = spawnFeetFor(dest.world, col);
  }

  p.dimension = targetDim;
  p.feet = destFeet;
  p.lastFeet = destFeet;
  p.vitals.trackingFall = false;
  p.portalTimer = 0.f;
  p.portalCooldown = 4.f;

  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::S2C_ChangeDimension));
  w.writeU8(static_cast<uint8_t>(targetDim));
  w.writeI32(dest.world.getSeed());
  w.writeVec3(p.feet);
  w.writeVec3(p.rotation);
  sendToPeer(p.peer, p.isLocal, Channel::Reliable, w.buf);
  sendEditsToPlayer(p, targetDim);
  sendContainerState(p);
  sendSelfState(p);

  broadcastChat("Server", p.name + " entered " + dimensionName(targetDim));
}

void GameServer::handleDisconnect(PeerId peer) {
  auto it = sessions.find(peer);
  if (it == sessions.end())
    return;
  PlayerSession &p = it->second;
  if (p.authenticated) {
    dim(p.dimension).boats.dismount(p.id);
    returnCraftingGridToPlayer(p);
    SavedPlayerRecord rec{p.feet, p.rotation, p.creative, p.vitals, p.inventory, p.dimension};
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
  auto &blockEntities = dim(p.dimension).blockEntities;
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
      syncContainerViewers(p.dimension, p.containerPos);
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
      p.dimension = savedIt->second.dimension;
      p.feet = savedIt->second.feet;
      p.rotation = savedIt->second.rotation;
      p.creative = savedIt->second.creative;
      p.vitals = savedIt->second.vitals;
      p.inventory = savedIt->second.inventory;
    } else {
      p.dimension = Dimension::Overworld;
      p.feet = spawnFeetFor(overworld().world, overworld().world.findSpawnColumn());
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
      w.writeI32(overworld().world.getSeed());
      w.writeF32(timeOfDay);
      w.writeVec3(p.feet);
      w.writeVec3(p.rotation);
      w.writeBool(p.creative);
      w.writeU8(static_cast<uint8_t>(p.dimension));
      sendToPeer(peer, isLocal, Channel::Reliable, w.buf);
      sendToPeer(peer, isLocal, Channel::Reliable, worldTimePacket());
      sendToPeer(peer, isLocal, Channel::Reliable, weatherPacket());
    }

    // Stream existing block edits for the player's current dimension.
    sendEditsToPlayer(p, p.dimension);

    sendSelfState(p);
    broadcastChat("Server", p.name + " joined the game");
    std::cout << "[Server] Player joined: " << p.name << " (id=" << p.id << ", " << (isLocal ? "local" : udp.peerAddress(peer)) << ")" << std::endl;
    return;
  }

  if (!p.authenticated)
    return;

  auto &ds = dim(p.dimension);
  auto &world = ds.world;
  auto &blockEntities = ds.blockEntities;
  auto &blockPhysics = ds.blockPhysics;
  auto &droppedItems = ds.droppedItems;
  auto &mobs = ds.mobs;
  auto &boats = ds.boats;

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
    if (boats.boatForRider(p.id) != nullptr || p.riding.riding)
      break; // while mounted in a boat or transit vehicle, server drives feet position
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

    // Breaking a portal block or portal frame extinguishes connected GARAGE_PORTAL blocks.
    for (const auto &b : broken) {
      if (b.state == BlockState::GARAGE_PORTAL || isPortalFrame(b.state))
        extinguishConnectedPortals(world, b.pos, edits);
    }

    for (const auto &[epos, estate] : edits) {
      broadcastBlockUpdate(p.dimension, epos, estate);
      blockPhysics.notifyAround(world, epos);
    }

    for (const auto &b : broken) {
      // Drop any contents stored in a Furnace or Chest at this position.
      for (const auto &stored : blockEntities.remove(b.pos)) {
        droppedItems.spawn(stored, glm::vec3(b.pos),
                           {randRange(rngState, -1.8f, 1.8f), -3.f, randRange(rngState, -1.8f, 1.8f)}, 0.3f);
      }
      // Close any player's open container at that block in this dimension.
      for (auto &[op, other] : sessions) {
        if (other.dimension == p.dimension &&
            (other.openContainer == OpenContainerKind::Furnace || other.openContainer == OpenContainerKind::Chest ||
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
      broadcastBlockUpdate(p.dimension, pos, bot);
      broadcastBlockUpdate(p.dimension, above, top);
      blockPhysics.notifyAround(world, pos);
      blockPhysics.notifyAround(world, above);
      break;
    }

    // Furniture faces the player; road markings run along the view; a bed takes two cells (the
    // head one further away).
    {
      const float fx = std::sin(p.rotation.y), fz = std::cos(p.rotation.y);
      const bool alongX = std::abs(fx) > std::abs(fz);
      const int towardsPlayer = !alongX ? (fz >= 0.f ? 0 : 1) : (fx >= 0.f ? 2 : 3);
      if (alongX && placing == BlockState::ROAD_LINE_WHITE_Z)
        placing = BlockState::ROAD_LINE_WHITE_X;
      if (alongX && placing == BlockState::ROAD_LINE_YELLOW_Z)
        placing = BlockState::ROAD_LINE_YELLOW_X;
      if (alongX && placing == BlockState::CROSSWALK_Z)
        placing = BlockState::CROSSWALK_X;
      if (isFurniture(placing)) {
        const Furniture kind = furnitureKind(placing);
        placing = furnitureState(kind, towardsPlayer);
        if (kind == Furniture::BED_FOOT) {
          static constexpr int FX[4] = {0, 0, -1, 1}, FZ[4] = {-1, 1, 0, 0}; // front of each facing
          const glm::ivec3 headPos = pos - glm::ivec3{FX[towardsPlayer], 0, FZ[towardsPlayer]};
          const BlockState headCur = world.getBlock(headPos.x, headPos.y, headPos.z);
          if (headCur != BlockState::AIR && !isLiquid(headCur) && !isPlant(headCur))
            break;
          const BlockState head = furnitureState(Furniture::BED_HEAD, towardsPlayer);
          world.setBlock(pos, placing);
          world.setBlock(headPos, head);
          if (!p.creative) {
            p.inventory.consumeHeld(1);
            sendSelfState(p);
          }
          broadcastBlockUpdate(p.dimension, pos, placing);
          broadcastBlockUpdate(p.dimension, headPos, head);
          break;
        }
      }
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
    broadcastBlockUpdate(p.dimension, pos, placing);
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
      broadcastBlockUpdate(p.dimension, pos, toggled);
      blockPhysics.notifyAround(world, pos);
      const glm::ivec3 otherPos = pos + glm::ivec3{0, isDoorBottom(b) ? -1 : 1, 0};
      const BlockState other = world.getBlock(otherPos.x, otherPos.y, otherPos.z);
      if (isDoor(other)) {
        const BlockState otherToggled = doorToggle(other);
        world.setBlock(otherPos, otherToggled);
        broadcastBlockUpdate(p.dimension, otherPos, otherToggled);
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
    if (mobId & VillagerSim::ID_FLAG) {
      if (ds.villagers && ds.villagers->hit(mobId, p.feet, dmg, dayCount)) {
        if (!p.creative) {
          p.vitals.addExhaustion(0.1f);
          p.inventory.damageHeld(1);
          sendSelfState(p);
        }
      }
      break;
    }
    std::vector<ItemStack> loot;
    glm::vec3 deathPos{0.f};
    if (mobs.hit(mobId, p.feet, dmg, loot, deathPos, p.id)) {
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
    p.tradeMobId = 0;
    p.tradeShopKind = ShopKind::None;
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
    if (p.riding.riding) {
      p.riding = {};
      sendRiderState(p);
    }
    p.vitals.reset();
    p.portalTimer = 0.f;
    p.portalCooldown = 2.f;
    if (p.dimension != Dimension::Overworld) {
      p.dimension = Dimension::Overworld;
      p.feet = spawnFeetFor(overworld().world, overworld().world.findSpawnColumn());
      p.lastFeet = p.feet;
      ByteWriter w;
      w.writeU8(static_cast<uint8_t>(PacketType::S2C_ChangeDimension));
      w.writeU8(static_cast<uint8_t>(Dimension::Overworld));
      w.writeI32(overworld().world.getSeed());
      w.writeVec3(p.feet);
      w.writeVec3(p.rotation);
      sendToPeer(p.peer, p.isLocal, Channel::Reliable, w.buf);
      sendEditsToPlayer(p, Dimension::Overworld);
    } else {
      p.feet = spawnFeetFor(overworld().world, overworld().world.findSpawnColumn());
      p.lastFeet = p.feet;
      sendTeleport(p, p.feet, p.rotation);
    }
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
    for (size_t di = 0; di < static_cast<size_t>(Dimension::Count); di++) {
      const auto d = static_cast<Dimension>(di);
      auto &dsReset = dim(d);
      dsReset.villagers.reset();
      dsReset.transit.reset();
      dsReset.world.reset(newSeed, d);
      dsReset.rebuildSettlementSim(d);
      dsReset.blockEntities.clear();
      dsReset.blockPhysics.clear();
      dsReset.droppedItems.clear();
      dsReset.mobs.clear();
      dsReset.boats.clear();
    }
    dayCount = 0;
    shopStock.clear();
    savedPlayers.clear();
    const glm::vec3 sp = spawnFeetFor(overworld().world, overworld().world.findSpawnColumn());
    for (auto &[op, other] : sessions) {
      if (!other.authenticated)
        continue;
      other.dimension = Dimension::Overworld;
      other.portalTimer = 0.f;
      other.portalCooldown = 0.f;
      other.vitals.reset();
      other.inventory.clear();
      other.craftGrid.fill({});
      other.openContainer = OpenContainerKind::None;
      other.riding = {};
      other.feet = sp;
      other.lastFeet = sp;
      ByteWriter w;
      w.writeU8(static_cast<uint8_t>(PacketType::S2C_WorldReset));
      w.writeI32(newSeed);
      w.writeVec3(sp);
      sendToPeer(other.peer, other.isLocal, Channel::Reliable, w.buf);
      sendRiderState(other);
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
    if (p.riding.riding) {
      p.riding = {};
      sendRiderState(p);
    }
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
    broadcast(Channel::Reliable, worldTimePacket());
    break;
  }

  case PacketType::C2S_AdminSetWeather: {
    if (!p.isLocal)
      break;
    const uint8_t mode = r.readU8();
    const bool strike = r.readBool();
    if (!r.ok() || mode >= static_cast<uint8_t>(WeatherMode::Count))
      break;
    weather.setMode(static_cast<WeatherMode>(mode));
    weather.update(0.f, [&] { return randRange(rngState, 0.f, 1.f); });
    broadcast(Channel::Reliable, weatherPacket());
    if (strike && p.dimension == Dimension::Overworld)
      strikeLightning(p.feet, true);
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
        broadcastBlockUpdate(p.dimension, pos, BlockState::AIR);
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
        broadcastBlockUpdate(p.dimension, pos, placed);
        blockPhysics.notifyAround(world, pos);
        if (!p.creative) {
          held = ItemStack::make(ItemId::BUCKET, 1);
          sendSelfState(p);
        }
      }
    }
    break;
  }

  case PacketType::C2S_UseLighter: {
    const glm::ivec3 insidePos = r.readIVec3();
    if (!r.ok() || p.vitals.dead)
      break;
    const glm::vec3 eye = p.feet - glm::vec3{0.f, EYE_HEIGHT, 0.f};
    if (!p.creative && glm::distance(eye, glm::vec3(insidePos)) > MAX_INTERACT_REACH + 1.f)
      break;
    if (p.inventory.held().id != ItemId::RED_LIGHTER)
      break;
    std::vector<std::pair<glm::ivec3, BlockState>> portalEdits;
    if (tryIgniteGaragePortal(world, insidePos, portalEdits)) {
      for (const auto &[epos, estate] : portalEdits)
        broadcastBlockUpdate(p.dimension, epos, estate);
      if (!p.creative) {
        p.inventory.damageHeld(1);
        sendSelfState(p);
      }
      broadcastChat("Server", p.name + " lit a portal to Ballefars Garasje!");
    }
    break;
  }

  case PacketType::C2S_AdminSwitchDimension: {
    const uint8_t dimIdx = r.readU8();
    if (!r.ok() || !p.isLocal || dimIdx >= static_cast<uint8_t>(Dimension::Count))
      break;
    const auto target = static_cast<Dimension>(dimIdx);
    if (target != p.dimension)
      transferPlayerDimension(p, target, true);
    break;
  }

  case PacketType::C2S_InteractMob: {
    const uint32_t mobId = r.readU32();
    if (!r.ok() || p.vitals.dead || !(mobId & VillagerSim::ID_FLAG) || !ds.villagers)
      break;
    const auto info = ds.villagers->info(mobId);
    if (!info || !info->atCounter || !info->settlement || info->building < 0)
      break;
    if (glm::distance(p.feet, info->feet) > 4.2f)
      break;
    const ShopKind sk = effectiveShopKind(info->shop, info->buildingType);
    if (sk == ShopKind::None)
      break;
    returnCraftingGridToPlayer(p);
    p.openContainer = OpenContainerKind::Trade;
    p.tradeMobId = mobId;
    p.tradeShopKind = sk;
    p.tradeSettlementSeed = info->settlement->seed;
    p.tradeBuilding = info->building;
    p.tradeShopKey = shopStorageKey(info->settlement->seed, info->building);
    sendTradeOffers(p);
    break;
  }

  case PacketType::C2S_Trade: {
    const uint8_t offerIdx = r.readU8();
    if (!r.ok() || p.vitals.dead || p.openContainer != OpenContainerKind::Trade || !ds.villagers)
      break;
    const auto info = ds.villagers->info(p.tradeMobId);
    if (!info || !info->atCounter || glm::distance(p.feet, info->feet) > 4.8f) {
      p.openContainer = OpenContainerKind::None;
      p.tradeMobId = 0;
      p.tradeShopKind = ShopKind::None;
      sendContainerState(p);
      break;
    }
    std::vector<TradeOffer> offers = generateShopOffers(p.tradeShopKind, p.tradeSettlementSeed, p.tradeBuilding);
    auto &stock = shopStock[p.tradeShopKey];
    applyShopStock(offers, stock, dayCount);
    if (offerIdx >= offers.size() || offers[offerIdx].remaining == 0)
      break;
    if (!executeTrade(p.inventory, offers[offerIdx]))
      break;
    stock.used[offerIdx]++;
    sendSelfState(p);
    // Sync updated stock to all players viewing this shop.
    for (const auto &[op, other] : sessions) {
      if (other.authenticated && other.dimension == p.dimension &&
          other.openContainer == OpenContainerKind::Trade && other.tradeShopKey == p.tradeShopKey) {
        sendTradeOffers(other);
      }
    }
    break;
  }

  case PacketType::C2S_VehicleBoard: {
    const uint64_t routeKey = r.readU64();
    const int32_t vehicle = r.readI32();
    const int32_t car = r.readI32();
    if (!r.ok() || p.vitals.dead || p.riding.riding || !ds.transit)
      break;
    std::vector<const TransitRoute *> tmpRoutes;
    ds.transit->routesNear({p.feet.x, p.feet.z}, 160.f, tmpRoutes);
    const TransitRoute *rt = ds.transit->route(routeKey);
    if (!rt || vehicle < 0 || vehicle >= rt->vehicles || car < 0 || car >= rt->cars)
      break;
    const double now = transitClock();
    const VehiclePose vp = TransitNetwork::pose(*rt, vehicle, now);
    if (vp.stop < 0)
      break; // must be stopped at a station / gate
    const glm::mat4 inv = glm::inverse(TransitNetwork::carTransform(*rt, vp, car));
    const glm::vec3 localP = glm::vec3(inv * glm::vec4(p.feet, 1.f));
    const float hw = rt->carWidth * 0.5f;
    const float ch = TransitNetwork::carHeight(rt->kind);
    const glm::vec3 clamped{std::clamp(localP.x, -hw, hw), std::clamp(localP.y, -ch, 0.f),
                            std::clamp(localP.z, -rt->carLength, 0.f)};
    if (glm::length(localP - clamped) > 6.5f)
      break;
    boats.dismount(p.id);
    if (p.openContainer != OpenContainerKind::None) {
      returnCraftingGridToPlayer(p);
      p.openContainer = OpenContainerKind::None;
      sendContainerState(p);
    }
    const float seatY = rt->kind == VehicleKind::Plane ? -0.35f : -0.15f;
    const float seatX = (p.id & 1u) ? 0.45f : -0.45f;
    const float seatZ = -std::clamp(2.5f + static_cast<float>((p.id % 3u) * 2u), 1.5f, rt->carLength - 1.5f);
    p.riding = RiderState{true, routeKey, vehicle, car, {seatX, seatY, seatZ}};
    p.feet = TransitNetwork::riderWorldFeet(*rt, p.riding, now);
    p.lastFeet = p.feet;
    p.vitals.trackingFall = false;
    sendRiderState(p);
    break;
  }

  case PacketType::C2S_VehicleLeave: {
    if (!p.riding.riding)
      break;
    const TransitRoute *rt = ds.transit ? ds.transit->route(p.riding.routeKey) : nullptr;
    if (!rt) {
      p.riding = {};
      sendRiderState(p);
      break;
    }
    const double now = transitClock();
    const VehiclePose vp = TransitNetwork::pose(*rt, p.riding.vehicle, now);
    if (vp.stop < 0)
      break; // cannot leave while moving (planes only at gates, trains/subways only at stops)
    const glm::mat4 m = TransitNetwork::carTransform(*rt, vp, p.riding.car);
    const glm::vec3 center = glm::vec3(m * glm::vec4(0.f, 0.f, -rt->carLength * 0.5f, 1.f));
    glm::vec3 right = glm::vec3(m * glm::vec4(1.f, 0.f, 0.f, 0.f));
    right.y = 0.f;
    if (glm::length(right) < 1e-4f)
      right = {1.f, 0.f, 0.f};
    else
      right = glm::normalize(right);

    glm::vec3 exitFeet = center + right * (rt->carWidth * 0.5f + 1.5f);
    bool foundPlatform = false;
    const int baseY = static_cast<int>(std::floor(center.y + 0.5f));
    for (float dist : {rt->carWidth * 0.5f + 1.4f, rt->carWidth * 0.5f + 2.2f, rt->carWidth * 0.5f + 3.0f}) {
      for (float side : {1.f, -1.f}) {
        const glm::vec3 cand = center + right * (side * dist);
        const int bx = static_cast<int>(std::floor(cand.x + 0.5f));
        const int bz = static_cast<int>(std::floor(cand.z + 0.5f));
        for (int dy : {0, -1, 1}) {
          const int by = baseY + dy;
          if (by < 2 || by >= CHUNK_SIZE_Y - 2)
            continue;
          const bool floorSolid = blockProperties(world.getBlock(bx, by + 1, bz)).solid;
          const bool feetFree = !blockProperties(world.getBlock(bx, by, bz)).solid;
          const bool headFree = !blockProperties(world.getBlock(bx, by - 1, bz)).solid;
          if (floorSolid && feetFree && headFree) {
            exitFeet = {static_cast<float>(bx), static_cast<float>(by + 1) - 0.5f - 0.001f, static_cast<float>(bz)};
            foundPlatform = true;
            break;
          }
        }
        if (foundPlatform)
          break;
      }
      if (foundPlatform)
        break;
    }
    if (!foundPlatform) {
      const int bx = static_cast<int>(std::floor(exitFeet.x + 0.5f));
      const int bz = static_cast<int>(std::floor(exitFeet.z + 0.5f));
      exitFeet = spawnFeetFor(world, {bx, bz});
    }
    p.riding = {};
    p.feet = exitFeet;
    p.lastFeet = exitFeet;
    p.vitals.trackingFall = false;
    sendRiderState(p);
    sendTeleport(p, p.feet, p.rotation);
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
  for (size_t di = 0; di < static_cast<size_t>(Dimension::Count); di++) {
    const auto d = static_cast<Dimension>(di);
    const auto &ds = dim(d);

    std::vector<const PlayerSession *> active;
    for (const auto &[peer, p] : sessions) {
      if (p.authenticated && p.dimension == d)
        active.push_back(&p);
    }
    if (active.empty())
      continue;

    // 1. Remote player snapshots (each player receives all OTHER players in the same dimension).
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

    // 2. Mob snapshots (mobs + materialised villagers), per player: the nearest ones only, split
    // into small self-contained unreliable packets (a city street can have hundreds of villagers;
    // one big reliable message per tick fell behind and the client saw a handful). The client
    // drops a mob when it hasn't been in any packet for a while.
    {
      auto snaps = ds.mobs.snapshots();
      std::vector<const IRect *> indoor(snaps.size(), nullptr);
      if (ds.villagers) {
        auto vs = ds.villagers->snapshots();
        snaps.insert(snaps.end(), vs.begin(), vs.end());
        const auto plots = ds.villagers->indoorPlots();
        indoor.insert(indoor.end(), plots.begin(), plots.end());
      }
      constexpr size_t MAX_MOBS_PER_PLAYER = 150;
      constexpr size_t MOBS_PER_PACKET = 18; // ~46 bytes each: stays within one UDP fragment
      constexpr float MOB_SYNC_RADIUS = 128.f;
      std::vector<std::pair<float, size_t>> order;
      for (const auto &[peer, recipient] : sessions) {
        if (!recipient.authenticated || recipient.dimension != d)
          continue;
        order.clear();
        for (size_t i = 0; i < snaps.size(); i++) {
          const float dist = glm::length(glm::vec2(snaps[i].feet.x - recipient.feet.x, snaps[i].feet.z - recipient.feet.z));
          // Same priority as the villager selection: other storeys are mostly hidden.
          if (dist < MOB_SYNC_RADIUS)
            order.push_back({dist + std::abs(snaps[i].feet.y - recipient.feet.y) * 4.f +
                                 VillagerSim::hiddenPenalty(indoor[i], recipient.feet),
                             i});
        }
        std::sort(order.begin(), order.end());
        if (order.size() > MAX_MOBS_PER_PLAYER)
          order.resize(MAX_MOBS_PER_PLAYER);
        for (size_t first = 0; first < std::max<size_t>(order.size(), 1); first += MOBS_PER_PACKET) {
          const size_t count = std::min(MOBS_PER_PACKET, order.size() - std::min(first, order.size()));
          ByteWriter w;
          w.writeU8(static_cast<uint8_t>(PacketType::S2C_MobSnapshots));
          w.writeU16(static_cast<uint16_t>(count));
          for (size_t k = 0; k < count; k++)
            w.writeMob(snaps[order[first + k].second]);
          sendToPeer(peer, recipient.isLocal, Channel::Unreliable, w.buf);
          if (order.empty())
            break;
        }
      }
    }

    // 3. Dropped item snapshots (per dimension).
    {
      const auto &drops = ds.droppedItems.all();
      ByteWriter w;
      w.writeU8(static_cast<uint8_t>(PacketType::S2C_DroppedItems));
      w.writeU16(static_cast<uint16_t>(std::min<size_t>(drops.size(), 96)));
      for (size_t i = 0; i < std::min<size_t>(drops.size(), 96); i++)
        w.writeDroppedItem(drops[i]);
      broadcastToDimension(d, Channel::Unreliable, w.buf);
    }

    // 4. Boat snapshots (per dimension).
    {
      const auto bSnaps = ds.boats.snapshots();
      ByteWriter w;
      w.writeU8(static_cast<uint8_t>(PacketType::S2C_BoatSnapshots));
      w.writeU16(static_cast<uint16_t>(std::min<size_t>(bSnaps.size(), 64)));
      for (size_t i = 0; i < std::min<size_t>(bSnaps.size(), 64); i++)
        w.writeBoat(bSnaps[i]);
      broadcastToDimension(d, Channel::Unreliable, w.buf);
    }
  }
}

void GameServer::tickOnce(float dt) {
  std::lock_guard<std::mutex> lock(stateMutex);
  processEvents();

  tickCount++;
  if (!cfg.timePaused && cfg.dayLengthMinutes > 0.f) {
    const float nextTod = timeOfDay + dt * 24.f / (cfg.dayLengthMinutes * 60.f);
    if (nextTod >= 24.f)
      dayCount += static_cast<int64_t>(std::floor(nextTod / 24.f));
    timeOfDay = std::fmod(nextTod, 24.f);
  }

  const float daylight = skyAt(timeOfDay).daylight;
  updateWeather(dt);
  const double now = transitClock();
  const double dayLength = std::max(1.0, static_cast<double>(cfg.dayLengthMinutes) * 60.0);
  const double dayStart = now - (static_cast<double>(timeOfDay) / 24.0) * dayLength;

  // Tick boats in each dimension first so seated players inherit updated boat seat position.
  for (size_t di = 0; di < static_cast<size_t>(Dimension::Count); di++) {
    auto &ds = dim(static_cast<Dimension>(di));
    ds.boats.update(dt, ds.world);
  }

  // Tick player vitals, portal travel, and dropped item pickup.
  std::array<std::vector<MobPlayerTarget>, static_cast<size_t>(Dimension::Count)> dimPlayers;
  std::vector<std::pair<PeerId, Dimension>> pendingTransfers;

  for (auto &[peer, p] : sessions) {
    if (!p.authenticated)
      continue;
    auto &ds = dim(p.dimension);
    if (const BoatSnapshot *riding = ds.boats.boatForRider(p.id)) {
      p.feet = ds.boats.riderSeatFeet(*riding);
      p.lastFeet = p.feet;
      p.onGround = true;
      p.inWater = false;
      p.eyesUnderwater = false;
      p.sprinting = false;
      p.vitals.trackingFall = false;
    } else if (p.riding.riding && ds.transit) {
      if (const TransitRoute *rt = ds.transit->route(p.riding.routeKey)) {
        p.feet = TransitNetwork::riderWorldFeet(*rt, p.riding, now);
        p.lastFeet = p.feet;
        p.onGround = true;
        p.inWater = false;
        p.eyesUnderwater = false;
        p.sprinting = false;
        p.vitals.trackingFall = false;
      } else {
        p.riding = {};
        sendRiderState(p);
      }
    }

    p.portalCooldown = std::max(0.f, p.portalCooldown - dt);
    const BlockState feetBlock = ds.world.blockAtPosition(p.feet - glm::vec3{0.f, 0.3f, 0.f});
    const BlockState bodyBlock = ds.world.blockAtPosition(p.feet - glm::vec3{0.f, 1.0f, 0.f});
    const bool inPortal = !p.vitals.dead && (feetBlock == BlockState::GARAGE_PORTAL || bodyBlock == BlockState::GARAGE_PORTAL);
    if (inPortal && p.portalCooldown <= 0.f) {
      p.portalTimer += dt;
      if (p.portalTimer >= 1.2f) {
        const Dimension dest =
            (p.dimension == Dimension::Overworld) ? Dimension::BallefarGarage : Dimension::Overworld;
        pendingTransfers.emplace_back(peer, dest);
        continue;
      }
    } else if (!inPortal) {
      p.portalTimer = 0.f;
    }

    if (!p.vitals.dead)
      dimPlayers[static_cast<size_t>(p.dimension)].push_back(MobPlayerTarget{p.id, p.feet, p.creative});

    const glm::vec2 dh{p.feet.x - p.lastFeet.x, p.feet.z - p.lastFeet.z};
    const float moved = glm::length(dh);
    p.lastFeet = p.feet;

    const bool inLava = isLava(feetBlock) || isLava(bodyBlock);

    const float prevHealth = p.vitals.health;
    const float prevHunger = p.vitals.hunger;
    const float prevBreath = p.vitals.breath;
    const auto res = p.vitals.tick(dt, p.creative, p.feet, p.onGround, p.inWater, p.eyesUnderwater, inLava, moved,
                                   p.sprinting, p.inventory.totalArmorPoints());
    if (res.armorDamaged)
      p.inventory.damageArmor(1);
    if (res.diedThisTick) {
      ds.boats.dismount(p.id);
      if (p.riding.riding) {
        p.riding = {};
        sendRiderState(p);
      }
      returnCraftingGridToPlayer(p);
      p.openContainer = OpenContainerKind::None;
      for (const auto &item : p.inventory.takeAllItems()) {
        ds.droppedItems.spawn(item, p.feet - glm::vec3{0.f, 0.8f, 0.f},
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
      if (ds.droppedItems.collectForPlayer(dt, centre, p.inventory))
        sendSelfState(p);
    }
  }

  for (const auto &[peer, destDim] : pendingTransfers) {
    if (auto it = sessions.find(peer); it != sessions.end() && it->second.authenticated)
      transferPlayerDimension(it->second, destDim, true);
  }

  // Tick furnaces, block physics, dropped items, and mobs in each dimension.
  for (size_t di = 0; di < static_cast<size_t>(Dimension::Count); di++) {
    const auto d = static_cast<Dimension>(di);
    auto &ds = dim(d);
    const float dimDaylight = (d == Dimension::BallefarGarage) ? 0.f : daylight;

    ds.blockEntities.tickAll(
        dt,
        [&](glm::ivec3 pos, bool nowLit) {
          const BlockState next = nowLit ? BlockState::FURNACE_LIT : BlockState::FURNACE;
          const BlockState cur = ds.world.getBlock(pos.x, pos.y, pos.z);
          if (cur == BlockState::FURNACE || cur == BlockState::FURNACE_LIT) {
            ds.world.setBlock(pos, next);
            broadcastBlockUpdate(d, pos, next);
          }
        },
        [&](glm::ivec3 pos) {
          if (tickCount % 4 == 0)
            syncContainerViewers(d, pos);
        });

    {
      std::vector<std::pair<glm::ivec3, BlockState>> physEdits;
      std::vector<std::pair<glm::vec3, ItemStack>> physDrops;
      ds.blockPhysics.tick(dt, ds.world, physEdits, physDrops);
      for (const auto &[epos, estate] : physEdits)
        broadcastBlockUpdate(d, epos, estate);
      for (const auto &[dpos, dstack] : physDrops) {
        ds.droppedItems.spawn(dstack, dpos,
                              {randRange(rngState, -1.2f, 1.2f), -2.5f, randRange(rngState, -1.2f, 1.2f)}, 0.25f);
      }
    }

    ds.droppedItems.update(dt, ds.world);

    std::vector<MobAttackEvent> attacks;
    ds.mobs.update(dt, ds.world, dimPlayers[di], dimDaylight, &attacks);
    for (const auto &atk : attacks) {
      for (auto &[peer, p] : sessions) {
        if (!p.authenticated || p.id != atk.playerId || p.dimension != d || p.creative || p.vitals.dead)
          continue;
        bool armDmg = false;
        const float dealt = p.vitals.applyDamage(atk.damage, DamageSource::Combat, p.inventory.totalArmorPoints(), armDmg);
        if (dealt > 0.f) {
          if (armDmg)
            p.inventory.damageArmor(1);
          sendKnockback(p, atk.knockback);
          if (p.vitals.dead) {
            ds.boats.dismount(p.id);
            returnCraftingGridToPlayer(p);
            p.openContainer = OpenContainerKind::None;
            for (const auto &item : p.inventory.takeAllItems()) {
              ds.droppedItems.spawn(item, p.feet - glm::vec3{0.f, 0.8f, 0.f},
                                    {randRange(rngState, -2.5f, 2.5f), -3.5f, randRange(rngState, -2.5f, 2.5f)}, 0.6f);
            }
            broadcastChat("Server", p.name + " was bonked by " + MobSim::displayName(atk.attackerKind));
            sendContainerState(p);
          }
          sendSelfState(p);
        }
        break;
      }
    }

    if (ds.villagers) {
      std::vector<glm::vec3> pFeet;
      pFeet.reserve(dimPlayers[di].size());
      for (const auto &pt : dimPlayers[di])
        pFeet.push_back(pt.feet);
      std::vector<std::pair<glm::ivec3, BlockState>> vEdits;
      ds.villagers->update(dt, pFeet, now, dayStart, dayLength, dayCount, vEdits);
      for (const auto &[epos, estate] : vEdits)
        broadcastBlockUpdate(d, epos, estate);
    }
  }

  broadcastSnapshots();

  // Periodic world time sync (every 2 seconds).
  timeSyncTimer += dt;
  if (timeSyncTimer >= 2.f) {
    timeSyncTimer = 0.f;
    broadcast(Channel::Unreliable, worldTimePacket());
    broadcast(Channel::Unreliable, weatherPacket());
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
