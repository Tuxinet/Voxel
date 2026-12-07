#pragma once

#include "game/item_textures.hpp"
#include "world/block_textures.hpp"
#include "world/block_types.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <cstdint>
#include <vector>

namespace lve {

enum class ItemCategory : uint8_t { None, Block, Material, Tool, Weapon, Armor, Food };

enum class ArmorSlot : uint8_t { None = 0, Helmet = 1, Chestplate = 2, Leggings = 3, Boots = 4 };

enum class ItemTag : uint8_t { None = 0, AnyPlanks, AnyLog, AnyCoal, AnyStone };

enum class ItemId : uint16_t {
  NONE = 0,

  // --- Placeable Block Items ---
  STONE,
  COBBLESTONE,
  MOSSY_COBBLESTONE,
  STONE_BRICKS,
  DIRT,
  GRASS,
  SAND,
  SANDSTONE,
  RED_SAND,
  RED_ROCK,
  GRAVEL,
  CLAY,
  BRICKS,
  GREYSTONE,
  OBSIDIAN,
  SNOW,
  ICE,
  GLASS,
  STAINED_GLASS_RED,
  STAINED_GLASS_YELLOW,
  STAINED_GLASS_GREEN,
  STAINED_GLASS_BLUE,
  STAINED_GLASS_PURPLE,
  OAK_LOG,
  BIRCH_LOG,
  SPRUCE_LOG,
  OAK_PLANKS,
  BIRCH_PLANKS,
  SPRUCE_PLANKS,
  OAK_LEAVES,
  AUTUMN_LEAVES,
  SPRUCE_LEAVES,
  CACTUS,
  MUSHROOM_CAP_RED,
  MUSHROOM_CAP_TAN,
  MUSHROOM_STEM,
  COAL_ORE,
  COPPER_ORE,
  IRON_ORE,
  GOLD_ORE,
  DIAMOND_ORE,
  EMERALD_ORE,
  RUBY_ORE,
  COAL_BLOCK,
  COPPER_BLOCK,
  IRON_BLOCK,
  GOLD_BLOCK,
  DIAMOND_BLOCK,
  CRAFTING_TABLE,
  FURNACE,
  CHEST,
  TORCH,
  CAMPFIRE,
  HAY_BALE,
  WOOL_WHITE,
  GLOW_CRYSTAL,
  GLOW_MUSHROOM,
  FLOWER_RED,
  FLOWER_YELLOW,
  FLOWER_BLUE,
  FLOWER_WHITE,
  LAVENDER,
  MUSHROOM_RED,
  MUSHROOM_BROWN,

  // --- Materials, Ores, Ingots, Gems & Dyes ---
  STICK,
  COAL,
  CHARCOAL,
  RAW_COPPER,
  RAW_IRON,
  RAW_GOLD,
  COPPER_INGOT,
  IRON_INGOT,
  GOLD_INGOT,
  DIAMOND,
  EMERALD,
  RUBY,
  FLINT,
  CLAY_BALL,
  BRICK,
  LEATHER,
  FEATHER,
  BONE,
  STRING,
  WHEAT,
  GLOW_SHARD,
  BOWL,
  DYE_RED,
  DYE_YELLOW,
  DYE_GREEN,
  DYE_BLUE,
  DYE_PURPLE,
  DYE_WHITE,

  // --- Tools & Weapons (6 tiers x 5) ---
  WOOD_PICKAXE,
  WOOD_AXE,
  WOOD_SHOVEL,
  WOOD_HOE,
  WOOD_SWORD,

  STONE_PICKAXE,
  STONE_AXE,
  STONE_SHOVEL,
  STONE_HOE,
  STONE_SWORD,

  COPPER_PICKAXE,
  COPPER_AXE,
  COPPER_SHOVEL,
  COPPER_HOE,
  COPPER_SWORD,

  IRON_PICKAXE,
  IRON_AXE,
  IRON_SHOVEL,
  IRON_HOE,
  IRON_SWORD,

  GOLD_PICKAXE,
  GOLD_AXE,
  GOLD_SHOVEL,
  GOLD_HOE,
  GOLD_SWORD,

  DIAMOND_PICKAXE,
  DIAMOND_AXE,
  DIAMOND_SHOVEL,
  DIAMOND_HOE,
  DIAMOND_SWORD,

  // --- Armor (5 tiers x 4) ---
  LEATHER_HELMET,
  LEATHER_CHESTPLATE,
  LEATHER_LEGGINGS,
  LEATHER_BOOTS,

  COPPER_HELMET,
  COPPER_CHESTPLATE,
  COPPER_LEGGINGS,
  COPPER_BOOTS,

  IRON_HELMET,
  IRON_CHESTPLATE,
  IRON_LEGGINGS,
  IRON_BOOTS,

  GOLD_HELMET,
  GOLD_CHESTPLATE,
  GOLD_LEGGINGS,
  GOLD_BOOTS,

  DIAMOND_HELMET,
  DIAMOND_CHESTPLATE,
  DIAMOND_LEGGINGS,
  DIAMOND_BOOTS,

  // --- Food & Consumables ---
  APPLE,
  BREAD,
  RAW_MEAT,
  COOKED_MEAT,
  MUSHROOM_STEW,
  ROASTED_MUSHROOM,
  WILD_BERRY,
  GOLDEN_APPLE,

  // --- Vehicles & Fluid Tools ---
  OAK_BOAT,
  BUCKET,
  WATER_BUCKET,
  LAVA_BUCKET,
  OAK_DOOR,

  // --- Ballefars Garasje Blocks & Gear ---
  GARAGE_CONCRETE,
  GARAGE_FLOOR,
  CORRUGATED_METAL,
  CARDBOARD_BOX,
  FLUORESCENT_LIGHT,
  WASHING_MACHINE,
  OIL_DRUM,
  RED_LIGHTER,
  GARAGE_WRENCH,

  // --- Settlements: building blocks ---
  ASPHALT,
  ROAD_MARKING, // white dashes, oriented along the player's view when placed
  YELLOW_LINE,
  CROSSWALK,
  SIDEWALK,
  CONCRETE,
  CONCRETE_RED,
  CONCRETE_BLUE,
  CONCRETE_YELLOW,
  CONCRETE_GREEN,
  CONCRETE_BLACK,
  CONCRETE_PANEL,
  OFFICE_WINDOW,
  ROOF_TILES_RED,
  ROOF_TILES_GREY,
  PLASTER,
  TILE_FLOOR,
  PARQUET,
  METRO_TILE,
  STEEL,
  MARBLE,
  BRONZE,
  BOOKSHELF,
  LAMP,
  // --- Furniture & fixtures: one per Furniture kind (FURN_BED_FOOT is "Bed"; FURN_BED_HEAD is
  // hidden, the bed's head comes with it) ---
#define VOXEL_FURNITURE_ITEM(name) FURN_##name,
  VOXEL_FURNITURE(VOXEL_FURNITURE_ITEM)
#undef VOXEL_FURNITURE_ITEM

  ITEM_COUNT
};

struct ItemDef {
  ItemId id = ItemId::NONE;
  const char *name = "Empty";
  ItemCategory category = ItemCategory::None;
  uint16_t maxStack = 64;
  BlockState placesBlock = BlockState::AIR;

  // Icon rendering: either a tile in blocks.png (`iconFromBlocks = true`) or in items.png (`false`).
  bool iconFromBlocks = false;
  uint32_t iconTile = 0;
  glm::vec4 iconTint{1.f};

  // Tool / weapon properties.
  ToolCategory toolType = ToolCategory::None;
  // 0 = none, 1 = wood, 2 = stone, 3 = copper/iron, 4 = diamond (gold mines fast at tier 1).
  uint8_t toolTier = 0;
  float miningSpeed = 1.f;
  float attackDamage = 1.f;
  uint16_t maxDurability = 0; // 0 = indestructible / non-durable

  // Armor properties.
  ArmorSlot armorSlot = ArmorSlot::None;
  float armorPoints = 0.f;

  // Food properties.
  float hungerRestore = 0.f;
  float saturationRestore = 0.f;

  // Furnace fuel burn duration in seconds (0 = not a fuel).
  float fuelSeconds = 0.f;

  // Crafting tag membership.
  ItemTag tag = ItemTag::None;
};

struct ItemStack {
  ItemId id = ItemId::NONE;
  uint16_t count = 0;
  uint16_t durability = 0; // remaining uses when maxDurability > 0

  bool empty() const { return id == ItemId::NONE || count == 0; }
  void clear() {
    id = ItemId::NONE;
    count = 0;
    durability = 0;
  }

  bool operator==(const ItemStack &o) const {
    if (empty() && o.empty())
      return true;
    return id == o.id && count == o.count && durability == o.durability;
  }
  bool operator!=(const ItemStack &o) const { return !(*this == o); }

  static ItemStack make(ItemId id, uint16_t count = 1);
  bool canStackWith(const ItemStack &other) const;
  uint16_t maxStack() const;
};

const ItemDef &itemDef(ItemId id);
ItemId itemForBlock(BlockState block);
bool itemMatchesTag(ItemId id, ItemTag tag);

// Survival block drop table. Enforces minHarvestTier & preferredTool rules.
std::vector<ItemStack> computeBlockDrops(BlockState block, const ItemStack &heldTool, uint32_t &rngState);

} // namespace lve
