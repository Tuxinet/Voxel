#include "trade_registry.hpp"

// std
#include <algorithm>
#include <numeric>

namespace lve {

namespace {

uint32_t hash32(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  x ^= x >> 16;
  return x;
}

TradeOffer offer1(ItemId giveA, uint16_t countA, ItemId get, uint16_t countGet, uint16_t stock = 8) {
  TradeOffer o{};
  o.costA = ItemStack::make(giveA, countA);
  o.result = ItemStack::make(get, countGet);
  o.maxStock = stock;
  o.remaining = stock;
  return o;
}

TradeOffer offer2(ItemId giveA, uint16_t countA, ItemId giveB, uint16_t countB, ItemId get, uint16_t countGet,
                  uint16_t stock = 6) {
  TradeOffer o{};
  o.costA = ItemStack::make(giveA, countA);
  o.costB = ItemStack::make(giveB, countB);
  o.result = ItemStack::make(get, countGet);
  o.maxStock = stock;
  o.remaining = stock;
  return o;
}

const std::vector<TradeOffer> &poolFor(ShopKind kind) {
  static const std::vector<TradeOffer> EMPTY{};

  static const std::vector<TradeOffer> BAKERY = {
      offer1(ItemId::WHEAT, 4, ItemId::BREAD, 2, 10),
      offer1(ItemId::COAL, 3, ItemId::BREAD, 2, 8),
      offer1(ItemId::OAK_LOG, 3, ItemId::BREAD, 2, 8),
      offer1(ItemId::APPLE, 3, ItemId::BREAD, 3, 8),
      offer1(ItemId::WILD_BERRY, 6, ItemId::BREAD, 2, 10),
      offer2(ItemId::WHEAT, 6, ItemId::APPLE, 2, ItemId::BREAD, 5, 6),
      offer1(ItemId::CHARCOAL, 4, ItemId::BREAD, 3, 8),
      offer2(ItemId::GOLD_INGOT, 4, ItemId::APPLE, 1, ItemId::GOLDEN_APPLE, 1, 3),
      offer1(ItemId::HAY_BALE, 2, ItemId::BREAD, 5, 6),
  };

  static const std::vector<TradeOffer> BUTCHER = {
      offer1(ItemId::RAW_MEAT, 3, ItemId::COOKED_MEAT, 2, 10),
      offer1(ItemId::COAL, 4, ItemId::COOKED_MEAT, 2, 8),
      offer1(ItemId::WHEAT, 6, ItemId::RAW_MEAT, 3, 8),
      offer1(ItemId::IRON_INGOT, 2, ItemId::COOKED_MEAT, 4, 6),
      offer1(ItemId::LEATHER, 3, ItemId::COOKED_MEAT, 3, 8),
      offer2(ItemId::RAW_MEAT, 2, ItemId::COAL, 1, ItemId::COOKED_MEAT, 3, 8),
      offer1(ItemId::BONE, 4, ItemId::LEATHER, 2, 8),
      offer1(ItemId::COPPER_INGOT, 3, ItemId::COOKED_MEAT, 3, 6),
  };

  static const std::vector<TradeOffer> GREENGROCER = {
      offer1(ItemId::WHEAT, 5, ItemId::APPLE, 3, 10),
      offer1(ItemId::OAK_LOG, 4, ItemId::APPLE, 4, 8),
      offer1(ItemId::COBBLESTONE, 12, ItemId::WHEAT, 6, 10),
      offer1(ItemId::DIRT, 16, ItemId::WILD_BERRY, 6, 10),
      offer1(ItemId::MUSHROOM_RED, 3, ItemId::MUSHROOM_STEW, 1, 6),
      offer2(ItemId::MUSHROOM_RED, 2, ItemId::MUSHROOM_BROWN, 2, ItemId::MUSHROOM_STEW, 2, 6),
      offer1(ItemId::COAL, 2, ItemId::ROASTED_MUSHROOM, 3, 8),
      offer1(ItemId::WHEAT, 8, ItemId::HAY_BALE, 2, 8),
      offer1(ItemId::SAND, 12, ItemId::CACTUS, 4, 8),
  };

  static const std::vector<TradeOffer> TOOLSMITH = {
      offer2(ItemId::IRON_INGOT, 2, ItemId::COAL, 3, ItemId::IRON_PICKAXE, 1, 4),
      offer2(ItemId::IRON_INGOT, 2, ItemId::OAK_LOG, 2, ItemId::IRON_AXE, 1, 4),
      offer2(ItemId::IRON_INGOT, 1, ItemId::COAL, 2, ItemId::IRON_SHOVEL, 1, 5),
      offer2(ItemId::IRON_INGOT, 2, ItemId::LEATHER, 2, ItemId::IRON_SWORD, 1, 4),
      offer1(ItemId::COPPER_INGOT, 3, ItemId::COPPER_PICKAXE, 1, 6),
      offer1(ItemId::COPPER_INGOT, 3, ItemId::COPPER_AXE, 1, 6),
      offer1(ItemId::COAL, 6, ItemId::IRON_INGOT, 2, 8),
      offer2(ItemId::DIAMOND, 2, ItemId::IRON_INGOT, 4, ItemId::DIAMOND_PICKAXE, 1, 2),
      offer2(ItemId::DIAMOND, 2, ItemId::COAL, 6, ItemId::DIAMOND_SWORD, 1, 2),
      offer1(ItemId::RAW_IRON, 4, ItemId::IRON_INGOT, 3, 8),
  };

  static const std::vector<TradeOffer> ARMORER = {
      offer2(ItemId::IRON_INGOT, 4, ItemId::COAL, 2, ItemId::IRON_HELMET, 1, 4),
      offer2(ItemId::IRON_INGOT, 6, ItemId::LEATHER, 2, ItemId::IRON_CHESTPLATE, 1, 3),
      offer2(ItemId::IRON_INGOT, 5, ItemId::COAL, 2, ItemId::IRON_LEGGINGS, 1, 3),
      offer2(ItemId::IRON_INGOT, 3, ItemId::LEATHER, 1, ItemId::IRON_BOOTS, 1, 4),
      offer1(ItemId::COPPER_INGOT, 5, ItemId::COPPER_CHESTPLATE, 1, 4),
      offer1(ItemId::COPPER_INGOT, 4, ItemId::COPPER_HELMET, 1, 5),
      offer1(ItemId::LEATHER, 5, ItemId::LEATHER_CHESTPLATE, 1, 6),
      offer2(ItemId::DIAMOND, 4, ItemId::IRON_INGOT, 4, ItemId::DIAMOND_HELMET, 1, 2),
      offer2(ItemId::DIAMOND, 6, ItemId::IRON_INGOT, 6, ItemId::DIAMOND_CHESTPLATE, 1, 2),
  };

  static const std::vector<TradeOffer> CLOTHING = {
      offer1(ItemId::WOOL_WHITE, 4, ItemId::LEATHER_CHESTPLATE, 1, 5),
      offer1(ItemId::WOOL_WHITE, 3, ItemId::LEATHER_HELMET, 1, 6),
      offer1(ItemId::WOOL_WHITE, 3, ItemId::LEATHER_BOOTS, 1, 6),
      offer1(ItemId::STRING, 6, ItemId::WOOL_WHITE, 3, 8),
      offer1(ItemId::LEATHER, 4, ItemId::LEATHER_LEGGINGS, 1, 5),
      offer1(ItemId::WHEAT, 8, ItemId::WOOL_WHITE, 4, 8),
      offer1(ItemId::FLOWER_RED, 3, ItemId::DYE_RED, 4, 10),
      offer1(ItemId::FLOWER_BLUE, 3, ItemId::DYE_BLUE, 4, 10),
      offer1(ItemId::LAVENDER, 3, ItemId::DYE_PURPLE, 4, 10),
  };

  static const std::vector<TradeOffer> BOOKSTORE = {
      offer1(ItemId::LEATHER, 3, ItemId::FEATHER, 6, 8),
      offer1(ItemId::OAK_PLANKS, 8, ItemId::TORCH, 8, 10),
      offer1(ItemId::COAL, 4, ItemId::GLASS, 6, 8),
      offer1(ItemId::FEATHER, 4, ItemId::DYE_BLUE, 3, 8),
      offer1(ItemId::STRING, 4, ItemId::LEATHER, 2, 8),
      offer2(ItemId::GLASS, 4, ItemId::DYE_BLUE, 1, ItemId::STAINED_GLASS_BLUE, 4, 6),
      offer2(ItemId::GLASS, 4, ItemId::DYE_PURPLE, 1, ItemId::STAINED_GLASS_PURPLE, 4, 6),
      offer1(ItemId::EMERALD, 1, ItemId::GLOW_CRYSTAL, 2, 4),
  };

  static const std::vector<TradeOffer> FLORIST = {
      offer1(ItemId::DIRT, 8, ItemId::FLOWER_RED, 4, 10),
      offer1(ItemId::DIRT, 8, ItemId::FLOWER_YELLOW, 4, 10),
      offer1(ItemId::DIRT, 8, ItemId::FLOWER_BLUE, 4, 10),
      offer1(ItemId::DIRT, 8, ItemId::LAVENDER, 4, 10),
      offer1(ItemId::BONE, 2, ItemId::FLOWER_WHITE, 4, 10),
      offer1(ItemId::OAK_LEAVES, 6, ItemId::DYE_GREEN, 4, 10),
      offer1(ItemId::WHEAT, 4, ItemId::DYE_YELLOW, 4, 10),
      offer1(ItemId::IRON_INGOT, 1, ItemId::GLOW_MUSHROOM, 3, 6),
  };

  static const std::vector<TradeOffer> JEWELER = {
      offer1(ItemId::GOLD_INGOT, 3, ItemId::EMERALD, 1, 6),
      offer1(ItemId::GOLD_INGOT, 3, ItemId::RUBY, 1, 6),
      offer2(ItemId::EMERALD, 2, ItemId::RUBY, 2, ItemId::DIAMOND, 1, 3),
      offer1(ItemId::DIAMOND, 1, ItemId::GOLD_INGOT, 5, 6),
      offer1(ItemId::RUBY, 2, ItemId::GLOW_CRYSTAL, 3, 6),
      offer1(ItemId::EMERALD, 2, ItemId::GOLDEN_APPLE, 1, 4),
      offer2(ItemId::GOLD_INGOT, 4, ItemId::RUBY, 1, ItemId::GOLD_HELMET, 1, 3),
      offer1(ItemId::RAW_GOLD, 5, ItemId::GOLD_INGOT, 4, 8),
  };

  static const std::vector<TradeOffer> HARDWARE = {
      offer1(ItemId::COBBLESTONE, 16, ItemId::STONE_BRICKS, 12, 10),
      offer1(ItemId::CLAY_BALL, 8, ItemId::BRICKS, 4, 10),
      offer1(ItemId::SAND, 12, ItemId::GLASS, 8, 10),
      offer1(ItemId::OAK_LOG, 4, ItemId::OAK_PLANKS, 16, 10),
      offer1(ItemId::IRON_INGOT, 2, ItemId::BUCKET, 1, 6),
      offer1(ItemId::OAK_PLANKS, 6, ItemId::OAK_DOOR, 2, 8),
      offer1(ItemId::OAK_PLANKS, 8, ItemId::CHEST, 2, 8),
      offer1(ItemId::COBBLESTONE, 8, ItemId::FURNACE, 1, 6),
      offer1(ItemId::COAL, 4, ItemId::TORCH, 12, 10),
      offer1(ItemId::IRON_INGOT, 3, ItemId::OBSIDIAN, 2, 4),
      // City building materials and furniture.
      offer1(ItemId::GRAVEL, 8, ItemId::CONCRETE, 8, 10),
      offer1(ItemId::GRAVEL, 8, ItemId::ASPHALT, 8, 10),
      offer1(ItemId::COBBLESTONE, 12, ItemId::SIDEWALK, 8, 10),
      offer1(ItemId::CLAY_BALL, 6, ItemId::ROOF_TILES_RED, 8, 8),
      offer2(ItemId::GLASS, 4, ItemId::IRON_INGOT, 1, ItemId::OFFICE_WINDOW, 6, 8),
      offer1(ItemId::SAND, 8, ItemId::PLASTER, 6, 10),
      offer1(ItemId::OAK_PLANKS, 6, ItemId::PARQUET, 8, 10),
      offer1(ItemId::IRON_INGOT, 2, ItemId::STEEL, 2, 6),
      offer1(ItemId::OAK_PLANKS, 6, ItemId::FURN_TABLE, 1, 4),
      offer1(ItemId::OAK_PLANKS, 4, ItemId::FURN_CHAIR, 2, 6),
      offer2(ItemId::WOOL_WHITE, 3, ItemId::OAK_PLANKS, 3, ItemId::FURN_BED_FOOT, 1, 3),
      offer2(ItemId::WOOL_WHITE, 4, ItemId::OAK_PLANKS, 3, ItemId::FURN_SOFA, 1, 3),
      offer1(ItemId::OAK_PLANKS, 8, ItemId::FURN_WARDROBE, 1, 3),
      offer2(ItemId::IRON_INGOT, 3, ItemId::COBBLESTONE, 4, ItemId::FURN_STOVE, 1, 2),
      offer1(ItemId::IRON_INGOT, 4, ItemId::FURN_FRIDGE, 1, 2),
      offer1(ItemId::IRON_INGOT, 2, ItemId::FURN_LAMP_POST, 3, 6),
      offer2(ItemId::IRON_INGOT, 2, ItemId::GLOW_CRYSTAL, 1, ItemId::FURN_STREET_LAMP, 2, 4),
      offer1(ItemId::IRON_INGOT, 3, ItemId::FURN_RAIL, 16, 6),
  };

  static const std::vector<TradeOffer> CAFE = {
      offer1(ItemId::WHEAT, 3, ItemId::BREAD, 2, 10),
      offer1(ItemId::WILD_BERRY, 4, ItemId::APPLE, 3, 10),
      offer1(ItemId::BOWL, 2, ItemId::MUSHROOM_STEW, 2, 8),
      offer1(ItemId::MUSHROOM_BROWN, 3, ItemId::ROASTED_MUSHROOM, 3, 10),
      offer1(ItemId::COAL, 2, ItemId::COOKED_MEAT, 2, 8),
      offer1(ItemId::COPPER_INGOT, 1, ItemId::BREAD, 3, 10),
      offer1(ItemId::APPLE, 4, ItemId::MUSHROOM_STEW, 2, 6),
      offer1(ItemId::IRON_INGOT, 1, ItemId::COOKED_MEAT, 3, 8),
  };

  static const std::vector<TradeOffer> GENERAL_STORE = {
      offer1(ItemId::COBBLESTONE, 12, ItemId::TORCH, 8, 10),
      offer1(ItemId::OAK_LOG, 4, ItemId::BREAD, 3, 10),
      offer1(ItemId::COAL, 4, ItemId::IRON_INGOT, 1, 8),
      offer1(ItemId::WHEAT, 6, ItemId::LEATHER, 2, 8),
      offer1(ItemId::GRAVEL, 8, ItemId::FLINT, 4, 10),
      offer1(ItemId::OAK_PLANKS, 8, ItemId::OAK_BOAT, 1, 5),
      offer1(ItemId::IRON_INGOT, 2, ItemId::BUCKET, 1, 6),
      offer1(ItemId::SAND, 10, ItemId::GLASS, 6, 8),
      offer1(ItemId::COPPER_INGOT, 4, ItemId::CAMPFIRE, 1, 6),
      offer1(ItemId::STRING, 4, ItemId::WOOL_WHITE, 2, 8),
  };

  switch (kind) {
  case ShopKind::Bakery: return BAKERY;
  case ShopKind::Butcher: return BUTCHER;
  case ShopKind::Greengrocer: return GREENGROCER;
  case ShopKind::Toolsmith: return TOOLSMITH;
  case ShopKind::Armorer: return ARMORER;
  case ShopKind::Clothing: return CLOTHING;
  case ShopKind::Bookstore: return BOOKSTORE;
  case ShopKind::Florist: return FLORIST;
  case ShopKind::Jeweler: return JEWELER;
  case ShopKind::Hardware: return HARDWARE;
  case ShopKind::Cafe: return CAFE;
  case ShopKind::GeneralStore: return GENERAL_STORE;
  default: return EMPTY;
  }
}

} // namespace

ShopKind effectiveShopKind(ShopKind shop, BuildingType buildingType) {
  if (shop != ShopKind::None)
    return shop;
  switch (buildingType) {
  case BuildingType::Bakery: return ShopKind::Bakery;
  case BuildingType::GeneralStore: return ShopKind::GeneralStore;
  case BuildingType::Smithy: return ShopKind::Toolsmith;
  default: return ShopKind::None;
  }
}

std::vector<TradeOffer> generateShopOffers(ShopKind kind, uint32_t settlementSeed, int buildingIndex) {
  const auto &pool = poolFor(kind);
  if (pool.empty())
    return {};

  uint32_t rng = hash32(settlementSeed ^ (static_cast<uint32_t>(buildingIndex) * 0x9e3779b9u) ^
                        (static_cast<uint32_t>(kind) * 0x85ebca6bu));
  const size_t minOffers = std::min<size_t>(4, pool.size());
  const size_t maxOffers = std::min<size_t>(8, pool.size());
  const size_t count = minOffers + (maxOffers > minOffers ? (rng % (maxOffers - minOffers + 1)) : 0);

  std::vector<size_t> indices(pool.size());
  std::iota(indices.begin(), indices.end(), 0);
  // Deterministic Fisher-Yates shuffle.
  for (size_t i = indices.size(); i > 1; i--) {
    rng = hash32(rng + static_cast<uint32_t>(i));
    std::swap(indices[i - 1], indices[rng % i]);
  }
  // Sort chosen indices so similar shops present offers in a consistent order.
  std::sort(indices.begin(), indices.begin() + static_cast<ptrdiff_t>(count));

  std::vector<TradeOffer> out;
  out.reserve(count);
  for (size_t i = 0; i < count; i++)
    out.push_back(pool[indices[i]]);
  return out;
}

void applyShopStock(std::vector<TradeOffer> &offers, ShopStockRecord &stock, int64_t dayCount) {
  if (stock.lastRestockDay != dayCount) {
    stock.lastRestockDay = dayCount;
    stock.used.assign(offers.size(), 0);
  }
  if (stock.used.size() < offers.size())
    stock.used.resize(offers.size(), 0);
  for (size_t i = 0; i < offers.size(); i++) {
    const uint16_t used = stock.used[i];
    offers[i].remaining = used >= offers[i].maxStock ? 0 : static_cast<uint16_t>(offers[i].maxStock - used);
  }
}

bool canAffordTrade(const Inventory &inv, const TradeOffer &offer) {
  if (offer.costA.empty() || offer.result.empty())
    return false;
  if (!offer.costB.empty() && offer.costA.id == offer.costB.id)
    return inv.countOf(offer.costA.id) >= static_cast<uint32_t>(offer.costA.count) + offer.costB.count;
  if (inv.countOf(offer.costA.id) < offer.costA.count)
    return false;
  if (!offer.costB.empty() && inv.countOf(offer.costB.id) < offer.costB.count)
    return false;
  return true;
}

bool executeTrade(Inventory &inv, const TradeOffer &offer) {
  if (!canAffordTrade(inv, offer))
    return false;
  Inventory probe = inv;
  if (probe.removeItem(offer.costA.id, offer.costA.count) != offer.costA.count)
    return false;
  if (!offer.costB.empty() && probe.removeItem(offer.costB.id, offer.costB.count) != offer.costB.count)
    return false;
  if (!probe.addItem(offer.result).empty())
    return false; // inventory full
  inv = std::move(probe);
  return true;
}

} // namespace lve
