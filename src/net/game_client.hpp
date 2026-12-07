#pragma once

#include "game/block_entity.hpp"
#include "game/boat_sim.hpp"
#include "game/dropped_items.hpp"
#include "game/inventory.hpp"
#include "game/mob_sim.hpp"
#include "game/player_vitals.hpp"
#include "game/weather.hpp"
#include "game/trade_registry.hpp"
#include "game/transit.hpp"
#include "local_transport.hpp"
#include "protocol.hpp"
#include "udp_transport.hpp"

// std
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lve {

// Network client replica talking to either an embedded GameServer (LocalTransportPair)
// or a remote host over dual-stack UDP (UdpTransport).
class GameClient {
public:
  enum class State : uint8_t { Disconnected, Connecting, Connected, Failed };

  GameClient() = default;
  ~GameClient() { disconnect(); }

  void connectLocal(std::shared_ptr<LocalTransportPair> pair, const std::string &username);
  bool connectRemote(const std::string &host, uint16_t port, const std::string &username);
  void disconnect();

  void poll(float dt);

  State state() const { return connState; }
  bool isLocal() const { return localPair != nullptr; }
  bool isConnected() const { return connState == State::Connected; }
  const std::string &statusMessage() const { return statusMsg; }
  const std::string &connectedAddress() const { return remoteAddr; }
  uint32_t selfPlayerId() const { return playerId; }
  int32_t worldSeed() const { return seed; }
  Dimension dimension() const { return currentDimension; }
  float worldTimeOfDay() const { return timeOfDay; }
  bool hasServerTime() const { return receivedTime; }
  bool hasWeather() const { return receivedWeather; }
  WeatherKind weatherKind() const { return weather; }
  WeatherMode weatherMode() const { return weatherOverride; }
  double transitSeconds() const { return transitClock; }
  int64_t dayCount() const { return currentDayCount; }

  // Authoritative local player replica.
  const Inventory &inventory() const { return inv; }
  Inventory &inventoryMut() { return inv; }
  const PlayerVitals &vitals() const { return vit; }
  bool isCreative() const { return creative; }

  // Open container replica.
  OpenContainerKind openContainer() const { return containerKind; }
  glm::ivec3 openContainerPos() const { return containerPos; }
  const std::array<ItemStack, 9> &craftGrid() const { return craft; }
  const FurnaceState &furnaceState() const { return furnace; }
  const ChestState &chestState() const { return chest; }
  const std::vector<TradeOffer> &tradeOffers() const { return currentTradeOffers; }
  const std::string &tradeTitle() const { return currentTradeTitle; }
  ShopKind tradeShopKind() const { return currentTradeShopKind; }
  uint32_t tradeMerchantId() const { return currentTradeMobId; }

  // Open local player 2x2 inventory screen immediately (does not need server block).
  void openPlayerInventoryLocally() {
    if (containerKind == OpenContainerKind::None)
      containerKind = OpenContainerKind::PlayerInventory;
  }

  // World & entity replicas.
  const std::vector<RemotePlayerSnapshot> &remotePlayers() const { return remotes; }
  const std::vector<MobSnapshot> &mobs() const { return mobSnaps; }
  const std::vector<DroppedItem> &droppedItems() const { return drops; }
  const std::vector<BoatSnapshot> &boats() const { return boatSnaps; }
  const BoatSnapshot *mountedBoat() const;
  const RiderState &ridingVehicle() const { return riderState; }
  const std::vector<ChatLine> &chatLog() const { return chat; }

  // One-shot world events drained by FirstApp each frame.
  struct WorldResetEvent {
    int32_t seed = 1337;
    Dimension dimension = Dimension::Overworld;
  };
  struct TeleportEvent {
    glm::vec3 feet{0.f};
    glm::vec3 rotation{0.f};
  };
  std::optional<WorldResetEvent> takeWorldReset();
  std::optional<TeleportEvent> takeTeleport();
  std::optional<glm::vec3> takeKnockback();
  std::vector<std::pair<glm::ivec3, BlockState>> takeBlockUpdates();
  struct LightningEvent {
    glm::vec3 strike{0.f}; // top of the struck block
    uint32_t seed = 0;     // bolt shape
  };
  std::vector<LightningEvent> takeLightning();

  // Outgoing actions (Client -> Server).
  void sendMove(glm::vec3 feet, glm::vec3 rot, bool onGround, bool inWater, bool eyesUnderwater, bool sprinting,
                bool jumped);
  void sendBreakBlock(glm::ivec3 pos);
  void sendPlaceBlock(glm::ivec3 pos, glm::ivec3 faceNormal = {0, -1, 0});
  void sendInteractBlock(glm::ivec3 pos);
  void sendAttackMob(uint32_t mobId);
  void sendEatHeld();
  void sendDropHeld(bool dropAll);
  void sendSelectHotbar(uint8_t slot);
  void sendSlotClick(SlotRegion region, uint8_t index, ClickAction action);
  void sendCraftTake(bool shiftAll);
  void sendCloseContainer();
  void sendCreativeGive(ItemId id, uint16_t count);
  void sendSetCreative(bool creativeMode);
  void sendRespawn();
  void sendChat(const std::string &text);
  void sendAdminResetWorld(int32_t newSeed);
  void sendAdminSaveWorld();
  void sendAdminTeleport(int32_t x, int32_t z);
  void sendAdminSetTime(float tod, bool paused, float dayLenMinutes);
  // Host only: weather override (Auto runs the cycle) and optionally a lightning strike nearby.
  void sendAdminSetWeather(WeatherMode mode, bool strikeNearby);
  void sendPlaceBoat(glm::vec3 pos, float yaw);
  void sendBoatInteract(uint32_t boatId);
  void sendBoatInput(float throttle, float steer, bool dismount);
  void sendAttackBoat(uint32_t boatId);
  void sendUseBucket(glm::ivec3 pos);
  void sendUseLighter(glm::ivec3 insidePos);
  void sendAdminSwitchDimension(Dimension targetDim);
  void sendInteractMob(uint32_t mobId);
  void sendTrade(uint8_t offerIndex);
  void sendVehicleBoard(uint64_t routeKey, int32_t vehicle, int32_t car);
  void sendVehicleLeave();

private:
  void send(Channel channel, const std::vector<uint8_t> &payload);
  void sendHello();
  void handlePacket(const std::vector<uint8_t> &payload);
  void updateEntityInterpolation(float dt);

  template <typename T>
  struct InterpTrack {
    T prev{};
    T target{};
    T rendered{};
    float elapsed = 0.f;
    float duration = 0.05f;
  };

  std::shared_ptr<LocalTransportPair> localPair;
  UdpTransport udp;

  State connState = State::Disconnected;
  std::string user;
  std::string remoteAddr;
  std::string statusMsg;
  float connectTimer = 0.f;
  float helloRetryTimer = 0.f;
  float moveSendTimer = 0.f;

  uint32_t playerId = 0;
  int32_t seed = 1337;
  Dimension currentDimension = Dimension::Overworld;
  // Server clock, advanced locally between S2C_WorldTime syncs (every 2 s).
  float timeOfDay = 10.f;
  bool timePaused = false;
  float dayLengthMinutes = 20.f;
  bool receivedTime = false;
  bool receivedWeather = false;
  WeatherKind weather = WeatherKind::Clear;
  WeatherMode weatherOverride = WeatherMode::Auto;
  std::vector<LightningEvent> pendingLightning;
  double transitClock = 0.0;
  int64_t currentDayCount = 0;
  bool creative = false;
  Inventory inv{};
  PlayerVitals vit{};

  OpenContainerKind containerKind = OpenContainerKind::None;
  glm::ivec3 containerPos{0};
  std::array<ItemStack, 9> craft{};
  FurnaceState furnace{};
  ChestState chest{};
  uint32_t currentTradeMobId = 0;
  ShopKind currentTradeShopKind = ShopKind::None;
  std::string currentTradeTitle;
  std::vector<TradeOffer> currentTradeOffers;
  RiderState riderState{};

  std::vector<RemotePlayerSnapshot> remotes;
  std::vector<MobSnapshot> mobSnaps;
  std::vector<DroppedItem> drops;
  std::vector<BoatSnapshot> boatSnaps;
  std::unordered_map<uint32_t, InterpTrack<RemotePlayerSnapshot>> remoteTracks;
  std::unordered_map<uint32_t, InterpTrack<MobSnapshot>> mobTracks;
  std::unordered_map<uint32_t, InterpTrack<DroppedItem>> dropTracks;
  std::unordered_map<uint32_t, InterpTrack<BoatSnapshot>> boatTracks;
  float remoteSinceSnap = 0.05f;
  float mobSinceSnap = 0.05f;
  // Mob snapshots come in partial packets: when each mob was last in one (client clock).
  static constexpr float MOB_TIMEOUT = 0.4f;
  float mobClock = 0.f;
  std::unordered_map<uint32_t, float> mobLastSeen;
  float dropSinceSnap = 0.05f;
  float boatSinceSnap = 0.05f;
  std::vector<ChatLine> chat;

  std::optional<WorldResetEvent> pendingWorldReset;
  std::optional<TeleportEvent> pendingTeleport;
  std::optional<glm::vec3> pendingKnockback;
  std::vector<std::pair<glm::ivec3, BlockState>> pendingBlockUpdates;
};

} // namespace lve
