#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "game/block_entity.hpp"
#include "game/inventory.hpp"
#include "game/item_types.hpp"
#include "game/recipe_registry.hpp"

using namespace lve;

TEST_CASE("ItemRegistry and block drop rules", "[items]") {
  REQUIRE(static_cast<size_t>(ItemId::ITEM_COUNT) > 120);
  REQUIRE(itemForBlock(BlockState::CRAFTING_TABLE) == ItemId::CRAFTING_TABLE);
  REQUIRE(itemForBlock(BlockState::FURNACE_LIT) == ItemId::FURNACE);
  REQUIRE(itemMatchesTag(ItemId::BIRCH_PLANKS, ItemTag::AnyPlanks));
  REQUIRE(itemMatchesTag(ItemId::CHARCOAL, ItemTag::AnyCoal));

  uint32_t rng = 42u;
  // Stone requires wooden pickaxe or better to drop cobblestone.
  REQUIRE(computeBlockDrops(BlockState::STONE, {}, rng).empty());
  auto cobbleDrops = computeBlockDrops(BlockState::STONE, ItemStack::make(ItemId::WOOD_PICKAXE), rng);
  REQUIRE(cobbleDrops.size() == 1);
  REQUIRE(cobbleDrops[0].id == ItemId::COBBLESTONE);

  // Iron ore needs stone pickaxe (tier 2), not wood (tier 1).
  REQUIRE(computeBlockDrops(BlockState::IRON_ORE, ItemStack::make(ItemId::WOOD_PICKAXE), rng).empty());
  auto ironDrops = computeBlockDrops(BlockState::IRON_ORE, ItemStack::make(ItemId::STONE_PICKAXE), rng);
  REQUIRE(ironDrops.size() == 1);
  REQUIRE(ironDrops[0].id == ItemId::RAW_IRON);

  // Diamond ore needs iron pickaxe (tier 3).
  REQUIRE(computeBlockDrops(BlockState::DIAMOND_ORE, ItemStack::make(ItemId::STONE_PICKAXE), rng).empty());
  auto diaDrops = computeBlockDrops(BlockState::DIAMOND_ORE, ItemStack::make(ItemId::IRON_PICKAXE), rng);
  REQUIRE(diaDrops.size() == 1);
  REQUIRE(diaDrops[0].id == ItemId::DIAMOND);

  // Obsidian needs diamond pickaxe (tier 4).
  REQUIRE(computeBlockDrops(BlockState::OBSIDIAN, ItemStack::make(ItemId::IRON_PICKAXE), rng).empty());
  auto obsDrops = computeBlockDrops(BlockState::OBSIDIAN, ItemStack::make(ItemId::DIAMOND_PICKAXE), rng);
  REQUIRE(obsDrops.size() == 1);
  REQUIRE(obsDrops[0].id == ItemId::OBSIDIAN);
}

TEST_CASE("Inventory stacking, splitting, armor, and durability", "[inventory]") {
  Inventory inv;
  REQUIRE(inv.addItem(ItemStack::make(ItemId::OAK_PLANKS, 50)).empty());
  REQUIRE(inv.addItem(ItemStack::make(ItemId::OAK_PLANKS, 30)).empty());
  REQUIRE(inv.main[0].count == 64);
  REQUIRE(inv.main[1].count == 16);
  REQUIRE(inv.countOf(ItemId::OAK_PLANKS) == 80);

  // Right-click split half into cursor.
  ItemStack cursor{};
  REQUIRE(Inventory::interactSlot(inv.main[0], cursor, ClickAction::Right));
  REQUIRE(cursor.count == 32);
  REQUIRE(inv.main[0].count == 32);

  // Right-click places 1 back.
  REQUIRE(Inventory::interactSlot(inv.main[0], cursor, ClickAction::Right));
  REQUIRE(cursor.count == 31);
  REQUIRE(inv.main[0].count == 33);

  // Armor slot rejects non-armor and accepts helmet.
  ItemStack dirt = ItemStack::make(ItemId::DIRT, 5);
  REQUIRE_FALSE(Inventory::interactSlot(inv.armor[0], dirt, ClickAction::Left, false, ArmorSlot::Helmet));
  ItemStack helm = ItemStack::make(ItemId::IRON_HELMET, 1);
  REQUIRE(Inventory::interactSlot(inv.armor[0], helm, ClickAction::Left, false, ArmorSlot::Helmet));
  REQUIRE(inv.totalArmorPoints() == Catch::Approx(2.f));

  // Tool durability breaks at 0.
  inv.main[0] = ItemStack::make(ItemId::GOLD_PICKAXE, 1);
  inv.selectedHotbar = 0;
  REQUIRE(inv.held().durability == 32);
  REQUIRE_FALSE(inv.damageHeld(31));
  REQUIRE(inv.held().durability == 1);
  REQUIRE(inv.damageHeld(1));
  REQUIRE(inv.held().empty());
}

TEST_CASE("Minecraft crafting rules: 2x2, 3x3 shaped, translated, mirrored, tags, shapeless", "[crafting]") {
  const auto &reg = RecipeRegistry::instance();

  // 2x2 shapeless: 1 Birch Log anywhere -> 4 Birch Planks.
  std::array<ItemStack, 4> grid2{};
  grid2[3] = ItemStack::make(ItemId::BIRCH_LOG, 2);
  auto out = reg.matchCrafting(grid2.data(), 2, 2);
  REQUIRE(out.has_value());
  REQUIRE(out->id == ItemId::BIRCH_PLANKS);
  REQUIRE(out->count == 4);

  // 2x2 shaped with tag wildcard (mixed plank types -> Crafting Table).
  grid2 = {ItemStack::make(ItemId::OAK_PLANKS, 1), ItemStack::make(ItemId::BIRCH_PLANKS, 1),
           ItemStack::make(ItemId::SPRUCE_PLANKS, 1), ItemStack::make(ItemId::OAK_PLANKS, 1)};
  out = reg.matchCrafting(grid2.data(), 2, 2);
  REQUIRE(out.has_value());
  REQUIRE(out->id == ItemId::CRAFTING_TABLE);

  // 3x3 shaped translated to bottom-right: Sticks (2 planks vertically).
  std::array<ItemStack, 9> grid3{};
  grid3[5] = ItemStack::make(ItemId::SPRUCE_PLANKS, 1);
  grid3[8] = ItemStack::make(ItemId::OAK_PLANKS, 1);
  out = reg.matchCrafting(grid3.data(), 3, 3);
  REQUIRE(out.has_value());
  REQUIRE(out->id == ItemId::STICK);
  REQUIRE(out->count == 4);

  // 3x3 shaped horizontally mirrored: Stone Axe mirrored to the right!
  grid3.fill({});
  // Normal axe: MM / MS / _S -> Mirrored: MM / SM / S_
  grid3[1] = ItemStack::make(ItemId::COBBLESTONE, 1);
  grid3[2] = ItemStack::make(ItemId::COBBLESTONE, 1);
  grid3[4] = ItemStack::make(ItemId::STICK, 1);
  grid3[5] = ItemStack::make(ItemId::COBBLESTONE, 1);
  grid3[7] = ItemStack::make(ItemId::STICK, 1);
  out = reg.matchCrafting(grid3.data(), 3, 3);
  REQUIRE(out.has_value());
  REQUIRE(out->id == ItemId::STONE_AXE);
  REQUIRE(out->durability == 131);

  // Craft one consumes 1 from each occupied slot.
  ItemStack crafted{};
  REQUIRE(reg.craftOne(grid3.data(), 3, 3, crafted));
  REQUIRE(crafted.id == ItemId::STONE_AXE);
  for (const auto &s : grid3)
    REQUIRE(s.empty());
}

TEST_CASE("Furnace smelting, fuel consumption, and lit state transitions", "[block_entity]") {
  BlockEntityMap map;
  glm::ivec3 pos{10, 120, -4};
  auto &ent = map.getOrCreate(pos, BlockEntity::Kind::Furnace);
  ent.furnace.input = ItemStack::make(ItemId::RAW_IRON, 2);
  ent.furnace.fuel = ItemStack::make(ItemId::COAL, 1);

  bool litNow = false;
  int litTransitions = 0;
  map.tickAll(0.1f, [&](glm::ivec3 p, bool lit) {
    REQUIRE(p == pos);
    litNow = lit;
    litTransitions++;
  });
  REQUIRE(litNow);
  REQUIRE(litTransitions == 1);
  REQUIRE(ent.furnace.fuel.empty()); // consumed the coal

  // Advance 8 seconds -> 1 Iron Ingot smelted.
  for (int i = 0; i < 80; i++)
    map.tickAll(0.1f, [&](glm::ivec3, bool lit) { litNow = lit; });
  REQUIRE(ent.furnace.output.id == ItemId::IRON_INGOT);
  REQUIRE(ent.furnace.output.count == 1);
  REQUIRE(ent.furnace.input.count == 1);

  // Advance remaining burn time -> finishes 2nd ingot and extinguishes.
  for (int i = 0; i < 800; i++)
    map.tickAll(0.1f, [&](glm::ivec3, bool lit) { litNow = lit; });
  REQUIRE(ent.furnace.output.count == 2);
  REQUIRE(ent.furnace.input.empty());
  REQUIRE_FALSE(litNow);
}
