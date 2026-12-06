#pragma once

// Barter trading for settlement shops (villages and cities).
// Pure item-for-item barter (no currency): each ShopKind has a pool of offers and each shop
// deterministically selects 4-8 offers from (settlementSeed, buildingIndex), with daily stock
// that restocks every morning.

#include "game/inventory.hpp"
#include "game/item_types.hpp"
#include "world/settlement.hpp"

// std
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace lve {

struct TradeOffer {
  ItemStack costA{};
  ItemStack costB{}; // optional second ingredient (empty for single-item barter)
  ItemStack result{};
  uint16_t maxStock = 8;
  uint16_t remaining = 8;
};

struct ShopStockRecord {
  int64_t lastRestockDay = -1;
  std::vector<uint16_t> used; // purchases made today per offer index
};

// Maps village buildings (Bakery, GeneralStore, Smithy) onto their ShopKind when b.shop == None.
ShopKind effectiveShopKind(ShopKind shop, BuildingType buildingType);

// Unique persistence/stock key for one shop building in a settlement.
inline uint64_t shopStorageKey(uint32_t settlementSeed, int buildingIndex) {
  return (static_cast<uint64_t>(settlementSeed) << 32) | static_cast<uint32_t>(buildingIndex);
}

// Deterministic 4-8 barter offers for a specific shop building.
std::vector<TradeOffer> generateShopOffers(ShopKind kind, uint32_t settlementSeed, int buildingIndex);

// Populates `offer.remaining` on `offers` using `stock` for `dayCount` (restocking if the day changed).
void applyShopStock(std::vector<TradeOffer> &offers, ShopStockRecord &stock, int64_t dayCount);

// Returns true if the player has all required input items (handles costA.id == costB.id).
bool canAffordTrade(const Inventory &inv, const TradeOffer &offer);

// Atomically consumes costA (+ costB) and adds result to `inv`. Returns false without modifying
// `inv` if the player lacks items or doesn't have enough free space for `result`.
bool executeTrade(Inventory &inv, const TradeOffer &offer);

} // namespace lve
