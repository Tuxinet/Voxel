#pragma once

#include "engine/lve_device.hpp"
#include "engine/lve_texture.hpp"
#include "net/game_client.hpp"
#include "net/game_server.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <cstdint>
#include <map>
#include <string>
#include <unordered_set>
#include <vector>

namespace lve {

// One-shot UI actions emitted by GameHud each frame for FirstApp to execute.
struct HudActions {
  bool openHostNetwork = false;
  uint16_t hostPort = DEFAULT_SERVER_PORT;
  bool hostUpnp = true;
  bool closeHostNetwork = false;
  std::string kickPlayer;

  bool joinRemote = false;
  std::string joinHost;
  uint16_t joinPort = DEFAULT_SERVER_PORT;
  std::string username;

  bool returnToSingleplayer = false;
  bool saveWorld = false;
  bool quitApp = false;
};

// Gameplay HUD and modal screens (Vitals, Hotbar, Mining progress, Inventory, Crafting Table,
// Recipe Book, Furnace, Chest, Creative Palette, Death screen, Chat, and Multiplayer Host/Join).
// Shares the ImGui context created by LveDebugUi.
class GameHud {
public:
  GameHud(LveDevice &device, const LveTextureArray &blockTextures, const LveTexture2D &itemTextures);
  ~GameHud();

  GameHud(const GameHud &) = delete;
  GameHud &operator=(const GameHud &) = delete;

  // Handles E (inventory), T (chat), F2 (multiplayer menu), Esc (close modals).
  void handleHotkeys(GameClient &client, bool debugMenuOpen, bool mouseCaptured);

  // Draws HUD overlays and any open modal windows. Returns requested high-level actions.
  HudActions draw(GameClient &client, GameServer *localServer, const glm::mat4 &viewProjection,
                  float mineProgress, bool mouseCaptured, const std::string &currentUsername);

  // True whenever a gameplay modal (inventory, container, chat, death, multiplayer menu) wants the mouse.
  bool isModalOpen(const GameClient &client) const;
  bool wantsKeyboard(const GameClient &client) const;
  bool isMultiplayerMenuOpen() const { return multiplayerMenuOpen; }
  void openMultiplayerMenu() { multiplayerMenuOpen = true; }

private:
  void drawVitalsAndHotbar(const GameClient &client, float mineProgress);
  void drawNameplates(const GameClient &client, const glm::mat4 &viewProjection);
  void drawChat(GameClient &client);
  void drawContainerModal(GameClient &client);
  void drawRecipeBook(GameClient &client, int gridDim);
  void drawCreativePalette(GameClient &client);
  void drawDeathScreen(GameClient &client);
  void drawMultiplayerMenu(GameClient &client, GameServer *localServer, HudActions &actions);

  void drawItemIcon(const ItemStack &stack, float x0, float y0, float x1, float y1, bool drawToForeground = false);
  void drawSlotWidget(const char *id, const ItemStack &stack, float size, GameClient &client, SlotRegion region,
                      uint8_t index, const char *placeholder = nullptr);
  void drawItemTooltip(const ItemStack &stack);
  uint64_t blockTileIcon(uint32_t tile);

  LveDevice &device;
  const LveTextureArray &blockTextures;
  const LveTexture2D &itemTextures;

  struct BlockIcon {
    VkImageView view = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
  };
  std::map<uint32_t, BlockIcon> blockIcons;
  VkDescriptorSet itemAtlasSet = VK_NULL_HANDLE;

  bool chatOpen = false;
  bool focusChatInput = false;
  char chatBuf[200]{};

  bool multiplayerMenuOpen = false;
  bool showRecipeBook = true;
  bool showCreativeTab = false;
  bool rightDragActive = false;
  std::unordered_set<uint32_t> rightDragVisited;
  char recipeSearch[64]{};
  char creativeSearch[64]{};

  // Multiplayer form inputs.
  char usernameBuf[32] = "Player";
  char joinAddrBuf[128] = "127.0.0.1:25565";
  int hostPortInput = DEFAULT_SERVER_PORT;
  bool hostUpnpInput = true;
  bool usernameInit = false;

  int lastHotbarSlot = -1;
  ItemId lastHotbarItem = ItemId::NONE;
  float hotbarNameTimer = 0.f;
};

} // namespace lve
