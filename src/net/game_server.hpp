#pragma once

#include "game/block_entity.hpp"
#include "game/block_physics.hpp"
#include "game/boat_sim.hpp"
#include "game/dropped_items.hpp"
#include "game/inventory.hpp"
#include "game/mob_sim.hpp"
#include "game/player_vitals.hpp"
#include "game/weather.hpp"
#include "game/trade_registry.hpp"
#include "game/transit.hpp"
#include "game/villager_sim.hpp"
#include "game/world_persistence.hpp"
#include "local_transport.hpp"
#include "nat_mapper.hpp"
#include "protocol.hpp"
#include "udp_transport.hpp"
#include "world/server_world.hpp"

// std
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace lve {

struct ServerConfig {
  int32_t seed = 1337;
  std::string worldDir;
  uint16_t port = DEFAULT_SERVER_PORT;
  size_t maxPlayers = 16;
  bool openNetworkOnStart = false;
  bool enableUpnp = true;
  float autosaveSeconds = 60.f;
  float dayLengthMinutes = 20.f;
  bool timePaused = false;
  float initialTimeOfDay = 10.f;
  bool initialTimeOverridesSave = false; // VOXEL_TIME: ignore the time stored in the world save
  WeatherMode initialWeatherMode = WeatherMode::Auto;
};

// Authoritative 20 TPS voxel survival server.
// Used identically for:
//  - Singleplayer (in-process LocalTransportPair, no socket bound)
//  - In-client Listen Server (LocalTransportPair + UdpTransport + NatMapper opened at runtime)
//  - Standalone headless VoxelServer executable (UdpTransport + NatMapper, no local peer)
class GameServer {
public:
  static constexpr float TICK_RATE = 20.f;
  static constexpr float TICK_DT = 1.f / TICK_RATE;

  explicit GameServer(ServerConfig config = {});
  ~GameServer();

  GameServer(const GameServer &) = delete;
  GameServer &operator=(const GameServer &) = delete;

  // Attaches an in-process local client transport (used by LveEngine for Singleplayer / Listen Host).
  std::shared_ptr<LocalTransportPair> attachLocalClient();

  // Starts/stops the background 20 TPS server thread (used by LveEngine).
  void startBackground();
  void stop();

  // Single-step tick for standalone VoxelServer main loop or deterministic tests.
  void tickOnce(float dt);

  // Runtime listen-server controls (thread-safe).
  bool openToNetwork(uint16_t port = DEFAULT_SERVER_PORT, bool enableUpnp = true);
  void closeNetwork();
  bool isNetworkOpen() const { return networkOpen.load(); }
  uint16_t activeNetworkPort() const { return networkPort.load(); }
  NatStatus natStatus() const { return natMapper.status(); }

  // World management (thread-safe).
  bool saveWorldNow();
  void kickPlayer(const std::string &username);
  std::vector<std::string> connectedPlayerNames() const;
  size_t connectedPlayerCount() const;
  int32_t worldSeed() const { return overworld().world.getSeed(); }

  // Dev aid for VOXEL_MOB_TEST.
  void spawnTestBallefars();

private:
  struct DimensionState {
    ServerWorld world;
    BlockEntityMap blockEntities;
    BlockPhysics blockPhysics;
    DroppedItemSim droppedItems;
    MobSim mobs;
    BoatSim boats;
    std::unique_ptr<TransitNetwork> transit;
    std::unique_ptr<VillagerSim> villagers;

    DimensionState(int seed, Dimension dim) : world{seed, 512, dim} { rebuildSettlementSim(dim); }

    void rebuildSettlementSim(Dimension dim) {
      villagers.reset();
      transit.reset();
      if (dim == Dimension::Overworld) {
        transit = std::make_unique<TransitNetwork>(world.getGenerator());
        villagers = std::make_unique<VillagerSim>(world, *transit);
      }
    }
  };

  struct PlayerSession {
    uint32_t id = 0;
    PeerId peer = INVALID_PEER;
    bool isLocal = false;
    bool authenticated = false;
    std::string name;
    Dimension dimension = Dimension::Overworld;
    glm::vec3 feet{0.f};
    glm::vec3 rotation{0.f};
    glm::vec3 lastFeet{0.f};
    bool onGround = true;
    bool inWater = false;
    bool eyesUnderwater = false;
    bool sprinting = false;
    bool creative = false;
    float walkPhase = 0.f;
    float portalTimer = 0.f;
    float portalCooldown = 0.f;

    PlayerVitals vitals{};
    Inventory inventory{};

    OpenContainerKind openContainer = OpenContainerKind::None;
    glm::ivec3 containerPos{0};
    std::array<ItemStack, 9> craftGrid{};
    uint32_t tradeMobId = 0;
    uint64_t tradeShopKey = 0;
    ShopKind tradeShopKind = ShopKind::None;
    uint32_t tradeSettlementSeed = 0;
    int tradeBuilding = -1;
    RiderState riding{};
  };

  DimensionState &dim(Dimension d) { return *dimensions[static_cast<size_t>(d)]; }
  const DimensionState &dim(Dimension d) const { return *dimensions[static_cast<size_t>(d)]; }
  DimensionState &overworld() { return dim(Dimension::Overworld); }
  const DimensionState &overworld() const { return dim(Dimension::Overworld); }

  void threadMain();
  void processEvents();
  void handlePacket(PeerId peer, bool isLocal, const std::vector<uint8_t> &payload);
  void handleDisconnect(PeerId peer);
  void handleSlotClick(PlayerSession &p, SlotRegion region, uint8_t index, ClickAction action);
  void handleCraftTake(PlayerSession &p, bool shiftAll);
  void returnCraftingGridToPlayer(PlayerSession &p);
  void transferPlayerDimension(PlayerSession &p, Dimension targetDim, bool createReturnPortal);

  void sendToPeer(PeerId peer, bool isLocal, Channel channel, const std::vector<uint8_t> &payload);
  void broadcast(Channel channel, const std::vector<uint8_t> &payload, PeerId exclude = INVALID_PEER);
  void broadcastToDimension(Dimension d, Channel channel, const std::vector<uint8_t> &payload,
                            PeerId exclude = INVALID_PEER);
  void broadcastChat(const std::string &sender, const std::string &text);
  void broadcastBlockUpdate(Dimension d, glm::ivec3 pos, BlockState state);
  void sendEditsToPlayer(const PlayerSession &p, Dimension d);
  void sendSelfState(const PlayerSession &p);
  void sendTeleport(const PlayerSession &p, glm::vec3 feet, glm::vec3 rot);
  void sendKnockback(const PlayerSession &p, glm::vec3 velocityDelta);
  void sendContainerState(const PlayerSession &p);
  void syncContainerViewers(Dimension d, glm::ivec3 pos);
  void sendTradeOffers(const PlayerSession &p);
  void sendRiderState(const PlayerSession &p);
  void broadcastSnapshots();
  std::vector<uint8_t> worldTimePacket() const;
  std::vector<uint8_t> weatherPacket() const;

  // Weather (overworld): the cycle, lightning strikes near players, and the fires they start.
  void updateWeather(float dt);
  void strikeLightning(glm::vec3 nearFeet, bool close);
  void ignite(glm::ivec3 pos);

  void loadWorldIfPresent();
  bool saveWorldLocked();
  size_t connectedPlayerCountLocked() const;

  ServerConfig cfg;
  std::array<std::unique_ptr<DimensionState>, static_cast<size_t>(Dimension::Count)> dimensions;

  UdpTransport udp;
  NatMapper natMapper;
  std::shared_ptr<LocalTransportPair> localTransport;

  mutable std::mutex stateMutex;
  std::unordered_map<PeerId, PlayerSession> sessions;
  std::unordered_map<std::string, SavedPlayerRecord> savedPlayers;
  std::unordered_map<uint64_t, ShopStockRecord> shopStock;
  uint32_t nextPlayerId = 1;
  uint32_t rngState = 0xC0FFEEu;

  float timeOfDay = 10.f;
  uint64_t tickCount = 0;
  int64_t dayCount = 0;
  float autosaveTimer = 0.f;
  float timeSyncTimer = 0.f;

  struct ActiveFire {
    glm::ivec3 pos{0};
    float timeLeft = 0.f;
    float spreadTimer = 0.f;
  };
  static constexpr size_t MAX_FIRES = 48;
  WeatherCycle weather;
  float lightningTimer = 4.f;
  std::vector<ActiveFire> fires;
  double transitClock() const { return static_cast<double>(tickCount) / static_cast<double>(TICK_RATE); }

  std::atomic<bool> running{false};
  std::atomic<bool> networkOpen{false};
  std::atomic<uint16_t> networkPort{0};
  std::thread serverThread;
};

} // namespace lve
