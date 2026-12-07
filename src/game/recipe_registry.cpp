#include "recipe_registry.hpp"

// std
#include <algorithm>
#include <cstring>

namespace lve {

namespace {

bool matchShapedPattern(const CraftingRecipe &recipe, const ItemStack *grid, int gridW, int minX, int minY, int boxW,
                        int boxH, bool mirror) {
  if (recipe.width != boxW || recipe.height != boxH)
    return false;
  for (int y = 0; y < boxH; y++) {
    for (int x = 0; x < boxW; x++) {
      const int rx = mirror ? (boxW - 1 - x) : x;
      const Ingredient &need = recipe.pattern[static_cast<size_t>(y * recipe.width + rx)];
      const ItemStack &have = grid[(minY + y) * gridW + (minX + x)];
      const ItemId haveId = have.empty() ? ItemId::NONE : have.id;
      if (!need.matches(haveId))
        return false;
    }
  }
  return true;
}

bool matchShapelessBacktrack(const std::vector<Ingredient> &needs, const std::vector<ItemId> &items, size_t idx,
                             uint32_t usedMask) {
  if (idx == needs.size())
    return true;
  for (size_t i = 0; i < items.size(); i++) {
    if (usedMask & (1u << i))
      continue;
    if (needs[idx].matches(items[i])) {
      if (matchShapelessBacktrack(needs, items, idx + 1, usedMask | (1u << i)))
        return true;
    }
  }
  return false;
}

} // namespace

const RecipeRegistry &RecipeRegistry::instance() {
  static const RecipeRegistry reg;
  return reg;
}

RecipeRegistry::RecipeRegistry() { registerDefaults(); }

void RecipeRegistry::addShaped(const char *name, std::initializer_list<const char *> rows,
                               std::initializer_list<std::pair<char, Ingredient>> key, ItemStack output) {
  CraftingRecipe r{};
  r.name = name;
  r.shaped = true;
  r.height = static_cast<uint8_t>(rows.size());
  r.width = 0;
  for (const char *row : rows)
    r.width = std::max<uint8_t>(r.width, static_cast<uint8_t>(std::strlen(row)));
  r.output = output;

  int y = 0;
  for (const char *row : rows) {
    const size_t len = std::strlen(row);
    for (int x = 0; x < r.width; x++) {
      const char ch = (static_cast<size_t>(x) < len) ? row[x] : ' ';
      Ingredient ing = Ingredient::empty();
      if (ch != ' ') {
        for (const auto &[k, v] : key) {
          if (k == ch) {
            ing = v;
            break;
          }
        }
      }
      r.pattern[static_cast<size_t>(y * r.width + x)] = ing;
    }
    y++;
  }
  craftingRecipes.push_back(std::move(r));
}

void RecipeRegistry::addShapeless(const char *name, std::initializer_list<Ingredient> inputs, ItemStack output) {
  CraftingRecipe r{};
  r.name = name;
  r.shaped = false;
  r.shapeless.assign(inputs.begin(), inputs.end());
  r.output = output;
  craftingRecipes.push_back(std::move(r));
}

void RecipeRegistry::addSmelt(Ingredient input, ItemStack output, float cookSeconds) {
  smeltRecipes.push_back(SmeltRecipe{input, output, cookSeconds});
}

void RecipeRegistry::registerDefaults() {
  using I = Ingredient;
  const Ingredient planks = I::ofTag(ItemTag::AnyPlanks);
  const Ingredient logs = I::ofTag(ItemTag::AnyLog);
  const Ingredient coal = I::ofTag(ItemTag::AnyCoal);
  const Ingredient cobble = I::of(ItemId::COBBLESTONE);
  const Ingredient stick = I::of(ItemId::STICK);

  // --- Basic Wood & Workstations ---
  addShapeless("Oak Planks", {I::of(ItemId::OAK_LOG)}, ItemStack::make(ItemId::OAK_PLANKS, 4));
  addShapeless("Birch Planks", {I::of(ItemId::BIRCH_LOG)}, ItemStack::make(ItemId::BIRCH_PLANKS, 4));
  addShapeless("Spruce Planks", {I::of(ItemId::SPRUCE_LOG)}, ItemStack::make(ItemId::SPRUCE_PLANKS, 4));

  addShaped("Sticks", {"P", "P"}, {{'P', planks}}, ItemStack::make(ItemId::STICK, 4));
  addShaped("Crafting Table", {"PP", "PP"}, {{'P', planks}}, ItemStack::make(ItemId::CRAFTING_TABLE, 1));
  addShaped("Furnace", {"CCC", "C C", "CCC"}, {{'C', cobble}}, ItemStack::make(ItemId::FURNACE, 1));
  addShaped("Chest", {"PPP", "P P", "PPP"}, {{'P', planks}}, ItemStack::make(ItemId::CHEST, 1));
  addShaped("Torch", {"C", "S"}, {{'C', coal}, {'S', stick}}, ItemStack::make(ItemId::TORCH, 4));
  addShaped("Campfire", {" S ", "SCS", "LLL"}, {{'S', stick}, {'C', coal}, {'L', logs}},
            ItemStack::make(ItemId::CAMPFIRE, 1));
  addShaped("Wooden Bowl", {"P P", " P "}, {{'P', planks}}, ItemStack::make(ItemId::BOWL, 4));
  addShaped("Oak Boat", {"P P", "PPP"}, {{'P', planks}}, ItemStack::make(ItemId::OAK_BOAT, 1));
  addShaped("Oak Door", {"PP", "PP", "PP"}, {{'P', planks}}, ItemStack::make(ItemId::OAK_DOOR, 3));
  addShaped("Bucket", {"I I", " I "}, {{'I', I::of(ItemId::IRON_INGOT)}}, ItemStack::make(ItemId::BUCKET, 1));
  addShapeless("Ballefars Lighter", {I::of(ItemId::IRON_INGOT), I::of(ItemId::FLINT)},
               ItemStack::make(ItemId::RED_LIGHTER, 1));
  addShaped("Garage Wrench", {"I I", " I ", " I "}, {{'I', I::of(ItemId::IRON_INGOT)}},
            ItemStack::make(ItemId::GARAGE_WRENCH, 1));
  addShaped("Fluorescent Light", {"GGG", "ICI", "GGG"},
            {{'G', I::of(ItemId::GLASS)}, {'I', I::of(ItemId::IRON_INGOT)}, {'C', I::of(ItemId::GLOW_SHARD)}},
            ItemStack::make(ItemId::FLUORESCENT_LIGHT, 2));
  addShaped("Corrugated Metal", {"II", "II"}, {{'I', I::of(ItemId::IRON_INGOT)}},
            ItemStack::make(ItemId::CORRUGATED_METAL, 4));

  // --- Building & Decorative Blocks ---
  addShaped("Stone Bricks", {"SS", "SS"}, {{'S', I::of(ItemId::STONE)}}, ItemStack::make(ItemId::STONE_BRICKS, 4));
  addShaped("Sandstone", {"SS", "SS"}, {{'S', I::of(ItemId::SAND)}}, ItemStack::make(ItemId::SANDSTONE, 1));
  addShaped("Bricks", {"BB", "BB"}, {{'B', I::of(ItemId::BRICK)}}, ItemStack::make(ItemId::BRICKS, 1));
  addShaped("Clay Block", {"CC", "CC"}, {{'C', I::of(ItemId::CLAY_BALL)}}, ItemStack::make(ItemId::CLAY, 1));
  addShaped("Hay Bale", {"WWW", "WWW", "WWW"}, {{'W', I::of(ItemId::WHEAT)}}, ItemStack::make(ItemId::HAY_BALE, 1));
  addShapeless("Wheat from Hay Bale", {I::of(ItemId::HAY_BALE)}, ItemStack::make(ItemId::WHEAT, 9));
  addShaped("Glow Crystal", {"GG", "GG"}, {{'G', I::of(ItemId::GLOW_SHARD)}}, ItemStack::make(ItemId::GLOW_CRYSTAL, 1));
  addShaped("White Wool", {"SS", "SS"}, {{'S', I::of(ItemId::STRING)}}, ItemStack::make(ItemId::WOOL_WHITE, 1));

  // --- Mineral Storage Blocks <-> Ingots / Gems ---
  auto registerStorage = [&](const char *blockName, const char *unpackName, ItemId item, ItemId block) {
    addShaped(blockName, {"XXX", "XXX", "XXX"}, {{'X', I::of(item)}}, ItemStack::make(block, 1));
    addShapeless(unpackName, {I::of(block)}, ItemStack::make(item, 9));
  };
  registerStorage("Coal Block", "Coal from Block", ItemId::COAL, ItemId::COAL_BLOCK);
  registerStorage("Copper Block", "Copper from Block", ItemId::COPPER_INGOT, ItemId::COPPER_BLOCK);
  registerStorage("Iron Block", "Iron from Block", ItemId::IRON_INGOT, ItemId::IRON_BLOCK);
  registerStorage("Gold Block", "Gold from Block", ItemId::GOLD_INGOT, ItemId::GOLD_BLOCK);
  registerStorage("Diamond Block", "Diamond from Block", ItemId::DIAMOND, ItemId::DIAMOND_BLOCK);

  // --- Dyes & Stained Glass ---
  addShapeless("Red Dye", {I::of(ItemId::FLOWER_RED)}, ItemStack::make(ItemId::DYE_RED, 2));
  addShapeless("Yellow Dye", {I::of(ItemId::FLOWER_YELLOW)}, ItemStack::make(ItemId::DYE_YELLOW, 2));
  addShapeless("Blue Dye", {I::of(ItemId::FLOWER_BLUE)}, ItemStack::make(ItemId::DYE_BLUE, 2));
  addShapeless("White Dye", {I::of(ItemId::FLOWER_WHITE)}, ItemStack::make(ItemId::DYE_WHITE, 2));
  addShapeless("Purple Dye", {I::of(ItemId::LAVENDER)}, ItemStack::make(ItemId::DYE_PURPLE, 2));
  addShapeless("Green Dye", {I::of(ItemId::CACTUS)}, ItemStack::make(ItemId::DYE_GREEN, 2));

  auto registerStained = [&](const char *name, ItemId dye, ItemId glass) {
    addShaped(name, {"GGG", "GDG", "GGG"}, {{'G', I::of(ItemId::GLASS)}, {'D', I::of(dye)}}, ItemStack::make(glass, 8));
  };
  registerStained("Red Stained Glass", ItemId::DYE_RED, ItemId::STAINED_GLASS_RED);
  registerStained("Yellow Stained Glass", ItemId::DYE_YELLOW, ItemId::STAINED_GLASS_YELLOW);
  registerStained("Green Stained Glass", ItemId::DYE_GREEN, ItemId::STAINED_GLASS_GREEN);
  registerStained("Blue Stained Glass", ItemId::DYE_BLUE, ItemId::STAINED_GLASS_BLUE);
  registerStained("Purple Stained Glass", ItemId::DYE_PURPLE, ItemId::STAINED_GLASS_PURPLE);

  // --- Food ---
  addShaped("Bread", {"WWW"}, {{'W', I::of(ItemId::WHEAT)}}, ItemStack::make(ItemId::BREAD, 1));
  addShapeless("Mushroom Stew", {I::of(ItemId::BOWL), I::of(ItemId::MUSHROOM_RED), I::of(ItemId::MUSHROOM_BROWN)},
               ItemStack::make(ItemId::MUSHROOM_STEW, 1));
  addShaped("Golden Apple", {"GGG", "GAG", "GGG"}, {{'G', I::of(ItemId::GOLD_INGOT)}, {'A', I::of(ItemId::APPLE)}},
            ItemStack::make(ItemId::GOLDEN_APPLE, 1));

  // --- Tools & Weapons (6 tiers) ---
  auto registerToolSet = [&](const char *tierName, Ingredient mat, ItemId pick, ItemId axe, ItemId shovel, ItemId hoe,
                             ItemId sword) {
    addShaped((std::string(tierName) + " Pickaxe").c_str(), {"MMM", " S ", " S "}, {{'M', mat}, {'S', stick}},
              ItemStack::make(pick, 1));
    addShaped((std::string(tierName) + " Axe").c_str(), {"MM", "MS", " S"}, {{'M', mat}, {'S', stick}},
              ItemStack::make(axe, 1));
    addShaped((std::string(tierName) + " Shovel").c_str(), {"M", "S", "S"}, {{'M', mat}, {'S', stick}},
              ItemStack::make(shovel, 1));
    addShaped((std::string(tierName) + " Hoe").c_str(), {"MM", " S", " S"}, {{'M', mat}, {'S', stick}},
              ItemStack::make(hoe, 1));
    addShaped((std::string(tierName) + " Sword").c_str(), {"M", "M", "S"}, {{'M', mat}, {'S', stick}},
              ItemStack::make(sword, 1));
  };
  registerToolSet("Wooden", planks, ItemId::WOOD_PICKAXE, ItemId::WOOD_AXE, ItemId::WOOD_SHOVEL, ItemId::WOOD_HOE,
                  ItemId::WOOD_SWORD);
  registerToolSet("Stone", cobble, ItemId::STONE_PICKAXE, ItemId::STONE_AXE, ItemId::STONE_SHOVEL, ItemId::STONE_HOE,
                  ItemId::STONE_SWORD);
  registerToolSet("Copper", I::of(ItemId::COPPER_INGOT), ItemId::COPPER_PICKAXE, ItemId::COPPER_AXE,
                  ItemId::COPPER_SHOVEL, ItemId::COPPER_HOE, ItemId::COPPER_SWORD);
  registerToolSet("Iron", I::of(ItemId::IRON_INGOT), ItemId::IRON_PICKAXE, ItemId::IRON_AXE, ItemId::IRON_SHOVEL,
                  ItemId::IRON_HOE, ItemId::IRON_SWORD);
  registerToolSet("Golden", I::of(ItemId::GOLD_INGOT), ItemId::GOLD_PICKAXE, ItemId::GOLD_AXE, ItemId::GOLD_SHOVEL,
                  ItemId::GOLD_HOE, ItemId::GOLD_SWORD);
  registerToolSet("Diamond", I::of(ItemId::DIAMOND), ItemId::DIAMOND_PICKAXE, ItemId::DIAMOND_AXE,
                  ItemId::DIAMOND_SHOVEL, ItemId::DIAMOND_HOE, ItemId::DIAMOND_SWORD);

  // --- Armor (5 tiers) ---
  auto registerArmorSet = [&](const char *tierName, Ingredient mat, ItemId helm, ItemId chest, ItemId legs,
                              ItemId boots) {
    addShaped((std::string(tierName) + " Helmet").c_str(), {"MMM", "M M"}, {{'M', mat}}, ItemStack::make(helm, 1));
    addShaped((std::string(tierName) + " Chestplate").c_str(), {"M M", "MMM", "MMM"}, {{'M', mat}},
              ItemStack::make(chest, 1));
    addShaped((std::string(tierName) + " Leggings").c_str(), {"MMM", "M M", "M M"}, {{'M', mat}},
              ItemStack::make(legs, 1));
    addShaped((std::string(tierName) + " Boots").c_str(), {"M M", "M M"}, {{'M', mat}}, ItemStack::make(boots, 1));
  };
  registerArmorSet("Leather", I::of(ItemId::LEATHER), ItemId::LEATHER_HELMET, ItemId::LEATHER_CHESTPLATE,
                   ItemId::LEATHER_LEGGINGS, ItemId::LEATHER_BOOTS);
  registerArmorSet("Copper", I::of(ItemId::COPPER_INGOT), ItemId::COPPER_HELMET, ItemId::COPPER_CHESTPLATE,
                   ItemId::COPPER_LEGGINGS, ItemId::COPPER_BOOTS);
  registerArmorSet("Iron", I::of(ItemId::IRON_INGOT), ItemId::IRON_HELMET, ItemId::IRON_CHESTPLATE,
                   ItemId::IRON_LEGGINGS, ItemId::IRON_BOOTS);
  registerArmorSet("Golden", I::of(ItemId::GOLD_INGOT), ItemId::GOLD_HELMET, ItemId::GOLD_CHESTPLATE,
                   ItemId::GOLD_LEGGINGS, ItemId::GOLD_BOOTS);
  registerArmorSet("Diamond", I::of(ItemId::DIAMOND), ItemId::DIAMOND_HELMET, ItemId::DIAMOND_CHESTPLATE,
                   ItemId::DIAMOND_LEGGINGS, ItemId::DIAMOND_BOOTS);

  // --- Furnace Smelting Recipes ---
  addSmelt(I::of(ItemId::RAW_COPPER), ItemStack::make(ItemId::COPPER_INGOT, 1), 8.f);
  addSmelt(I::of(ItemId::COPPER_ORE), ItemStack::make(ItemId::COPPER_INGOT, 1), 8.f);
  addSmelt(I::of(ItemId::RAW_IRON), ItemStack::make(ItemId::IRON_INGOT, 1), 8.f);
  addSmelt(I::of(ItemId::IRON_ORE), ItemStack::make(ItemId::IRON_INGOT, 1), 8.f);
  addSmelt(I::of(ItemId::RAW_GOLD), ItemStack::make(ItemId::GOLD_INGOT, 1), 8.f);
  addSmelt(I::of(ItemId::GOLD_ORE), ItemStack::make(ItemId::GOLD_INGOT, 1), 8.f);
  addSmelt(I::of(ItemId::COBBLESTONE), ItemStack::make(ItemId::STONE, 1), 8.f);
  addSmelt(I::of(ItemId::SAND), ItemStack::make(ItemId::GLASS, 1), 8.f);
  addSmelt(I::of(ItemId::RED_SAND), ItemStack::make(ItemId::GLASS, 1), 8.f);
  addSmelt(I::of(ItemId::CLAY_BALL), ItemStack::make(ItemId::BRICK, 1), 8.f);
  addSmelt(logs, ItemStack::make(ItemId::CHARCOAL, 1), 8.f);
  addSmelt(I::of(ItemId::RAW_MEAT), ItemStack::make(ItemId::COOKED_MEAT, 1), 7.f);
  addSmelt(I::of(ItemId::MUSHROOM_RED), ItemStack::make(ItemId::ROASTED_MUSHROOM, 1), 6.f);
  addSmelt(I::of(ItemId::MUSHROOM_BROWN), ItemStack::make(ItemId::ROASTED_MUSHROOM, 1), 6.f);
  addSmelt(I::of(ItemId::CACTUS), ItemStack::make(ItemId::DYE_GREEN, 1), 6.f);

  // --- Settlement building blocks ---
  const Ingredient iron = I::of(ItemId::IRON_INGOT);
  const Ingredient wool = I::of(ItemId::WOOL_WHITE);
  const Ingredient glass = I::of(ItemId::GLASS);
  const Ingredient stone = I::of(ItemId::STONE);
  const Ingredient concrete = I::of(ItemId::CONCRETE);
  const Ingredient asphalt = I::of(ItemId::ASPHALT);
  addShaped("Concrete", {"SG", "GS"}, {{'S', I::of(ItemId::SAND)}, {'G', I::of(ItemId::GRAVEL)}},
            ItemStack::make(ItemId::CONCRETE, 4));
  addShapeless("Red Concrete", {concrete, I::of(ItemId::DYE_RED)}, ItemStack::make(ItemId::CONCRETE_RED, 1));
  addShapeless("Blue Concrete", {concrete, I::of(ItemId::DYE_BLUE)}, ItemStack::make(ItemId::CONCRETE_BLUE, 1));
  addShapeless("Yellow Concrete", {concrete, I::of(ItemId::DYE_YELLOW)}, ItemStack::make(ItemId::CONCRETE_YELLOW, 1));
  addShapeless("Green Concrete", {concrete, I::of(ItemId::DYE_GREEN)}, ItemStack::make(ItemId::CONCRETE_GREEN, 1));
  addShapeless("Black Concrete", {concrete, coal}, ItemStack::make(ItemId::CONCRETE_BLACK, 1));
  addShaped("Concrete Panel", {"CC", "CC"}, {{'C', concrete}}, ItemStack::make(ItemId::CONCRETE_PANEL, 4));
  addShapeless("Asphalt", {I::of(ItemId::GRAVEL), I::of(ItemId::GRAVEL), coal}, ItemStack::make(ItemId::ASPHALT, 2));
  addShapeless("Road Marking", {asphalt, I::of(ItemId::DYE_WHITE)}, ItemStack::make(ItemId::ROAD_MARKING, 1));
  addShapeless("Yellow Road Line", {asphalt, I::of(ItemId::DYE_YELLOW)}, ItemStack::make(ItemId::YELLOW_LINE, 1));
  addShapeless("Crosswalk", {asphalt, I::of(ItemId::DYE_WHITE), I::of(ItemId::DYE_WHITE)},
               ItemStack::make(ItemId::CROSSWALK, 1));
  addShaped("Sidewalk", {"CS", "SC"}, {{'C', concrete}, {'S', stone}}, ItemStack::make(ItemId::SIDEWALK, 4));
  addShaped("Office Window", {"GIG"}, {{'G', glass}, {'I', iron}}, ItemStack::make(ItemId::OFFICE_WINDOW, 2));
  addShaped("Red Roof Tiles", {" B ", "B B"}, {{'B', I::of(ItemId::BRICK)}}, ItemStack::make(ItemId::ROOF_TILES_RED, 4));
  addShaped("Grey Roof Tiles", {" S ", "S S"}, {{'S', stone}}, ItemStack::make(ItemId::ROOF_TILES_GREY, 4));
  addShapeless("Plaster", {I::of(ItemId::SAND), I::of(ItemId::CLAY_BALL), I::of(ItemId::DYE_WHITE)},
               ItemStack::make(ItemId::PLASTER, 4));
  addShapeless("Tile Floor", {stone, I::of(ItemId::DYE_WHITE)}, ItemStack::make(ItemId::TILE_FLOOR, 2));
  addShaped("Parquet", {"PS", "SP"}, {{'P', planks}, {'S', stick}}, ItemStack::make(ItemId::PARQUET, 4));
  addShapeless("Metro Tiles", {I::of(ItemId::TILE_FLOOR), glass}, ItemStack::make(ItemId::METRO_TILE, 2));
  addShaped("Steel", {"ICI"}, {{'I', iron}, {'C', coal}}, ItemStack::make(ItemId::STEEL, 2));
  addShaped("Marble", {"SDS"}, {{'S', stone}, {'D', I::of(ItemId::DYE_WHITE)}}, ItemStack::make(ItemId::MARBLE, 2));
  addShapeless("Bronze", {I::of(ItemId::COPPER_INGOT), I::of(ItemId::COPPER_INGOT), I::of(ItemId::COPPER_INGOT), coal},
               ItemStack::make(ItemId::BRONZE, 1));
  addShaped("Bookshelf", {"PPP", "LLL", "PPP"}, {{'P', planks}, {'L', I::of(ItemId::LEATHER)}},
            ItemStack::make(ItemId::BOOKSHELF, 1));
  addShaped("Lamp", {"GCG"}, {{'G', glass}, {'C', I::of(ItemId::GLOW_CRYSTAL)}}, ItemStack::make(ItemId::LAMP, 2));

  // --- Furniture & fixtures ---
  auto furniture = [](Furniture kind, uint16_t count = 1) {
    return ItemStack::make(static_cast<ItemId>(static_cast<int>(ItemId::FURN_RAIL) + static_cast<int>(kind)), count);
  };
  addShaped("Rail", {"I I", "ISI", "I I"}, {{'I', iron}, {'S', stick}}, furniture(Furniture::RAIL, 16));
  addShapeless("Carpet", {wool, wool, I::of(ItemId::DYE_RED)}, furniture(Furniture::CARPET, 3));
  addShaped("Bed", {"WWW", "PPP"}, {{'W', wool}, {'P', planks}}, furniture(Furniture::BED_FOOT));
  addShaped("Table", {"PPP", "S S", "S S"}, {{'P', planks}, {'S', stick}}, furniture(Furniture::TABLE));
  addShaped("Chair", {"P  ", "PPP", "S S"}, {{'P', planks}, {'S', stick}}, furniture(Furniture::CHAIR, 2));
  addShaped("Sofa", {"W  ", "WWW", "PPP"}, {{'W', wool}, {'P', planks}}, furniture(Furniture::SOFA));
  addShaped("Desk", {"PPP", "P P"}, {{'P', planks}}, furniture(Furniture::DESK));
  addShapeless("Office Chair", {wool, iron, stick}, furniture(Furniture::OFFICE_CHAIR));
  addShapeless("Computer", {glass, iron, iron, I::of(ItemId::GLOW_CRYSTAL)}, furniture(Furniture::COMPUTER));
  addShapeless("Television", {glass, glass, iron, I::of(ItemId::GLOW_CRYSTAL)}, furniture(Furniture::TV));
  addShaped("Wardrobe", {"PPP", "PSP", "PPP"}, {{'P', planks}, {'S', stick}}, furniture(Furniture::WARDROBE));
  addShaped("Kitchen Counter", {"SSS", "PPP"}, {{'S', stone}, {'P', planks}}, furniture(Furniture::KITCHEN_COUNTER, 2));
  addShaped("Stove", {"III", "IFI"}, {{'I', iron}, {'F', I::of(ItemId::FURNACE)}}, furniture(Furniture::STOVE));
  addShaped("Fridge", {"II", "II", "II"}, {{'I', iron}}, furniture(Furniture::FRIDGE));
  addShaped("Sink", {"I I", "SSS"}, {{'I', iron}, {'S', stone}}, furniture(Furniture::SINK));
  addShaped("Toilet", {"C  ", "CCC", " C "}, {{'C', I::of(ItemId::CLAY)}}, furniture(Furniture::TOILET));
  addShaped("Bathtub", {"C C", "CCC"}, {{'C', I::of(ItemId::CLAY)}}, furniture(Furniture::BATHTUB));
  addShaped("Shop Counter", {"PPP", "LLL"}, {{'P', planks}, {'L', logs}}, furniture(Furniture::SHOP_COUNTER, 2));
  addShaped("Goods Shelf", {"PSP", "PSP", "PSP"}, {{'P', planks}, {'S', stick}}, furniture(Furniture::GOODS_SHELF, 2));
  addShapeless("Cash Register", {iron, glass, I::of(ItemId::GOLD_INGOT)}, furniture(Furniture::CASH_REGISTER));
  addShaped("Cafe Table", {"M", "I", "I"}, {{'M', I::of(ItemId::MARBLE)}, {'I', iron}}, furniture(Furniture::CAFE_TABLE));
  addShapeless("Cinema Seat", {wool, wool, iron, I::of(ItemId::DYE_RED)}, furniture(Furniture::CINEMA_SEAT));
  addShapeless("Train Seat", {wool, wool, iron, I::of(ItemId::DYE_BLUE)}, furniture(Furniture::TRAIN_SEAT));
  addShapeless("Plane Seat", {wool, wool, iron, I::of(ItemId::DYE_WHITE)}, furniture(Furniture::PLANE_SEAT));
  addShapeless("Ticket Gate", {iron, iron, stick, I::of(ItemId::DYE_RED)}, furniture(Furniture::TICKET_GATE));
  addShaped("Bench", {"PPP", "S S"}, {{'P', planks}, {'S', stick}}, furniture(Furniture::BENCH));
  addShaped("Lamp Post", {"I", "I", "I"}, {{'I', iron}}, furniture(Furniture::LAMP_POST, 3));
  addShaped("Street Lamp", {"III", " L "}, {{'I', iron}, {'L', I::of(ItemId::LAMP)}}, furniture(Furniture::STREET_LAMP, 2));
  addShaped("Planter", {"PLP", " P "}, {{'P', planks}, {'L', I::of(ItemId::OAK_LEAVES)}}, furniture(Furniture::PLANTER));
  // Stairs and slabs.
  auto stairs = [&](const char *name, Ingredient block, Furniture kind) {
    addShaped(name, {"B  ", "BB ", "BBB"}, {{'B', block}}, furniture(kind, 4));
  };
  auto slabs = [&](const char *name, Ingredient block, Furniture kind) {
    addShaped(name, {"BBB"}, {{'B', block}}, furniture(kind, 6));
  };
  stairs("Red Roof Stairs", I::of(ItemId::ROOF_TILES_RED), Furniture::ROOF_STAIR_RED);
  stairs("Grey Roof Stairs", I::of(ItemId::ROOF_TILES_GREY), Furniture::ROOF_STAIR_GREY);
  stairs("Wooden Stairs", planks, Furniture::WOOD_STAIR);
  stairs("Stone Stairs", I::of(ItemId::STONE_BRICKS), Furniture::STONE_STAIR);
  stairs("Snowy Roof Stairs", I::of(ItemId::SNOW), Furniture::SNOW_STAIR);
  slabs("Red Roof Slab", I::of(ItemId::ROOF_TILES_RED), Furniture::ROOF_SLAB_RED);
  slabs("Grey Roof Slab", I::of(ItemId::ROOF_TILES_GREY), Furniture::ROOF_SLAB_GREY);
  slabs("Wooden Slab", planks, Furniture::WOOD_SLAB);
  slabs("Stone Slab", I::of(ItemId::STONE_BRICKS), Furniture::STONE_SLAB);
  addShaped("Fence", {"PSP", "PSP"}, {{'P', planks}, {'S', stick}}, furniture(Furniture::FENCE, 3));
  addShapeless("Window Box", {planks, I::of(ItemId::FLOWER_RED), I::of(ItemId::FLOWER_YELLOW)},
               furniture(Furniture::WINDOW_BOX));
  addShapeless("Red Awning", {wool, wool, wool, I::of(ItemId::DYE_RED)}, furniture(Furniture::AWNING_RED, 2));
  addShapeless("Green Awning", {wool, wool, wool, I::of(ItemId::DYE_GREEN)}, furniture(Furniture::AWNING_GREEN, 2));
  addShapeless("Blue Awning", {wool, wool, wool, I::of(ItemId::DYE_BLUE)}, furniture(Furniture::AWNING_BLUE, 2));
  addShapeless("Traffic Light", {iron, iron, I::of(ItemId::LAMP), I::of(ItemId::DYE_GREEN)},
               furniture(Furniture::TRAFFIC_LIGHT));
  addShapeless("Bus Shelter", {iron, glass, glass, planks}, furniture(Furniture::BUS_SHELTER));
  addShapeless("Trash Bin", {iron, iron, I::of(ItemId::DYE_GREEN)}, furniture(Furniture::TRASH_BIN));
  addShapeless("Fire Hydrant", {iron, I::of(ItemId::DYE_RED)}, furniture(Furniture::HYDRANT));
  addShapeless("Air Conditioner", {iron, iron, iron, stick}, furniture(Furniture::HVAC));
  addShaped("Railing", {"III", "I I"}, {{'I', iron}}, furniture(Furniture::RAILING, 6));
}

std::optional<ItemStack> RecipeRegistry::matchCrafting(const ItemStack *grid, int gridWidth, int gridHeight) const {
  // Compute bounding box and collect non-empty items in one pass.
  int minX = gridWidth, maxX = -1, minY = gridHeight, maxY = -1;
  std::vector<ItemId> present;
  present.reserve(9);
  for (int y = 0; y < gridHeight; y++) {
    for (int x = 0; x < gridWidth; x++) {
      const ItemStack &s = grid[y * gridWidth + x];
      if (!s.empty()) {
        minX = std::min(minX, x);
        maxX = std::max(maxX, x);
        minY = std::min(minY, y);
        maxY = std::max(maxY, y);
        present.push_back(s.id);
      }
    }
  }
  if (present.empty())
    return std::nullopt;

  const int boxW = maxX - minX + 1;
  const int boxH = maxY - minY + 1;

  for (const auto &recipe : craftingRecipes) {
    if (recipe.shaped) {
      if (matchShapedPattern(recipe, grid, gridWidth, minX, minY, boxW, boxH, false) ||
          (boxW > 1 && matchShapedPattern(recipe, grid, gridWidth, minX, minY, boxW, boxH, true)))
        return recipe.output;
    } else {
      if (recipe.shapeless.size() == present.size() && matchShapelessBacktrack(recipe.shapeless, present, 0, 0u))
        return recipe.output;
    }
  }
  return std::nullopt;
}

bool RecipeRegistry::craftOne(ItemStack *grid, int gridWidth, int gridHeight, ItemStack &out) const {
  auto matched = matchCrafting(grid, gridWidth, gridHeight);
  if (!matched)
    return false;
  for (int i = 0; i < gridWidth * gridHeight; i++) {
    if (!grid[i].empty()) {
      grid[i].count -= 1;
      if (grid[i].count == 0)
        grid[i].clear();
    }
  }
  out = *matched;
  return true;
}

std::optional<SmeltRecipe> RecipeRegistry::matchSmelt(ItemId input) const {
  if (input == ItemId::NONE)
    return std::nullopt;
  for (const auto &r : smeltRecipes) {
    if (r.input.matches(input))
      return r;
  }
  return std::nullopt;
}

float RecipeRegistry::fuelSeconds(ItemId fuel) const {
  if (fuel == ItemId::NONE)
    return 0.f;
  return itemDef(fuel).fuelSeconds;
}

} // namespace lve
