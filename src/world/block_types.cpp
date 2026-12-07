// The block property table (see blockProperties() in block_types.hpp).

#include "block_types.hpp"

namespace lve {

const BlockProperties *blockPropertiesTable() {
  using namespace block_props;
  static const std::array<BlockProperties, BLOCK_STATE_COUNT> table = [] {
    std::array<BlockProperties, BLOCK_STATE_COUNT> t{};
    t[AIR] = BlockProperties{};
    t[AIR].name = "Air";
    t[AIR].solid = false;
    t[AIR].breakable = false;
    t[AIR].hardness = -1.f;
    t[AIR].lightOpacity = 0;

    BlockProperties water = cube("Water", tex::WATER, RenderLayer::Translucent);
    water.tint = {0.12f, 0.32f, 0.55f, 1.f};
    water.surfaceDrop = 0.125f;
    water.absorption = 0.3f;
    water.solid = false;
    water.breakable = false;
    water.hardness = -1.f;
    water.lightOpacity = 2;
    t[WATER] = water;

    t[STONE] = mine(cube("Stone", tex::STONE), 2.2f, ToolCategory::Pickaxe, 1);
    t[DIRT] = mine(cube("Dirt", tex::DIRT), 0.65f, ToolCategory::Shovel, 0);
    t[GRASS] = mine(biomeTinted(cube("Grass Block", tex::GRASS_TOP, tex::GRASS_SIDE, tex::DIRT)), 0.75f,
                    ToolCategory::Shovel, 0);
    t[GRASS].biomeTintTopOnly = true;
    t[SAND] = mine(cube("Sand", tex::SAND), 0.6f, ToolCategory::Shovel, 0);
    t[ICE] = mine(with(cube("Ice", tex::ICE, RenderLayer::Translucent), {0.9f, 0.95f, 1.f, 0.5f}), 0.7f,
                  ToolCategory::Pickaxe, 0);
    t[GLASS] = mine(cube("Glass", tex::GLASS, RenderLayer::Cutout), 0.4f, ToolCategory::None, 0);
    t[GLASS].lightOpacity = 0;

    t[PLANKS] = mine(cube("Oak Planks", tex::PLANKS), 1.8f, ToolCategory::Axe, 0);

    BlockProperties torch = cube("Torch", tex::LAVA, tex::LOG_SIDE, tex::LOG_TOP, RenderLayer::Cutout);
    torch.shape = BlockShape::Torch;
    torch.solid = false;
    torch.hardness = 0.05f;
    torch.lightOpacity = 0;
    torch.emissive = true;
    torch.lightEmission = {15, 11, 6};
    torch.emission = {1.4f, 1.0f, 0.6f};
    t[TORCH] = torch;

    // Linear tints (sRGB-ish saturated colours), alpha = pane opacity.
    auto stained = [](const char *name, glm::vec3 colour) {
      BlockProperties p = mine(with(cube(name, tex::GLASS, RenderLayer::Translucent), glm::vec4{colour, 0.55f}), 0.4f);
      p.stained = true;
      p.lightOpacity = 0;
      return p;
    };
    t[STAINED_GLASS_RED] = stained("Red Stained Glass", {0.85f, 0.04f, 0.03f});
    t[STAINED_GLASS_YELLOW] = stained("Yellow Stained Glass", {0.9f, 0.7f, 0.02f});
    t[STAINED_GLASS_GREEN] = stained("Green Stained Glass", {0.08f, 0.7f, 0.06f});
    t[STAINED_GLASS_BLUE] = stained("Blue Stained Glass", {0.04f, 0.15f, 0.9f});
    t[STAINED_GLASS_PURPLE] = stained("Purple Stained Glass", {0.5f, 0.05f, 0.8f});

    BlockProperties entity{}; // layer None: never meshed or collided with
    entity.name = "Entity";
    entity.shape = BlockShape::Entity;
    entity.solid = false;
    entity.breakable = false;
    entity.hardness = -1.f;
    entity.lightOpacity = 0;
    t[ENTITY] = entity;

    t[LEAVES] = mine(biomeTinted(cube("Oak Leaves", tex::LEAVES, RenderLayer::Cutout)), 0.3f, ToolCategory::Hoe, 0);
    t[LOG] = mine(cube("Oak Log", tex::LOG_TOP, tex::LOG_SIDE, tex::LOG_TOP), 2.0f, ToolCategory::Axe, 0);
    t[BIRCH_LOG] = mine(cube("Birch Log", tex::BIRCH_TOP, tex::BIRCH_SIDE, tex::BIRCH_TOP), 2.0f, ToolCategory::Axe, 0);
    t[AUTUMN_LEAVES] = mine(cube("Autumn Leaves", tex::AUTUMN_LEAVES, RenderLayer::Cutout), 0.3f, ToolCategory::Hoe, 0);
    t[SNOWY_GRASS] = mine(cube("Snowy Grass", tex::SNOW, tex::SNOW_DIRT_SIDE, tex::DIRT), 0.75f, ToolCategory::Shovel, 0);
    t[SNOW] = mine(cube("Snow Block", tex::SNOW), 0.5f, ToolCategory::Shovel, 0);
    t[SNOWY_STONE] = mine(cube("Snowy Stone", tex::SNOW, tex::SNOW_STONE_SIDE, tex::STONE), 2.2f, ToolCategory::Pickaxe, 1);
    t[GRAVEL] = mine(cube("Gravel", tex::GRAVEL), 0.75f, ToolCategory::Shovel, 0);
    t[RED_SAND] = mine(cube("Red Sand", tex::RED_SAND, tex::RED_SAND_SIDE, tex::RED_ROCK), 0.65f, ToolCategory::Shovel, 0);
    t[RED_ROCK] = mine(cube("Red Rock", tex::RED_ROCK), 2.4f, ToolCategory::Pickaxe, 1);
    t[GREYSTONE] = mine(cube("Deepslate", tex::GREYSTONE), 3.0f, ToolCategory::Pickaxe, 1);
    t[CACTUS] = mine(cube("Cactus", tex::CACTUS_TOP, tex::CACTUS_SIDE, tex::CACTUS_TOP), 0.5f, ToolCategory::None, 0);
    t[MUSHROOM_CAP_RED] = mine(cube("Red Mushroom Cap", tex::MUSHROOM_CAP_RED), 0.5f, ToolCategory::Axe, 0);
    t[MUSHROOM_CAP_TAN] = mine(cube("Brown Mushroom Cap", tex::MUSHROOM_CAP_TAN), 0.5f, ToolCategory::Axe, 0);
    t[MUSHROOM_STEM] = mine(cube("Mushroom Stem", tex::BIRCH_TOP, tex::BIRCH_SIDE, tex::BIRCH_TOP), 0.5f, ToolCategory::Axe, 0);

    BlockProperties lava = cube("Lava", tex::LAVA);
    lava.solid = false;
    lava.breakable = false;
    lava.hardness = -1.f;
    lava.surfaceDrop = 0.125f;
    lava.emissive = true;
    lava.lightOpacity = 0;
    lava.lightEmission = {15, 9, 3};
    lava.emission = {1.2f, 1.0f, 0.8f};
    t[LAVA] = lava;

    t[COAL_ORE] = mine(cube("Coal Ore", tex::COAL_ORE), 3.0f, ToolCategory::Pickaxe, 1);
    t[IRON_ORE] = mine(cube("Iron Ore", tex::IRON_ORE), 3.6f, ToolCategory::Pickaxe, 2);
    t[GOLD_ORE] = mine(cube("Gold Ore", tex::GOLD_ORE), 4.0f, ToolCategory::Pickaxe, 3);
    t[DIAMOND_ORE] = mine(cube("Diamond Ore", tex::DIAMOND_ORE), 4.8f, ToolCategory::Pickaxe, 3);
    t[EMERALD_ORE] = mine(cube("Emerald Ore", tex::EMERALD_ORE), 4.8f, ToolCategory::Pickaxe, 3);
    t[RUBY_ORE] = mine(cube("Ruby Ore", tex::RUBY_ORE), 4.8f, ToolCategory::Pickaxe, 3);

    t[TALL_GRASS] = plant("Tall Grass", tex::TUFT_B, true);
    t[SHORT_GRASS] = plant("Short Grass", tex::TUFT_A, true);
    t[FERN] = plant("Fern", tex::TUFT_C, true);
    t[DRY_GRASS] = plant("Dry Grass", tex::DRY_GRASS);
    t[DEAD_BUSH] = plant("Dead Bush", tex::DEAD_BUSH);
    t[FLOWER_RED] = plant("Red Poppy", tex::FLOWER_RED);
    t[FLOWER_YELLOW] = plant("Dandelion", tex::FLOWER_YELLOW);
    t[FLOWER_BLUE] = plant("Cornflower", tex::FLOWER_BLUE);
    t[FLOWER_WHITE] = plant("Oxeye Daisy", tex::FLOWER_WHITE);
    t[LAVENDER] = plant("Lavender", tex::LAVENDER);
    t[MUSHROOM_RED] = plant("Red Mushroom", tex::MUSHROOM_RED);
    t[MUSHROOM_BROWN] = plant("Brown Mushroom", tex::MUSHROOM_BROWN);
    t[PEBBLES] = plant("Pebbles", tex::PEBBLES);
    t[MOSSY_PEBBLES] = plant("Mossy Pebbles", tex::MOSSY_PEBBLES);
    t[WHEAT] = plant("Wild Wheat", tex::WHEAT);

    BlockProperties crystal = mine(with(cube("Glow Crystal", tex::ICE), {0.5f, 0.16f, 1.f, 1.f}), 1.5f, ToolCategory::Pickaxe, 1);
    crystal.emissive = true;
    crystal.lightEmission = {10, 5, 14};
    crystal.emission = {0.5f, 0.5f, 0.5f};
    t[GLOW_CRYSTAL] = crystal;

    BlockProperties glowMushroom = with(plant("Glow Mushroom", tex::MUSHROOM_BROWN), {0.08f, 0.85f, 1.f, 1.f});
    glowMushroom.emissive = true;
    glowMushroom.lightEmission = {3, 11, 12};
    glowMushroom.emission = {0.8f, 0.8f, 0.8f};
    t[GLOW_MUSHROOM] = glowMushroom;

    // --- Survival expansion blocks ---
    BlockProperties bedrock = cube("Bedrock", tex::BEDROCK);
    bedrock.breakable = false;
    bedrock.hardness = -1.f;
    t[BEDROCK] = bedrock;

    t[COBBLESTONE] = mine(cube("Cobblestone", tex::COBBLESTONE), 2.4f, ToolCategory::Pickaxe, 1);
    t[MOSSY_COBBLESTONE] = mine(cube("Mossy Cobblestone", tex::MOSSY_COBBLESTONE), 2.4f, ToolCategory::Pickaxe, 1);
    t[STONE_BRICKS] = mine(cube("Stone Bricks", tex::STONE_BRICKS), 2.4f, ToolCategory::Pickaxe, 1);
    t[SANDSTONE] = mine(cube("Sandstone", tex::SANDSTONE_TOP, tex::SANDSTONE_SIDE, tex::SANDSTONE_TOP), 1.6f,
                        ToolCategory::Pickaxe, 1);
    t[CLAY] = mine(cube("Clay", tex::CLAY), 0.75f, ToolCategory::Shovel, 0);
    t[BRICKS] = mine(cube("Bricks", tex::BRICKS), 2.6f, ToolCategory::Pickaxe, 1);
    t[OBSIDIAN] = mine(cube("Obsidian", tex::OBSIDIAN), 14.0f, ToolCategory::Pickaxe, 4);
    t[COPPER_ORE] = mine(cube("Copper Ore", tex::COPPER_ORE), 3.2f, ToolCategory::Pickaxe, 2);

    t[SPRUCE_LOG] = mine(cube("Spruce Log", tex::SPRUCE_LOG_TOP, tex::SPRUCE_LOG_SIDE, tex::SPRUCE_LOG_TOP), 2.0f,
                         ToolCategory::Axe, 0);
    t[SPRUCE_LEAVES] = mine(cube("Spruce Leaves", tex::SPRUCE_LEAVES, RenderLayer::Cutout), 0.3f, ToolCategory::Hoe, 0);
    t[BIRCH_PLANKS] = mine(cube("Birch Planks", tex::BIRCH_PLANKS), 1.8f, ToolCategory::Axe, 0);
    t[SPRUCE_PLANKS] = mine(cube("Spruce Planks", tex::SPRUCE_PLANKS), 1.8f, ToolCategory::Axe, 0);

    BlockProperties craftingTable = mine(
        withFront(cube("Crafting Table", tex::CRAFTING_TABLE_TOP, tex::CRAFTING_TABLE_SIDE, tex::PLANKS),
                  tex::CRAFTING_TABLE_FRONT),
        2.0f, ToolCategory::Axe, 0);
    craftingTable.interactable = true;
    t[CRAFTING_TABLE] = craftingTable;

    BlockProperties furnace = mine(
        withFront(cube("Furnace", tex::FURNACE_TOP, tex::FURNACE_SIDE, tex::FURNACE_TOP), tex::FURNACE_FRONT),
        3.0f, ToolCategory::Pickaxe, 1);
    furnace.interactable = true;
    t[FURNACE] = furnace;

    BlockProperties furnaceLit = mine(
        withFront(cube("Lit Furnace", tex::FURNACE_TOP, tex::FURNACE_SIDE, tex::FURNACE_TOP), tex::FURNACE_FRONT_LIT),
        3.0f, ToolCategory::Pickaxe, 1);
    furnaceLit.interactable = true;
    furnaceLit.emissive = true;
    furnaceLit.lightEmission = {15, 9, 4};
    furnaceLit.emission = {0.9f, 0.55f, 0.25f};
    t[FURNACE_LIT] = furnaceLit;

    BlockProperties chest =
        mine(withFront(cube("Chest", tex::CHEST_TOP, tex::CHEST_SIDE, tex::CHEST_TOP), tex::CHEST_FRONT), 2.2f,
             ToolCategory::Axe, 0);
    chest.interactable = true;
    t[CHEST] = chest;

    t[COAL_BLOCK] = mine(cube("Coal Block", tex::COAL_BLOCK), 3.6f, ToolCategory::Pickaxe, 1);
    t[COPPER_BLOCK] = mine(cube("Copper Block", tex::COPPER_BLOCK), 3.8f, ToolCategory::Pickaxe, 2);
    t[IRON_BLOCK] = mine(cube("Iron Block", tex::IRON_BLOCK), 4.2f, ToolCategory::Pickaxe, 2);
    t[GOLD_BLOCK] = mine(cube("Gold Block", tex::GOLD_BLOCK), 4.0f, ToolCategory::Pickaxe, 3);
    t[DIAMOND_BLOCK] = mine(cube("Diamond Block", tex::DIAMOND_BLOCK), 5.0f, ToolCategory::Pickaxe, 3);

    t[HAY_BALE] = mine(cube("Hay Bale", tex::HAY_BALE_TOP, tex::HAY_BALE_SIDE, tex::HAY_BALE_TOP), 0.7f,
                       ToolCategory::Hoe, 0);
    t[WOOL_WHITE] = mine(cube("White Wool", tex::WOOL_WHITE), 0.8f, ToolCategory::None, 0);

    BlockProperties campfire =
        mine(cube("Campfire", tex::CAMPFIRE_TOP, tex::LOG_SIDE, tex::LOG_TOP), 1.5f, ToolCategory::Axe, 0);
    campfire.emissive = true;
    campfire.lightEmission = {15, 10, 4};
    campfire.emission = {1.3f, 0.8f, 0.35f};
    t[CAMPFIRE] = campfire;

    t[TORCH_WALL_PX] = torch;
    t[TORCH_WALL_NX] = torch;
    t[TORCH_WALL_PZ] = torch;
    t[TORCH_WALL_NZ] = torch;

    // Flowing water levels (progressively lower surfaceDrop as stream spreads outward).
    static constexpr float WATER_DROPS[7] = {0.22f, 0.34f, 0.46f, 0.58f, 0.70f, 0.80f, 0.88f};
    for (int i = 0; i < 7; i++) {
      BlockProperties wf = water;
      wf.name = "Flowing Water";
      wf.surfaceDrop = WATER_DROPS[i];
      t[static_cast<size_t>(WATER_FLOW_1) + i] = wf;
    }
    {
      BlockProperties wfall = water;
      wfall.name = "Falling Water";
      wfall.surfaceDrop = 0.f;
      t[WATER_FALL] = wfall;
    }

    // Flowing lava levels (spreads 3 blocks horizontally in overworld).
    static constexpr float LAVA_DROPS[3] = {0.30f, 0.52f, 0.74f};
    for (int i = 0; i < 3; i++) {
      BlockProperties lf = lava;
      lf.name = "Flowing Lava";
      lf.surfaceDrop = LAVA_DROPS[i];
      t[static_cast<size_t>(LAVA_FLOW_1) + i] = lf;
    }
    {
      BlockProperties lfall = lava;
      lfall.name = "Falling Lava";
      lfall.surfaceDrop = 0.f;
      t[LAVA_FALL] = lfall;
    }

    // Openable 2-block-tall Oak Doors (closed = solid, open = pass-through; all interactable).
    auto makeDoor = [](bool top, bool open) {
      BlockProperties d = mine(cube("Oak Door", tex::PLANKS, top ? tex::DOOR_OAK_TOP : tex::DOOR_OAK_BOTTOM,
                                    tex::PLANKS, RenderLayer::Cutout),
                               2.0f, ToolCategory::Axe, 0);
      d.shape = BlockShape::Door;
      d.interactable = true;
      d.solid = !open;
      d.lightOpacity = open ? 0 : 1;
      return d;
    };
    const BlockProperties doorBotClosed = makeDoor(false, false);
    const BlockProperties doorBotOpen = makeDoor(false, true);
    const BlockProperties doorTopClosed = makeDoor(true, false);
    const BlockProperties doorTopOpen = makeDoor(true, true);
    for (int f = 0; f < 4; f++) {
      t[static_cast<size_t>(DOOR_BOT_N) + f] = doorBotClosed;
      t[static_cast<size_t>(DOOR_BOT_N_OPEN) + f] = doorBotOpen;
      t[static_cast<size_t>(DOOR_TOP_N) + f] = doorTopClosed;
      t[static_cast<size_t>(DOOR_TOP_N_OPEN) + f] = doorTopOpen;
    }

    // --- Ballefars Garasje dimension blocks ---
    t[GARAGE_CONCRETE] = mine(cube("Garage Concrete", tex::GARAGE_CONCRETE), 2.8f, ToolCategory::Pickaxe, 1);
    t[GARAGE_FLOOR] = mine(cube("Garage Floor", tex::GARAGE_FLOOR), 2.6f, ToolCategory::Pickaxe, 1);
    t[CORRUGATED_METAL] = mine(cube("Corrugated Metal", tex::CORRUGATED_METAL), 3.0f, ToolCategory::Pickaxe, 1);
    t[CARDBOARD_BOX] = mine(cube("Cardboard Box", tex::CARDBOARD_BOX_TOP, tex::CARDBOARD_BOX_SIDE, tex::CARDBOARD_BOX_TOP),
                            0.55f, ToolCategory::Axe, 0);

    BlockProperties fluor = mine(cube("Fluorescent Light", tex::FLUORESCENT_LIGHT), 0.7f, ToolCategory::Pickaxe, 0);
    fluor.emissive = true;
    fluor.lightEmission = {13, 15, 13};
    fluor.emission = {1.15f, 1.38f, 1.18f};
    t[FLUORESCENT_LIGHT] = fluor;

    t[WASHING_MACHINE] = mine(
        withFront(cube("Washing Machine", tex::WASHING_MACHINE_SIDE, tex::WASHING_MACHINE_SIDE, tex::WASHING_MACHINE_SIDE),
                  tex::WASHING_MACHINE_FRONT),
        3.2f, ToolCategory::Pickaxe, 2);
    t[OIL_DRUM] = mine(cube("Oil Drum", tex::OIL_DRUM_TOP, tex::OIL_DRUM_SIDE, tex::OIL_DRUM_TOP), 2.6f,
                       ToolCategory::Pickaxe, 1);

    BlockProperties portal = cube("Garage Portal", tex::GARAGE_PORTAL, RenderLayer::Translucent);
    portal.tint = {1.0f, 0.74f, 0.36f, 0.78f};
    portal.solid = false;
    portal.breakable = true;
    portal.hardness = 0.25f;
    portal.lightOpacity = 0;
    portal.emissive = true;
    portal.lightEmission = {15, 8, 2};
    portal.emission = {1.55f, 0.62f, 0.12f};
    t[GARAGE_PORTAL] = portal;

    // Fire from lightning strikes: crossed animated flames, emits light, burns out on its own.
    BlockProperties fire = plant("Fire", tex::FIRE_0);
    fire.top = fire.side = fire.bottom = {tex::FIRE_0, 4, 90};
    fire.breakable = true;
    fire.hardness = 0.f;
    fire.emissive = true;
    fire.lightEmission = {15, 10, 4};
    fire.emission = {2.2f, 1.2f, 0.45f};
    t[FIRE] = fire;
    // --- Settlements: streets, buildings, interiors ---
    t[ASPHALT] = mine(cube("Asphalt", tex::ASPHALT), 1.8f, ToolCategory::Pickaxe, 1);
    t[ROAD_LINE_WHITE_Z] = mine(cube("Road Marking", tex::ROAD_LINE_WHITE, tex::ASPHALT, tex::ASPHALT), 1.8f, ToolCategory::Pickaxe, 1);
    t[ROAD_LINE_WHITE_X] = mine(cube("Road Marking", tex::ROAD_LINE_WHITE_X, tex::ASPHALT, tex::ASPHALT), 1.8f, ToolCategory::Pickaxe, 1);
    t[ROAD_LINE_YELLOW_Z] = mine(cube("Road Marking", tex::ROAD_LINE_YELLOW, tex::ASPHALT, tex::ASPHALT), 1.8f, ToolCategory::Pickaxe, 1);
    t[ROAD_LINE_YELLOW_X] = mine(cube("Road Marking", tex::ROAD_LINE_YELLOW_X, tex::ASPHALT, tex::ASPHALT), 1.8f, ToolCategory::Pickaxe, 1);
    t[CROSSWALK_Z] = mine(cube("Crosswalk", tex::CROSSWALK, tex::ASPHALT, tex::ASPHALT), 1.8f, ToolCategory::Pickaxe, 1);
    t[CROSSWALK_X] = mine(cube("Crosswalk", tex::CROSSWALK_X, tex::ASPHALT, tex::ASPHALT), 1.8f, ToolCategory::Pickaxe, 1);
    t[SIDEWALK] = mine(cube("Sidewalk", tex::SIDEWALK, tex::CONCRETE, tex::CONCRETE), 1.8f, ToolCategory::Pickaxe, 1);
    t[CONCRETE] = mine(cube("Concrete", tex::CONCRETE), 1.8f, ToolCategory::Pickaxe, 1);
    t[CONCRETE_RED] = mine(with(cube("Red Concrete", tex::CONCRETE), {0.62f, 0.16f, 0.12f, 1.f}), 1.8f, ToolCategory::Pickaxe, 1);
    t[CONCRETE_BLUE] = mine(with(cube("Blue Concrete", tex::CONCRETE), {0.14f, 0.26f, 0.58f, 1.f}), 1.8f, ToolCategory::Pickaxe, 1);
    t[CONCRETE_YELLOW] = mine(with(cube("Yellow Concrete", tex::CONCRETE), {0.86f, 0.66f, 0.16f, 1.f}), 1.8f, ToolCategory::Pickaxe, 1);
    t[CONCRETE_GREEN] = mine(with(cube("Green Concrete", tex::CONCRETE), {0.22f, 0.46f, 0.20f, 1.f}), 1.8f, ToolCategory::Pickaxe, 1);
    t[CONCRETE_BLACK] = mine(with(cube("Black Concrete", tex::CONCRETE), {0.12f, 0.12f, 0.13f, 1.f}), 1.8f, ToolCategory::Pickaxe, 1);
    t[CONCRETE_PANEL] = mine(cube("Concrete Panel", tex::CONCRETE_PANEL), 1.8f, ToolCategory::Pickaxe, 1);
    t[OFFICE_WINDOW] = mine(cube("Office Window", tex::OFFICE_WINDOW), 0.6f);
    t[ROOF_TILES_RED] = mine(cube("Red Roof Tiles", tex::ROOF_TILES_RED), 1.5f, ToolCategory::Pickaxe, 0);
    t[ROOF_TILES_GREY] = mine(cube("Grey Roof Tiles", tex::ROOF_TILES_GREY), 1.5f, ToolCategory::Pickaxe, 0);
    t[PLASTER] = mine(cube("Plaster", tex::PLASTER), 1.2f, ToolCategory::Pickaxe, 0);
    t[TILE_FLOOR] = mine(cube("Tile Floor", tex::TILE_FLOOR), 1.5f, ToolCategory::Pickaxe, 0);
    t[PARQUET] = mine(cube("Parquet", tex::PARQUET), 1.5f, ToolCategory::Axe, 0);
    t[METRO_TILE] = mine(cube("Metro Tiles", tex::METRO_TILE), 1.5f, ToolCategory::Pickaxe, 0);
    t[STEEL] = mine(cube("Steel", tex::STEEL), 4.f, ToolCategory::Pickaxe, 2);
    t[MARBLE] = mine(cube("Marble", tex::MARBLE), 2.5f, ToolCategory::Pickaxe, 1);
    t[BRONZE] = mine(cube("Bronze", tex::BRONZE), 4.f, ToolCategory::Pickaxe, 2);
    t[BOOKSHELF] = mine(cube("Bookshelf", tex::PLANKS, tex::BOOKSHELF, tex::PLANKS), 1.5f, ToolCategory::Axe, 0);
    BlockProperties lampGlow = mine(cube("Lamp", tex::LAMP_GLOW), 0.6f);
    lampGlow.emissive = true;
    lampGlow.lightEmission = {14, 13, 10};
    lampGlow.emission = {2.2f, 1.95f, 1.45f};
    t[LAMP_GLOW] = lampGlow;

    // Furniture & fixtures: Boxes shape (furniture_defs.hpp), see-through for light and culling.
    for (int k = 0; k < FURNITURE_COUNT; k++) {
      const furniture_detail::Kind &kind = furniture_detail::kinds()[static_cast<size_t>(k)];
      const uint32_t tile = kind.boxes.empty() ? tex::PLANKS : kind.boxes.front().tile;
      BlockProperties f = mine(cube(kind.name, tile), kind.hardness, ToolCategory::Axe, 0);
      f.shape = BlockShape::Boxes;
      f.solid = kind.solid;
      f.lightOpacity = kind.blocksLight ? 15 : 0;
      if (kind.lightEmission != glm::u8vec3{0}) {
        f.emissive = true;
        f.lightEmission = kind.lightEmission;
        f.emission = kind.emission;
      }
      for (int facing = 0; facing < 4; facing++)
        t[furnitureState(static_cast<Furniture>(k), facing)] = f;
    }

    return t;
  }();
  return table.data();
}

} // namespace lve
