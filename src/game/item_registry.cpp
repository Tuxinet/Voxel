#include "item_types.hpp"

// std
#include <algorithm>
#include <array>
#include <initializer_list>

namespace lve {

namespace {

uint32_t nextRand(uint32_t &state) {
  state = state * 1664525u + 1013904223u;
  return state;
}

float rand01(uint32_t &state) { return static_cast<float>((nextRand(state) >> 8) & 0xFFFFu) / 65536.f; }

ItemDef makeBlockItem(ItemId id, BlockState block, const char *overrideName = nullptr, float fuel = 0.f,
                      ItemTag tag = ItemTag::None) {
  const BlockProperties &bp = blockProperties(block);
  ItemDef d{};
  d.id = id;
  d.name = overrideName ? overrideName : bp.name;
  d.category = ItemCategory::Block;
  d.maxStack = 64;
  d.placesBlock = block;
  d.iconFromBlocks = true;
  d.iconTile = bp.hasFront ? bp.front.tile : bp.side.tile;
  d.iconTint = bp.tint;
  d.fuelSeconds = fuel;
  d.tag = tag;
  return d;
}

ItemDef makeMaterial(ItemId id, const char *name, uint32_t icon, float fuel = 0.f, ItemTag tag = ItemTag::None) {
  ItemDef d{};
  d.id = id;
  d.name = name;
  d.category = ItemCategory::Material;
  d.maxStack = 64;
  d.iconFromBlocks = false;
  d.iconTile = icon;
  d.fuelSeconds = fuel;
  d.tag = tag;
  return d;
}

ItemDef makeTool(ItemId id, const char *name, uint32_t icon, ToolCategory type, uint8_t tier, float speed,
                 float damage, uint16_t durability, float fuel = 0.f) {
  ItemDef d{};
  d.id = id;
  d.name = name;
  d.category = (type == ToolCategory::Sword) ? ItemCategory::Weapon : ItemCategory::Tool;
  d.maxStack = 1;
  d.iconFromBlocks = false;
  d.iconTile = icon;
  d.toolType = type;
  d.toolTier = tier;
  d.miningSpeed = speed;
  d.attackDamage = damage;
  d.maxDurability = durability;
  d.fuelSeconds = fuel;
  return d;
}

ItemDef makeArmor(ItemId id, const char *name, uint32_t icon, ArmorSlot slot, float defense, uint16_t durability) {
  ItemDef d{};
  d.id = id;
  d.name = name;
  d.category = ItemCategory::Armor;
  d.maxStack = 1;
  d.iconFromBlocks = false;
  d.iconTile = icon;
  d.armorSlot = slot;
  d.armorPoints = defense;
  d.maxDurability = durability;
  return d;
}

ItemDef makeFood(ItemId id, const char *name, uint32_t icon, float hunger, float saturation, uint16_t maxStack = 64) {
  ItemDef d{};
  d.id = id;
  d.name = name;
  d.category = ItemCategory::Food;
  d.maxStack = maxStack;
  d.iconFromBlocks = false;
  d.iconTile = icon;
  d.hungerRestore = hunger;
  d.saturationRestore = saturation;
  return d;
}

const std::array<ItemDef, static_cast<size_t>(ItemId::ITEM_COUNT)> &registryTable() {
  static const auto table = [] {
    std::array<ItemDef, static_cast<size_t>(ItemId::ITEM_COUNT)> t{};
    auto set = [&](ItemDef def) { t[static_cast<size_t>(def.id)] = def; };

    // --- Placeable Blocks ---
    set(makeBlockItem(ItemId::STONE, BlockState::STONE, nullptr, 0.f, ItemTag::AnyStone));
    set(makeBlockItem(ItemId::COBBLESTONE, BlockState::COBBLESTONE, nullptr, 0.f, ItemTag::AnyStone));
    set(makeBlockItem(ItemId::MOSSY_COBBLESTONE, BlockState::MOSSY_COBBLESTONE));
    set(makeBlockItem(ItemId::STONE_BRICKS, BlockState::STONE_BRICKS));
    set(makeBlockItem(ItemId::DIRT, BlockState::DIRT));
    set(makeBlockItem(ItemId::GRASS, BlockState::GRASS));
    set(makeBlockItem(ItemId::SAND, BlockState::SAND));
    set(makeBlockItem(ItemId::SANDSTONE, BlockState::SANDSTONE));
    set(makeBlockItem(ItemId::RED_SAND, BlockState::RED_SAND));
    set(makeBlockItem(ItemId::RED_ROCK, BlockState::RED_ROCK));
    set(makeBlockItem(ItemId::GRAVEL, BlockState::GRAVEL));
    set(makeBlockItem(ItemId::CLAY, BlockState::CLAY));
    set(makeBlockItem(ItemId::BRICKS, BlockState::BRICKS));
    set(makeBlockItem(ItemId::GREYSTONE, BlockState::GREYSTONE, nullptr, 0.f, ItemTag::AnyStone));
    set(makeBlockItem(ItemId::OBSIDIAN, BlockState::OBSIDIAN));
    set(makeBlockItem(ItemId::SNOW, BlockState::SNOW));
    set(makeBlockItem(ItemId::ICE, BlockState::ICE));
    set(makeBlockItem(ItemId::GLASS, BlockState::GLASS));
    set(makeBlockItem(ItemId::STAINED_GLASS_RED, BlockState::STAINED_GLASS_RED));
    set(makeBlockItem(ItemId::STAINED_GLASS_YELLOW, BlockState::STAINED_GLASS_YELLOW));
    set(makeBlockItem(ItemId::STAINED_GLASS_GREEN, BlockState::STAINED_GLASS_GREEN));
    set(makeBlockItem(ItemId::STAINED_GLASS_BLUE, BlockState::STAINED_GLASS_BLUE));
    set(makeBlockItem(ItemId::STAINED_GLASS_PURPLE, BlockState::STAINED_GLASS_PURPLE));

    set(makeBlockItem(ItemId::OAK_LOG, BlockState::LOG, "Oak Log", 15.f, ItemTag::AnyLog));
    set(makeBlockItem(ItemId::BIRCH_LOG, BlockState::BIRCH_LOG, "Birch Log", 15.f, ItemTag::AnyLog));
    set(makeBlockItem(ItemId::SPRUCE_LOG, BlockState::SPRUCE_LOG, "Spruce Log", 15.f, ItemTag::AnyLog));
    set(makeBlockItem(ItemId::OAK_PLANKS, BlockState::PLANKS, "Oak Planks", 15.f, ItemTag::AnyPlanks));
    set(makeBlockItem(ItemId::BIRCH_PLANKS, BlockState::BIRCH_PLANKS, "Birch Planks", 15.f, ItemTag::AnyPlanks));
    set(makeBlockItem(ItemId::SPRUCE_PLANKS, BlockState::SPRUCE_PLANKS, "Spruce Planks", 15.f, ItemTag::AnyPlanks));

    // --- Settlements: building blocks ---
    set(makeBlockItem(ItemId::ASPHALT, BlockState::ASPHALT));
    set(makeBlockItem(ItemId::ROAD_MARKING, BlockState::ROAD_LINE_WHITE_Z, "Road Marking"));
    set(makeBlockItem(ItemId::YELLOW_LINE, BlockState::ROAD_LINE_YELLOW_Z, "Yellow Road Line"));
    set(makeBlockItem(ItemId::CROSSWALK, BlockState::CROSSWALK_Z, "Crosswalk"));
    for (const auto &[item, block] : std::initializer_list<std::pair<ItemId, BlockState>>{
             {ItemId::SIDEWALK, BlockState::SIDEWALK},
             {ItemId::CONCRETE, BlockState::CONCRETE},
             {ItemId::CONCRETE_RED, BlockState::CONCRETE_RED},
             {ItemId::CONCRETE_BLUE, BlockState::CONCRETE_BLUE},
             {ItemId::CONCRETE_YELLOW, BlockState::CONCRETE_YELLOW},
             {ItemId::CONCRETE_GREEN, BlockState::CONCRETE_GREEN},
             {ItemId::CONCRETE_BLACK, BlockState::CONCRETE_BLACK},
             {ItemId::CONCRETE_PANEL, BlockState::CONCRETE_PANEL},
             {ItemId::OFFICE_WINDOW, BlockState::OFFICE_WINDOW},
             {ItemId::ROOF_TILES_RED, BlockState::ROOF_TILES_RED},
             {ItemId::ROOF_TILES_GREY, BlockState::ROOF_TILES_GREY},
             {ItemId::PLASTER, BlockState::PLASTER},
             {ItemId::TILE_FLOOR, BlockState::TILE_FLOOR},
             {ItemId::PARQUET, BlockState::PARQUET},
             {ItemId::METRO_TILE, BlockState::METRO_TILE},
             {ItemId::STEEL, BlockState::STEEL},
             {ItemId::MARBLE, BlockState::MARBLE},
             {ItemId::BRONZE, BlockState::BRONZE},
             {ItemId::BOOKSHELF, BlockState::BOOKSHELF},
             {ItemId::LAMP, BlockState::LAMP_GLOW}})
      set(makeBlockItem(item, block));
    // --- Furniture: placed facing the player (game_server); the icon is the piece's main tile.
    for (int k = 0; k < FURNITURE_COUNT; k++) {
      const auto kind = static_cast<Furniture>(k);
      const ItemId id = static_cast<ItemId>(static_cast<int>(ItemId::FURN_RAIL) + k);
      const furniture_detail::Kind &def = furniture_detail::kinds()[static_cast<size_t>(k)];
      ItemDef item = makeBlockItem(id, furnitureState(kind, 0));
      item.maxStack = kind == Furniture::RAIL || kind == Furniture::CARPET ? 64 : 16;
      if (!def.boxes.empty()) {
        // The biggest box shows the piece best.
        const furniture_detail::Box16 *best = &def.boxes.front();
        for (const auto &b : def.boxes)
          if ((b.x1 - b.x0) * (b.y1 - b.y0) * (b.z1 - b.z0) > (best->x1 - best->x0) * (best->y1 - best->y0) * (best->z1 - best->z0))
            best = &b;
        item.iconTile = best->tile;
        item.iconTint = glm::vec4(best->tint, 1.f);
      }
      if (kind == Furniture::BED_HEAD)
        item.category = ItemCategory::None; // comes with the bed (FURN_BED_FOOT)
      set(item);
    }

    set(makeBlockItem(ItemId::OAK_LEAVES, BlockState::LEAVES));
    set(makeBlockItem(ItemId::AUTUMN_LEAVES, BlockState::AUTUMN_LEAVES));
    set(makeBlockItem(ItemId::SPRUCE_LEAVES, BlockState::SPRUCE_LEAVES));
    set(makeBlockItem(ItemId::CACTUS, BlockState::CACTUS));
    set(makeBlockItem(ItemId::MUSHROOM_CAP_RED, BlockState::MUSHROOM_CAP_RED));
    set(makeBlockItem(ItemId::MUSHROOM_CAP_TAN, BlockState::MUSHROOM_CAP_TAN));
    set(makeBlockItem(ItemId::MUSHROOM_STEM, BlockState::MUSHROOM_STEM));

    set(makeBlockItem(ItemId::COAL_ORE, BlockState::COAL_ORE));
    set(makeBlockItem(ItemId::COPPER_ORE, BlockState::COPPER_ORE));
    set(makeBlockItem(ItemId::IRON_ORE, BlockState::IRON_ORE));
    set(makeBlockItem(ItemId::GOLD_ORE, BlockState::GOLD_ORE));
    set(makeBlockItem(ItemId::DIAMOND_ORE, BlockState::DIAMOND_ORE));
    set(makeBlockItem(ItemId::EMERALD_ORE, BlockState::EMERALD_ORE));
    set(makeBlockItem(ItemId::RUBY_ORE, BlockState::RUBY_ORE));

    set(makeBlockItem(ItemId::COAL_BLOCK, BlockState::COAL_BLOCK, "Coal Block", 800.f));
    set(makeBlockItem(ItemId::COPPER_BLOCK, BlockState::COPPER_BLOCK));
    set(makeBlockItem(ItemId::IRON_BLOCK, BlockState::IRON_BLOCK));
    set(makeBlockItem(ItemId::GOLD_BLOCK, BlockState::GOLD_BLOCK));
    set(makeBlockItem(ItemId::DIAMOND_BLOCK, BlockState::DIAMOND_BLOCK));

    set(makeBlockItem(ItemId::CRAFTING_TABLE, BlockState::CRAFTING_TABLE, "Crafting Table", 15.f));
    set(makeBlockItem(ItemId::FURNACE, BlockState::FURNACE, "Furnace"));
    set(makeBlockItem(ItemId::CHEST, BlockState::CHEST, "Chest", 15.f));

    {
      ItemDef torch = makeBlockItem(ItemId::TORCH, BlockState::TORCH, "Torch");
      torch.iconFromBlocks = false;
      torch.iconTile = item_tex::TORCH_ITEM;
      set(torch);
    }
    set(makeBlockItem(ItemId::CAMPFIRE, BlockState::CAMPFIRE, "Campfire"));
    set(makeBlockItem(ItemId::HAY_BALE, BlockState::HAY_BALE));
    set(makeBlockItem(ItemId::WOOL_WHITE, BlockState::WOOL_WHITE));
    set(makeBlockItem(ItemId::GLOW_CRYSTAL, BlockState::GLOW_CRYSTAL));
    set(makeBlockItem(ItemId::GLOW_MUSHROOM, BlockState::GLOW_MUSHROOM));
    set(makeBlockItem(ItemId::FLOWER_RED, BlockState::FLOWER_RED));
    set(makeBlockItem(ItemId::FLOWER_YELLOW, BlockState::FLOWER_YELLOW));
    set(makeBlockItem(ItemId::FLOWER_BLUE, BlockState::FLOWER_BLUE));
    set(makeBlockItem(ItemId::FLOWER_WHITE, BlockState::FLOWER_WHITE));
    set(makeBlockItem(ItemId::LAVENDER, BlockState::LAVENDER));
    set(makeBlockItem(ItemId::MUSHROOM_RED, BlockState::MUSHROOM_RED));
    set(makeBlockItem(ItemId::MUSHROOM_BROWN, BlockState::MUSHROOM_BROWN));

    // --- Materials ---
    set(makeMaterial(ItemId::STICK, "Stick", item_tex::STICK, 5.f));
    set(makeMaterial(ItemId::COAL, "Coal", item_tex::COAL, 80.f, ItemTag::AnyCoal));
    set(makeMaterial(ItemId::CHARCOAL, "Charcoal", item_tex::CHARCOAL, 80.f, ItemTag::AnyCoal));
    set(makeMaterial(ItemId::RAW_COPPER, "Raw Copper", item_tex::RAW_COPPER));
    set(makeMaterial(ItemId::RAW_IRON, "Raw Iron", item_tex::RAW_IRON));
    set(makeMaterial(ItemId::RAW_GOLD, "Raw Gold", item_tex::RAW_GOLD));
    set(makeMaterial(ItemId::COPPER_INGOT, "Copper Ingot", item_tex::COPPER_INGOT));
    set(makeMaterial(ItemId::IRON_INGOT, "Iron Ingot", item_tex::IRON_INGOT));
    set(makeMaterial(ItemId::GOLD_INGOT, "Gold Ingot", item_tex::GOLD_INGOT));
    set(makeMaterial(ItemId::DIAMOND, "Diamond", item_tex::DIAMOND));
    set(makeMaterial(ItemId::EMERALD, "Emerald", item_tex::EMERALD));
    set(makeMaterial(ItemId::RUBY, "Ruby", item_tex::RUBY));
    set(makeMaterial(ItemId::FLINT, "Flint", item_tex::FLINT));
    set(makeMaterial(ItemId::CLAY_BALL, "Clay Ball", item_tex::CLAY_BALL));
    set(makeMaterial(ItemId::BRICK, "Brick", item_tex::BRICK));
    set(makeMaterial(ItemId::LEATHER, "Leather", item_tex::LEATHER));
    set(makeMaterial(ItemId::FEATHER, "Feather", item_tex::FEATHER));
    set(makeMaterial(ItemId::BONE, "Bone", item_tex::BONE));
    set(makeMaterial(ItemId::STRING, "String", item_tex::STRING));
    set(makeMaterial(ItemId::WHEAT, "Wheat", item_tex::WHEAT_ITEM));
    set(makeMaterial(ItemId::GLOW_SHARD, "Glow Shard", item_tex::GLOW_SHARD));
    set(makeMaterial(ItemId::BOWL, "Wooden Bowl", item_tex::BOWL, 5.f));
    set(makeMaterial(ItemId::DYE_RED, "Red Dye", item_tex::DYE_RED));
    set(makeMaterial(ItemId::DYE_YELLOW, "Yellow Dye", item_tex::DYE_YELLOW));
    set(makeMaterial(ItemId::DYE_GREEN, "Green Dye", item_tex::DYE_GREEN));
    set(makeMaterial(ItemId::DYE_BLUE, "Blue Dye", item_tex::DYE_BLUE));
    set(makeMaterial(ItemId::DYE_PURPLE, "Purple Dye", item_tex::DYE_PURPLE));
    set(makeMaterial(ItemId::DYE_WHITE, "White Dye", item_tex::DYE_WHITE));

    // --- Tools & Weapons ---
    // Wood (tier 1, durability 59, speed 2.0)
    set(makeTool(ItemId::WOOD_PICKAXE, "Wooden Pickaxe", item_tex::WOOD_PICKAXE, ToolCategory::Pickaxe, 1, 2.f, 2.f, 59, 10.f));
    set(makeTool(ItemId::WOOD_AXE, "Wooden Axe", item_tex::WOOD_AXE, ToolCategory::Axe, 1, 2.f, 4.f, 59, 10.f));
    set(makeTool(ItemId::WOOD_SHOVEL, "Wooden Shovel", item_tex::WOOD_SHOVEL, ToolCategory::Shovel, 1, 2.f, 1.5f, 59, 10.f));
    set(makeTool(ItemId::WOOD_HOE, "Wooden Hoe", item_tex::WOOD_HOE, ToolCategory::Hoe, 1, 2.f, 1.f, 59, 10.f));
    set(makeTool(ItemId::WOOD_SWORD, "Wooden Sword", item_tex::WOOD_SWORD, ToolCategory::Sword, 1, 1.5f, 4.f, 59, 10.f));

    // Stone (tier 2, durability 131, speed 4.0)
    set(makeTool(ItemId::STONE_PICKAXE, "Stone Pickaxe", item_tex::STONE_PICKAXE, ToolCategory::Pickaxe, 2, 4.f, 3.f, 131));
    set(makeTool(ItemId::STONE_AXE, "Stone Axe", item_tex::STONE_AXE, ToolCategory::Axe, 2, 4.f, 5.f, 131));
    set(makeTool(ItemId::STONE_SHOVEL, "Stone Shovel", item_tex::STONE_SHOVEL, ToolCategory::Shovel, 2, 4.f, 2.f, 131));
    set(makeTool(ItemId::STONE_HOE, "Stone Hoe", item_tex::STONE_HOE, ToolCategory::Hoe, 2, 4.f, 1.f, 131));
    set(makeTool(ItemId::STONE_SWORD, "Stone Sword", item_tex::STONE_SWORD, ToolCategory::Sword, 2, 1.5f, 5.f, 131));

    // Copper (tier 2, durability 190, speed 5.0)
    set(makeTool(ItemId::COPPER_PICKAXE, "Copper Pickaxe", item_tex::COPPER_PICKAXE, ToolCategory::Pickaxe, 2, 5.f, 3.5f, 190));
    set(makeTool(ItemId::COPPER_AXE, "Copper Axe", item_tex::COPPER_AXE, ToolCategory::Axe, 2, 5.f, 5.5f, 190));
    set(makeTool(ItemId::COPPER_SHOVEL, "Copper Shovel", item_tex::COPPER_SHOVEL, ToolCategory::Shovel, 2, 5.f, 2.5f, 190));
    set(makeTool(ItemId::COPPER_HOE, "Copper Hoe", item_tex::COPPER_HOE, ToolCategory::Hoe, 2, 5.f, 1.f, 190));
    set(makeTool(ItemId::COPPER_SWORD, "Copper Sword", item_tex::COPPER_SWORD, ToolCategory::Sword, 2, 1.5f, 5.5f, 190));

    // Iron (tier 3, durability 250, speed 6.0)
    set(makeTool(ItemId::IRON_PICKAXE, "Iron Pickaxe", item_tex::IRON_PICKAXE, ToolCategory::Pickaxe, 3, 6.f, 4.f, 250));
    set(makeTool(ItemId::IRON_AXE, "Iron Axe", item_tex::IRON_AXE, ToolCategory::Axe, 3, 6.f, 6.f, 250));
    set(makeTool(ItemId::IRON_SHOVEL, "Iron Shovel", item_tex::IRON_SHOVEL, ToolCategory::Shovel, 3, 6.f, 3.f, 250));
    set(makeTool(ItemId::IRON_HOE, "Iron Hoe", item_tex::IRON_HOE, ToolCategory::Hoe, 3, 6.f, 1.f, 250));
    set(makeTool(ItemId::IRON_SWORD, "Iron Sword", item_tex::IRON_SWORD, ToolCategory::Sword, 3, 1.5f, 6.f, 250));

    // Gold (tier 1, durability 32, ultra-fast speed 12.0)
    set(makeTool(ItemId::GOLD_PICKAXE, "Golden Pickaxe", item_tex::GOLD_PICKAXE, ToolCategory::Pickaxe, 1, 12.f, 2.f, 32));
    set(makeTool(ItemId::GOLD_AXE, "Golden Axe", item_tex::GOLD_AXE, ToolCategory::Axe, 1, 12.f, 4.f, 32));
    set(makeTool(ItemId::GOLD_SHOVEL, "Golden Shovel", item_tex::GOLD_SHOVEL, ToolCategory::Shovel, 1, 12.f, 1.5f, 32));
    set(makeTool(ItemId::GOLD_HOE, "Golden Hoe", item_tex::GOLD_HOE, ToolCategory::Hoe, 1, 12.f, 1.f, 32));
    set(makeTool(ItemId::GOLD_SWORD, "Golden Sword", item_tex::GOLD_SWORD, ToolCategory::Sword, 1, 1.5f, 4.f, 32));

    // Diamond (tier 4, durability 1561, speed 8.0)
    set(makeTool(ItemId::DIAMOND_PICKAXE, "Diamond Pickaxe", item_tex::DIAMOND_PICKAXE, ToolCategory::Pickaxe, 4, 8.f, 5.f, 1561));
    set(makeTool(ItemId::DIAMOND_AXE, "Diamond Axe", item_tex::DIAMOND_AXE, ToolCategory::Axe, 4, 8.f, 7.f, 1561));
    set(makeTool(ItemId::DIAMOND_SHOVEL, "Diamond Shovel", item_tex::DIAMOND_SHOVEL, ToolCategory::Shovel, 4, 8.f, 3.5f, 1561));
    set(makeTool(ItemId::DIAMOND_HOE, "Diamond Hoe", item_tex::DIAMOND_HOE, ToolCategory::Hoe, 4, 8.f, 1.f, 1561));
    set(makeTool(ItemId::DIAMOND_SWORD, "Diamond Sword", item_tex::DIAMOND_SWORD, ToolCategory::Sword, 4, 1.5f, 8.f, 1561));

    // --- Armor ---
    set(makeArmor(ItemId::LEATHER_HELMET, "Leather Cap", item_tex::LEATHER_HELMET, ArmorSlot::Helmet, 1.f, 55));
    set(makeArmor(ItemId::LEATHER_CHESTPLATE, "Leather Tunic", item_tex::LEATHER_CHESTPLATE, ArmorSlot::Chestplate, 3.f, 80));
    set(makeArmor(ItemId::LEATHER_LEGGINGS, "Leather Pants", item_tex::LEATHER_LEGGINGS, ArmorSlot::Leggings, 2.f, 75));
    set(makeArmor(ItemId::LEATHER_BOOTS, "Leather Boots", item_tex::LEATHER_BOOTS, ArmorSlot::Boots, 1.f, 65));

    set(makeArmor(ItemId::COPPER_HELMET, "Copper Helmet", item_tex::COPPER_HELMET, ArmorSlot::Helmet, 2.f, 120));
    set(makeArmor(ItemId::COPPER_CHESTPLATE, "Copper Chestplate", item_tex::COPPER_CHESTPLATE, ArmorSlot::Chestplate, 5.f, 175));
    set(makeArmor(ItemId::COPPER_LEGGINGS, "Copper Leggings", item_tex::COPPER_LEGGINGS, ArmorSlot::Leggings, 4.f, 160));
    set(makeArmor(ItemId::COPPER_BOOTS, "Copper Boots", item_tex::COPPER_BOOTS, ArmorSlot::Boots, 1.5f, 140));

    set(makeArmor(ItemId::IRON_HELMET, "Iron Helmet", item_tex::IRON_HELMET, ArmorSlot::Helmet, 2.f, 165));
    set(makeArmor(ItemId::IRON_CHESTPLATE, "Iron Chestplate", item_tex::IRON_CHESTPLATE, ArmorSlot::Chestplate, 6.f, 240));
    set(makeArmor(ItemId::IRON_LEGGINGS, "Iron Leggings", item_tex::IRON_LEGGINGS, ArmorSlot::Leggings, 5.f, 225));
    set(makeArmor(ItemId::IRON_BOOTS, "Iron Boots", item_tex::IRON_BOOTS, ArmorSlot::Boots, 2.f, 195));

    set(makeArmor(ItemId::GOLD_HELMET, "Golden Helmet", item_tex::GOLD_HELMET, ArmorSlot::Helmet, 2.f, 77));
    set(makeArmor(ItemId::GOLD_CHESTPLATE, "Golden Chestplate", item_tex::GOLD_CHESTPLATE, ArmorSlot::Chestplate, 5.f, 112));
    set(makeArmor(ItemId::GOLD_LEGGINGS, "Golden Leggings", item_tex::GOLD_LEGGINGS, ArmorSlot::Leggings, 3.f, 105));
    set(makeArmor(ItemId::GOLD_BOOTS, "Golden Boots", item_tex::GOLD_BOOTS, ArmorSlot::Boots, 1.f, 91));

    set(makeArmor(ItemId::DIAMOND_HELMET, "Diamond Helmet", item_tex::DIAMOND_HELMET, ArmorSlot::Helmet, 3.f, 363));
    set(makeArmor(ItemId::DIAMOND_CHESTPLATE, "Diamond Chestplate", item_tex::DIAMOND_CHESTPLATE, ArmorSlot::Chestplate, 8.f, 528));
    set(makeArmor(ItemId::DIAMOND_LEGGINGS, "Diamond Leggings", item_tex::DIAMOND_LEGGINGS, ArmorSlot::Leggings, 6.f, 495));
    set(makeArmor(ItemId::DIAMOND_BOOTS, "Diamond Boots", item_tex::DIAMOND_BOOTS, ArmorSlot::Boots, 3.f, 429));

    // --- Food ---
    set(makeFood(ItemId::APPLE, "Apple", item_tex::APPLE, 4.f, 2.4f));
    set(makeFood(ItemId::BREAD, "Bread", item_tex::BREAD, 5.f, 6.0f));
    set(makeFood(ItemId::RAW_MEAT, "Raw Porkchop", item_tex::RAW_MEAT, 3.f, 1.8f));
    set(makeFood(ItemId::COOKED_MEAT, "Cooked Porkchop", item_tex::COOKED_MEAT, 8.f, 12.8f));
    set(makeFood(ItemId::MUSHROOM_STEW, "Mushroom Stew", item_tex::MUSHROOM_STEW, 6.f, 7.2f, 1));
    set(makeFood(ItemId::ROASTED_MUSHROOM, "Roasted Mushroom", item_tex::ROASTED_MUSHROOM, 4.f, 4.0f));
    set(makeFood(ItemId::WILD_BERRY, "Wild Berries", item_tex::WILD_BERRY, 2.f, 1.2f));
    set(makeFood(ItemId::GOLDEN_APPLE, "Golden Apple", item_tex::GOLDEN_APPLE, 8.f, 14.4f));

    // --- Vehicles & Buckets ---
    {
      ItemDef boat{};
      boat.id = ItemId::OAK_BOAT;
      boat.name = "Oak Boat";
      boat.category = ItemCategory::Tool;
      boat.maxStack = 1;
      boat.iconFromBlocks = false;
      boat.iconTile = item_tex::OAK_BOAT;
      boat.fuelSeconds = 60.f;
      set(boat);

      ItemDef bucket{};
      bucket.id = ItemId::BUCKET;
      bucket.name = "Bucket";
      bucket.category = ItemCategory::Tool;
      bucket.maxStack = 16;
      bucket.iconFromBlocks = false;
      bucket.iconTile = item_tex::BUCKET;
      set(bucket);

      ItemDef wBucket = bucket;
      wBucket.id = ItemId::WATER_BUCKET;
      wBucket.name = "Water Bucket";
      wBucket.maxStack = 1;
      wBucket.iconTile = item_tex::WATER_BUCKET;
      set(wBucket);

      ItemDef lBucket = bucket;
      lBucket.id = ItemId::LAVA_BUCKET;
      lBucket.name = "Lava Bucket";
      lBucket.maxStack = 1;
      lBucket.iconTile = item_tex::LAVA_BUCKET;
      lBucket.fuelSeconds = 1000.f;
      set(lBucket);

      ItemDef door{};
      door.id = ItemId::OAK_DOOR;
      door.name = "Oak Door";
      door.category = ItemCategory::Block;
      door.maxStack = 64;
      door.placesBlock = BlockState::DOOR_BOT_N;
      door.iconFromBlocks = false;
      door.iconTile = item_tex::OAK_DOOR;
      door.fuelSeconds = 10.f;
      set(door);

      // --- Ballefars Garasje Blocks & Gear ---
      set(makeBlockItem(ItemId::GARAGE_CONCRETE, BlockState::GARAGE_CONCRETE, nullptr, 0.f, ItemTag::AnyStone));
      set(makeBlockItem(ItemId::GARAGE_FLOOR, BlockState::GARAGE_FLOOR, nullptr, 0.f, ItemTag::AnyStone));
      set(makeBlockItem(ItemId::CORRUGATED_METAL, BlockState::CORRUGATED_METAL));
      set(makeBlockItem(ItemId::CARDBOARD_BOX, BlockState::CARDBOARD_BOX, "Cardboard Box", 12.f));
      set(makeBlockItem(ItemId::FLUORESCENT_LIGHT, BlockState::FLUORESCENT_LIGHT));
      set(makeBlockItem(ItemId::WASHING_MACHINE, BlockState::WASHING_MACHINE));
      set(makeBlockItem(ItemId::OIL_DRUM, BlockState::OIL_DRUM));

      ItemDef lighter{};
      lighter.id = ItemId::RED_LIGHTER;
      lighter.name = "Ballefars Lighter";
      lighter.category = ItemCategory::Tool;
      lighter.maxStack = 1;
      lighter.iconFromBlocks = false;
      lighter.iconTile = item_tex::RED_LIGHTER;
      lighter.maxDurability = 64;
      set(lighter);

      set(makeTool(ItemId::GARAGE_WRENCH, "Garage Wrench", item_tex::GARAGE_WRENCH, ToolCategory::Pickaxe, 3, 5.5f,
                   6.5f, 340));
    }

    return t;
  }();
  return table;
}

} // namespace

const ItemDef &itemDef(ItemId id) {
  const auto idx = static_cast<size_t>(id);
  const auto &table = registryTable();
  if (idx >= table.size())
    return table[0];
  return table[idx];
}

ItemId itemForBlock(BlockState block) {
  static const auto map = [] {
    std::array<ItemId, BLOCK_STATE_COUNT> m{};
    m.fill(ItemId::NONE);
    const auto &table = registryTable();
    for (size_t i = 1; i < table.size(); i++) {
      if (table[i].placesBlock != BlockState::AIR)
        m[static_cast<size_t>(table[i].placesBlock)] = static_cast<ItemId>(i);
    }
    m[static_cast<size_t>(BlockState::FURNACE_LIT)] = ItemId::FURNACE;
    m[static_cast<size_t>(BlockState::TORCH_WALL_PX)] = ItemId::TORCH;
    m[static_cast<size_t>(BlockState::TORCH_WALL_NX)] = ItemId::TORCH;
    m[static_cast<size_t>(BlockState::TORCH_WALL_PZ)] = ItemId::TORCH;
    m[static_cast<size_t>(BlockState::TORCH_WALL_NZ)] = ItemId::TORCH;
    for (int d = static_cast<int>(BlockState::DOOR_BOT_N); d <= static_cast<int>(BlockState::DOOR_TOP_E_OPEN); d++)
      m[static_cast<size_t>(d)] = ItemId::OAK_DOOR;
    // Furniture: every facing; both halves of a bed are one bed.
    for (int st = static_cast<int>(FURNITURE_FIRST); st < static_cast<int>(BLOCK_STATE_COUNT); st++) {
      const Furniture kind = furnitureKind(static_cast<BlockState>(st));
      const int k = static_cast<int>(kind == Furniture::BED_HEAD ? Furniture::BED_FOOT : kind);
      m[static_cast<size_t>(st)] = static_cast<ItemId>(static_cast<int>(ItemId::FURN_RAIL) + k);
    }
    m[static_cast<size_t>(BlockState::ROAD_LINE_WHITE_X)] = ItemId::ROAD_MARKING;
    m[static_cast<size_t>(BlockState::ROAD_LINE_YELLOW_X)] = ItemId::YELLOW_LINE;
    m[static_cast<size_t>(BlockState::CROSSWALK_X)] = ItemId::CROSSWALK;
    return m;
  }();
  const auto idx = static_cast<size_t>(block);
  return idx < map.size() ? map[idx] : ItemId::NONE;
}

bool itemMatchesTag(ItemId id, ItemTag tag) {
  if (tag == ItemTag::None)
    return false;
  return itemDef(id).tag == tag;
}

ItemStack ItemStack::make(ItemId id, uint16_t count) {
  if (id == ItemId::NONE || count == 0)
    return {};
  const ItemDef &def = itemDef(id);
  return ItemStack{id, std::min<uint16_t>(count, def.maxStack), def.maxDurability};
}

bool ItemStack::canStackWith(const ItemStack &other) const {
  if (empty() || other.empty())
    return false;
  if (id != other.id)
    return false;
  if (itemDef(id).maxStack <= 1)
    return false;
  return durability == other.durability;
}

uint16_t ItemStack::maxStack() const { return empty() ? 0 : itemDef(id).maxStack; }

std::vector<ItemStack> computeBlockDrops(BlockState block, const ItemStack &heldTool, uint32_t &rngState) {
  std::vector<ItemStack> drops;
  const BlockProperties &bp = blockProperties(block);
  if (!bp.breakable)
    return drops;

  const ItemDef &tool = itemDef(heldTool.id);
  if (bp.minHarvestTier > 0) {
    const bool rightTool = (bp.preferredTool == ToolCategory::None) || (tool.toolType == bp.preferredTool);
    if (!rightTool || tool.toolTier < bp.minHarvestTier)
      return drops; // wrong tool or too low tier -> breaks without dropping
  }

  switch (block) {
  case BlockState::STONE:
  case BlockState::SNOWY_STONE:
    drops.push_back(ItemStack::make(ItemId::COBBLESTONE, 1));
    break;
  case BlockState::GRASS:
  case BlockState::SNOWY_GRASS:
    drops.push_back(ItemStack::make(ItemId::DIRT, 1));
    break;
  case BlockState::COAL_ORE:
    drops.push_back(ItemStack::make(ItemId::COAL, 1));
    break;
  case BlockState::COPPER_ORE:
    drops.push_back(ItemStack::make(ItemId::RAW_COPPER, static_cast<uint16_t>(2 + (nextRand(rngState) % 2))));
    break;
  case BlockState::IRON_ORE:
    drops.push_back(ItemStack::make(ItemId::RAW_IRON, 1));
    break;
  case BlockState::GOLD_ORE:
    drops.push_back(ItemStack::make(ItemId::RAW_GOLD, 1));
    break;
  case BlockState::DIAMOND_ORE:
    drops.push_back(ItemStack::make(ItemId::DIAMOND, 1));
    break;
  case BlockState::EMERALD_ORE:
    drops.push_back(ItemStack::make(ItemId::EMERALD, 1));
    break;
  case BlockState::RUBY_ORE:
    drops.push_back(ItemStack::make(ItemId::RUBY, 1));
    break;
  case BlockState::CLAY:
    drops.push_back(ItemStack::make(ItemId::CLAY_BALL, 4));
    break;
  case BlockState::GRAVEL:
    drops.push_back(ItemStack::make(rand01(rngState) < 0.18f ? ItemId::FLINT : ItemId::GRAVEL, 1));
    break;
  case BlockState::LEAVES:
  case BlockState::AUTUMN_LEAVES:
  case BlockState::SPRUCE_LEAVES: {
    const float r = rand01(rngState);
    if (r < 0.12f)
      drops.push_back(ItemStack::make(ItemId::APPLE, 1));
    else if (r < 0.25f)
      drops.push_back(ItemStack::make(ItemId::STICK, 1));
    else if (r < 0.34f)
      drops.push_back(ItemStack::make(ItemId::WILD_BERRY, 1));
    break;
  }
  case BlockState::WHEAT:
    drops.push_back(ItemStack::make(ItemId::WHEAT, static_cast<uint16_t>(1 + (nextRand(rngState) % 2))));
    break;
  case BlockState::TALL_GRASS:
  case BlockState::SHORT_GRASS:
  case BlockState::FERN:
    if (rand01(rngState) < 0.20f)
      drops.push_back(ItemStack::make(ItemId::WHEAT, 1));
    else if (rand01(rngState) < 0.10f)
      drops.push_back(ItemStack::make(ItemId::WILD_BERRY, 1));
    break;
  case BlockState::DEAD_BUSH:
    drops.push_back(ItemStack::make(ItemId::STICK, static_cast<uint16_t>(1 + (nextRand(rngState) % 2))));
    break;
  case BlockState::PEBBLES:
  case BlockState::MOSSY_PEBBLES:
    drops.push_back(ItemStack::make(ItemId::COBBLESTONE, 1));
    break;
  case BlockState::GLOW_CRYSTAL:
    drops.push_back(ItemStack::make(ItemId::GLOW_SHARD, static_cast<uint16_t>(2 + (nextRand(rngState) % 2))));
    break;
  case BlockState::GLASS:
  case BlockState::ICE:
    // Fragile without silk touch: shatters (stained glass still drops itself for convenience).
    break;
  case BlockState::FURNACE_LIT:
    drops.push_back(ItemStack::make(ItemId::FURNACE, 1));
    break;
  case BlockState::GARAGE_PORTAL:
    // Portal vanishes without dropping an item.
    break;
  case BlockState::CARDBOARD_BOX: {
    // "Garasjefunn" — breaking a cardboard box rummages up random basement/garage loot!
    const float r = rand01(rngState);
    if (r < 0.16f)
      drops.push_back(ItemStack::make(ItemId::COAL, static_cast<uint16_t>(2 + (nextRand(rngState) % 3))));
    else if (r < 0.30f)
      drops.push_back(ItemStack::make(ItemId::STRING, static_cast<uint16_t>(1 + (nextRand(rngState) % 3))));
    else if (r < 0.44f)
      drops.push_back(ItemStack::make(ItemId::RAW_COPPER, static_cast<uint16_t>(2 + (nextRand(rngState) % 3))));
    else if (r < 0.58f)
      drops.push_back(ItemStack::make(ItemId::RAW_IRON, static_cast<uint16_t>(1 + (nextRand(rngState) % 3))));
    else if (r < 0.68f)
      drops.push_back(ItemStack::make(ItemId::TORCH, static_cast<uint16_t>(2 + (nextRand(rngState) % 4))));
    else if (r < 0.77f)
      drops.push_back(ItemStack::make(ItemId::LEATHER, static_cast<uint16_t>(1 + (nextRand(rngState) % 2))));
    else if (r < 0.84f)
      drops.push_back(ItemStack::make(ItemId::FLINT, static_cast<uint16_t>(1 + (nextRand(rngState) % 2))));
    else if (r < 0.90f)
      drops.push_back(ItemStack::make(ItemId::RAW_GOLD, static_cast<uint16_t>(1 + (nextRand(rngState) % 2))));
    else if (r < 0.94f)
      drops.push_back(ItemStack::make(ItemId::RED_LIGHTER, 1));
    else if (r < 0.975f)
      drops.push_back(ItemStack::make(ItemId::GARAGE_WRENCH, 1));
    else
      drops.push_back(ItemStack::make(ItemId::DIAMOND, 1));
    // Always a small chance to keep an empty box too.
    if (rand01(rngState) < 0.35f)
      drops.push_back(ItemStack::make(ItemId::CARDBOARD_BOX, 1));
    break;
  }
  default: {
    const ItemId direct = itemForBlock(block);
    if (direct != ItemId::NONE)
      drops.push_back(ItemStack::make(direct, 1));
    break;
  }
  }
  return drops;
}

} // namespace lve
