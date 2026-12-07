#include <catch2/catch_test_macros.hpp>

#include "net/game_client.hpp"
#include "net/game_server.hpp"
#include "world/world_generator.hpp"

using namespace lve;

// Regression: a player on a city street at rush hour must see a crowd. Two bugs hid it: plans
// were invalidated whenever the time of day was paused or drifted (every resident was re-planned
// forever, nobody got placed), and all villagers went out in one huge reliable message per tick
// that fell hopelessly behind.
TEST_CASE("A player on a city street at rush hour sees a crowd of villagers", "[villagers][net]") {
  ServerConfig cfg{};
  cfg.seed = 1337;
  cfg.enableUpnp = false;
  cfg.initialTimeOfDay = 8.25f;
  cfg.timePaused = true;
  GameServer server(cfg);
  GameClient client;
  client.connectLocal(server.attachLocalClient(), "Commuter");
  for (int i = 0; i < 20; i++) {
    server.tickOnce(GameServer::TICK_DT);
    client.poll(GameServer::TICK_DT);
  }
  REQUIRE(client.isConnected());

  // The nearest city's avenue at +128 north of its centre.
  const WorldGenerator generator{1337};
  std::shared_ptr<const Settlement> city;
  for (int rx = -2; rx <= 2 && !city; rx++)
    for (int rz = -2; rz <= 2 && !city; rz++)
      city = generator.settlements().cityInRegion(rx, rz);
  REQUIRE(city);
  client.sendAdminTeleport(city->centre.x + 300, city->centre.y + 133);
  client.sendAdminSetTime(8.25f, true, 20.f);

  size_t most = 0;
  for (int i = 0; i < 20 * 20; i++) { // 20 simulated seconds
    server.tickOnce(GameServer::TICK_DT);
    client.poll(GameServer::TICK_DT);
    most = std::max(most, client.mobs().size());
  }
  REQUIRE(most >= 100);
}
