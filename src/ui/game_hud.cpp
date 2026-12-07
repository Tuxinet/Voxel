#include "game_hud.hpp"

#include "game/item_textures.hpp"
#include "game/recipe_registry.hpp"

// libs
#include "imgui.h"
#include "imgui_impl_vulkan.h"

// std
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace lve {

namespace {

// Linearise sRGB [0..255] to linear ImU32 for our sRGB swapchain.
ImU32 linCol(int r, int g, int b, int a = 255) {
  auto toLin = [](int c) -> int {
    const float f = std::clamp(c / 255.f, 0.f, 1.f);
    return static_cast<int>(std::pow(f, 2.2f) * 255.f + 0.5f);
  };
  return IM_COL32(toLin(r), toLin(g), toLin(b), std::clamp(a, 0, 255));
}

ImU32 linearVecCol(glm::vec3 c, float a = 1.f) {
  c = glm::clamp(c, 0.f, 1.f);
  return IM_COL32(static_cast<int>(c.r * 255.f), static_cast<int>(c.g * 255.f), static_cast<int>(c.b * 255.f),
                  static_cast<int>(std::clamp(a, 0.f, 1.f) * 255.f));
}

bool containsCaseInsensitive(const char *haystack, const char *needle) {
  if (!needle || !*needle)
    return true;
  std::string h(haystack ? haystack : ""), n(needle);
  for (char &c : h)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  for (char &c : n)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return h.find(n) != std::string::npos;
}

bool parseHostPort(const std::string &input, std::string &hostOut, uint16_t &portOut) {
  std::string s = input;
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
    s.erase(s.begin());
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
    s.pop_back();
  if (s.empty())
    return false;

  portOut = DEFAULT_SERVER_PORT;
  if (s.front() == '[') {
    const auto close = s.find(']');
    if (close == std::string::npos)
      return false;
    hostOut = s.substr(1, close - 1);
    if (close + 1 < s.size() && s[close + 1] == ':')
      portOut = static_cast<uint16_t>(std::atoi(s.substr(close + 2).c_str()));
    return !hostOut.empty();
  }
  const auto colon = s.rfind(':');
  const auto firstColon = s.find(':');
  if (colon != std::string::npos && colon == firstColon) {
    hostOut = s.substr(0, colon);
    portOut = static_cast<uint16_t>(std::atoi(s.substr(colon + 1).c_str()));
  } else {
    hostOut = s;
  }
  return !hostOut.empty();
}

const char *categoryLabel(ItemCategory c) {
  switch (c) {
  case ItemCategory::Block: return "Block";
  case ItemCategory::Material: return "Material";
  case ItemCategory::Tool: return "Tool";
  case ItemCategory::Weapon: return "Weapon";
  case ItemCategory::Armor: return "Armor";
  case ItemCategory::Food: return "Food";
  default: return "";
  }
}

const char *ingredientDisplayName(const Ingredient &ing) {
  if (ing.tag == ItemTag::AnyPlanks)
    return "Any Planks";
  if (ing.tag == ItemTag::AnyLog)
    return "Any Log";
  if (ing.tag == ItemTag::AnyCoal)
    return "Coal/Charcoal";
  if (ing.tag == ItemTag::AnyStone)
    return "Any Stone";
  if (ing.item != ItemId::NONE)
    return itemDef(ing.item).name;
  return "";
}

} // namespace

GameHud::GameHud(LveDevice &device, const LveTextureArray &blockTextures, const LveTexture2D &itemTextures)
    : device{device}, blockTextures{blockTextures}, itemTextures{itemTextures} {
  itemAtlasSet = ImGui_ImplVulkan_AddTexture(itemTextures.getSampler(), itemTextures.getImageView(),
                                             VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

GameHud::~GameHud() {
  if (itemAtlasSet != VK_NULL_HANDLE)
    ImGui_ImplVulkan_RemoveTexture(itemAtlasSet);
  for (auto &[tile, icon] : blockIcons) {
    ImGui_ImplVulkan_RemoveTexture(icon.set);
    vkDestroyImageView(device.device(), icon.view, nullptr);
  }
}

uint64_t GameHud::blockTileIcon(uint32_t tile) {
  auto it = blockIcons.find(tile);
  if (it == blockIcons.end()) {
    BlockIcon icon{};
    icon.view = blockTextures.createLayerView(tile);
    icon.set = ImGui_ImplVulkan_AddTexture(blockTextures.getSampler(), icon.view,
                                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    it = blockIcons.emplace(tile, icon).first;
  }
  return reinterpret_cast<uint64_t>(it->second.set);
}

bool GameHud::isModalOpen(const GameClient &client) const {
  return client.openContainer() != OpenContainerKind::None || chatOpen || multiplayerMenuOpen || client.vitals().dead;
}

bool GameHud::wantsKeyboard(const GameClient &client) const {
  return isModalOpen(client) || ImGui::GetIO().WantTextInput;
}

void GameHud::handleHotkeys(GameClient &client, bool debugMenuOpen, bool mouseCaptured) {
  if (debugMenuOpen || client.vitals().dead)
    return;

  if (ImGui::IsKeyPressed(ImGuiKey_F2, false)) {
    if (client.openContainer() != OpenContainerKind::None)
      client.sendCloseContainer();
    chatOpen = false;
    multiplayerMenuOpen = !multiplayerMenuOpen;
    return;
  }

  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
    if (chatOpen) {
      chatOpen = false;
      return;
    }
    if (client.openContainer() != OpenContainerKind::None) {
      client.sendCloseContainer();
      return;
    }
    if (multiplayerMenuOpen) {
      multiplayerMenuOpen = false;
      return;
    }
    // When mouse isn't captured and no modal is open, Esc toggles Pause/Multiplayer menu.
    if (!mouseCaptured) {
      multiplayerMenuOpen = true;
      return;
    }
  }

  if (chatOpen || multiplayerMenuOpen || ImGui::GetIO().WantTextInput)
    return;

  if (ImGui::IsKeyPressed(ImGuiKey_E, false)) {
    if (client.openContainer() != OpenContainerKind::None)
      client.sendCloseContainer();
    else
      client.openPlayerInventoryLocally();
    return;
  }

  if (client.openContainer() == OpenContainerKind::None && ImGui::IsKeyPressed(ImGuiKey_T, false)) {
    chatOpen = true;
    focusChatInput = true;
    chatBuf[0] = '\0';
  }
}

void GameHud::drawItemIcon(const ItemStack &stack, float x0, float y0, float x1, float y1, bool drawToForeground) {
  if (stack.empty())
    return;
  const ItemDef &def = itemDef(stack.id);
  ImDrawList *dl = drawToForeground ? ImGui::GetForegroundDrawList() : ImGui::GetWindowDrawList();
  if (!drawToForeground && !dl)
    dl = ImGui::GetBackgroundDrawList();

  if (def.iconFromBlocks) {
    const BlockProperties &bp = blockProperties(def.placesBlock);
    if (bp.stained) {
      dl->AddRectFilled({x0, y0}, {x1, y1}, linearVecCol(glm::vec3(bp.tint), 0.85f));
      dl->AddImage(ImTextureRef(blockTileIcon(def.iconTile)), {x0, y0}, {x1, y1});
    } else {
      dl->AddImage(ImTextureRef(blockTileIcon(def.iconTile)), {x0, y0}, {x1, y1}, {0, 0}, {1, 1},
                   linearVecCol(glm::vec3(def.iconTint)));
    }
  } else {
    const uint32_t col = def.iconTile % item_tex::SHEET_COLUMNS;
    const uint32_t row = def.iconTile / item_tex::SHEET_COLUMNS;
    const float du = 1.f / static_cast<float>(item_tex::SHEET_COLUMNS);
    const float dv = 1.f / static_cast<float>(item_tex::SHEET_ROWS);
    dl->AddImage(ImTextureRef(reinterpret_cast<uint64_t>(itemAtlasSet)), {x0, y0}, {x1, y1},
                 {col * du, row * dv}, {(col + 1) * du, (row + 1) * dv});
  }

  // Durability bar for damaged tools/armor.
  if (def.maxDurability > 0 && stack.durability < def.maxDurability) {
    const float frac = std::clamp(static_cast<float>(stack.durability) / static_cast<float>(def.maxDurability), 0.f, 1.f);
    const float w = x1 - x0;
    const float barH = std::max(3.f, w * 0.09f);
    dl->AddRectFilled({x0, y1 - barH}, {x1, y1}, linCol(18, 18, 20, 230));
    const ImU32 barCol = frac > 0.5f ? linCol(64, 224, 72) : (frac > 0.25f ? linCol(240, 200, 48) : linCol(232, 48, 48));
    dl->AddRectFilled({x0, y1 - barH}, {x0 + w * frac, y1}, barCol);
  }

  // Stack count badge.
  if (stack.count > 1) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%u", static_cast<unsigned>(stack.count));
    const ImVec2 ts = ImGui::CalcTextSize(buf);
    const ImVec2 pos{x1 - ts.x + 1.f, y1 - ts.y + 2.f};
    dl->AddText({pos.x + 1.f, pos.y + 1.f}, linCol(10, 10, 10, 230), buf);
    dl->AddText(pos, linCol(255, 255, 255, 255), buf);
  }
}

void GameHud::drawItemTooltip(const ItemStack &stack) {
  if (stack.empty())
    return;
  const ItemDef &def = itemDef(stack.id);
  ImGui::BeginTooltip();
  ImGui::TextUnformatted(def.name);
  ImGui::TextDisabled("%s", categoryLabel(def.category));
  if (def.attackDamage > 1.f)
    ImGui::Text("Attack Damage: %.1f", def.attackDamage);
  if (def.toolType != ToolCategory::None)
    ImGui::Text("Mining Speed: %.1fx (Tier %u)", def.miningSpeed, static_cast<unsigned>(def.toolTier));
  if (def.armorPoints > 0.f)
    ImGui::Text("Armor: +%.1f", def.armorPoints);
  if (def.hungerRestore > 0.f)
    ImGui::Text("Restores %.0f Hunger (%.1f Saturation)", def.hungerRestore, def.saturationRestore);
  if (def.fuelSeconds > 0.f)
    ImGui::Text("Furnace Fuel: %.0fs", def.fuelSeconds);
  if (def.maxDurability > 0)
    ImGui::Text("Durability: %u / %u", static_cast<unsigned>(stack.durability), static_cast<unsigned>(def.maxDurability));
  ImGui::EndTooltip();
}

void GameHud::drawSlotWidget(const char *id, const ItemStack &stack, float size, GameClient &client, SlotRegion region,
                             uint8_t index, const char *placeholder) {
  const ImVec2 p0 = ImGui::GetCursorScreenPos();
  const ImVec2 p1{p0.x + size, p0.y + size};
  ImGui::InvisibleButton(id, {size, size});
  const bool hovered = ImGui::IsItemHovered();

  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(p0, p1, hovered ? linCol(92, 96, 108, 220) : linCol(52, 54, 62, 210), 4.f);
  dl->AddRect(p0, p1, hovered ? linCol(235, 240, 255, 230) : linCol(115, 118, 130, 180), 4.f, 0, 1.5f);

  if (!stack.empty()) {
    const float pad = size * 0.12f;
    drawItemIcon(stack, p0.x + pad, p0.y + pad, p1.x - pad, p1.y - pad, false);
  } else if (placeholder) {
    const ImVec2 ts = ImGui::CalcTextSize(placeholder);
    dl->AddText({p0.x + (size - ts.x) * 0.5f, p0.y + (size - ts.y) * 0.5f}, linCol(140, 144, 156, 140), placeholder);
  }

  if (hovered) {
    if (!stack.empty() && client.inventory().cursor.empty())
      drawItemTooltip(stack);
    const uint32_t slotKey = (static_cast<uint32_t>(region) << 8) | static_cast<uint32_t>(index);
    const bool outputOnly = (region == SlotRegion::FurnaceOutput);
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      const bool shift = ImGui::GetIO().KeyShift;
      client.sendSlotClick(region, index, shift ? ClickAction::ShiftLeft : ClickAction::Left);
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
      if (!client.inventory().cursor.empty() && !outputOnly) {
        rightDragActive = true;
        rightDragVisited.clear();
        rightDragVisited.insert(slotKey);
      }
      client.sendSlotClick(region, index, ClickAction::Right);
    } else if (rightDragActive && ImGui::IsMouseDown(ImGuiMouseButton_Right) && !outputOnly &&
               !client.inventory().cursor.empty() && !rightDragVisited.count(slotKey)) {
      // Minecraft-style right-click drag: paint 1 item into each newly hovered slot.
      rightDragVisited.insert(slotKey);
      client.sendSlotClick(region, index, ClickAction::Right);
    }
  }
}

void GameHud::drawVitalsAndHotbar(const GameClient &client, float mineProgress) {
  ImDrawList *draw = ImGui::GetBackgroundDrawList();
  const ImVec2 display = ImGui::GetIO().DisplaySize;
  const PlayerVitals &v = client.vitals();
  const Inventory &inv = client.inventory();

  // Hurt flash vignette.
  if (v.hurtFlashTimer > 0.f && !client.isCreative()) {
    const float alpha = std::clamp(v.hurtFlashTimer / 0.35f, 0.f, 1.f) * 0.40f;
    draw->AddRectFilled({0, 0}, display, linCol(210, 20, 20, static_cast<int>(alpha * 255.f)));
  }

  // Mining progress bar right beneath the crosshair.
  if (mineProgress > 0.01f && !client.isCreative()) {
    const float bw = 72.f, bh = 7.f;
    const ImVec2 a{display.x * 0.5f - bw * 0.5f, display.y * 0.5f + 22.f};
    draw->AddRectFilled(a, {a.x + bw, a.y + bh}, linCol(20, 20, 24, 200), 3.f);
    draw->AddRectFilled({a.x + 1.f, a.y + 1.f}, {a.x + 1.f + (bw - 2.f) * std::clamp(mineProgress, 0.f, 1.f), a.y + bh - 1.f},
                        linCol(235, 204, 72, 240), 2.f);
  }

  // Hotbar geometry.
  const float slot = std::clamp(display.y * 0.055f, 44.f, 68.f);
  const float gap = slot * 0.08f;
  const float width = Inventory::HOTBAR_SIZE * slot + (Inventory::HOTBAR_SIZE - 1) * gap;
  const ImVec2 origin{(display.x - width) * 0.5f, display.y - slot - slot * 0.32f};

  // Survival Vitals directly above the hotbar (10 hearts left, 10 hunger drumsticks right).
  float topOfHudY = origin.y - gap * 2.f;
  if (!client.isCreative()) {
    const float iconSize = std::clamp(slot * 0.30f, 13.f, 20.f);
    const float iconGap = 3.f;
    const float barY = origin.y - iconSize - 10.f;
    topOfHudY = barY;

    // 10 Hearts (left half).
    for (int i = 0; i < 10; i++) {
      const float hx = origin.x + i * (iconSize + iconGap);
      const float hpForHeart = v.health - i * 2.f;
      draw->AddRectFilled({hx, barY}, {hx + iconSize, barY + iconSize}, linCol(24, 18, 22, 200), 3.f);
      if (hpForHeart >= 2.f) {
        draw->AddRectFilled({hx + 2.f, barY + 2.f}, {hx + iconSize - 2.f, barY + iconSize - 2.f}, linCol(224, 34, 42), 2.f);
      } else if (hpForHeart >= 0.5f) {
        draw->AddRectFilled({hx + 2.f, barY + 2.f}, {hx + iconSize * 0.5f, barY + iconSize - 2.f}, linCol(224, 34, 42), 2.f);
      }
      draw->AddRect({hx, barY}, {hx + iconSize, barY + iconSize}, linCol(18, 12, 14, 220), 3.f);
    }

    // Armor icons above hearts when wearing armor.
    const float armorPts = inv.totalArmorPoints();
    if (armorPts > 0.f) {
      const float armY = barY - iconSize - 5.f;
      topOfHudY = std::min(topOfHudY, armY);
      for (int i = 0; i < 10; i++) {
        const float ax = origin.x + i * (iconSize + iconGap);
        const float pts = armorPts - i * 2.f;
        draw->AddRectFilled({ax, armY}, {ax + iconSize, armY + iconSize}, linCol(28, 32, 40, 190), 3.f);
        if (pts >= 2.f)
          draw->AddRectFilled({ax + 2.f, armY + 2.f}, {ax + iconSize - 2.f, armY + iconSize - 2.f}, linCol(190, 210, 232), 2.f);
        else if (pts >= 0.5f)
          draw->AddRectFilled({ax + 2.f, armY + 2.f}, {ax + iconSize * 0.5f, armY + iconSize - 2.f}, linCol(190, 210, 232), 2.f);
      }
    }

    // 10 Hunger Drumsticks (right half, filling right-to-left like Minecraft).
    for (int i = 0; i < 10; i++) {
      const float fx = origin.x + width - (i + 1) * iconSize - i * iconGap;
      const float val = v.hunger - i * 2.f;
      draw->AddRectFilled({fx, barY}, {fx + iconSize, barY + iconSize}, linCol(28, 22, 18, 200), 3.f);
      if (val >= 2.f)
        draw->AddRectFilled({fx + 2.f, barY + 2.f}, {fx + iconSize - 2.f, barY + iconSize - 2.f}, linCol(204, 122, 48), 2.f);
      else if (val >= 0.5f)
        draw->AddRectFilled({fx + iconSize * 0.5f, barY + 2.f}, {fx + iconSize - 2.f, barY + iconSize - 2.f}, linCol(204, 122, 48), 2.f);
      draw->AddRect({fx, barY}, {fx + iconSize, barY + iconSize}, linCol(20, 14, 10, 220), 3.f);
    }

    // Air bubbles above hunger when underwater.
    if (v.breath < PlayerVitals::MAX_BREATH - 0.1f) {
      const float airY = barY - iconSize - 5.f;
      topOfHudY = std::min(topOfHudY, airY);
      for (int i = 0; i < 10; i++) {
        const float bx = origin.x + width - (i + 1) * iconSize - i * iconGap;
        const float val = v.breath - i * 2.f;
        if (val >= 0.5f) {
          draw->AddCircleFilled({bx + iconSize * 0.5f, airY + iconSize * 0.5f}, iconSize * 0.42f,
                                val >= 2.f ? linCol(84, 186, 250, 230) : linCol(84, 186, 250, 120));
          draw->AddCircle({bx + iconSize * 0.5f, airY + iconSize * 0.5f}, iconSize * 0.42f, linCol(220, 244, 255, 220));
        }
      }
    }
  }

  // Hotbar frame & 9 slots.
  draw->AddRectFilled({origin.x - gap * 2, origin.y - gap * 2}, {origin.x + width + gap * 2, origin.y + slot + gap * 2},
                      linCol(12, 14, 18, 155), gap * 2);
  for (size_t i = 0; i < Inventory::HOTBAR_SIZE; i++) {
    const ImVec2 lo{origin.x + i * (slot + gap), origin.y};
    const ImVec2 hi{lo.x + slot, lo.y + slot};
    draw->AddRectFilled(lo, hi, linCol(46, 48, 56, 175), gap);
    const ItemStack &st = inv.main[i];
    if (!st.empty()) {
      const float pad = slot * 0.13f;
      const ImVec2 ilo{lo.x + pad, lo.y + pad}, ihi{hi.x - pad, hi.y - pad};
      const ItemDef &def = itemDef(st.id);
      if (def.iconFromBlocks) {
        const BlockProperties &bp = blockProperties(def.placesBlock);
        if (bp.stained) {
          draw->AddRectFilled(ilo, ihi, linearVecCol(glm::vec3(bp.tint), 0.85f));
          draw->AddImage(ImTextureRef(blockTileIcon(def.iconTile)), ilo, ihi);
        } else {
          draw->AddImage(ImTextureRef(blockTileIcon(def.iconTile)), ilo, ihi, {0, 0}, {1, 1},
                         linearVecCol(glm::vec3(def.iconTint)));
        }
      } else {
        const uint32_t col = def.iconTile % item_tex::SHEET_COLUMNS;
        const uint32_t row = def.iconTile / item_tex::SHEET_COLUMNS;
        const float du = 1.f / static_cast<float>(item_tex::SHEET_COLUMNS);
        const float dv = 1.f / static_cast<float>(item_tex::SHEET_ROWS);
        draw->AddImage(ImTextureRef(reinterpret_cast<uint64_t>(itemAtlasSet)), ilo, ihi,
                       {col * du, row * dv}, {(col + 1) * du, (row + 1) * dv});
      }
      if (def.maxDurability > 0 && st.durability < def.maxDurability) {
        const float frac = std::clamp(static_cast<float>(st.durability) / static_cast<float>(def.maxDurability), 0.f, 1.f);
        const float barH = 4.f;
        draw->AddRectFilled({ilo.x, ihi.y - barH}, {ihi.x, ihi.y}, linCol(18, 18, 20, 230));
        const ImU32 bc = frac > 0.5f ? linCol(64, 224, 72) : (frac > 0.25f ? linCol(240, 200, 48) : linCol(232, 48, 48));
        draw->AddRectFilled({ilo.x, ihi.y - barH}, {ilo.x + (ihi.x - ilo.x) * frac, ihi.y}, bc);
      }
      if (st.count > 1) {
        char cbuf[16];
        std::snprintf(cbuf, sizeof(cbuf), "%u", static_cast<unsigned>(st.count));
        const ImVec2 ts = ImGui::CalcTextSize(cbuf);
        draw->AddText({hi.x - ts.x - 3.f, hi.y - ts.y - 2.f}, linCol(10, 10, 10, 230), cbuf);
        draw->AddText({hi.x - ts.x - 4.f, hi.y - ts.y - 3.f}, linCol(255, 255, 255, 255), cbuf);
      }
    }
    if (static_cast<int>(i) == static_cast<int>(inv.selectedHotbar))
      draw->AddRect({lo.x - gap * 0.5f, lo.y - gap * 0.5f}, {hi.x + gap * 0.5f, hi.y + gap * 0.5f},
                    linCol(255, 255, 255, 240), gap, 0, gap * 0.9f);
    char key[2] = {static_cast<char>('1' + i), 0};
    draw->AddText({lo.x + gap, lo.y + gap * 0.5f}, linCol(235, 235, 235, 160), key);
  }

  // Fading name of the currently held item.
  const ItemId curId = inv.held().id;
  if (static_cast<int>(inv.selectedHotbar) != lastHotbarSlot || curId != lastHotbarItem) {
    lastHotbarSlot = inv.selectedHotbar;
    lastHotbarItem = curId;
    hotbarNameTimer = 2.2f;
  }
  hotbarNameTimer = std::max(hotbarNameTimer - ImGui::GetIO().DeltaTime, 0.f);
  if (hotbarNameTimer > 0.f && curId != ItemId::NONE) {
    const char *name = itemDef(curId).name;
    const ImVec2 ts = ImGui::CalcTextSize(name);
    const float alpha = std::min(hotbarNameTimer, 1.f);
    draw->AddText({(display.x - ts.x) * 0.5f, topOfHudY - ts.y - 8.f},
                  linCol(255, 255, 255, static_cast<int>(alpha * 255.f)), name);
  }

  // Boat or transit riding prompt above HUD when seated.
  if (client.mountedBoat() != nullptr) {
    const char *hint = "W/S: Row   A/D: Steer   Shift: Exit Boat";
    const ImVec2 ts = ImGui::CalcTextSize(hint);
    draw->AddRectFilled({(display.x - ts.x) * 0.5f - 8.f, topOfHudY - ts.y - 34.f},
                        {(display.x + ts.x) * 0.5f + 8.f, topOfHudY - 26.f}, linCol(12, 14, 18, 170), 4.f);
    draw->AddText({(display.x - ts.x) * 0.5f, topOfHudY - ts.y - 30.f}, linCol(245, 240, 215, 245), hint);
  } else if (client.ridingVehicle().riding) {
    const char *hint = "Riding Transit   Shift: Exit at stop / gate";
    const ImVec2 ts = ImGui::CalcTextSize(hint);
    draw->AddRectFilled({(display.x - ts.x) * 0.5f - 8.f, topOfHudY - ts.y - 34.f},
                        {(display.x + ts.x) * 0.5f + 8.f, topOfHudY - 26.f}, linCol(12, 14, 18, 170), 4.f);
    draw->AddText({(display.x - ts.x) * 0.5f, topOfHudY - ts.y - 30.f}, linCol(220, 240, 255, 245), hint);
  }

  // Compact keybind reminder bottom-left.
  draw->AddText({14.f, display.y - 24.f}, linCol(220, 224, 234, 155),
                "E: Inventory  Q: Drop  T: Chat  F1: Debug  F2: Multiplayer  C: Creative");
}

void GameHud::drawNameplates(const GameClient &client, const glm::mat4 &viewProjection) {
  ImDrawList *draw = ImGui::GetBackgroundDrawList();
  const ImVec2 size = ImGui::GetIO().DisplaySize;
  for (const auto &rp : client.remotePlayers()) {
    if (rp.dead)
      continue;
    const glm::vec3 headPos = rp.feet - glm::vec3{0.f, 2.08f, 0.f};
    const glm::vec4 clip = viewProjection * glm::vec4(headPos, 1.f);
    if (clip.w <= 0.1f)
      continue;
    const float sx = (clip.x / clip.w * 0.5f + 0.5f) * size.x;
    const float sy = (clip.y / clip.w * 0.5f + 0.5f) * size.y;
    if (sx < -80.f || sx > size.x + 80.f || sy < -40.f || sy > size.y + 40.f)
      continue;
    const ImVec2 ts = ImGui::CalcTextSize(rp.name.c_str());
    draw->AddRectFilled({sx - ts.x * 0.5f - 6.f, sy - ts.y - 4.f}, {sx + ts.x * 0.5f + 6.f, sy + 2.f},
                        linCol(14, 16, 22, 165), 4.f);
    draw->AddText({sx - ts.x * 0.5f, sy - ts.y - 1.f}, linCol(255, 255, 255, 240), rp.name.c_str());
  }
}

void GameHud::drawChat(GameClient &client) {
  const ImVec2 display = ImGui::GetIO().DisplaySize;
  const float chatX = 14.f;
  const float chatBottomY = display.y - 115.f;
  const auto &log = client.chatLog();

  ImDrawList *dl = ImGui::GetBackgroundDrawList();
  int shown = 0;
  float y = chatBottomY;
  for (int i = static_cast<int>(log.size()) - 1; i >= 0 && shown < 10; i--) {
    const auto &line = log[static_cast<size_t>(i)];
    if (!chatOpen && line.age > 10.f)
      continue;
    const float alpha = chatOpen ? 1.f : std::clamp(1.f - std::max(0.f, line.age - 8.f) * 0.5f, 0.f, 1.f);
    const std::string full = "<" + line.sender + "> " + line.text;
    const ImVec2 ts = ImGui::CalcTextSize(full.c_str());
    y -= (ts.y + 6.f);
    dl->AddRectFilled({chatX - 4.f, y - 2.f}, {chatX + ts.x + 8.f, y + ts.y + 3.f},
                      linCol(12, 14, 18, static_cast<int>(alpha * 150.f)), 3.f);
    dl->AddText({chatX, y}, linCol(245, 245, 250, static_cast<int>(alpha * 255.f)), full.c_str());
    shown++;
  }

  if (!chatOpen)
    return;

  ImGui::SetNextWindowPos({chatX, chatBottomY + 8.f}, ImGuiCond_Always);
  ImGui::SetNextWindowSize({440.f, 44.f}, ImGuiCond_Always);
  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings;
  if (ImGui::Begin("##ChatInputWin", nullptr, flags)) {
    if (focusChatInput) {
      ImGui::SetKeyboardFocusHere();
      focusChatInput = false;
    }
    ImGui::SetNextItemWidth(-1.f);
    if (ImGui::InputText("##chat", chatBuf, sizeof(chatBuf), ImGuiInputTextFlags_EnterReturnsTrue)) {
      if (chatBuf[0] != '\0')
        client.sendChat(chatBuf);
      chatBuf[0] = '\0';
      chatOpen = false;
    }
  }
  ImGui::End();
}

void GameHud::drawRecipeBook(GameClient &client, int gridDim) {
  ImGui::BeginChild("RecipeBook", {250.f, 360.f}, true);
  ImGui::TextUnformatted("Recipe Book");
  ImGui::SetNextItemWidth(-1.f);
  ImGui::InputTextWithHint("##rsearch", "Search recipes...", recipeSearch, sizeof(recipeSearch));
  ImGui::Separator();

  const auto &recipes = RecipeRegistry::instance().allCraftingRecipes();
  for (size_t i = 0; i < recipes.size(); i++) {
    const auto &r = recipes[i];
    if (r.shaped && (r.width > gridDim || r.height > gridDim))
      continue;
    if (!r.shaped && r.shapeless.size() > static_cast<size_t>(gridDim * gridDim))
      continue;
    if (!containsCaseInsensitive(r.name.c_str(), recipeSearch))
      continue;

    ImGui::PushID(static_cast<int>(i));
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::Selectable("##rec", false, 0, {0.f, 26.f});
    const bool hovered = ImGui::IsItemHovered();
    drawItemIcon(r.output, p0.x + 2.f, p0.y + 2.f, p0.x + 24.f, p0.y + 24.f, false);
    ImGui::GetWindowDrawList()->AddText({p0.x + 30.f, p0.y + 5.f}, linCol(240, 242, 248), r.name.c_str());

    if (hovered) {
      ImGui::BeginTooltip();
      ImGui::Text("%s (x%u)", r.name.c_str(), static_cast<unsigned>(r.output.count));
      ImGui::Separator();
      if (r.shaped) {
        for (int y = 0; y < r.height; y++) {
          std::string rowStr;
          for (int x = 0; x < r.width; x++) {
            const Ingredient &ing = r.pattern[static_cast<size_t>(y * r.width + x)];
            if (x > 0)
              rowStr += " | ";
            rowStr += ing.isEmpty() ? "." : ingredientDisplayName(ing);
          }
          ImGui::TextUnformatted(rowStr.c_str());
        }
      } else {
        std::string list = "Shapeless: ";
        for (size_t k = 0; k < r.shapeless.size(); k++) {
          if (k > 0)
            list += " + ";
          list += ingredientDisplayName(r.shapeless[k]);
        }
        ImGui::TextUnformatted(list.c_str());
      }
      if (client.isCreative())
        ImGui::TextDisabled("Click to take in Creative");
      ImGui::EndTooltip();
    }
    if (clicked && client.isCreative())
      client.sendCreativeGive(r.output.id, r.output.count);
    ImGui::PopID();
  }
  ImGui::EndChild();
}

void GameHud::drawCreativePalette(GameClient &client) {
  ImGui::SetNextItemWidth(260.f);
  ImGui::InputTextWithHint("##csearch", "Search all 141 items...", creativeSearch, sizeof(creativeSearch));
  ImGui::SameLine();
  ImGui::TextDisabled("LMB: full stack | RMB: 1");
  ImGui::Separator();

  ImGui::BeginChild("CreativeGrid", {540.f, 320.f}, true);
  constexpr int COLS = 9;
  constexpr float SZ = 50.f;
  int col = 0;
  for (uint16_t raw = 1; raw < static_cast<uint16_t>(ItemId::ITEM_COUNT); raw++) {
    const ItemId id = static_cast<ItemId>(raw);
    const ItemDef &def = itemDef(id);
    if (def.category == ItemCategory::None || !containsCaseInsensitive(def.name, creativeSearch))
      continue;
    if (col > 0)
      ImGui::SameLine();
    ImGui::PushID(raw);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##cg", {SZ, SZ});
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, {p0.x + SZ, p0.y + SZ}, hovered ? linCol(92, 98, 114, 220) : linCol(52, 54, 62, 200), 4.f);
    const ItemStack sample = ItemStack::make(id, 1);
    drawItemIcon(sample, p0.x + 6.f, p0.y + 6.f, p0.x + SZ - 6.f, p0.y + SZ - 6.f, false);
    if (hovered) {
      drawItemTooltip(sample);
      if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        client.sendCreativeGive(id, def.maxStack);
      else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right))
        client.sendCreativeGive(id, 1);
    }
    ImGui::PopID();
    col = (col + 1) % COLS;
  }
  ImGui::EndChild();
}

void GameHud::drawContainerModal(GameClient &client) {
  if (!ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
    rightDragActive = false;
    rightDragVisited.clear();
  }
  const OpenContainerKind kind = client.openContainer();
  if (kind == OpenContainerKind::None) {
    rightDragActive = false;
    rightDragVisited.clear();
    return;
  }

  const ImVec2 display = ImGui::GetIO().DisplaySize;
  ImGui::SetNextWindowPos({display.x * 0.5f, display.y * 0.5f}, ImGuiCond_Always, {0.5f, 0.5f});

  const char *title = "Inventory";
  if (kind == OpenContainerKind::CraftingTable)
    title = "Crafting Table";
  else if (kind == OpenContainerKind::Furnace)
    title = "Furnace";
  else if (kind == OpenContainerKind::Chest)
    title = "Chest";
  else if (kind == OpenContainerKind::Trade)
    title = client.tradeTitle().empty() ? "Shop" : client.tradeTitle().c_str();

  bool open = true;
  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;
  if (!ImGui::Begin(title, &open, flags)) {
    ImGui::End();
    if (!open)
      client.sendCloseContainer();
    return;
  }

  constexpr float SLOT = 52.f;

  // Optional tab toggle in Creative mode.
  if (client.isCreative() && kind == OpenContainerKind::PlayerInventory) {
    if (ImGui::Button(showCreativeTab ? "Switch to Survival Inventory" : "Open Creative Item Palette"))
      showCreativeTab = !showCreativeTab;
    ImGui::Separator();
  } else {
    showCreativeTab = false;
  }

  if (showCreativeTab && client.isCreative()) {
    drawCreativePalette(client);
  } else {
    const bool hasCrafting = (kind == OpenContainerKind::PlayerInventory || kind == OpenContainerKind::CraftingTable);
    const int craftDim = (kind == OpenContainerKind::CraftingTable) ? 3 : 2;

    if (hasCrafting && showRecipeBook) {
      drawRecipeBook(client, craftDim);
      ImGui::SameLine(0.f, 14.f);
    }

    ImGui::BeginGroup();

    // --- Top Workstation / Armor Area ---
    if (kind == OpenContainerKind::PlayerInventory) {
      ImGui::BeginGroup();
      ImGui::TextDisabled("Armor (Def %.0f)", client.inventory().totalArmorPoints());
      static constexpr const char *ARMOR_HINTS[4] = {"Head", "Body", "Legs", "Feet"};
      for (int a = 0; a < 4; a++) {
        if (a > 0)
          ImGui::SameLine();
        char id[24];
        std::snprintf(id, sizeof(id), "##arm_%d", a);
        drawSlotWidget(id, client.inventory().armor[static_cast<size_t>(a)], SLOT, client, SlotRegion::Armor,
                       static_cast<uint8_t>(a), ARMOR_HINTS[a]);
      }
      ImGui::EndGroup();

      ImGui::SameLine(0.f, 28.f);

      ImGui::BeginGroup();
      ImGui::TextDisabled("Crafting (2x2)");
      for (int y = 0; y < 2; y++) {
        for (int x = 0; x < 2; x++) {
          if (x > 0)
            ImGui::SameLine();
          const uint8_t idx = static_cast<uint8_t>(y * 2 + x);
          char id[24];
          std::snprintf(id, sizeof(id), "##cg2_%u", idx);
          drawSlotWidget(id, client.craftGrid()[idx], SLOT, client, SlotRegion::CraftGrid, idx);
        }
      }
      ImGui::EndGroup();

      ImGui::SameLine(0.f, 16.f);
      ImGui::BeginGroup();
      ImGui::TextDisabled("Result");
      const auto preview = RecipeRegistry::instance().matchCrafting(client.craftGrid().data(), 2, 2);
      const ItemStack outStack = preview.value_or(ItemStack{});
      const ImVec2 p0 = ImGui::GetCursorScreenPos();
      ImGui::InvisibleButton("##craft_out2", {SLOT * 1.15f, SLOT * 1.15f});
      const bool hov = ImGui::IsItemHovered();
      ImDrawList *dl = ImGui::GetWindowDrawList();
      dl->AddRectFilled(p0, {p0.x + SLOT * 1.15f, p0.y + SLOT * 1.15f},
                        hov ? linCol(96, 118, 92, 230) : linCol(58, 66, 58, 220), 6.f);
      dl->AddRect(p0, {p0.x + SLOT * 1.15f, p0.y + SLOT * 1.15f}, linCol(180, 210, 175, 220), 6.f, 0, 2.f);
      if (!outStack.empty()) {
        drawItemIcon(outStack, p0.x + 6.f, p0.y + 6.f, p0.x + SLOT * 1.15f - 6.f, p0.y + SLOT * 1.15f - 6.f, false);
        if (hov) {
          drawItemTooltip(outStack);
          if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            client.sendCraftTake(ImGui::GetIO().KeyShift);
        }
      }
      ImGui::EndGroup();
    } else if (kind == OpenContainerKind::CraftingTable) {
      ImGui::BeginGroup();
      ImGui::TextDisabled("Crafting Grid (3x3)");
      for (int y = 0; y < 3; y++) {
        for (int x = 0; x < 3; x++) {
          if (x > 0)
            ImGui::SameLine();
          const uint8_t idx = static_cast<uint8_t>(y * 3 + x);
          char id[24];
          std::snprintf(id, sizeof(id), "##cg3_%u", idx);
          drawSlotWidget(id, client.craftGrid()[idx], SLOT, client, SlotRegion::CraftGrid, idx);
        }
      }
      ImGui::EndGroup();

      ImGui::SameLine(0.f, 24.f);
      ImGui::BeginGroup();
      ImGui::TextDisabled("Result (Shift+Click: All)");
      const auto preview = RecipeRegistry::instance().matchCrafting(client.craftGrid().data(), 3, 3);
      const ItemStack outStack = preview.value_or(ItemStack{});
      const ImVec2 p0 = ImGui::GetCursorScreenPos();
      ImGui::InvisibleButton("##craft_out3", {SLOT * 1.25f, SLOT * 1.25f});
      const bool hov = ImGui::IsItemHovered();
      ImDrawList *dl = ImGui::GetWindowDrawList();
      dl->AddRectFilled(p0, {p0.x + SLOT * 1.25f, p0.y + SLOT * 1.25f},
                        hov ? linCol(96, 118, 92, 230) : linCol(58, 66, 58, 220), 6.f);
      dl->AddRect(p0, {p0.x + SLOT * 1.25f, p0.y + SLOT * 1.25f}, linCol(180, 210, 175, 220), 6.f, 0, 2.f);
      if (!outStack.empty()) {
        drawItemIcon(outStack, p0.x + 6.f, p0.y + 6.f, p0.x + SLOT * 1.25f - 6.f, p0.y + SLOT * 1.25f - 6.f, false);
        if (hov) {
          drawItemTooltip(outStack);
          if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            client.sendCraftTake(ImGui::GetIO().KeyShift);
        }
      }
      ImGui::EndGroup();
    } else if (kind == OpenContainerKind::Furnace) {
      const FurnaceState &f = client.furnaceState();
      ImGui::BeginGroup();
      ImGui::TextDisabled("Input");
      drawSlotWidget("##furn_in", f.input, SLOT, client, SlotRegion::FurnaceInput, 0, "Ore");
      ImGui::ProgressBar(f.burnFraction(), {SLOT, 12.f}, f.isLit() ? "Hot" : "");
      drawSlotWidget("##furn_fuel", f.fuel, SLOT, client, SlotRegion::FurnaceFuel, 0, "Fuel");
      ImGui::EndGroup();

      ImGui::SameLine(0.f, 24.f);
      ImGui::BeginGroup();
      ImGui::Dummy({0.f, 34.f});
      ImGui::ProgressBar(f.cookFraction(), {110.f, 20.f});
      ImGui::TextDisabled(f.isLit() ? "Smelting..." : "Add ore & fuel");
      ImGui::EndGroup();

      ImGui::SameLine(0.f, 24.f);
      ImGui::BeginGroup();
      ImGui::TextDisabled("Output");
      drawSlotWidget("##furn_out", f.output, SLOT * 1.15f, client, SlotRegion::FurnaceOutput, 0, "Out");
      ImGui::EndGroup();
    } else if (kind == OpenContainerKind::Chest) {
      ImGui::TextDisabled("Chest Storage (27 slots)");
      for (int row = 0; row < 3; row++) {
        for (int col = 0; col < 9; col++) {
          if (col > 0)
            ImGui::SameLine();
          const uint8_t idx = static_cast<uint8_t>(row * 9 + col);
          char id[24];
          std::snprintf(id, sizeof(id), "##ch_%u", idx);
          drawSlotWidget(id, client.chestState().slots[idx], SLOT, client, SlotRegion::Chest, idx);
        }
      }
    } else if (kind == OpenContainerKind::Trade) {
      ImGui::TextDisabled("Barter Offers (item for item, restocks every morning)");
      const auto &offers = client.tradeOffers();
      const float listW = 9.f * SLOT + 8.f * ImGui::GetStyle().ItemSpacing.x;
      ImGui::BeginChild("TradeOfferList", {listW, 250.f}, true);
      constexpr float ICON = 38.f;
      ImDrawList *dl = ImGui::GetWindowDrawList();
      auto drawTradeSlot = [&](const char *btnId, const ItemStack &st, bool dimmed) {
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton(btnId, {ICON, ICON});
        dl->AddRectFilled(p0, {p0.x + ICON, p0.y + ICON},
                          dimmed ? linCol(36, 38, 44, 180) : linCol(52, 54, 62, 220), 4.f);
        dl->AddRect(p0, {p0.x + ICON, p0.y + ICON},
                    dimmed ? linCol(75, 78, 86, 150) : linCol(125, 130, 145, 200), 4.f);
        if (!st.empty()) {
          drawItemIcon(st, p0.x + 4.f, p0.y + 4.f, p0.x + ICON - 4.f, p0.y + ICON - 4.f, false);
          if (ImGui::IsItemHovered())
            drawItemTooltip(st);
        }
      };

      for (size_t i = 0; i < offers.size(); i++) {
        const TradeOffer &o = offers[i];
        const bool outOfStock = o.remaining == 0;
        const bool affordable = !outOfStock && canAffordTrade(client.inventory(), o);

        ImGui::PushID(static_cast<int>(i));
        if (outOfStock)
          ImGui::BeginDisabled();

        drawTradeSlot("##ca", o.costA, outOfStock);
        ImGui::SameLine(0.f, 6.f);
        if (!o.costB.empty()) {
          ImGui::AlignTextToFramePadding();
          ImGui::TextUnformatted("+");
          ImGui::SameLine(0.f, 6.f);
          drawTradeSlot("##cb", o.costB, outOfStock);
        } else {
          ImGui::Dummy({ICON + 18.f, ICON});
        }
        ImGui::SameLine(0.f, 10.f);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("->");
        ImGui::SameLine(0.f, 10.f);
        drawTradeSlot("##res", o.result, outOfStock);

        ImGui::SameLine(0.f, 14.f);
        ImGui::BeginGroup();
        ImGui::Text("%s x%u", itemDef(o.result.id).name, static_cast<unsigned>(o.result.count));
        if (outOfStock)
          ImGui::TextDisabled("Out of stock");
        else
          ImGui::TextDisabled("Stock: %u / %u", static_cast<unsigned>(o.remaining), static_cast<unsigned>(o.maxStock));
        ImGui::EndGroup();

        ImGui::SameLine(listW - 110.f);
        if (!outOfStock && !affordable)
          ImGui::BeginDisabled();
        if (ImGui::Button("Trade", {84.f, ICON}))
          client.sendTrade(static_cast<uint8_t>(i));
        if (!outOfStock && !affordable)
          ImGui::EndDisabled();

        if (outOfStock)
          ImGui::EndDisabled();
        ImGui::PopID();
        if (i + 1 < offers.size())
          ImGui::Separator();
      }
      ImGui::EndChild();
    }

    ImGui::Spacing();
    ImGui::Separator();
    if (hasCrafting) {
      ImGui::Checkbox("Show Recipe Book", &showRecipeBook);
      ImGui::SameLine();
    }
    ImGui::TextDisabled("LMB: Take/Place  RMB: Split/Place 1  Shift+LMB: Quick Move");

    // --- Backpack (27 slots: indices 9..35) ---
    for (int row = 0; row < 3; row++) {
      for (int col = 0; col < 9; col++) {
        if (col > 0)
          ImGui::SameLine();
        const uint8_t idx = static_cast<uint8_t>(Inventory::HOTBAR_SIZE + row * 9 + col);
        char id[24];
        std::snprintf(id, sizeof(id), "##bp_%u", idx);
        drawSlotWidget(id, client.inventory().main[idx], SLOT, client, SlotRegion::Main, idx);
      }
    }

    ImGui::Spacing();
    // --- Hotbar (9 slots: indices 0..8) ---
    for (int col = 0; col < 9; col++) {
      if (col > 0)
        ImGui::SameLine();
      char id[24];
      std::snprintf(id, sizeof(id), "##hb_%d", col);
      drawSlotWidget(id, client.inventory().main[static_cast<size_t>(col)], SLOT, client, SlotRegion::Main,
                     static_cast<uint8_t>(col));
    }

    ImGui::EndGroup();
  }

  ImGui::End();

  // Floating cursor-held item rendered on top of everything.
  if (!client.inventory().cursor.empty()) {
    const ImVec2 m = ImGui::GetIO().MousePos;
    drawItemIcon(client.inventory().cursor, m.x - 22.f, m.y - 22.f, m.x + 22.f, m.y + 22.f, true);
  }

  if (!open)
    client.sendCloseContainer();
}

void GameHud::drawDeathScreen(GameClient &client) {
  if (!client.vitals().dead)
    return;
  const ImVec2 display = ImGui::GetIO().DisplaySize;
  ImGui::GetBackgroundDrawList()->AddRectFilled({0, 0}, display, linCol(110, 12, 12, 165));

  ImGui::SetNextWindowPos({display.x * 0.5f, display.y * 0.5f}, ImGuiCond_Always, {0.5f, 0.5f});
  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings;
  if (ImGui::Begin("##DeathScreen", nullptr, flags)) {
    ImGui::Text("YOU DIED!");
    ImGui::Separator();
    ImGui::Text("You %s.", damageCauseText(client.vitals().lastDamageSource));
    ImGui::TextDisabled("Your items were dropped where you fell.");
    ImGui::Spacing();
    if (ImGui::Button("Respawn", {220.f, 38.f}))
      client.sendRespawn();
  }
  ImGui::End();
}

void GameHud::drawMultiplayerMenu(GameClient &client, GameServer *localServer, HudActions &actions) {
  if (!multiplayerMenuOpen)
    return;
  const ImVec2 display = ImGui::GetIO().DisplaySize;
  ImGui::SetNextWindowPos({display.x * 0.5f, display.y * 0.5f}, ImGuiCond_FirstUseEver, {0.5f, 0.5f});
  ImGui::SetNextWindowSize({520.f, 0.f}, ImGuiCond_FirstUseEver);

  if (!ImGui::Begin("Game & Multiplayer Menu (F2)", &multiplayerMenuOpen)) {
    ImGui::End();
    return;
  }

  if (ImGui::Button("Resume Game", {150.f, 30.f}))
    multiplayerMenuOpen = false;
  ImGui::SameLine();
  if (localServer && ImGui::Button("Save World Now", {150.f, 30.f}))
    actions.saveWorld = true;
  ImGui::SameLine();
  if (ImGui::Button("Quit", {90.f, 30.f}))
    actions.quitApp = true;

  ImGui::Separator();
  ImGui::Text("Session: %s", client.isLocal() ? "Local World (Embedded Server)" : "Connected to Remote Server");
  ImGui::TextDisabled("Status: %s", client.statusMessage().c_str());

  // --- Host Game (Listen Server with UPnP / NAT-PMP) ---
  if (localServer && client.isLocal()) {
    ImGui::Spacing();
    if (ImGui::CollapsingHeader("Host Game (Open to LAN & Internet)", ImGuiTreeNodeFlags_DefaultOpen)) {
      if (!localServer->isNetworkOpen()) {
        ImGui::InputInt("UDP Port", &hostPortInput);
        hostPortInput = std::clamp(hostPortInput, 1024, 65535);
        ImGui::Checkbox("Auto port-map via UPnP / NAT-PMP (no manual port forwarding)", &hostUpnpInput);
        if (ImGui::Button("Open World to Friends", {240.f, 32.f})) {
          actions.openHostNetwork = true;
          actions.hostPort = static_cast<uint16_t>(hostPortInput);
          actions.hostUpnp = hostUpnpInput;
        }
      } else {
        const uint16_t port = localServer->activeNetworkPort();
        const NatStatus nat = localServer->natStatus();
        ImGui::TextColored({0.3f, 0.9f, 0.3f, 1.f}, "Server OPEN on UDP port %u (IPv4 + IPv6)", port);
        ImGui::TextWrapped("NAT: %s", nat.message.c_str());

        auto addrRow = [&](const char *label, const std::string &addr) {
          if (addr.empty())
            return;
          ImGui::Text("%s: %s", label, addr.c_str());
          ImGui::SameLine();
          std::string btn = std::string("Copy##") + label;
          if (ImGui::SmallButton(btn.c_str()))
            ImGui::SetClipboardText(addr.c_str());
        };
        if (!nat.externalIpv4.empty())
          addrRow("Share IPv4", nat.externalIpv4 + ":" + std::to_string(port));
        if (!nat.localIpv4.empty())
          addrRow("LAN IPv4  ", nat.localIpv4 + ":" + std::to_string(port));
        if (!nat.globalIpv6.empty())
          addrRow("Share IPv6", "[" + nat.globalIpv6 + "]:" + std::to_string(port));

        ImGui::Separator();
        const auto names = localServer->connectedPlayerNames();
        ImGui::Text("Connected Players (%zu):", names.size());
        for (const auto &name : names) {
          ImGui::BulletText("%s", name.c_str());
          if (name != usernameBuf) {
            ImGui::SameLine();
            std::string kbtn = "Kick##" + name;
            if (ImGui::SmallButton(kbtn.c_str()))
              actions.kickPlayer = name;
          }
        }
        ImGui::Spacing();
        if (ImGui::Button("Close Network Hosting"))
          actions.closeHostNetwork = true;
      }
    }
  }

  // --- Join Remote Server ---
  ImGui::Spacing();
  if (ImGui::CollapsingHeader("Join Multiplayer Server", ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::InputText("Username", usernameBuf, sizeof(usernameBuf));
    ImGui::InputText("Server IP:Port", joinAddrBuf, sizeof(joinAddrBuf));
    ImGui::TextDisabled("Accepts IPv4 (1.2.3.4:25565), IPv6 ([2001:db8::1]:25565), or hostname.");
    if (ImGui::Button("Connect to Server", {190.f, 30.f})) {
      std::string host;
      uint16_t port = DEFAULT_SERVER_PORT;
      if (parseHostPort(joinAddrBuf, host, port)) {
        actions.joinRemote = true;
        actions.joinHost = host;
        actions.joinPort = port;
        actions.username = usernameBuf;
      }
    }
    if (!client.isLocal()) {
      ImGui::SameLine();
      if (ImGui::Button("Disconnect & Return to Singleplayer", {260.f, 30.f}))
        actions.returnToSingleplayer = true;
    }
  }

  ImGui::End();
}

HudActions GameHud::draw(GameClient &client, GameServer *localServer, const glm::mat4 &viewProjection,
                         float mineProgress, bool mouseCaptured, const std::string &currentUsername) {
  (void)mouseCaptured;
  if (!usernameInit && !currentUsername.empty()) {
    std::snprintf(usernameBuf, sizeof(usernameBuf), "%s", currentUsername.c_str());
    usernameInit = true;
  }

  HudActions actions{};
  drawNameplates(client, viewProjection);
  drawVitalsAndHotbar(client, mineProgress);
  drawChat(client);
  drawContainerModal(client);
  drawDeathScreen(client);
  drawMultiplayerMenu(client, localServer, actions);
  return actions;
}

} // namespace lve
