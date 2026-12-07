// Furniture definitions and their rotated boxes (see furniture_defs.hpp).

#include "block_types.hpp"

#include <algorithm>

namespace lve {
namespace furniture_detail {
const std::array<Kind, FURNITURE_COUNT> &kinds() {
  static const std::array<Kind, FURNITURE_COUNT> table = [] {
    std::array<Kind, FURNITURE_COUNT> k{};
    using F = Furniture;
    auto at = [&k](F f) -> Kind & { return k[static_cast<size_t>(f)]; };
    const glm::vec3 wood{1.f}, white{1.f}, steelTint{1.f};
    const glm::vec3 darkFabric{0.30f, 0.32f, 0.36f}, red{0.62f, 0.10f, 0.09f}, blue{0.12f, 0.24f, 0.55f};
    // Legs at the four corners of [a, b] (sixteenths) up to height h.
    auto legs = [](std::vector<Box16> &v, float a, float b, float h, uint32_t tile, glm::vec3 tint = glm::vec3{1.f},
                   BlockState material = BlockState::AIR) {
      for (float x : {a, b - 2.f})
        for (float z : {a, b - 2.f})
          v.push_back({x, 0.f, z, x + 2.f, h, z + 2.f, tile, tint, material});
    };

    at(F::RAIL) = {"Rail", {{0, 0, 0, 16, 1, 16, tex::RAIL, wood, BlockState::AIR, tex::RAIL_X}}, false};
    at(F::CARPET) = {"Carpet", {{0, 0, 0, 16, 1, 16, tex::FABRIC, red}}, false};

    // Bed: the foot at the front, the head block behind it (+Z of the foot).
    const glm::vec3 blanket{0.16f, 0.30f, 0.62f};
    at(F::BED_FOOT) = {"Bed",
                       {{0, 0, 0, 16, 4, 16, tex::DARK_WOOD},
                        {1, 4, 0, 15, 8, 16, tex::FABRIC, white},
                        {0.5f, 8, 0, 15.5f, 9, 16, tex::FABRIC, blanket},
                        {0, 0, 0, 16, 9, 1.5f, tex::DARK_WOOD}}};
    at(F::BED_HEAD) = {"Bed",
                       {{0, 0, 0, 16, 4, 16, tex::DARK_WOOD},
                        {1, 4, 0, 15, 8, 14, tex::FABRIC, white},
                        {0.5f, 8, 0, 15.5f, 9, 7, tex::FABRIC, blanket},
                        {2, 8, 8, 14, 10.5f, 13, tex::FABRIC, white},
                        {0, 0, 14, 16, 15, 16, tex::DARK_WOOD}}};
    {
      Kind table{"Table", {{0, 13, 0, 16, 15, 16, tex::PLANKS}}};
      legs(table.boxes, 1, 15, 13, tex::PLANKS);
      at(F::TABLE) = table;
    }
    {
      Kind chair{"Chair", {{2, 7, 2, 14, 9, 14, tex::PLANKS}, {2, 9, 12, 14, 16, 14, tex::PLANKS}}};
      legs(chair.boxes, 2, 14, 7, tex::PLANKS);
      at(F::CHAIR) = chair;
    }
    {
      const glm::vec3 sofa{0.42f, 0.36f, 0.30f};
      at(F::SOFA) = {"Sofa",
                     {{0, 2, 0, 16, 8, 16, tex::FABRIC, sofa},
                      {0, 8, 11, 16, 15, 16, tex::FABRIC, sofa},
                      {0, 0, 1, 2, 2, 3, tex::DARK_WOOD},
                      {14, 0, 1, 16, 2, 3, tex::DARK_WOOD},
                      {0, 0, 13, 2, 2, 15, tex::DARK_WOOD},
                      {14, 0, 13, 16, 2, 15, tex::DARK_WOOD}}};
    }
    at(F::DESK) = {"Desk",
                   {{0, 13, 0, 16, 15, 16, tex::DARK_WOOD},
                    {0, 0, 1, 2, 13, 15, tex::DARK_WOOD},
                    {14, 0, 1, 16, 13, 15, tex::DARK_WOOD},
                    {2, 6, 14, 14, 13, 15, tex::DARK_WOOD}}};
    at(F::OFFICE_CHAIR) = {"Office Chair",
                           {{7, 1, 7, 9, 6, 9, tex::STEEL, steelTint, BlockState::STEEL},
                            {3, 0, 7, 13, 1, 9, tex::STEEL, steelTint, BlockState::STEEL},
                            {7, 0, 3, 9, 1, 13, tex::STEEL, steelTint, BlockState::STEEL},
                            {3, 6, 3, 13, 8, 13, tex::FABRIC, darkFabric},
                            {3, 8, 11, 13, 16, 13, tex::FABRIC, darkFabric}}};
    at(F::COMPUTER) = {"Computer",
                       {{7, 0, 9, 9, 3, 11, tex::STEEL, steelTint, BlockState::STEEL},
                        {5, 0, 8, 11, 0.5f, 12, tex::STEEL, steelTint, BlockState::STEEL},
                        {2, 3, 8, 14, 11, 9, tex::SCREEN},
                        {2, 3, 9, 14, 11, 10, tex::STEEL, steelTint, BlockState::STEEL},
                        {3, 0, 2, 13, 0.75f, 5, tex::STEEL, glm::vec3{0.35f}, BlockState::STEEL}}};
    at(F::TV) = {"Television",
                 {{6, 0, 11, 10, 3, 14, tex::STEEL, glm::vec3{0.3f}, BlockState::STEEL},
                  {0, 3, 12, 16, 13, 13, tex::SCREEN},
                  {0, 3, 13, 16, 13, 14, tex::STEEL, glm::vec3{0.25f}, BlockState::STEEL}}};
    at(F::WARDROBE) = {"Wardrobe",
                       {{1, 0, 1, 15, 16, 16, tex::DARK_WOOD}, {7.75f, 2, 0.5f, 8.25f, 14, 1, tex::STEEL}}};
    at(F::KITCHEN_COUNTER) = {"Kitchen Counter",
                              {{0, 0, 1, 16, 14, 16, tex::APPLIANCE, glm::vec3{0.95f, 0.93f, 0.88f}},
                               {0, 14, 0, 16, 16, 16, tex::MARBLE}}};
    at(F::STOVE) = {"Stove",
                    {{0, 0, 1, 16, 14, 16, tex::APPLIANCE}, {0, 14, 1, 16, 15, 16, tex::STOVE_TOP},
                     {2, 3, 0.5f, 14, 11, 1, tex::SCREEN, glm::vec3{0.25f}}}};
    at(F::FRIDGE) = {"Fridge", {{1, 0, 1, 15, 16, 16, tex::APPLIANCE}, {12, 4, 0.5f, 13, 14, 1, tex::STEEL}}};
    at(F::SINK) = {"Sink",
                   {{0, 0, 1, 16, 12, 16, tex::APPLIANCE, glm::vec3{0.95f, 0.93f, 0.88f}},
                    {0, 12, 0, 16, 14, 16, tex::MARBLE},
                    {0, 14, 0, 16, 16, 3, tex::MARBLE},
                    {0, 14, 13, 16, 16, 16, tex::MARBLE},
                    {0, 14, 3, 3, 16, 13, tex::MARBLE},
                    {13, 14, 3, 16, 16, 13, tex::MARBLE},
                    {7.5f, 14, 13, 8.5f, 16, 14.5f, tex::STEEL}}};
    at(F::TOILET) = {"Toilet",
                     {{4, 0, 2, 12, 7, 12, tex::APPLIANCE},
                      {3, 7, 11, 13, 14, 15, tex::APPLIANCE},
                      {4, 7, 2, 12, 8, 11, tex::APPLIANCE, glm::vec3{0.92f}}}};
    at(F::BATHTUB) = {"Bathtub",
                      {{0, 0, 0, 16, 2, 16, tex::APPLIANCE},
                       {0, 2, 0, 16, 9, 2, tex::APPLIANCE},
                       {0, 2, 14, 16, 9, 16, tex::APPLIANCE},
                       {0, 2, 2, 2, 9, 14, tex::APPLIANCE},
                       {14, 2, 2, 16, 9, 14, tex::APPLIANCE}}};
    at(F::SHOP_COUNTER) = {"Shop Counter",
                           {{0, 0, 4, 16, 14, 16, tex::DARK_WOOD}, {0, 14, 2, 16, 16, 16, tex::PLANKS}}};
    at(F::GOODS_SHELF) = {"Goods Shelf",
                          {{0, 0, 8, 16, 16, 16, tex::GOODS_SHELF}, {0, 0, 6, 16, 1, 8, tex::STEEL}}};
    at(F::CASH_REGISTER) = {"Cash Register",
                            {{3, 0, 4, 13, 5, 14, tex::STEEL, glm::vec3{0.4f}, BlockState::STEEL},
                             {4, 5, 9, 12, 10, 11, tex::SCREEN}}};
    at(F::CAFE_TABLE) = {"Cafe Table",
                         {{3, 12, 3, 13, 13, 13, tex::MARBLE},
                          {7, 0.5f, 7, 9, 12, 9, tex::STEEL, steelTint, BlockState::STEEL},
                          {5, 0, 5, 11, 0.5f, 11, tex::STEEL, steelTint, BlockState::STEEL}}};
    auto seat = [](const char *name, glm::vec3 fabric, float backTop) {
      Kind seatKind{name,
                    {{2, 5, 2, 14, 8, 14, tex::FABRIC, fabric},
                     {2, 8, 12, 14, backTop, 15, tex::FABRIC, fabric},
                     {0, 0, 3, 2, 10, 14, tex::STEEL, glm::vec3{0.5f}, BlockState::STEEL},
                     {14, 0, 3, 16, 10, 14, tex::STEEL, glm::vec3{0.5f}, BlockState::STEEL}}};
      return seatKind;
    };
    at(F::CINEMA_SEAT) = seat("Cinema Seat", red, 16);
    at(F::TRAIN_SEAT) = seat("Train Seat", blue, 16);
    at(F::PLANE_SEAT) = seat("Plane Seat", glm::vec3{0.34f, 0.38f, 0.46f}, 16);
    at(F::TICKET_GATE) = {"Ticket Gate",
                          {{0, 0, 0, 3, 14, 16, tex::STEEL, steelTint, BlockState::STEEL},
                           {13, 0, 0, 16, 14, 16, tex::STEEL, steelTint, BlockState::STEEL},
                           {3, 8, 7, 13, 10, 9, tex::FABRIC, glm::vec3{0.8f, 0.1f, 0.1f}}},
                          false};
    {
      Kind bench{"Bench", {{0, 6, 3, 16, 8, 13, tex::PLANKS}, {0, 8, 12, 16, 14, 14, tex::PLANKS}}};
      for (float x : {1.f, 13.f})
        bench.boxes.push_back({x, 0, 4, x + 2, 6, 12, tex::STEEL, glm::vec3{0.35f}, BlockState::STEEL});
      at(F::BENCH) = bench;
    }
    at(F::LAMP_POST) = {"Lamp Post", {{7, 0, 7, 9, 16, 9, tex::STEEL, glm::vec3{0.35f}, BlockState::STEEL}}, false};
    // The lamp head glows (the block's own, emissive material); the arm uses steel's.
    at(F::STREET_LAMP) = {"Street Lamp",
                          {{7, 0, 7, 9, 10, 9, tex::STEEL, glm::vec3{0.35f}, BlockState::STEEL},
                           {3, 10, 3, 13, 13, 13, tex::STEEL, glm::vec3{0.30f}, BlockState::STEEL},
                           {4, 9, 4, 12, 10, 12, tex::LAMP_GLOW}},
                          false, {13, 12, 9}, {2.4f, 2.1f, 1.5f}};
    at(F::PLANTER) = {"Planter",
                      {{2, 0, 2, 14, 7, 14, tex::PLANKS},
                       {3, 7, 3, 13, 13, 13, tex::FABRIC, glm::vec3{0.16f, 0.42f, 0.14f}}}};

    // Stairs (low step at the front, -Z) and slabs: sloped roofs, stairways.
    auto stair = [](const char *name, uint32_t tile) {
      return Kind{name, {{0, 0, 0, 16, 8, 16, tile}, {0, 8, 8, 16, 16, 16, tile}}, true, {0, 0, 0}, {0.f, 0.f, 0.f}, 1.5f, true};
    };
    auto slab = [](const char *name, uint32_t tile) {
      return Kind{name, {{0, 0, 0, 16, 8, 16, tile}}, true, {0, 0, 0}, {0.f, 0.f, 0.f}, 1.5f, true};
    };
    at(F::ROOF_STAIR_RED) = stair("Red Roof Stairs", tex::ROOF_TILES_RED);
    at(F::ROOF_STAIR_GREY) = stair("Grey Roof Stairs", tex::ROOF_TILES_GREY);
    at(F::WOOD_STAIR) = stair("Wooden Stairs", tex::PLANKS);
    at(F::STONE_STAIR) = stair("Stone Stairs", tex::STONE_BRICKS);
    at(F::ROOF_SLAB_RED) = slab("Red Roof Slab", tex::ROOF_TILES_RED);
    at(F::ROOF_SLAB_GREY) = slab("Grey Roof Slab", tex::ROOF_TILES_GREY);
    at(F::WOOD_SLAB) = slab("Wooden Slab", tex::PLANKS);
    at(F::STONE_SLAB) = slab("Stone Slab", tex::STONE_BRICKS);
    at(F::SNOW_STAIR) = stair("Snowy Roof Stairs", tex::SNOW);

    // Fence: a post with two rails along x (along z when turned east/west).
    at(F::FENCE) = {"Fence",
                    {{6, 0, 6, 10, 16, 10, tex::PLANKS}, {0, 6, 7, 16, 8, 9, tex::PLANKS}, {0, 12, 7, 16, 14, 9, tex::PLANKS}}};
    // Window box: hangs on the outside of a wall (wall at the back, +Z) under a window.
    at(F::WINDOW_BOX) = {"Window Box",
                         {{1, 0, 10, 15, 4, 16, tex::DARK_WOOD},
                          {2, 4, 11, 6, 7, 15, tex::FABRIC, glm::vec3{0.75f, 0.08f, 0.10f}},
                          {6, 4, 11, 10, 7, 15, tex::FABRIC, glm::vec3{0.85f, 0.70f, 0.10f}},
                          {10, 4, 11, 14, 7, 15, tex::FABRIC, glm::vec3{0.62f, 0.25f, 0.70f}}},
                         false};
    // Awnings over shop fronts: slope down and out from the wall (back) to the front edge.
    auto awning = [](const char *name, glm::vec3 colour) {
      return Kind{name,
                  {{0, 10, 0, 16, 11, 6, tex::FABRIC, colour},
                   {0, 11, 5, 16, 12, 11, tex::FABRIC, colour},
                   {0, 12, 10, 16, 13, 16, tex::FABRIC, colour},
                   {0, 8, 0, 16, 10, 1, tex::FABRIC, colour * 0.8f}},
                  false};
    };
    at(F::AWNING_RED) = awning("Red Awning", {0.62f, 0.08f, 0.07f});
    at(F::AWNING_GREEN) = awning("Green Awning", {0.08f, 0.38f, 0.14f});
    at(F::AWNING_BLUE) = awning("Blue Awning", {0.08f, 0.20f, 0.55f});
    // Traffic light: pole and a signal head facing the front, green lit (lamp material).
    at(F::TRAFFIC_LIGHT) = {"Traffic Light",
                            {{7, 0, 7, 9, 16, 9, tex::STEEL, glm::vec3{0.3f}, BlockState::STEEL},
                             {5, 8, 3, 11, 16, 7, tex::STEEL, glm::vec3{0.12f}, BlockState::STEEL},
                             {6, 13.5f, 2.5f, 10, 15.5f, 3, tex::FABRIC, glm::vec3{0.25f, 0.03f, 0.03f}},
                             {6, 11.f, 2.5f, 10, 13.f, 3, tex::FABRIC, glm::vec3{0.25f, 0.17f, 0.02f}},
                             {6, 8.5f, 2.5f, 10, 10.5f, 3, tex::LAMP_GLOW, glm::vec3{0.15f, 1.f, 0.35f}, BlockState::LAMP_GLOW}},
                            false};
    // Bus shelter: roof, glass back wall, one side wall and a bench.
    at(F::BUS_SHELTER) = {"Bus Shelter",
                          {{0, 15, 0, 16, 16, 16, tex::STEEL, glm::vec3{0.45f}, BlockState::STEEL},
                           {0, 1, 14, 16, 15, 15, tex::OFFICE_WINDOW},
                           {0, 1, 1, 1, 15, 14, tex::OFFICE_WINDOW},
                           {0, 0, 0, 1, 16, 1, tex::STEEL, glm::vec3{0.4f}, BlockState::STEEL},
                           {15, 0, 14, 16, 15, 16, tex::STEEL, glm::vec3{0.4f}, BlockState::STEEL},
                           {1, 5, 10, 15, 7, 14, tex::PLANKS}},
                          false};
    at(F::TRASH_BIN) = {"Trash Bin",
                        {{4, 0, 4, 12, 11, 12, tex::STEEL, glm::vec3{0.20f, 0.32f, 0.22f}, BlockState::STEEL},
                         {3.5f, 11, 3.5f, 12.5f, 12, 12.5f, tex::STEEL, glm::vec3{0.15f}, BlockState::STEEL}}};
    at(F::HYDRANT) = {"Fire Hydrant",
                      {{5, 0, 5, 11, 10, 11, tex::CONCRETE, glm::vec3{0.75f, 0.08f, 0.06f}},
                       {6, 10, 6, 10, 12, 10, tex::CONCRETE, glm::vec3{0.75f, 0.08f, 0.06f}},
                       {3, 5, 7, 13, 7, 9, tex::CONCRETE, glm::vec3{0.62f, 0.06f, 0.05f}}}};
    at(F::HVAC) = {"Air Conditioner",
                   {{1, 0, 1, 15, 10, 15, tex::STEEL, glm::vec3{0.85f}, BlockState::STEEL},
                    {3, 10, 3, 13, 10.5f, 13, tex::STEEL, glm::vec3{0.2f}, BlockState::STEEL}}};
    // Railing along the back edge of the cell (balconies, bridges, platforms).
    at(F::RAILING) = {"Railing",
                      {{0, 0, 14.5f, 1.5f, 11, 16, tex::STEEL, glm::vec3{0.5f}, BlockState::STEEL},
                       {14.5f, 0, 14.5f, 16, 11, 16, tex::STEEL, glm::vec3{0.5f}, BlockState::STEEL},
                       {0, 10, 14.75f, 16, 11.5f, 15.75f, tex::STEEL, glm::vec3{0.5f}, BlockState::STEEL},
                       {0, 5, 15, 16, 6, 15.5f, tex::STEEL, glm::vec3{0.5f}, BlockState::STEEL}}};
    // Trollgeir's cave: gnawed bones (a skull, long bones, ribs) and a fur rug.
    {
      const glm::vec3 bone{0.78f, 0.72f, 0.58f}, boneDark{0.52f, 0.46f, 0.34f};
      at(F::BONE_PILE) = {"Bone Pile",
                          {{2, 0, 3, 12, 1.5f, 5, tex::FABRIC, bone},        // long bone
                           {1, 0, 2.5f, 3, 2.5f, 5.5f, tex::FABRIC, bone},    // its knobbly ends
                           {11, 0, 2.5f, 13, 2.5f, 5.5f, tex::FABRIC, bone},
                           {9, 0, 7, 11, 1.5f, 15, tex::FABRIC, boneDark},    // second bone, across
                           {4, 0, 9, 9, 4, 14, tex::FABRIC, bone},            // skull
                           {5, 1, 8.5f, 6.5f, 2.5f, 9, tex::FABRIC, glm::vec3{0.05f}}, // eye sockets
                           {6.5f, 1, 8.5f, 8, 2.5f, 9, tex::FABRIC, glm::vec3{0.05f}},
                           {13, 0, 9, 14, 3, 10, tex::FABRIC, bone},          // ribs
                           {13, 0, 11, 14, 3, 12, tex::FABRIC, bone},
                           {13, 0, 13, 14, 3, 14, tex::FABRIC, bone}},
                          false};
      const glm::vec3 fur{0.30f, 0.19f, 0.10f}, furDark{0.15f, 0.09f, 0.05f};
      at(F::PELT) = {"Pelt",
                     {{1, 0, 1, 15, 1, 15, tex::FABRIC, fur},
                      {3, 1, 4, 7, 1.5f, 9, tex::FABRIC, furDark},
                      {9, 1, 8, 13, 1.5f, 12, tex::FABRIC, furDark},
                      {0, 0, 6, 1, 0.75f, 10, tex::FABRIC, fur},
                      {15, 0, 6, 16, 0.75f, 10, tex::FABRIC, fur}},
                     false};
    }
    return k;
  }();
  return table;
}
} // namespace furniture_detail

const std::vector<ShapeBox> &blockBoxes(BlockState state) {
  static const std::vector<std::vector<ShapeBox>> all = [] {
    std::vector<std::vector<ShapeBox>> out(static_cast<size_t>(FURNITURE_COUNT) * 4);
    for (int k = 0; k < FURNITURE_COUNT; k++) {
      for (int facing = 0; facing < 4; facing++) {
        const BlockState state = furnitureState(static_cast<Furniture>(k), facing);
        auto &boxes = out[static_cast<size_t>(k) * 4 + facing];
        for (const furniture_detail::Box16 &b : furniture_detail::kinds()[static_cast<size_t>(k)].boxes) {
          if (b.x0 >= b.x1 || b.y0 >= b.y1 || b.z0 >= b.z1)
            continue; // flat boxes make degenerate triangles (NaN normals in ray tracing)
          // North frame: x right, z towards the back (+Z); front faces -Z.
          auto rotate = [facing](float x, float z) -> glm::vec2 {
            switch (facing) {
            case 1:
              return {-x, -z}; // front +Z
            case 2:
              return {z, -x}; // front -X
            case 3:
              return {-z, x}; // front +X
            default:
              return {x, z};
            }
          };
          const glm::vec2 a = rotate(b.x0 / 16.f - 0.5f, b.z0 / 16.f - 0.5f);
          const glm::vec2 c = rotate(b.x1 / 16.f - 0.5f, b.z1 / 16.f - 0.5f);
          ShapeBox box;
          box.lo = {std::min(a.x, c.x), 0.5f - b.y1 / 16.f, std::min(a.y, c.y)};
          box.hi = {std::max(a.x, c.x), 0.5f - b.y0 / 16.f, std::max(a.y, c.y)};
          box.tile = (facing >= 2 && b.tileAlongX != UINT32_MAX) ? b.tileAlongX : b.tile;
          box.tint = b.tint;
          box.material = b.material == BlockState::AIR ? state : b.material;
          boxes.push_back(box);
        }
      }
    }
    return out;
  }();
  static const std::vector<ShapeBox> none;
  return isFurniture(state) ? all[static_cast<size_t>(state) - static_cast<size_t>(FURNITURE_FIRST)] : none;
}

} // namespace lve
