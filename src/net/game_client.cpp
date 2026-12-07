#include "game_client.hpp"

#include "binary_codec.hpp"

// std
#include <algorithm>
#include <cmath>
#include <iostream>
#include <unordered_set>

namespace lve {

namespace {
float lerpAngle(float a, float b, float t) {
  constexpr float PI = 3.14159265358979323846f;
  constexpr float TWO_PI = 6.28318530717958647692f;
  float diff = std::fmod(b - a + PI, TWO_PI);
  if (diff < 0.f)
    diff += TWO_PI;
  diff -= PI;
  return a + diff * t;
}
} // namespace

void GameClient::disconnect() {
  if (localPair) {
    localPair->disconnect();
    localPair.reset();
  }
  udp.close();
  connState = State::Disconnected;
  remotes.clear();
  mobSnaps.clear();
  drops.clear();
  boatSnaps.clear();
  remoteTracks.clear();
  mobTracks.clear();
  mobLastSeen.clear();
  dropTracks.clear();
  boatTracks.clear();
  remoteSinceSnap = mobSinceSnap = dropSinceSnap = boatSinceSnap = 0.05f;
  containerKind = OpenContainerKind::None;
  craft.fill({});
  currentTradeMobId = 0;
  currentTradeShopKind = ShopKind::None;
  currentTradeTitle.clear();
  currentTradeOffers.clear();
  riderState = {};
  pendingBlockUpdates.clear();
  pendingWorldReset.reset();
  pendingTeleport.reset();
  pendingKnockback.reset();
  currentDimension = Dimension::Overworld;
  receivedTime = false;
  transitClock = 0.0;
  currentDayCount = 0;
}

void GameClient::connectLocal(std::shared_ptr<LocalTransportPair> pair, const std::string &username) {
  disconnect();
  localPair = std::move(pair);
  user = username.empty() ? "Player" : username;
  remoteAddr = "local";
  statusMsg = "Connecting...";
  connState = State::Connecting;
  connectTimer = 0.f;
  helloRetryTimer = 0.f;
  localPair->connect();
  sendHello();
}

bool GameClient::connectRemote(const std::string &host, uint16_t port, const std::string &username) {
  disconnect();
  user = username.empty() ? "Player" : username;
  remoteAddr = host + ":" + std::to_string(port);
  if (!udp.connect(host, port)) {
    connState = State::Failed;
    statusMsg = "Could not resolve or connect to " + remoteAddr;
    return false;
  }
  connState = State::Connecting;
  statusMsg = "Connecting to " + remoteAddr + "...";
  connectTimer = 0.f;
  helloRetryTimer = 0.f;
  sendHello();
  return true;
}

void GameClient::send(Channel channel, const std::vector<uint8_t> &payload) {
  if (localPair)
    localPair->sendToServer(payload);
  else if (udp.isOpen())
    udp.send(UdpTransport::SERVER_PEER_ID, channel, payload);
}

void GameClient::sendHello() {
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_Hello));
  w.writeU16(PROTOCOL_VERSION);
  w.writeString(user);
  send(Channel::Reliable, w.buf);
}

void GameClient::poll(float dt) {
  if (receivedTime) {
    transitClock += static_cast<double>(dt);
    if (!timePaused && dayLengthMinutes > 0.f) {
      const float nextTod = timeOfDay + dt * 24.f / (dayLengthMinutes * 60.f);
      if (nextTod >= 24.f)
        currentDayCount += static_cast<int64_t>(std::floor(nextTod / 24.f));
      timeOfDay = std::fmod(nextTod, 24.f);
    }
  }

  for (auto &line : chat)
    line.age += dt;
  if (chat.size() > 64)
    chat.erase(chat.begin(), chat.begin() + static_cast<ptrdiff_t>(chat.size() - 64));

  if (connState == State::Connecting) {
    connectTimer += dt;
    helloRetryTimer += dt;
    if (!localPair && helloRetryTimer >= 1.5f) {
      helloRetryTimer = 0.f;
      sendHello();
    }
    if (connectTimer >= 8.f) {
      statusMsg = "Connection timed out (" + remoteAddr + ")";
      disconnect();
      connState = State::Failed;
      return;
    }
  }

  std::vector<TransportEvent> events;
  if (localPair)
    localPair->pollClient(events);
  else if (udp.isOpen())
    udp.poll(events);

  for (const auto &ev : events) {
    if (ev.type == TransportEvent::Type::Disconnected) {
      statusMsg = "Disconnected from server";
      connState = State::Disconnected;
      remotes.clear();
      mobSnaps.clear();
      drops.clear();
      boatSnaps.clear();
      remoteTracks.clear();
      mobTracks.clear();
      mobLastSeen.clear();
      dropTracks.clear();
      boatTracks.clear();
      return;
    }
    if (ev.type == TransportEvent::Type::Packet)
      handlePacket(ev.payload);
  }

  updateEntityInterpolation(dt);
}

void GameClient::updateEntityInterpolation(float dt) {
  remoteSinceSnap = std::min(remoteSinceSnap + dt, 0.5f);
  mobSinceSnap = std::min(mobSinceSnap + dt, 0.5f);
  dropSinceSnap = std::min(dropSinceSnap + dt, 0.5f);
  boatSinceSnap = std::min(boatSinceSnap + dt, 0.5f);

  remotes.clear();
  remotes.reserve(remoteTracks.size());
  for (auto &[id, tr] : remoteTracks) {
    tr.elapsed += dt;
    const float t = tr.duration > 1e-4f ? std::clamp(tr.elapsed / tr.duration, 0.f, 1.f) : 1.f;
    tr.rendered = tr.target;
    tr.rendered.feet = glm::mix(tr.prev.feet, tr.target.feet, t);
    tr.rendered.yaw = lerpAngle(tr.prev.yaw, tr.target.yaw, t);
    tr.rendered.pitch = glm::mix(tr.prev.pitch, tr.target.pitch, t);
    tr.rendered.walkPhase = glm::mix(tr.prev.walkPhase, tr.target.walkPhase, t);
    tr.rendered.hurtTimer = std::max(0.f, glm::mix(tr.prev.hurtTimer, tr.target.hurtTimer, t));
    remotes.push_back(tr.rendered);
  }

  mobClock += dt;
  for (auto it = mobTracks.begin(); it != mobTracks.end();) {
    auto seen = mobLastSeen.find(it->first);
    if (seen == mobLastSeen.end() || mobClock - seen->second > MOB_TIMEOUT) {
      if (seen != mobLastSeen.end())
        mobLastSeen.erase(seen);
      it = mobTracks.erase(it);
    } else {
      ++it;
    }
  }
  mobSnaps.clear();
  mobSnaps.reserve(mobTracks.size());
  for (auto &[id, tr] : mobTracks) {
    tr.elapsed += dt;
    const float t = tr.duration > 1e-4f ? std::clamp(tr.elapsed / tr.duration, 0.f, 1.f) : 1.f;
    tr.rendered = tr.target;
    tr.rendered.feet = glm::mix(tr.prev.feet, tr.target.feet, t);
    tr.rendered.yaw = lerpAngle(tr.prev.yaw, tr.target.yaw, t);
    tr.rendered.headYaw = lerpAngle(tr.prev.headYaw, tr.target.headYaw, t);
    tr.rendered.walkPhase = glm::mix(tr.prev.walkPhase, tr.target.walkPhase, t);
    tr.rendered.lighterRaise = glm::mix(tr.prev.lighterRaise, tr.target.lighterRaise, t);
    tr.rendered.hurtTimer = std::max(0.f, glm::mix(tr.prev.hurtTimer, tr.target.hurtTimer, t));
    if (tr.prev.deathTimer >= 0.f && tr.target.deathTimer >= 0.f)
      tr.rendered.deathTimer = glm::mix(tr.prev.deathTimer, tr.target.deathTimer, t);
    mobSnaps.push_back(tr.rendered);
  }

  drops.clear();
  drops.reserve(dropTracks.size());
  for (auto &[id, tr] : dropTracks) {
    tr.elapsed += dt;
    const float t = tr.duration > 1e-4f ? std::clamp(tr.elapsed / tr.duration, 0.f, 1.f) : 1.f;
    tr.rendered = tr.target;
    tr.rendered.pos = glm::mix(tr.prev.pos, tr.target.pos, t);
    drops.push_back(tr.rendered);
  }

  boatSnaps.clear();
  boatSnaps.reserve(boatTracks.size());
  for (auto &[id, tr] : boatTracks) {
    tr.elapsed += dt;
    const float t = tr.duration > 1e-4f ? std::clamp(tr.elapsed / tr.duration, 0.f, 1.f) : 1.f;
    tr.rendered = tr.target;
    tr.rendered.pos = glm::mix(tr.prev.pos, tr.target.pos, t);
    tr.rendered.yaw = lerpAngle(tr.prev.yaw, tr.target.yaw, t);
    tr.rendered.paddlePhase = glm::mix(tr.prev.paddlePhase, tr.target.paddlePhase, t);
    tr.rendered.hurtTimer = std::max(0.f, glm::mix(tr.prev.hurtTimer, tr.target.hurtTimer, t));
    boatSnaps.push_back(tr.rendered);
  }
}

const BoatSnapshot *GameClient::mountedBoat() const {
  if (playerId == 0)
    return nullptr;
  for (const auto &b : boatSnaps) {
    if (b.riderPlayerId == playerId)
      return &b;
  }
  return nullptr;
}

void GameClient::handlePacket(const std::vector<uint8_t> &payload) {
  if (payload.empty())
    return;
  ByteReader r(payload);
  const auto type = static_cast<PacketType>(r.readU8());

  switch (type) {
  case PacketType::S2C_Welcome: {
    playerId = r.readU32();
    seed = r.readI32();
    timeOfDay = r.readF32();
    receivedTime = true;
    const glm::vec3 feet = r.readVec3();
    const glm::vec3 rot = r.readVec3();
    creative = r.readBool();
    Dimension dimVal = Dimension::Overworld;
    if (r.remaining() >= 1) {
      const uint8_t d = r.readU8();
      if (d < static_cast<uint8_t>(Dimension::Count))
        dimVal = static_cast<Dimension>(d);
    }
    if (!r.ok())
      break;
    currentDimension = dimVal;
    connState = State::Connected;
    statusMsg = "Connected to " + remoteAddr;
    pendingWorldReset = WorldResetEvent{seed, currentDimension};
    pendingTeleport = TeleportEvent{feet, rot};
    break;
  }

  case PacketType::S2C_WorldEditsBatch: {
    const uint16_t count = r.readU16();
    for (uint16_t i = 0; i < count && r.ok(); i++) {
      const glm::ivec3 pos = r.readIVec3();
      const uint16_t b = r.readU16();
      if (r.ok() && b < static_cast<uint16_t>(BlockState::BLOCK_STATE_COUNT))
        pendingBlockUpdates.emplace_back(pos, static_cast<BlockState>(b));
    }
    break;
  }

  case PacketType::S2C_BlockUpdate: {
    const glm::ivec3 pos = r.readIVec3();
    const uint16_t b = r.readU16();
    if (r.ok() && b < static_cast<uint16_t>(BlockState::BLOCK_STATE_COUNT))
      pendingBlockUpdates.emplace_back(pos, static_cast<BlockState>(b));
    break;
  }

  case PacketType::S2C_SelfState: {
    const bool cr = r.readBool();
    const PlayerVitals v = r.readVitals();
    const Inventory i = r.readInventory();
    if (!r.ok())
      break;
    creative = cr;
    vit = v;
    inv = i;
    break;
  }

  case PacketType::S2C_TeleportSelf: {
    const glm::vec3 feet = r.readVec3();
    const glm::vec3 rot = r.readVec3();
    if (r.ok())
      pendingTeleport = TeleportEvent{feet, rot};
    break;
  }

  case PacketType::S2C_ContainerState: {
    const auto kind = static_cast<OpenContainerKind>(r.readU8());
    const glm::ivec3 pos = r.readIVec3();
    std::array<ItemStack, 9> g{};
    for (auto &s : g)
      s = r.readStack();
    FurnaceState f{};
    ChestState c{};
    if (kind == OpenContainerKind::Furnace)
      f = r.readFurnace();
    else if (kind == OpenContainerKind::Chest)
      c = r.readChest();
    if (!r.ok())
      break;
    containerKind = kind;
    containerPos = pos;
    craft = g;
    if (kind == OpenContainerKind::Furnace)
      furnace = f;
    else if (kind == OpenContainerKind::Chest)
      chest = c;
    break;
  }

  case PacketType::S2C_RemotePlayers: {
    const uint16_t count = r.readU16();
    std::vector<RemotePlayerSnapshot> next;
    next.reserve(count);
    for (uint16_t i = 0; i < count && r.ok(); i++) {
      RemotePlayerSnapshot rp{};
      rp.id = r.readU32();
      rp.name = r.readString();
      rp.feet = r.readVec3();
      rp.yaw = r.readF32();
      rp.pitch = r.readF32();
      rp.walkPhase = r.readF32();
      rp.hurtTimer = r.readF32();
      const uint16_t heldId = r.readU16();
      rp.heldItem = heldId < static_cast<uint16_t>(ItemId::ITEM_COUNT) ? static_cast<ItemId>(heldId) : ItemId::NONE;
      rp.dead = r.readBool();
      if (r.ok())
        next.push_back(std::move(rp));
    }
    if (r.ok()) {
      const float interval = std::clamp(remoteSinceSnap, 0.035f, 0.12f);
      remoteSinceSnap = 0.f;
      std::unordered_set<uint32_t> seen;
      seen.reserve(next.size());
      for (const auto &rp : next) {
        seen.insert(rp.id);
        auto it = remoteTracks.find(rp.id);
        if (it == remoteTracks.end() || glm::distance(it->second.rendered.feet, rp.feet) > 6.f) {
          remoteTracks[rp.id] = InterpTrack<RemotePlayerSnapshot>{rp, rp, rp, 0.f, interval};
        } else {
          it->second.prev = it->second.rendered;
          it->second.target = rp;
          it->second.elapsed = 0.f;
          it->second.duration = interval;
        }
      }
      for (auto it = remoteTracks.begin(); it != remoteTracks.end();) {
        if (!seen.count(it->first))
          it = remoteTracks.erase(it);
        else
          ++it;
      }
    }
    break;
  }

  case PacketType::S2C_MobSnapshots: {
    const uint16_t count = r.readU16();
    std::vector<MobSnapshot> next;
    next.reserve(count);
    for (uint16_t i = 0; i < count && r.ok(); i++)
      next.push_back(r.readMob());
    if (r.ok()) {
      // Snapshots arrive in several partial packets per tick (nearest mobs first); a mob is
      // dropped once it hasn't been in any packet for MOB_TIMEOUT (see the interpolation step).
      for (const auto &m : next) {
        float &seenAt = mobLastSeen[m.id];
        const float interval = seenAt > 0.f ? std::clamp(mobClock - seenAt, 0.035f, 0.12f) : 0.05f;
        seenAt = mobClock;
        auto it = mobTracks.find(m.id);
        if (it == mobTracks.end() || glm::distance(it->second.rendered.feet, m.feet) > 6.f) {
          mobTracks[m.id] = InterpTrack<MobSnapshot>{m, m, m, 0.f, interval};
        } else {
          it->second.prev = it->second.rendered;
          it->second.target = m;
          it->second.elapsed = 0.f;
          it->second.duration = interval;
        }
      }
    }
    break;
  }

  case PacketType::S2C_DroppedItems: {
    const uint16_t count = r.readU16();
    std::vector<DroppedItem> next;
    next.reserve(count);
    for (uint16_t i = 0; i < count && r.ok(); i++)
      next.push_back(r.readDroppedItem());
    if (r.ok()) {
      const float interval = std::clamp(dropSinceSnap, 0.035f, 0.12f);
      dropSinceSnap = 0.f;
      std::unordered_set<uint32_t> seen;
      seen.reserve(next.size());
      for (const auto &d : next) {
        seen.insert(d.id);
        auto it = dropTracks.find(d.id);
        if (it == dropTracks.end() || glm::distance(it->second.rendered.pos, d.pos) > 6.f) {
          dropTracks[d.id] = InterpTrack<DroppedItem>{d, d, d, 0.f, interval};
        } else {
          it->second.prev = it->second.rendered;
          it->second.target = d;
          it->second.elapsed = 0.f;
          it->second.duration = interval;
        }
      }
      for (auto it = dropTracks.begin(); it != dropTracks.end();) {
        if (!seen.count(it->first))
          it = dropTracks.erase(it);
        else
          ++it;
      }
    }
    break;
  }

  case PacketType::S2C_WorldTime: {
    const float tod = r.readF32();
    if (r.ok()) {
      timeOfDay = tod;
      receivedTime = true;
    }
    if (r.remaining() >= 5) {
      const bool paused = r.readBool();
      const float dayLen = r.readF32();
      if (r.ok()) {
        timePaused = paused;
        dayLengthMinutes = dayLen;
      }
    }
    if (r.remaining() >= 16) {
      const uint64_t srvTick = r.readU64();
      const uint64_t srvDay = r.readU64();
      if (r.ok()) {
        transitClock = static_cast<double>(srvTick) / 20.0;
        currentDayCount = static_cast<int64_t>(srvDay);
      }
    }
    break;
  }

  case PacketType::S2C_Weather: {
    const uint8_t kind = r.readU8();
    const uint8_t mode = r.readU8();
    if (r.ok() && kind < static_cast<uint8_t>(WeatherKind::Count) && mode < static_cast<uint8_t>(WeatherMode::Count)) {
      weather = static_cast<WeatherKind>(kind);
      weatherOverride = static_cast<WeatherMode>(mode);
      receivedWeather = true;
    }
    break;
  }

  case PacketType::S2C_Lightning: {
    LightningEvent e;
    e.strike = r.readVec3();
    e.seed = r.readU32();
    if (r.ok() && pendingLightning.size() < 16)
      pendingLightning.push_back(e);
    break;
  }

  case PacketType::S2C_Chat: {
    const std::string sender = r.readString();
    const std::string text = r.readString();
    if (r.ok())
      chat.push_back(ChatLine{sender, text, 0.f});
    break;
  }

  case PacketType::S2C_WorldReset: {
    const int32_t newSeed = r.readI32();
    const glm::vec3 sp = r.readVec3();
    if (r.ok()) {
      seed = newSeed;
      currentDimension = Dimension::Overworld;
      pendingWorldReset = WorldResetEvent{newSeed, Dimension::Overworld};
      pendingTeleport = TeleportEvent{sp, {-0.2f, 1.5707963f, 0.f}};
      pendingBlockUpdates.clear();
      containerKind = OpenContainerKind::None;
      riderState = {};
    }
    break;
  }

  case PacketType::S2C_ChangeDimension: {
    const uint8_t dimVal = r.readU8();
    const int32_t dimSeed = r.readI32();
    const glm::vec3 feet = r.readVec3();
    const glm::vec3 rot = r.readVec3();
    if (r.ok() && dimVal < static_cast<uint8_t>(Dimension::Count)) {
      currentDimension = static_cast<Dimension>(dimVal);
      seed = dimSeed;
      remotes.clear();
      mobSnaps.clear();
      drops.clear();
      boatSnaps.clear();
      remoteTracks.clear();
      mobTracks.clear();
      mobLastSeen.clear();
      dropTracks.clear();
      boatTracks.clear();
      pendingBlockUpdates.clear();
      containerKind = OpenContainerKind::None;
      riderState = {};
      pendingWorldReset = WorldResetEvent{dimSeed, currentDimension};
      pendingTeleport = TeleportEvent{feet, rot};
    }
    break;
  }

  case PacketType::S2C_PlayerKnockback: {
    const glm::vec3 kb = r.readVec3();
    if (r.ok()) {
      if (pendingKnockback)
        *pendingKnockback += kb;
      else
        pendingKnockback = kb;
    }
    break;
  }

  case PacketType::S2C_Reject: {
    const std::string reason = r.readString();
    statusMsg = "Disconnected: " + reason;
    disconnect();
    connState = State::Failed;
    break;
  }

  case PacketType::S2C_BoatSnapshots: {
    const uint16_t count = r.readU16();
    std::vector<BoatSnapshot> next;
    next.reserve(count);
    for (uint16_t i = 0; i < count && r.ok(); i++)
      next.push_back(r.readBoat());
    if (r.ok()) {
      const float interval = std::clamp(boatSinceSnap, 0.035f, 0.12f);
      boatSinceSnap = 0.f;
      std::unordered_set<uint32_t> seen;
      seen.reserve(next.size());
      for (const auto &b : next) {
        seen.insert(b.id);
        auto it = boatTracks.find(b.id);
        if (it == boatTracks.end() || glm::distance(it->second.rendered.pos, b.pos) > 6.f) {
          boatTracks[b.id] = InterpTrack<BoatSnapshot>{b, b, b, 0.f, interval};
        } else {
          it->second.prev = it->second.rendered;
          it->second.target = b;
          it->second.elapsed = 0.f;
          it->second.duration = interval;
        }
      }
      for (auto it = boatTracks.begin(); it != boatTracks.end();) {
        if (!seen.count(it->first))
          it = boatTracks.erase(it);
        else
          ++it;
      }
    }
    break;
  }

  case PacketType::S2C_TradeOffers: {
    const uint32_t mobId = r.readU32();
    const uint8_t sk = r.readU8();
    const std::string title = r.readString();
    const uint8_t count = r.readU8();
    std::vector<TradeOffer> next;
    next.reserve(count);
    for (uint8_t i = 0; i < count && r.ok(); i++)
      next.push_back(r.readTradeOffer());
    if (r.ok()) {
      containerKind = OpenContainerKind::Trade;
      currentTradeMobId = mobId;
      currentTradeShopKind =
          sk < static_cast<uint8_t>(ShopKind::Count) ? static_cast<ShopKind>(sk) : ShopKind::None;
      currentTradeTitle = title;
      currentTradeOffers = std::move(next);
    }
    break;
  }

  case PacketType::S2C_RiderState: {
    RiderState st{};
    st.riding = r.readBool();
    st.routeKey = r.readU64();
    st.vehicle = r.readI32();
    st.car = r.readI32();
    st.seatOffset = r.readVec3();
    if (r.ok())
      riderState = st;
    break;
  }

  default:
    break;
  }
}

std::optional<GameClient::WorldResetEvent> GameClient::takeWorldReset() {
  auto out = pendingWorldReset;
  pendingWorldReset.reset();
  return out;
}

std::optional<GameClient::TeleportEvent> GameClient::takeTeleport() {
  auto out = pendingTeleport;
  pendingTeleport.reset();
  return out;
}

std::optional<glm::vec3> GameClient::takeKnockback() {
  auto out = pendingKnockback;
  pendingKnockback.reset();
  return out;
}

std::vector<GameClient::LightningEvent> GameClient::takeLightning() {
  auto out = std::move(pendingLightning);
  pendingLightning.clear();
  return out;
}

std::vector<std::pair<glm::ivec3, BlockState>> GameClient::takeBlockUpdates() {
  auto out = std::move(pendingBlockUpdates);
  pendingBlockUpdates.clear();
  return out;
}

void GameClient::sendMove(glm::vec3 feet, glm::vec3 rot, bool onGround, bool inWater, bool eyesUnderwater,
                          bool sprinting, bool jumped) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_PlayerMove));
  w.writeVec3(feet);
  w.writeVec3(rot);
  w.writeBool(onGround);
  w.writeBool(inWater);
  w.writeBool(eyesUnderwater);
  w.writeBool(sprinting);
  w.writeBool(jumped);
  send(Channel::Unreliable, w.buf);
}

void GameClient::sendBreakBlock(glm::ivec3 pos) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_BreakBlock));
  w.writeIVec3(pos);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendPlaceBlock(glm::ivec3 pos, glm::ivec3 faceNormal) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_PlaceBlock));
  w.writeIVec3(pos);
  w.writeIVec3(faceNormal);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendInteractBlock(glm::ivec3 pos) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_InteractBlock));
  w.writeIVec3(pos);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendAttackMob(uint32_t mobId) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_AttackMob));
  w.writeU32(mobId);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendEatHeld() {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_EatHeld));
  send(Channel::Reliable, w.buf);
}

void GameClient::sendDropHeld(bool dropAll) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_DropHeld));
  w.writeBool(dropAll);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendSelectHotbar(uint8_t slot) {
  inv.selectedHotbar = slot % Inventory::HOTBAR_SIZE;
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_SelectHotbar));
  w.writeU8(inv.selectedHotbar);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendSlotClick(SlotRegion region, uint8_t index, ClickAction action) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_SlotClick));
  w.writeU8(static_cast<uint8_t>(region));
  w.writeU8(index);
  w.writeU8(static_cast<uint8_t>(action));
  send(Channel::Reliable, w.buf);
}

void GameClient::sendCraftTake(bool shiftAll) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_CraftTake));
  w.writeBool(shiftAll);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendCloseContainer() {
  containerKind = OpenContainerKind::None;
  currentTradeMobId = 0;
  currentTradeShopKind = ShopKind::None;
  currentTradeTitle.clear();
  currentTradeOffers.clear();
  riderState = {};
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_CloseContainer));
  send(Channel::Reliable, w.buf);
}

void GameClient::sendCreativeGive(ItemId id, uint16_t count) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_CreativeGive));
  w.writeU16(static_cast<uint16_t>(id));
  w.writeU16(count);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendSetCreative(bool creativeMode) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_SetCreative));
  w.writeBool(creativeMode);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendRespawn() {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_Respawn));
  send(Channel::Reliable, w.buf);
}

void GameClient::sendChat(const std::string &text) {
  if (!isConnected() || text.empty())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_Chat));
  w.writeString(text);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendAdminResetWorld(int32_t newSeed) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_AdminResetWorld));
  w.writeI32(newSeed);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendAdminSaveWorld() {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_AdminSaveWorld));
  send(Channel::Reliable, w.buf);
}

void GameClient::sendAdminTeleport(int32_t x, int32_t z) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_AdminTeleport));
  w.writeI32(x);
  w.writeI32(z);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendAdminSetWeather(WeatherMode mode, bool strikeNearby) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_AdminSetWeather));
  w.writeU8(static_cast<uint8_t>(mode));
  w.writeBool(strikeNearby);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendAdminSetTime(float tod, bool paused, float dayLenMinutes) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_AdminSetTime));
  w.writeF32(tod);
  w.writeBool(paused);
  w.writeF32(dayLenMinutes);
  send(Channel::Reliable, w.buf);
  // Apply right away so the host's sky follows the slider without waiting for the server echo.
  timeOfDay = std::fmod(std::max(0.f, tod), 24.f);
  timePaused = paused;
  dayLengthMinutes = std::max(0.5f, dayLenMinutes);
}

void GameClient::sendPlaceBoat(glm::vec3 pos, float yaw) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_PlaceBoat));
  w.writeVec3(pos);
  w.writeF32(yaw);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendBoatInteract(uint32_t boatId) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_BoatInteract));
  w.writeU32(boatId);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendBoatInput(float throttle, float steer, bool dismount) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_BoatInput));
  w.writeF32(throttle);
  w.writeF32(steer);
  w.writeBool(dismount);
  send(dismount ? Channel::Reliable : Channel::Unreliable, w.buf);
}

void GameClient::sendAttackBoat(uint32_t boatId) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_AttackBoat));
  w.writeU32(boatId);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendUseBucket(glm::ivec3 pos) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_UseBucket));
  w.writeIVec3(pos);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendUseLighter(glm::ivec3 insidePos) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_UseLighter));
  w.writeIVec3(insidePos);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendAdminSwitchDimension(Dimension targetDim) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_AdminSwitchDimension));
  w.writeU8(static_cast<uint8_t>(targetDim));
  send(Channel::Reliable, w.buf);
}

void GameClient::sendInteractMob(uint32_t mobId) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_InteractMob));
  w.writeU32(mobId);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendTrade(uint8_t offerIndex) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_Trade));
  w.writeU8(offerIndex);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendVehicleBoard(uint64_t routeKey, int32_t vehicle, int32_t car) {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_VehicleBoard));
  w.writeU64(routeKey);
  w.writeI32(vehicle);
  w.writeI32(car);
  send(Channel::Reliable, w.buf);
}

void GameClient::sendVehicleLeave() {
  if (!isConnected())
    return;
  ByteWriter w;
  w.writeU8(static_cast<uint8_t>(PacketType::C2S_VehicleLeave));
  send(Channel::Reliable, w.buf);
}

} // namespace lve
