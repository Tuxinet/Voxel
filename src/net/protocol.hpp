#pragma once

#include "game/inventory.hpp"
#include "game/item_types.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <cstdint>
#include <string>

namespace lve {

constexpr uint16_t PROTOCOL_VERSION = 4; // 2: 16-bit block states, 3: villagers + transit clock, 4: mob lean
constexpr uint16_t DEFAULT_SERVER_PORT = 25565;

enum class PacketType : uint8_t {
  // Client -> Server
  C2S_Hello = 1,
  C2S_PlayerMove = 2,
  C2S_BreakBlock = 3,
  C2S_PlaceBlock = 4,
  C2S_InteractBlock = 5,
  C2S_AttackMob = 6,
  C2S_EatHeld = 7,
  C2S_DropHeld = 8,
  C2S_SelectHotbar = 9,
  C2S_SlotClick = 10,
  C2S_CraftTake = 11,
  C2S_CloseContainer = 12,
  C2S_CreativeGive = 13,
  C2S_SetCreative = 14,
  C2S_Respawn = 15,
  C2S_Chat = 16,
  C2S_AdminResetWorld = 17,
  C2S_AdminSaveWorld = 18,
  C2S_AdminTeleport = 19,
  C2S_AdminSetTime = 20,
  C2S_PlaceBoat = 21,
  C2S_BoatInteract = 22,
  C2S_BoatInput = 23,
  C2S_AttackBoat = 24,
  C2S_UseBucket = 25,
  C2S_UseLighter = 26,
  C2S_AdminSwitchDimension = 27,
  C2S_AdminSetWeather = 28,
  C2S_InteractMob = 29,
  C2S_Trade = 30,
  C2S_VehicleBoard = 31,
  C2S_VehicleLeave = 32,

  // Server -> Client
  S2C_Welcome = 100,
  S2C_WorldEditsBatch = 101,
  S2C_BlockUpdate = 102,
  S2C_SelfState = 103,
  S2C_TeleportSelf = 104,
  S2C_ContainerState = 105,
  S2C_RemotePlayers = 106,
  S2C_MobSnapshots = 107,
  S2C_DroppedItems = 108,
  S2C_WorldTime = 109,
  S2C_Chat = 110,
  S2C_WorldReset = 111,
  S2C_Reject = 112,
  S2C_BoatSnapshots = 113,
  S2C_ChangeDimension = 114,
  S2C_PlayerKnockback = 115,
  S2C_Weather = 116,   // u8 kind, u8 mode (game/weather.hpp)
  S2C_Lightning = 117, // vec3 strike point (top of the struck block), u32 bolt seed
  S2C_TradeOffers = 118,
  S2C_RiderState = 119,
};

enum class OpenContainerKind : uint8_t {
  None = 0,
  PlayerInventory = 1,
  CraftingTable = 2,
  Furnace = 3,
  Chest = 4,
  Trade = 5
};

enum class SlotRegion : uint8_t {
  Main = 0,         // index 0..35
  Armor = 1,        // index 0..3
  CraftGrid = 2,    // index 0..3 (2x2) or 0..8 (3x3)
  FurnaceInput = 3, // index 0
  FurnaceFuel = 4,  // index 0
  FurnaceOutput = 5,// index 0
  Chest = 6,        // index 0..26
};

struct RemotePlayerSnapshot {
  uint32_t id = 0;
  std::string name;
  glm::vec3 feet{0.f};
  float yaw = 0.f;
  float pitch = 0.f;
  float walkPhase = 0.f;
  float hurtTimer = 0.f;
  ItemId heldItem = ItemId::NONE;
  bool dead = false;
};

struct ChatLine {
  std::string sender;
  std::string text;
  float age = 0.f;
};

} // namespace lve
