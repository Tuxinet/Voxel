#pragma once

#include "item_types.hpp"

// std
#include <array>
#include <cstdint>
#include <vector>

namespace lve {

enum class ClickAction : uint8_t { Left = 0, Right = 1, ShiftLeft = 2 };

// Minecraft-style player inventory: 9 hotbar slots (0..8), 27 backpack slots (9..35),
// 4 armor slots (0 Helmet, 1 Chestplate, 2 Leggings, 3 Boots), plus a cursor-held stack
// while an inventory/workstation screen is open.
class Inventory {
public:
  static constexpr size_t HOTBAR_SIZE = 9;
  static constexpr size_t BACKPACK_SIZE = 27;
  static constexpr size_t MAIN_SIZE = HOTBAR_SIZE + BACKPACK_SIZE; // 36
  static constexpr size_t ARMOR_SIZE = 4;

  std::array<ItemStack, MAIN_SIZE> main{};
  std::array<ItemStack, ARMOR_SIZE> armor{};
  ItemStack cursor{};
  uint8_t selectedHotbar = 0;

  ItemStack &held() { return main[selectedHotbar % HOTBAR_SIZE]; }
  const ItemStack &held() const { return main[selectedHotbar % HOTBAR_SIZE]; }

  // Adds as much of `stack` as fits (merges into existing stacks first, then empty hotbar,
  // then empty backpack). Returns leftover items that didn't fit.
  ItemStack addItem(ItemStack stack);

  // Adds into a specific slice [begin, end) of `main`. Returns leftover.
  ItemStack addItemRange(ItemStack stack, size_t begin, size_t end);

  // Total count of `id` across `main`.
  uint32_t countOf(ItemId id) const;
  // Removes up to `amount` of `id` from `main`; returns how many were removed.
  uint32_t removeItem(ItemId id, uint32_t amount);

  // Consumes `count` from currently held hotbar slot. Returns true if consumed.
  bool consumeHeld(uint16_t count = 1);

  // Reduces durability of the held item (if durable). Returns true if the item broke.
  bool damageHeld(uint16_t amount = 1);

  // Reduces durability of all equipped armor pieces by `amount`.
  void damageArmor(uint16_t amount = 1);

  float totalArmorPoints() const;

  void clear();
  // Empties inventory + armor + cursor and returns every non-empty stack (e.g. on death).
  std::vector<ItemStack> takeAllItems();

  // Standard Minecraft left/right slot click against `slot` with `cursor`.
  // `accepts` controls whether an item may be placed into `slot` (e.g. armor/fuel slots).
  // `outputOnly` means items can only be taken out (crafting/furnace output).
  static bool interactSlot(ItemStack &slot, ItemStack &cursor, ClickAction action, bool outputOnly = false,
                           ArmorSlot requiredArmor = ArmorSlot::None, bool fuelOnly = false);

  // Moves items from `slot` into `main` (hotbar/backpack or armor if applicable).
  bool shiftTransferIntoPlayer(ItemStack &slot, bool preferHotbar = false);
  // Shift-click a slot within player's own main inventory (hotbar <-> backpack, or equip armor).
  bool shiftClickMainSlot(size_t index);
};

} // namespace lve
