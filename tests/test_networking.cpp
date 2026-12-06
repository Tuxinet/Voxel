#include <catch2/catch_test_macros.hpp>

#include "net/game_client.hpp"
#include "net/game_server.hpp"
#include "net/udp_transport.hpp"

#include <chrono>
#include <cmath>
#include <thread>

using namespace lve;

namespace {
void pump(GameServer &server, GameClient &a, GameClient &b, int ticks = 10) {
  for (int i = 0; i < ticks; i++) {
    server.tickOnce(GameServer::TICK_DT);
    a.poll(GameServer::TICK_DT);
    b.poll(GameServer::TICK_DT);
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
}
} // namespace

TEST_CASE("UdpTransport reliable ordered delivery and fragmentation over IPv4 and IPv6", "[net]") {
  UdpTransport srv;
  REQUIRE(srv.listen(0));
  const uint16_t port = srv.boundPort();
  REQUIRE(port > 0);

  UdpTransport cli4;
  REQUIRE(cli4.connect("127.0.0.1", port));

  // Send a large 4500-byte payload that must be fragmented across 5 UDP frames and reassembled.
  std::vector<uint8_t> big(4500);
  for (size_t i = 0; i < big.size(); i++)
    big[i] = static_cast<uint8_t>((i * 37 + 13) & 0xFF);
  cli4.send(UdpTransport::SERVER_PEER_ID, Channel::Reliable, big);

  std::vector<uint8_t> received;
  for (int i = 0; i < 40 && received.empty(); i++) {
    std::vector<TransportEvent> evs;
    srv.poll(evs);
    cli4.poll(evs);
    for (const auto &ev : evs) {
      if (ev.type == TransportEvent::Type::Packet && ev.payload.size() == big.size())
        received = ev.payload;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  REQUIRE(received == big);

  // Also test native IPv6 loopback [::1] on the exact same dual-stack socket!
  UdpTransport cli6;
  REQUIRE(cli6.connect("::1", port));
  std::vector<uint8_t> msg6{1, 2, 3, 4, 5, 42};
  cli6.send(UdpTransport::SERVER_PEER_ID, Channel::Reliable, msg6);

  std::vector<uint8_t> got6;
  for (int i = 0; i < 40 && got6.empty(); i++) {
    std::vector<TransportEvent> evs;
    srv.poll(evs);
    cli6.poll(evs);
    for (const auto &ev : evs) {
      if (ev.type == TransportEvent::Type::Packet && ev.payload == msg6)
        got6 = ev.payload;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  REQUIRE(got6 == msg6);
}

TEST_CASE("GameServer + 2 Clients multiplayer sync: blocks, crafting, shared chest, chat", "[net]") {
  ServerConfig cfg{};
  cfg.seed = 1337;
  cfg.openNetworkOnStart = true;
  cfg.port = 0; // ephemeral port
  cfg.enableUpnp = false;

  GameServer server(cfg);
  REQUIRE(server.isNetworkOpen());
  const uint16_t port = server.activeNetworkPort();

  // Client A connects locally (like Listen Host), Client B connects via UDP (like remote friend).
  GameClient host;
  host.connectLocal(server.attachLocalClient(), "HostPlayer");
  GameClient friendCli;
  REQUIRE(friendCli.connectRemote("127.0.0.1", port, "FriendPlayer"));

  pump(server, host, friendCli, 20);
  REQUIRE(host.isConnected());
  REQUIRE(friendCli.isConnected());
  REQUIRE(server.connectedPlayerCount() == 2);

  // Both should see each other in remotePlayers!
  REQUIRE(host.remotePlayers().size() == 1);
  REQUIRE(host.remotePlayers()[0].name == "FriendPlayer");
  REQUIRE(friendCli.remotePlayers().size() == 1);
  REQUIRE(friendCli.remotePlayers()[0].name == "HostPlayer");

  // Host enters creative, gets a Chest + Diamond Pickaxe, places the Chest, puts Pickaxe inside.
  host.sendSetCreative(true);
  pump(server, host, friendCli, 5);
  host.sendCreativeGive(ItemId::CHEST, 1);
  host.sendCreativeGive(ItemId::DIAMOND_PICKAXE, 1);
  pump(server, host, friendCli, 5);
  REQUIRE(host.inventory().main[0].id == ItemId::CHEST);
  REQUIRE(host.inventory().main[1].id == ItemId::DIAMOND_PICKAXE);

  const auto tp = host.takeTeleport();
  REQUIRE(tp.has_value());
  const glm::ivec3 chestPos{static_cast<int>(std::round(tp->feet.x)) + 1, static_cast<int>(std::round(tp->feet.y)) - 1,
                            static_cast<int>(std::round(tp->feet.z))};
  host.sendSelectHotbar(0);
  host.sendPlaceBlock(chestPos);
  pump(server, host, friendCli, 10);

  // Friend client must have received the BlockUpdate for the placed chest!
  const auto friendUpdates = friendCli.takeBlockUpdates();
  bool sawChest = false;
  for (const auto &[p, b] : friendUpdates) {
    if (p == chestPos && b == BlockState::CHEST)
      sawChest = true;
  }
  REQUIRE(sawChest);

  // Host opens the chest and shift-clicks Diamond Pickaxe (slot 1) into the chest.
  host.sendInteractBlock(chestPos);
  pump(server, host, friendCli, 5);
  REQUIRE(host.openContainer() == OpenContainerKind::Chest);
  host.sendSlotClick(SlotRegion::Main, 1, ClickAction::ShiftLeft);
  pump(server, host, friendCli, 5);
  REQUIRE(host.chestState().slots[0].id == ItemId::DIAMOND_PICKAXE);

  // Friend opens the SAME chest and sees the Diamond Pickaxe, then shift-clicks it into their inventory!
  friendCli.sendInteractBlock(chestPos);
  pump(server, host, friendCli, 8);
  REQUIRE(friendCli.openContainer() == OpenContainerKind::Chest);
  REQUIRE(friendCli.chestState().slots[0].id == ItemId::DIAMOND_PICKAXE);

  friendCli.sendSlotClick(SlotRegion::Chest, 0, ClickAction::ShiftLeft);
  pump(server, host, friendCli, 8);
  REQUIRE(friendCli.inventory().countOf(ItemId::DIAMOND_PICKAXE) == 1);
  REQUIRE(host.chestState().slots[0].empty()); // synced live to Host too!

  // Chat broadcast test.
  host.sendChat("Hello friend!");
  pump(server, host, friendCli, 8);
  bool sawChat = false;
  for (const auto &line : friendCli.chatLog()) {
    if (line.sender == "HostPlayer" && line.text == "Hello friend!")
      sawChat = true;
  }
  REQUIRE(sawChat);
}

TEST_CASE("GameServer world time is shared by the listen host and a remote client", "[net]") {
  ServerConfig cfg{};
  cfg.seed = 1337;
  cfg.openNetworkOnStart = true;
  cfg.port = 0;
  cfg.enableUpnp = false;
  cfg.initialTimeOfDay = 22.f; // night (e.g. loaded from the save)
  cfg.timePaused = true;

  GameServer server(cfg);
  REQUIRE(server.isNetworkOpen());
  GameClient host;
  host.connectLocal(server.attachLocalClient(), "HostPlayer");
  GameClient friendCli;
  REQUIRE(friendCli.connectRemote("127.0.0.1", server.activeNetworkPort(), "FriendPlayer"));
  pump(server, host, friendCli, 20);
  REQUIRE(host.isConnected());
  REQUIRE(friendCli.isConnected());

  REQUIRE(host.hasServerTime());
  REQUIRE(friendCli.hasServerTime());
  REQUIRE(std::abs(host.worldTimeOfDay() - 22.f) < 0.01f);
  REQUIRE(std::abs(friendCli.worldTimeOfDay() - 22.f) < 0.01f);

  // Host sets the time to noon and unpauses: the friend follows without waiting for the 2 s sync.
  host.sendAdminSetTime(12.f, false, 1.f);
  pump(server, host, friendCli, 5);
  REQUIRE(std::abs(host.worldTimeOfDay() - 12.f) < 0.15f); // 5 ticks at 0.4 h/s
  REQUIRE(std::abs(friendCli.worldTimeOfDay() - 12.f) < 0.15f);

  // Both keep advancing at the server's day length (1 min/day → 0.4 h/s) and stay together.
  pump(server, host, friendCli, 40); // 2 s
  REQUIRE(host.worldTimeOfDay() > 12.5f);
  REQUIRE(std::abs(host.worldTimeOfDay() - friendCli.worldTimeOfDay()) < 0.1f);
}
