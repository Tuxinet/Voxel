#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "game/block_entity.hpp"
#include "game/block_physics.hpp"
#include "game/boat_sim.hpp"
#include "game/dropped_items.hpp"
#include "game/inventory.hpp"
#include "game/item_types.hpp"
#include "game/mining_system.hpp"
#include "game/mob_sim.hpp"
#include "game/player_vitals.hpp"
#include "game/portal_utils.hpp"
#include "game/recipe_registry.hpp"
#include "game/world_persistence.hpp"
#include "net/game_client.hpp"
#include "net/game_server.hpp"

#include <filesystem>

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

TEST_CASE("PlayerVitals: hunger, sprint gate, regen, fall damage, armor, eating", "[vitals]") {
  PlayerVitals v;
  REQUIRE(v.canSprint());
  v.hunger = 6.f;
  REQUIRE_FALSE(v.canSprint());
  REQUIRE(v.canSprint(true)); // creative always sprints

  REQUIRE(v.eat(itemDef(ItemId::COOKED_MEAT)));
  REQUIRE(v.hunger == Catch::Approx(14.f));
  REQUIRE(v.canSprint());

  // Fall damage (-Y is up: falling increases Y by 8 blocks -> 5 damage).
  v.reset();
  v.tick(0.05f, false, {0.f, 100.f, 0.f}, false, false, false, false, 0.f, false, 0.f);
  auto land = v.tick(0.05f, false, {0.f, 108.f, 0.f}, true, false, false, false, 0.f, false, 0.f);
  REQUIRE(land.damageDealt == Catch::Approx(5.f));
  REQUIRE(land.damageSource == DamageSource::Fall);
  REQUIRE(v.health == Catch::Approx(15.f));

  // Armor reduces combat damage up to 80% at 20 armor points.
  v.invulnTimer = 0.f;
  bool armDmg = false;
  float dealt = v.applyDamage(10.f, DamageSource::Combat, 15.f, armDmg); // 60% reduction -> 4 dmg
  REQUIRE(armDmg);
  REQUIRE(dealt == Catch::Approx(4.f));
  REQUIRE(v.health == Catch::Approx(11.f));

  // Natural regeneration when hunger == 20 and saturation > 0.
  v.hunger = 20.f;
  v.saturation = 5.f;
  for (int i = 0; i < 20; i++)
    v.tick(0.1f, false, {0.f, 108.f, 0.f}, true, false, false, false, 0.f, false, 0.f);
  REQUIRE(v.health > 11.f);
}

TEST_CASE("MiningSystem speed and harvest tier penalty", "[mining]") {
  const float stoneHand = computeBreakTime(BlockState::STONE, {});
  const float stoneWoodPick = computeBreakTime(BlockState::STONE, ItemStack::make(ItemId::WOOD_PICKAXE));
  const float stoneDiaPick = computeBreakTime(BlockState::STONE, ItemStack::make(ItemId::DIAMOND_PICKAXE));
  REQUIRE(stoneHand > stoneWoodPick * 4.f);
  REQUIRE(stoneDiaPick < stoneWoodPick);
  REQUIRE(computeBreakTime(BlockState::BEDROCK, ItemStack::make(ItemId::DIAMOND_PICKAXE)) < 0.f);
  REQUIRE(computeBreakTime(BlockState::TORCH, {}) == Catch::Approx(0.f));
}

TEST_CASE("DroppedItemSim merging and player pickup", "[drops]") {
  ServerWorld world(1337, 32);
  DroppedItemSim drops;
  drops.spawn(ItemStack::make(ItemId::COBBLESTONE, 5), {0.f, 120.f, 0.f}, {0.f, 0.f, 0.f}, 0.f);
  drops.spawn(ItemStack::make(ItemId::COBBLESTONE, 7), {0.3f, 120.f, 0.f}, {0.f, 0.f, 0.f}, 0.f);
  drops.update(0.05f, world);
  REQUIRE(drops.all().size() == 1);
  REQUIRE(drops.all()[0].stack.count == 12);

  Inventory inv;
  REQUIRE(drops.collectForPlayer(0.05f, drops.all()[0].pos, inv));
  REQUIRE(drops.all().empty());
  REQUIRE(inv.countOf(ItemId::COBBLESTONE) == 12);
}

TEST_CASE("MobSim WildBoar hit and loot drop", "[mobs]") {
  MobSim mobs;
  mobs.spawnAt(MobKind::WildBoar, {0.f, 120.f, 0.f}, 0.f);
  REQUIRE(mobs.count() == 1);
  auto snap = mobs.snapshots();
  REQUIRE(snap.size() == 1);

  std::vector<ItemStack> loot;
  glm::vec3 deathPos{0.f};
  REQUIRE(mobs.hit(snap[0].id, {2.f, 120.f, 0.f}, 10.f, loot, deathPos));
  REQUIRE_FALSE(loot.empty());
  REQUIRE(loot[0].id == ItemId::RAW_MEAT);
}

TEST_CASE("WorldPersistence round-trip save and load", "[persistence]") {
  const std::string dir = "/tmp/voxel_test_save_roundtrip";
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);

  WorldSaveData saved;
  saved.seed = 4242;
  saved.timeOfDay = 14.5f;
  saved.tickCount = 999;
  saved.edits.push_back({{3, 120, -7}, BlockState::CRAFTING_TABLE});
  saved.edits.push_back({{4, 120, -7}, BlockState::CHEST});
  auto &chest = saved.blockEntities.getOrCreate({4, 120, -7}, BlockEntity::Kind::Chest);
  chest.chest.slots[0] = ItemStack::make(ItemId::DIAMOND_PICKAXE, 1);
  chest.chest.slots[0].durability = 1234;
  SavedPlayerRecord p{};
  p.feet = {10.5f, 118.f, -2.5f};
  p.vitals.health = 16.f;
  p.vitals.hunger = 13.f;
  p.inventory.addItem(ItemStack::make(ItemId::IRON_INGOT, 24));
  saved.players["Alice"] = p;

  REQUIRE(saveWorldToDirectory(dir, saved));

  WorldSaveData loaded;
  REQUIRE(loadWorldFromDirectory(dir, loaded));
  REQUIRE(loaded.seed == 4242);
  REQUIRE(loaded.timeOfDay == Catch::Approx(14.5f));
  REQUIRE(loaded.tickCount == 999);
  REQUIRE(loaded.edits.size() == 2);
  const auto *loadedChest = loaded.blockEntities.find({4, 120, -7});
  REQUIRE(loadedChest != nullptr);
  REQUIRE(loadedChest->chest.slots[0].id == ItemId::DIAMOND_PICKAXE);
  REQUIRE(loadedChest->chest.slots[0].durability == 1234);
  REQUIRE(loaded.players.count("Alice") == 1);
  REQUIRE(loaded.players["Alice"].vitals.health == Catch::Approx(16.f));
  REQUIRE(loaded.players["Alice"].inventory.countOf(ItemId::IRON_INGOT) == 24);

  std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Oak Boat crafting, riding physics, breaking, and persistence", "[boat]") {
  // Craft Oak Boat from 5 mixed planks in U-shape.
  std::array<ItemStack, 9> grid{};
  grid[0] = ItemStack::make(ItemId::OAK_PLANKS, 1);
  grid[2] = ItemStack::make(ItemId::BIRCH_PLANKS, 1);
  grid[3] = ItemStack::make(ItemId::SPRUCE_PLANKS, 1);
  grid[4] = ItemStack::make(ItemId::OAK_PLANKS, 1);
  grid[5] = ItemStack::make(ItemId::OAK_PLANKS, 1);
  auto out = RecipeRegistry::instance().matchCrafting(grid.data(), 3, 3);
  REQUIRE(out.has_value());
  REQUIRE(out->id == ItemId::OAK_BOAT);
  REQUIRE(out->count == 1);

  // BoatSim: spawn, mount, row forward, steer, dismount, and break.
  ServerWorld world(1337, 32);
  BoatSim boats;
  const uint32_t bid = boats.spawn({0.f, 120.f, 0.f}, 0.f);
  REQUIRE(boats.count() == 1);
  REQUIRE(boats.mount(bid, 7));
  REQUIRE(boats.boatForRider(7) != nullptr);
  boats.setRiderInput(7, 1.f, 0.5f);
  for (int i = 0; i < 20; i++)
    boats.update(0.05f, world);
  REQUIRE(boats.boatForRider(7)->paddlePhase > 0.f);
  REQUIRE(boats.boatForRider(7)->yaw > 0.f);

  auto exitPos = boats.dismount(7);
  REQUIRE(exitPos.has_value());
  REQUIRE(boats.boatForRider(7) == nullptr);

  glm::vec3 dropPos{0.f};
  uint32_t ejected = 0;
  REQUIRE_FALSE(boats.hit(bid, false, dropPos, ejected)); // 1st survival hit damages
  REQUIRE(boats.hit(bid, false, dropPos, ejected));       // 2nd survival hit breaks
  REQUIRE(boats.count() == 0);
}

TEST_CASE("BlockPhysics: gravity sand/gravel, torch breaking, flowing water/lava, reactions, buckets", "[physics]") {
  ServerWorld world(1337, 32);
  BlockPhysics phys;
  auto stepFor = [&](int ticks) {
    std::vector<std::pair<glm::ivec3, BlockState>> edits;
    std::vector<std::pair<glm::vec3, ItemStack>> drops;
    for (int i = 0; i < ticks; i++)
      phys.tick(0.05f, world, edits, drops);
    return std::make_pair(edits, drops);
  };

  // Clear a test arena high in the sky (y = 30..45, -Y is up so y=42 is floor).
  for (int x = -12; x <= 12; x++)
    for (int z = -12; z <= 12; z++)
      for (int y = 28; y <= 45; y++)
        world.setBlock({x, y, z}, y == 42 ? BlockState::STONE : BlockState::AIR);

  // 1. Sand falls onto solid floor.
  world.setBlock({0, 38, 0}, BlockState::SAND);
  phys.notifyAround(world, {0, 38, 0});
  stepFor(40);
  REQUIRE(world.getBlock(0, 38, 0) == BlockState::AIR);
  REQUIRE(world.getBlock(0, 41, 0) == BlockState::SAND);

  // 2. Gravel falling onto a torch breaks into an item drop.
  world.setBlock({2, 41, 0}, BlockState::TORCH);
  world.setBlock({2, 39, 0}, BlockState::GRAVEL);
  phys.notifyAround(world, {2, 39, 0});
  auto [gEdits, gDrops] = stepFor(30);
  REQUIRE(world.getBlock(2, 39, 0) == BlockState::AIR);
  REQUIRE(world.getBlock(2, 41, 0) == BlockState::TORCH);
  REQUIRE(gDrops.size() == 1);
  REQUIRE(gDrops[0].second.id == ItemId::GRAVEL);

  // 3. Water spreads horizontally up to 7 blocks and dries cleanly when source is removed.
  world.setBlock({-2, 41, 0}, BlockState::WATER);
  phys.notifyAround(world, {-2, 41, 0});
  stepFor(80);
  REQUIRE(world.getBlock(-3, 41, 0) == BlockState::WATER_FLOW_1);
  REQUIRE(world.getBlock(-9, 41, 0) == BlockState::WATER_FLOW_7);
  REQUIRE(world.getBlock(-10, 41, 0) == BlockState::AIR);

  world.setBlock({-2, 41, 0}, BlockState::AIR);
  phys.notifyAround(world, {-2, 41, 0});
  stepFor(120);
  REQUIRE(world.getBlock(-3, 41, 0) == BlockState::AIR);
  REQUIRE(world.getBlock(-9, 41, 0) == BlockState::AIR);

  // 4. Infinite water spring: two adjacent sources around a cell fill it into a WATER source.
  world.setBlock({0, 41, 5}, BlockState::WATER);
  world.setBlock({2, 41, 5}, BlockState::WATER);
  phys.notifyAround(world, {0, 41, 5});
  phys.notifyAround(world, {2, 41, 5});
  stepFor(40);
  REQUIRE(world.getBlock(1, 41, 5) == BlockState::WATER);

  // 5. Water + Lava reactions: source -> OBSIDIAN, flowing lava -> COBBLESTONE, lava onto water -> STONE.
  world.setBlock({6, 41, 0}, BlockState::LAVA);
  world.setBlock({7, 41, 0}, BlockState::WATER);
  phys.notifyAround(world, {6, 41, 0});
  stepFor(20);
  REQUIRE(world.getBlock(6, 41, 0) == BlockState::OBSIDIAN);

  world.setBlock({6, 41, -5}, BlockState::LAVA_FLOW_2);
  world.setBlock({7, 41, -5}, BlockState::WATER);
  phys.notifyAround(world, {6, 41, -5});
  stepFor(20);
  REQUIRE(world.getBlock(6, 41, -5) == BlockState::COBBLESTONE);

  world.setBlock({6, 41, -8}, BlockState::WATER);
  world.setBlock({6, 40, -8}, BlockState::LAVA);
  phys.notifyAround(world, {6, 40, -8});
  stepFor(20);
  REQUIRE(world.getBlock(6, 41, -8) == BlockState::STONE);

  // 6. Bucket crafting + Lava Bucket furnace fuel returns empty Bucket.
  std::array<ItemStack, 9> grid{};
  grid[0] = ItemStack::make(ItemId::IRON_INGOT, 1);
  grid[2] = ItemStack::make(ItemId::IRON_INGOT, 1);
  grid[4] = ItemStack::make(ItemId::IRON_INGOT, 1);
  auto out = RecipeRegistry::instance().matchCrafting(grid.data(), 3, 3);
  REQUIRE(out.has_value());
  REQUIRE(out->id == ItemId::BUCKET);

  FurnaceState f{};
  f.input = ItemStack::make(ItemId::RAW_IRON, 1);
  f.fuel = ItemStack::make(ItemId::LAVA_BUCKET, 1);
  bool litChanged = false;
  f.tick(0.1f, litChanged);
  REQUIRE(f.isLit());
  REQUIRE(f.fuel.id == ItemId::BUCKET);
  REQUIRE(f.fuel.count == 1);
}

TEST_CASE("Oak Door crafting, state helpers, paired breaking, and tight bounds", "[door]") {
  // 6 Planks (2x3) -> 3 Oak Doors.
  std::array<ItemStack, 9> grid{};
  grid[0] = ItemStack::make(ItemId::OAK_PLANKS, 1);
  grid[1] = ItemStack::make(ItemId::OAK_PLANKS, 1);
  grid[3] = ItemStack::make(ItemId::OAK_PLANKS, 1);
  grid[4] = ItemStack::make(ItemId::OAK_PLANKS, 1);
  grid[6] = ItemStack::make(ItemId::OAK_PLANKS, 1);
  grid[7] = ItemStack::make(ItemId::OAK_PLANKS, 1);
  auto out = RecipeRegistry::instance().matchCrafting(grid.data(), 3, 3);
  REQUIRE(out.has_value());
  REQUIRE(out->id == ItemId::OAK_DOOR);
  REQUIRE(out->count == 3);

  // Open/close toggle flips solidity & panel edge cleanly.
  const BlockState closedBot = doorState(false, 0, false);
  const BlockState openBot = doorToggle(closedBot);
  REQUIRE(closedBot == BlockState::DOOR_BOT_N);
  REQUIRE(openBot == BlockState::DOOR_BOT_N_OPEN);
  REQUIRE(blockProperties(closedBot).solid);
  REQUIRE_FALSE(blockProperties(openBot).solid);
  REQUIRE(doorToggle(openBot) == closedBot);
  REQUIRE(doorPanelEdge(closedBot) != doorPanelEdge(openBot));

  glm::vec3 lo{}, hi{};
  blockSelectionBounds(closedBot, lo, hi);
  REQUIRE(hi.z - lo.z == Catch::Approx(3.f / 16.f));

  // Breaking either half removes both halves and drops exactly 1 Oak Door.
  ServerWorld world(1337, 32);
  world.setBlock({4, 42, 4}, BlockState::STONE);
  world.setBlock({4, 41, 4}, BlockState::DOOR_BOT_N);
  world.setBlock({4, 40, 4}, BlockState::DOOR_TOP_N);
  std::vector<BrokenBlock> broken;
  std::vector<std::pair<glm::ivec3, BlockState>> edits;
  REQUIRE(world.breakBlock({4, 40, 4}, &broken, &edits));
  REQUIRE(world.getBlock(4, 40, 4) == BlockState::AIR);
  REQUIRE(world.getBlock(4, 41, 4) == BlockState::AIR);
  REQUIRE(broken.size() == 1);
  uint32_t rng = 7u;
  auto drops = computeBlockDrops(broken[0].state, {}, rng);
  REQUIRE(drops.size() == 1);
  REQUIRE(drops[0].id == ItemId::OAK_DOOR);

  // Breaking the supporting floor block pops both door halves for 1 drop.
  world.setBlock({4, 41, 4}, BlockState::DOOR_BOT_S);
  world.setBlock({4, 40, 4}, BlockState::DOOR_TOP_S);
  broken.clear();
  edits.clear();
  REQUIRE(world.breakBlock({4, 42, 4}, &broken, &edits));
  REQUIRE(world.getBlock(4, 41, 4) == BlockState::AIR);
  REQUIRE(world.getBlock(4, 40, 4) == BlockState::AIR);
  REQUIRE(broken.size() == 2); // stone + 1 door
}

TEST_CASE("Ballefars Garasje: crafting, portal ignition/extinguish, dimension travel, mobs, and v3 save", "[garage]") {
  // 1. Ballefars Lighter (Iron Ingot + Flint) and Garage Wrench crafting.
  {
    std::array<ItemStack, 4> g2{};
    g2[0] = ItemStack::make(ItemId::IRON_INGOT, 1);
    g2[3] = ItemStack::make(ItemId::FLINT, 1);
    auto out = RecipeRegistry::instance().matchCrafting(g2.data(), 2, 2);
    REQUIRE(out.has_value());
    REQUIRE(out->id == ItemId::RED_LIGHTER);
  }
  {
    std::array<ItemStack, 9> g3{};
    g3[0] = ItemStack::make(ItemId::IRON_INGOT, 1);
    g3[2] = ItemStack::make(ItemId::IRON_INGOT, 1);
    g3[4] = ItemStack::make(ItemId::IRON_INGOT, 1);
    g3[7] = ItemStack::make(ItemId::IRON_INGOT, 1);
    auto out = RecipeRegistry::instance().matchCrafting(g3.data(), 3, 3);
    REQUIRE(out.has_value());
    REQUIRE(out->id == ItemId::GARAGE_WRENCH);
  }

  // 2. Cardboard Box drops random Garasjefunn loot.
  {
    uint32_t rng = 123u;
    int droppedCount = 0;
    for (int i = 0; i < 20; i++) {
      auto drops = computeBlockDrops(BlockState::CARDBOARD_BOX, {}, rng);
      if (!drops.empty())
        droppedCount++;
    }
    REQUIRE(droppedCount == 20);
  }

  // 3. Portal frame ignition & extinguishing.
  {
    ServerWorld w(1337, 32, Dimension::Overworld);
    for (int x = -3; x <= 6; x++)
      for (int y = 30; y <= 45; y++)
        for (int z = -2; z <= 2; z++)
          w.setBlock({x, y, z}, BlockState::AIR);
    // Build a 4-wide x 5-tall Deepslate frame at z=0, x=0..3, y=36..40 (2x3 interior).
    for (int x = 0; x <= 3; x++) {
      w.setBlock({x, 36, 0}, BlockState::GREYSTONE);
      w.setBlock({x, 40, 0}, BlockState::GREYSTONE);
    }
    for (int y = 37; y <= 39; y++) {
      w.setBlock({0, y, 0}, BlockState::GREYSTONE);
      w.setBlock({3, y, 0}, BlockState::GREYSTONE);
    }
    std::vector<std::pair<glm::ivec3, BlockState>> edits;
    REQUIRE(tryIgniteGaragePortal(w, {1, 39, 0}, edits));
    REQUIRE(edits.size() == 6);
    REQUIRE(w.getBlock(1, 38, 0) == BlockState::GARAGE_PORTAL);
    REQUIRE(w.getBlock(2, 37, 0) == BlockState::GARAGE_PORTAL);

    // Breaking a frame block extinguishes all 6 portal blocks.
    edits.clear();
    w.setBlock({0, 38, 0}, BlockState::AIR);
    extinguishConnectedPortals(w, {0, 38, 0}, edits);
    REQUIRE(edits.size() == 6);
    REQUIRE(w.getBlock(1, 38, 0) == BlockState::AIR);
  }

  // 4. Garasje-Ballefar retaliates with melee damage + knockback when provoked.
  {
    ServerWorld gw(1337, 32, Dimension::BallefarGarage);
    MobSim mobs;
    const glm::vec3 spawnPos{10.f, static_cast<float>(GARAGE_MAIN_FLOOR_Y) - 0.5f - 1e-3f, 10.f};
    mobs.spawnAt(MobKind::BallefarMechanic, spawnPos, 0.f);
    auto snaps = mobs.snapshots();
    REQUIRE(snaps.size() == 1);

    std::vector<ItemStack> loot;
    glm::vec3 deathPos{0.f};
    REQUIRE(mobs.hit(snaps[0].id, spawnPos + glm::vec3{0.f, 0.f, 1.5f}, 2.f, loot, deathPos, 77u));
    REQUIRE(loot.empty()); // still alive (16 HP -> 14 HP)

    std::vector<MobAttackEvent> attacks;
    std::vector<MobPlayerTarget> targets{{77u, spawnPos + glm::vec3{0.f, 0.f, 1.4f}, false}};
    for (int i = 0; i < 30 && attacks.empty(); i++)
      mobs.update(0.05f, gw, targets, 0.f, &attacks);
    REQUIRE_FALSE(attacks.empty());
    REQUIRE(attacks[0].playerId == 77u);
    REQUIRE(attacks[0].damage >= 4.f);
    REQUIRE(glm::length(attacks[0].knockback) > 1.f);
  }

  // 5. Server/Client dimension switching + automatic return portal + v3 persistence round-trip.
  {
    const std::string dir = "/tmp/voxel_test_garage_dim";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    {
      ServerConfig cfg{};
      cfg.seed = 2026;
      cfg.worldDir = dir;
      GameServer server(cfg);
      GameClient client;
      client.connectLocal(server.attachLocalClient(), "BalleTest");
      for (int i = 0; i < 5; i++) {
        server.tickOnce(0.05f);
        client.poll(0.05f);
      }
      REQUIRE(client.isConnected());
      REQUIRE(client.dimension() == Dimension::Overworld);
      client.takeWorldReset();

      client.sendAdminSwitchDimension(Dimension::BallefarGarage);
      for (int i = 0; i < 5; i++) {
        server.tickOnce(0.05f);
        client.poll(0.05f);
      }
      REQUIRE(client.dimension() == Dimension::BallefarGarage);
      auto reset = client.takeWorldReset();
      REQUIRE(reset.has_value());
      REQUIRE(reset->dimension == Dimension::BallefarGarage);
      auto updates = client.takeBlockUpdates();
      REQUIRE_FALSE(updates.empty()); // return portal built automatically!

      REQUIRE(server.saveWorldNow());
    }

    WorldSaveData loaded;
    REQUIRE(loadWorldFromDirectory(dir, loaded));
    REQUIRE(loaded.players.count("BalleTest") == 1);
    REQUIRE(loaded.players["BalleTest"].dimension == Dimension::BallefarGarage);
    REQUIRE_FALSE(loaded.garage.edits.empty());

    std::filesystem::remove_all(dir, ec);
  }
}
