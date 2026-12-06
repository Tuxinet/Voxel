#include "game/world_persistence.hpp"
#include "net/game_server.hpp"

// std
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

namespace {
std::atomic<bool> gStopRequested{false};

void handleSignal(int) { gStopRequested = true; }

void printUsage(const char *argv0) {
  std::cout << "Usage: " << argv0 << " [options]\n"
            << "  --port <port>          UDP port to listen on (default 25565)\n"
            << "  --seed <int>           World seed for new worlds (default 1337)\n"
            << "  --world <dir>          World save directory (default ~/.local/share/voxel/worlds/default)\n"
            << "  --max-players <n>      Maximum concurrent players (default 16)\n"
            << "  --save-interval <sec>  Autosave interval in seconds (default 60)\n"
            << "  --no-upnp              Disable automatic UPnP / NAT-PMP port mapping\n"
            << "  --help                 Show this help\n";
}
} // namespace

int main(int argc, char **argv) {
  lve::ServerConfig cfg{};
  cfg.worldDir = lve::defaultWorldDirectory();
  cfg.openNetworkOnStart = true;
  cfg.enableUpnp = true;

  for (int i = 1; i < argc; i++) {
    const std::string arg = argv[i];
    if (arg == "--help" || arg == "-h") {
      printUsage(argv[0]);
      return 0;
    } else if (arg == "--port" && i + 1 < argc) {
      cfg.port = static_cast<uint16_t>(std::atoi(argv[++i]));
    } else if (arg == "--seed" && i + 1 < argc) {
      cfg.seed = std::atoi(argv[++i]);
    } else if (arg == "--world" && i + 1 < argc) {
      cfg.worldDir = argv[++i];
    } else if (arg == "--max-players" && i + 1 < argc) {
      cfg.maxPlayers = static_cast<size_t>(std::max(1, std::atoi(argv[++i])));
    } else if (arg == "--save-interval" && i + 1 < argc) {
      cfg.autosaveSeconds = static_cast<float>(std::atof(argv[++i]));
    } else if (arg == "--no-upnp") {
      cfg.enableUpnp = false;
    } else {
      std::cerr << "Unknown argument: " << arg << std::endl;
      printUsage(argv[0]);
      return 1;
    }
  }

  std::signal(SIGINT, handleSignal);
  std::signal(SIGTERM, handleSignal);

  std::cout << "=== Voxel Dedicated Server ===" << std::endl;
  std::cout << "World dir: " << cfg.worldDir << " | Port: " << cfg.port << " | Max players: " << cfg.maxPlayers
            << std::endl;

  lve::GameServer server(cfg);
  if (!server.isNetworkOpen()) {
    std::cerr << "Failed to start network listener on UDP port " << cfg.port << std::endl;
    return 1;
  }

  bool reportedNat = !cfg.enableUpnp;
  using Clock = std::chrono::steady_clock;
  auto nextTick = Clock::now();
  while (!gStopRequested) {
    server.tickOnce(lve::GameServer::TICK_DT);

    if (!reportedNat) {
      const auto nat = server.natStatus();
      if (nat.state != lve::NatStatus::State::Mapping && nat.state != lve::NatStatus::State::Idle) {
        reportedNat = true;
        std::cout << "[NAT] " << nat.message << std::endl;
        if (!nat.externalIpv4.empty())
          std::cout << "[NAT] External IPv4: " << nat.externalIpv4 << ":" << server.activeNetworkPort() << std::endl;
        if (!nat.localIpv4.empty())
          std::cout << "[NAT] LAN IPv4:      " << nat.localIpv4 << ":" << server.activeNetworkPort() << std::endl;
        if (!nat.globalIpv6.empty())
          std::cout << "[NAT] Global IPv6:   [" << nat.globalIpv6 << "]:" << server.activeNetworkPort() << std::endl;
      }
    }

    nextTick += std::chrono::milliseconds(50);
    const auto now = Clock::now();
    if (nextTick > now)
      std::this_thread::sleep_until(nextTick);
    else
      nextTick = now;
  }

  std::cout << "\n[Server] Shutting down and saving world..." << std::endl;
  server.stop();
  std::cout << "[Server] Clean shutdown complete." << std::endl;
  return 0;
}
