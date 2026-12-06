#pragma once

#include "item_types.hpp"

// std
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace lve {

// A single recipe slot requirement: empty, exact ItemId, or an ItemTag (e.g. AnyPlanks).
struct Ingredient {
  ItemId item = ItemId::NONE;
  ItemTag tag = ItemTag::None;

  static Ingredient empty() { return {}; }
  static Ingredient of(ItemId id) { return Ingredient{id, ItemTag::None}; }
  static Ingredient ofTag(ItemTag t) { return Ingredient{ItemId::NONE, t}; }

  bool isEmpty() const { return item == ItemId::NONE && tag == ItemTag::None; }
  bool matches(ItemId candidate) const {
    if (isEmpty())
      return candidate == ItemId::NONE;
    if (candidate == ItemId::NONE)
      return false;
    if (tag != ItemTag::None)
      return itemMatchesTag(candidate, tag);
    return candidate == item;
  }
};

struct CraftingRecipe {
  std::string name;
  bool shaped = true;
  uint8_t width = 0;  // 1..3 for shaped
  uint8_t height = 0; // 1..3 for shaped
  std::array<Ingredient, 9> pattern{}; // row-major width*height
  std::vector<Ingredient> shapeless{};
  ItemStack output{};
};

struct SmeltRecipe {
  Ingredient input{};
  ItemStack output{};
  float cookSeconds = 8.f;
};

// Minecraft-accurate crafting & smelting registry:
// - Shaped recipes support bounding-box translation anywhere inside 2x2 or 3x3 grids AND horizontal mirroring.
// - Shapeless recipes match order-independently (including wildcard tag ingredients).
// - Smelting & fuel lookup for Furnaces.
class RecipeRegistry {
public:
  static const RecipeRegistry &instance();

  // Evaluates `grid` (row-major `gridWidth * gridHeight`, 2x2 or 3x3) and returns the output stack if matched.
  std::optional<ItemStack> matchCrafting(const ItemStack *grid, int gridWidth, int gridHeight) const;

  // Crafts one output from `grid`, decrementing 1 item from every occupied cell. Returns false if no match.
  bool craftOne(ItemStack *grid, int gridWidth, int gridHeight, ItemStack &out) const;

  // Smelting lookup.
  std::optional<SmeltRecipe> matchSmelt(ItemId input) const;

  // Fuel duration in seconds (0 if not burnable).
  float fuelSeconds(ItemId fuel) const;

  const std::vector<CraftingRecipe> &allCraftingRecipes() const { return craftingRecipes; }
  const std::vector<SmeltRecipe> &allSmeltRecipes() const { return smeltRecipes; }

private:
  RecipeRegistry();
  void registerDefaults();

  void addShaped(const char *name, std::initializer_list<const char *> rows,
                 std::initializer_list<std::pair<char, Ingredient>> key, ItemStack output);
  void addShapeless(const char *name, std::initializer_list<Ingredient> inputs, ItemStack output);
  void addSmelt(Ingredient input, ItemStack output, float cookSeconds = 8.f);

  std::vector<CraftingRecipe> craftingRecipes;
  std::vector<SmeltRecipe> smeltRecipes;
};

} // namespace lve
