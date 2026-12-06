#include <catch2/catch_test_macros.hpp>

#include "game/population.hpp"
#include "game/trade_registry.hpp"
#include "game/transit.hpp"
#include "game/villager_sim.hpp"
#include "game/world_persistence.hpp"
#include "net/game_client.hpp"
#include "net/game_server.hpp"
#include "world/lve_chunk_size.hpp"
#include "world/world_generator.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <thread>

using namespace lve;

namespace {

void pump1(GameServer &server, GameClient &a, int ticks = 10) {
  for (int i = 0; i < ticks; i++) {
    server.tickOnce(GameServer::TICK_DT);
    a.poll(GameServer::TICK_DT);
  }
}

void pump2(GameServer &server, GameClient &a, GameClient &b, int ticks = 10) {
  for (int i = 0; i < ticks; i++) {
    server.tickOnce(GameServer::TICK_DT);
    a.poll(GameServer::TICK_DT);
    b.poll(GameServer::TICK_DT);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

std::shared_ptr<const Settlement> findVillage(const WorldGenerator &g) {
  std::vector<std::shared_ptr<const Settlement>> found;
  g.settlements().overlapping({-3000, -3000, 3000, 3000}, found);
  for (const auto &s : found)
    if (s->kind == SettlementKind::Village)
      return s;
  return nullptr;
}

std::shared_ptr<const Settlement> findCity(const WorldGenerator &g) {
  for (int rx = -2; rx <= 2; rx++)
    for (int rz = -2; rz <= 2; rz++)
      if (auto c = g.settlements().cityInRegion(rx, rz))
        return c;
  return nullptr;
}

} // namespace

TEST_CASE("Trade registry: deterministic barter offers, atomic execution, and daily restock", "[trading]") {
  // Village BuildingTypes map to valid ShopKinds.
  REQUIRE(effectiveShopKind(ShopKind::None, BuildingType::Bakery) == ShopKind::Bakery);
  REQUIRE(effectiveShopKind(ShopKind::None, BuildingType::GeneralStore) == ShopKind::GeneralStore);
  REQUIRE(effectiveShopKind(ShopKind::None, BuildingType::Smithy) == ShopKind::Toolsmith);
  REQUIRE(effectiveShopKind(ShopKind::None, BuildingType::House) == ShopKind::None);
  REQUIRE(effectiveShopKind(ShopKind::Jeweler, BuildingType::Shop) == ShopKind::Jeweler);

  // Every ShopKind produces 4..8 deterministic barter offers.
  for (uint8_t k = 1; k < static_cast<uint8_t>(ShopKind::Count); k++) {
    const auto sk = static_cast<ShopKind>(k);
    const auto a = generateShopOffers(sk, 1337u, 5);
    const auto b = generateShopOffers(sk, 1337u, 5);
    REQUIRE(a.size() >= 4);
    REQUIRE(a.size() <= 8);
    REQUIRE(a.size() == b.size());
    for (size_t i = 0; i < a.size(); i++) {
      REQUIRE(a[i].costA == b[i].costA);
      REQUIRE(a[i].costB == b[i].costB);
      REQUIRE(a[i].result == b[i].result);
      REQUIRE(!a[i].costA.empty());
      REQUIRE(!a[i].result.empty());
      REQUIRE(a[i].maxStock > 0);
    }
  }

  // Execute trade: succeeds when affordable, fails atomically when lacking items or full.
  auto offers = generateShopOffers(ShopKind::Toolsmith, 42u, 1);
  const TradeOffer &o = offers[0];
  Inventory inv{};
  REQUIRE(!canAffordTrade(inv, o));
  REQUIRE(!executeTrade(inv, o));

  inv.addItem(o.costA);
  if (!o.costB.empty())
    inv.addItem(o.costB);
  REQUIRE(canAffordTrade(inv, o));
  REQUIRE(executeTrade(inv, o));
  REQUIRE(inv.countOf(o.result.id) == o.result.count);
  REQUIRE(inv.countOf(o.costA.id) == 0);

  // Inventory full check: fill every slot with sticks and attempt trade that doesn't free a slot.
  Inventory full{};
  full.addItem(ItemStack::make(o.costA.id, static_cast<uint16_t>(o.costA.count + 1)));
  if (!o.costB.empty())
    full.addItem(ItemStack::make(o.costB.id, static_cast<uint16_t>(o.costB.count + 1)));
  for (auto &slot : full.main)
    if (slot.empty())
      slot = ItemStack::make(ItemId::STICK, 64);
  // Only test overflow when result doesn't stack with existing slots.
  TradeOffer bigOut{};
  bigOut.costA = ItemStack::make(ItemId::DIRT, 1);
  bigOut.result = ItemStack::make(ItemId::IRON_PICKAXE, 1);
  Inventory fullDirt{};
  for (auto &slot : fullDirt.main)
    slot = ItemStack::make(ItemId::DIRT, 64);
  const uint32_t beforeDirt = fullDirt.countOf(ItemId::DIRT);
  REQUIRE(!executeTrade(fullDirt, bigOut));
  REQUIRE(fullDirt.countOf(ItemId::DIRT) == beforeDirt); // untouched!

  // Daily stock tracking & morning restock.
  ShopStockRecord rec{};
  applyShopStock(offers, rec, 0);
  REQUIRE(offers[0].remaining == offers[0].maxStock);
  rec.used[0] = offers[0].maxStock;
  applyShopStock(offers, rec, 0);
  REQUIRE(offers[0].remaining == 0);
  // Next morning (day 1): stock fully replenished!
  applyShopStock(offers, rec, 1);
  REQUIRE(offers[0].remaining == offers[0].maxStock);
}

TEST_CASE("GameServer materialises village villagers, syncs snapshots, and handles trading + persistence",
          "[villagers][trading][net]") {
  const WorldGenerator gen{1337};
  const auto village = findVillage(gen);
  REQUIRE(village);

  // Find a village shopkeeper building with a counter spot.
  int shopBuildingIdx = -1;
  glm::ivec3 counterSpot{0};
  for (size_t bi = 0; bi < village->buildings.size() && shopBuildingIdx < 0; bi++) {
    const Building &b = village->buildings[bi];
    if (effectiveShopKind(b.shop, b.type) == ShopKind::None)
      continue;
    for (const Spot &sp : b.spots) {
      if (sp.kind == SpotKind::Counter) {
        shopBuildingIdx = static_cast<int>(bi);
        counterSpot = sp.pos;
        break;
      }
    }
  }
  REQUIRE(shopBuildingIdx >= 0);

  const std::filesystem::path saveDir =
      std::filesystem::temp_directory_path() / "voxel_settlements_e2e_test";
  std::filesystem::remove_all(saveDir);

  uint32_t tradedMerchantId = 0;
  uint16_t expectedRemainingAfterSave = 0;
  uint32_t killedVillagerId = 0;

  {
    ServerConfig cfg{};
    cfg.seed = 1337;
    cfg.worldDir = saveDir.string();
    cfg.initialTimeOfDay = 11.f; // 11:00 on day 0 (weekday: everyone at work!)
    cfg.timePaused = true;       // keep at 11:00 so shopkeeper stays at counter
    cfg.openNetworkOnStart = true;
    cfg.port = 0;
    cfg.enableUpnp = false;

    GameServer server(cfg);
    GameClient host;
    host.connectLocal(server.attachLocalClient(), "TraderHost");
    GameClient friendCli;
    REQUIRE(friendCli.connectRemote("127.0.0.1", server.activeNetworkPort(), "TraderFriend"));
    pump2(server, host, friendCli, 20);
    REQUIRE(host.isConnected());
    REQUIRE(friendCli.isConnected());
    REQUIRE(host.transitSeconds() > 0.0);

    // Move both players right next to the shop counter.
    const glm::vec3 shopFeet{static_cast<float>(counterSpot.x) + 1.f,
                             static_cast<float>(CHUNK_SIZE_Y) - static_cast<float>(counterSpot.y) + 0.5f,
                             static_cast<float>(counterSpot.z)};
    host.sendMove(shopFeet, {0.f, 0.f, 0.f}, true, false, false, false, false);
    friendCli.sendMove(shopFeet + glm::vec3{0.5f, 0.f, 0.5f}, {0.f, 0.f, 0.f}, true, false, false, false, false);
    pump2(server, host, friendCli, 25); // > 0.5s scan interval

    // Both clients must receive Villager snapshots!
    size_t hostVillagers = 0;
    uint32_t counterVillagerId = 0;
    uint32_t otherVillagerId = 0;
    const glm::vec3 counterFeet{static_cast<float>(counterSpot.x),
                                static_cast<float>(CHUNK_SIZE_Y) - static_cast<float>(counterSpot.y) + 0.5f,
                                static_cast<float>(counterSpot.z)};
    for (const auto &m : host.mobs()) {
      if (m.kind == MobKind::Villager) {
        REQUIRE((m.id & VillagerSim::ID_FLAG) != 0);
        hostVillagers++;
        if (glm::distance(m.feet, counterFeet) < 0.8f)
          counterVillagerId = m.id;
        else if (otherVillagerId == 0)
          otherVillagerId = m.id;
      }
    }
    REQUIRE(hostVillagers >= 3);
    REQUIRE(counterVillagerId != 0);
    tradedMerchantId = counterVillagerId;

    // Open barter screen for both players!
    host.sendInteractMob(counterVillagerId);
    friendCli.sendInteractMob(counterVillagerId);
    pump2(server, host, friendCli, 10);
    REQUIRE(host.openContainer() == OpenContainerKind::Trade);
    REQUIRE(friendCli.openContainer() == OpenContainerKind::Trade);
    REQUIRE(host.tradeOffers().size() >= 4);
    const TradeOffer offer0 = host.tradeOffers()[0];
    REQUIRE(offer0.remaining == offer0.maxStock);

    // Without items, trade fails and stock does not change.
    host.sendTrade(0);
    pump2(server, host, friendCli, 6);
    REQUIRE(host.tradeOffers()[0].remaining == offer0.maxStock);

    // Give host the exact barter cost (via creative toggle + give, then back to survival) and trade!
    host.sendSetCreative(true);
    pump2(server, host, friendCli, 4);
    host.sendCreativeGive(offer0.costA.id, offer0.costA.count);
    if (!offer0.costB.empty())
      host.sendCreativeGive(offer0.costB.id, offer0.costB.count);
    host.sendSetCreative(false);
    pump2(server, host, friendCli, 4);

    host.sendTrade(0);
    pump2(server, host, friendCli, 8);
    REQUIRE(host.inventory().countOf(offer0.result.id) >= offer0.result.count);
    REQUIRE(host.tradeOffers()[0].remaining == offer0.maxStock - 1);
    // Remote friend viewing the same shop sees live decremented stock!
    REQUIRE(friendCli.tradeOffers()[0].remaining == offer0.maxStock - 1);
    expectedRemainingAfterSave = offer0.maxStock - 1;

    // Kill another villager and verify it dies & persists in the v5 save.
    if (otherVillagerId != 0) {
      killedVillagerId = otherVillagerId;
      for (int h = 0; h < 10; h++)
        host.sendAttackMob(otherVillagerId);
      pump2(server, host, friendCli, 45);
      bool stillAlive = false;
      for (const auto &m : host.mobs())
        if (m.id == otherVillagerId && m.deathTimer < 0.f)
          stillAlive = true;
      REQUIRE(!stillAlive);
    }

    REQUIRE(server.saveWorldNow());
  }

  // Reload the saved world: verify shop stock & dead resident persisted in format v5!
  {
    WorldSaveData loaded{};
    REQUIRE(loadWorldFromDirectory(saveDir.string(), loaded));
    REQUIRE(loaded.shopStock.size() == 1);
    if (killedVillagerId != 0)
      REQUIRE(!loaded.deadResidents.empty());

    ServerConfig cfg{};
    cfg.seed = 1337;
    cfg.worldDir = saveDir.string();
    cfg.initialTimeOfDay = 11.f;
    cfg.timePaused = true;
    GameServer server(cfg);
    GameClient host;
    host.connectLocal(server.attachLocalClient(), "TraderHost");
    pump1(server, host, 25);

    host.sendInteractMob(tradedMerchantId);
    pump1(server, host, 8);
    REQUIRE(host.openContainer() == OpenContainerKind::Trade);
    REQUIRE(host.tradeOffers()[0].remaining == expectedRemainingAfterSave);
  }

  std::filesystem::remove_all(saveDir);
}

TEST_CASE("Rideable transit: board subway at stop, ride in sync, reject mid-ride leave, leave at next stop",
          "[transit][net]") {
  const WorldGenerator gen{1337};
  const auto city = findCity(gen);
  REQUIRE(city);
  TransitNetwork clientTransit{gen};
  std::vector<const TransitRoute *> routes;
  clientTransit.routesNear(glm::vec2(city->centre), 800.f, routes);

  const TransitRoute *subway = nullptr;
  const TransitRoute *plane = nullptr;
  for (const TransitRoute *r : routes) {
    if (r->kind == VehicleKind::Subway && !subway)
      subway = r;
    if (r->kind == VehicleKind::Plane && !plane)
      plane = r;
  }
  REQUIRE(subway != nullptr);

  ServerConfig cfg{};
  cfg.seed = 1337;
  cfg.initialTimeOfDay = 10.f;
  cfg.timePaused = true;
  cfg.openNetworkOnStart = true;
  cfg.port = 0;
  cfg.enableUpnp = false;
  GameServer server(cfg);
  GameClient host;
  host.connectLocal(server.attachLocalClient(), "Commuter");
  GameClient observer;
  REQUIRE(observer.connectRemote("127.0.0.1", server.activeNetworkPort(), "Observer"));
  pump2(server, host, observer, 20);
  REQUIRE(host.isConnected());
  REQUIRE(observer.isConnected());

  // Advance until subway vehicle 0 is dwelling at stop 0.
  int stopNow = -1;
  for (int guard = 0; guard < 4000; guard++) {
    const double t = host.transitSeconds();
    subway->distanceAt(t, 0, &stopNow);
    if (stopNow == 0)
      break;
    pump2(server, host, observer, 5);
  }
  REQUIRE(stopNow == 0);

  // Place player right beside car 0 at stop 0.
  const VehiclePose vpStop = TransitNetwork::pose(*subway, 0, host.transitSeconds());
  const glm::mat4 carM = TransitNetwork::carTransform(*subway, vpStop, 0);
  const glm::vec3 carMid = glm::vec3(carM * glm::vec4(0.f, -0.5f, -subway->carLength * 0.5f, 1.f));
  const glm::vec3 right = glm::normalize(glm::vec3(carM * glm::vec4(1.f, 0.f, 0.f, 0.f)));
  const glm::vec3 platformStand = carMid + right * 2.5f;
  host.sendMove(platformStand, {0.f, 0.f, 0.f}, true, false, false, false, false);
  pump2(server, host, observer, 4);

  // Client raycast hits the stopped subway car.
  const glm::vec3 rayOrigin = platformStand - glm::vec3{0.f, 1.2f, 0.f};
  const glm::vec3 rayDir = glm::normalize(carMid - rayOrigin);
  const auto hit = clientTransit.raycastVehicles(rayOrigin, rayDir, 8.f, host.transitSeconds());
  REQUIRE(hit.has_value());
  REQUIRE(hit->routeKey == subway->key);
  REQUIRE(hit->stopped);

  // Board the subway!
  host.sendVehicleBoard(hit->routeKey, hit->vehicle, hit->car);
  pump2(server, host, observer, 5);
  REQUIRE(host.ridingVehicle().riding);
  REQUIRE(host.ridingVehicle().routeKey == subway->key);

  // Wait until the train departs (stop == -1) and verify movement + client/server pose agreement + rejected mid-ride leave.
  int curStop = 0;
  for (int guard = 0; guard < 600; guard++) {
    subway->distanceAt(host.transitSeconds(), hit->vehicle, &curStop);
    if (curStop < 0)
      break;
    pump2(server, host, observer, 5);
  }
  REQUIRE(curStop < 0);
  pump2(server, host, observer, 60); // 3 s into acceleration (~18 blocks)
  const glm::vec3 midRideClientPos = TransitNetwork::riderWorldFeet(*subway, host.ridingVehicle(), host.transitSeconds());
  REQUIRE(glm::distance(midRideClientPos, platformStand) > 5.f);
  REQUIRE(!observer.remotePlayers().empty());
  // Client timetable pose agrees with server's authoritative player pose!
  REQUIRE(glm::distance(midRideClientPos, observer.remotePlayers()[0].feet) < 2.0f);

  // Trying to exit while moving must be rejected!
  host.sendVehicleLeave();
  pump2(server, host, observer, 5);
  REQUIRE(host.ridingVehicle().riding);

  // Ride until arriving at the next stop (stop == 1), then leave onto the platform!
  for (int guard = 0; guard < 4000; guard++) {
    subway->distanceAt(host.transitSeconds(), hit->vehicle, &curStop);
    if (curStop >= 0)
      break;
    pump2(server, host, observer, 5);
  }
  REQUIRE(curStop == 1);

  const glm::vec3 arrivalPos = TransitNetwork::riderWorldFeet(*subway, host.ridingVehicle(), host.transitSeconds());
  host.sendVehicleLeave();
  pump2(server, host, observer, 5);
  REQUIRE(!host.ridingVehicle().riding);
  const auto exitTp = host.takeTeleport();
  REQUIRE(exitTp.has_value());
  // Teleported right beside the car at the destination stop (far from stop 0)!
  REQUIRE(glm::distance(exitTp->feet, arrivalPos) < 5.f);
  REQUIRE(glm::distance(exitTp->feet, platformStand) > 100.f);

  // Plane check: verify plane route exists and gates are the only stops.
  if (plane) {
    REQUIRE(plane->stops.size() == 2);
  }
}
