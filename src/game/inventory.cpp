#include "inventory.hpp"

// std
#include <algorithm>

namespace lve {

ItemStack Inventory::addItemRange(ItemStack stack, size_t begin, size_t end) {
  if (stack.empty())
    return {};
  end = std::min(end, MAIN_SIZE);
  // Pass 1: merge into existing matching stacks.
  for (size_t i = begin; i < end && !stack.empty(); i++) {
    if (main[i].canStackWith(stack)) {
      const uint16_t space = static_cast<uint16_t>(main[i].maxStack() - main[i].count);
      const uint16_t move = std::min(space, stack.count);
      main[i].count += move;
      stack.count -= move;
      if (stack.count == 0)
        stack.clear();
    }
  }
  // Pass 2: fill empty slots.
  for (size_t i = begin; i < end && !stack.empty(); i++) {
    if (main[i].empty()) {
      const uint16_t move = std::min<uint16_t>(stack.maxStack(), stack.count);
      main[i] = stack;
      main[i].count = move;
      stack.count -= move;
      if (stack.count == 0)
        stack.clear();
    }
  }
  return stack;
}

ItemStack Inventory::addItem(ItemStack stack) {
  if (stack.empty())
    return {};
  // Merge into any matching stack first (hotbar then backpack), then place in empty hotbar, then backpack.
  for (size_t i = 0; i < MAIN_SIZE && !stack.empty(); i++) {
    if (main[i].canStackWith(stack)) {
      const uint16_t space = static_cast<uint16_t>(main[i].maxStack() - main[i].count);
      const uint16_t move = std::min(space, stack.count);
      main[i].count += move;
      stack.count -= move;
      if (stack.count == 0)
        stack.clear();
    }
  }
  if (!stack.empty())
    stack = addItemRange(stack, 0, HOTBAR_SIZE);
  if (!stack.empty())
    stack = addItemRange(stack, HOTBAR_SIZE, MAIN_SIZE);
  return stack;
}

uint32_t Inventory::countOf(ItemId id) const {
  uint32_t total = 0;
  for (const auto &s : main) {
    if (!s.empty() && s.id == id)
      total += s.count;
  }
  return total;
}

uint32_t Inventory::removeItem(ItemId id, uint32_t amount) {
  uint32_t removed = 0;
  for (auto &s : main) {
    if (removed >= amount)
      break;
    if (!s.empty() && s.id == id) {
      const uint16_t take = static_cast<uint16_t>(std::min<uint32_t>(s.count, amount - removed));
      s.count -= take;
      removed += take;
      if (s.count == 0)
        s.clear();
    }
  }
  return removed;
}

bool Inventory::consumeHeld(uint16_t count) {
  ItemStack &s = held();
  if (s.empty() || s.count < count)
    return false;
  s.count -= count;
  if (s.count == 0)
    s.clear();
  return true;
}

bool Inventory::damageHeld(uint16_t amount) {
  ItemStack &s = held();
  if (s.empty() || amount == 0)
    return false;
  const ItemDef &def = itemDef(s.id);
  if (def.maxDurability == 0)
    return false;
  if (s.durability <= amount) {
    s.clear();
    return true;
  }
  s.durability -= amount;
  return false;
}

void Inventory::damageArmor(uint16_t amount) {
  if (amount == 0)
    return;
  for (auto &piece : armor) {
    if (piece.empty())
      continue;
    if (itemDef(piece.id).maxDurability == 0)
      continue;
    if (piece.durability <= amount)
      piece.clear();
    else
      piece.durability -= amount;
  }
}

float Inventory::totalArmorPoints() const {
  float total = 0.f;
  for (const auto &piece : armor) {
    if (!piece.empty())
      total += itemDef(piece.id).armorPoints;
  }
  return std::min(total, 20.f);
}

void Inventory::clear() {
  for (auto &s : main)
    s.clear();
  for (auto &s : armor)
    s.clear();
  cursor.clear();
}

std::vector<ItemStack> Inventory::takeAllItems() {
  std::vector<ItemStack> dropped;
  for (auto &s : main) {
    if (!s.empty()) {
      dropped.push_back(s);
      s.clear();
    }
  }
  for (auto &s : armor) {
    if (!s.empty()) {
      dropped.push_back(s);
      s.clear();
    }
  }
  if (!cursor.empty()) {
    dropped.push_back(cursor);
    cursor.clear();
  }
  return dropped;
}

bool Inventory::interactSlot(ItemStack &slot, ItemStack &cursor, ClickAction action, bool outputOnly,
                             ArmorSlot requiredArmor, bool fuelOnly) {
  auto canPlace = [&](const ItemStack &s) {
    if (s.empty())
      return true;
    if (outputOnly)
      return false;
    const ItemDef &def = itemDef(s.id);
    if (requiredArmor != ArmorSlot::None && def.armorSlot != requiredArmor)
      return false;
    if (fuelOnly && def.fuelSeconds <= 0.f)
      return false;
    return true;
  };

  if (outputOnly) {
    if (slot.empty())
      return false;
    if (cursor.empty()) {
      cursor = slot;
      slot.clear();
      return true;
    }
    if (cursor.canStackWith(slot) && cursor.count + slot.count <= cursor.maxStack()) {
      cursor.count += slot.count;
      slot.clear();
      return true;
    }
    return false;
  }

  if (action == ClickAction::Left) {
    if (cursor.empty()) {
      if (slot.empty())
        return false;
      cursor = slot;
      slot.clear();
      return true;
    }
    if (!canPlace(cursor))
      return false;
    if (slot.empty()) {
      slot = cursor;
      cursor.clear();
      return true;
    }
    if (slot.canStackWith(cursor)) {
      const uint16_t space = static_cast<uint16_t>(slot.maxStack() - slot.count);
      if (space == 0)
        return false;
      const uint16_t move = std::min(space, cursor.count);
      slot.count += move;
      cursor.count -= move;
      if (cursor.count == 0)
        cursor.clear();
      return true;
    }
    std::swap(slot, cursor);
    return true;
  }

  if (action == ClickAction::Right) {
    if (cursor.empty()) {
      if (slot.empty())
        return false;
      const uint16_t take = static_cast<uint16_t>((slot.count + 1) / 2);
      cursor = slot;
      cursor.count = take;
      slot.count -= take;
      if (slot.count == 0)
        slot.clear();
      return true;
    }
    if (!canPlace(cursor))
      return false;
    if (slot.empty()) {
      slot = cursor;
      slot.count = 1;
      cursor.count -= 1;
      if (cursor.count == 0)
        cursor.clear();
      return true;
    }
    if (slot.canStackWith(cursor) && slot.count < slot.maxStack()) {
      slot.count += 1;
      cursor.count -= 1;
      if (cursor.count == 0)
        cursor.clear();
      return true;
    }
    return false;
  }

  return false;
}

bool Inventory::shiftTransferIntoPlayer(ItemStack &slot, bool preferHotbar) {
  if (slot.empty())
    return false;
  const uint16_t orig = slot.count;
  if (preferHotbar) {
    slot = addItem(slot);
  } else {
    slot = addItemRange(slot, HOTBAR_SIZE, MAIN_SIZE);
    if (!slot.empty())
      slot = addItemRange(slot, 0, HOTBAR_SIZE);
  }
  return slot.empty() || slot.count != orig;
}

bool Inventory::shiftClickMainSlot(size_t index) {
  if (index >= MAIN_SIZE || main[index].empty())
    return false;
  ItemStack &slot = main[index];

  // Auto-equip armor if the corresponding armor slot is empty.
  const ArmorSlot aSlot = itemDef(slot.id).armorSlot;
  if (aSlot != ArmorSlot::None) {
    const size_t armorIdx = static_cast<size_t>(aSlot) - 1;
    if (armorIdx < ARMOR_SIZE && armor[armorIdx].empty()) {
      armor[armorIdx] = slot;
      slot.clear();
      return true;
    }
  }

  const uint16_t orig = slot.count;
  if (index < HOTBAR_SIZE)
    slot = addItemRange(slot, HOTBAR_SIZE, MAIN_SIZE);
  else
    slot = addItemRange(slot, 0, HOTBAR_SIZE);
  return slot.empty() || slot.count != orig;
}

} // namespace lve
