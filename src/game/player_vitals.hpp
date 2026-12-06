#pragma once

#include "item_types.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <cstdint>
#include <string>

namespace lve {

enum class DamageSource : uint8_t { Generic = 0, Fall = 1, Lava = 2, Drown = 3, Starve = 4, Combat = 5 };

const char *damageCauseText(DamageSource source);

// Classic Minecraft survival vitals:
// - 20 HP (10 hearts), 20 Hunger (10 drumsticks) + Saturation + Exhaustion, 20 Breath (10 bubbles).
// - Sprinting requires hunger > 6.
// - Natural health regeneration when hunger >= 18; starvation down to 1 HP at hunger == 0.
struct PlayerVitals {
  static constexpr float MAX_HEALTH = 20.f;
  static constexpr float MAX_HUNGER = 20.f;
  static constexpr float MAX_BREATH = 20.f;
  static constexpr float SPRINT_MIN_HUNGER = 6.f;

  float health = MAX_HEALTH;
  float hunger = MAX_HUNGER;
  float saturation = 5.f;
  float exhaustion = 0.f;
  float breath = MAX_BREATH;

  float invulnTimer = 0.f;
  float hurtFlashTimer = 0.f;
  float regenTimer = 0.f;
  float starveTimer = 0.f;
  float drownTimer = 0.f;
  float lavaTimer = 0.f;

  // Fall tracking (-Y is up: lowest Y coordinate = highest elevation).
  bool trackingFall = false;
  float highestY = 0.f;

  bool dead = false;
  DamageSource lastDamageSource = DamageSource::Generic;

  bool canSprint(bool creative = false) const { return creative || (!dead && hunger > SPRINT_MIN_HUNGER); }
  bool canEat() const { return !dead && hunger < MAX_HUNGER; }

  void reset();
  void addExhaustion(float amount);
  bool eat(const ItemDef &food);

  // Applies damage (mitigated by armor for physical sources). Returns actual damage dealt (0 if immune).
  // Sets `armorDamaged` to true if armor absorbed part of the hit.
  float applyDamage(float amount, DamageSource source, float armorPoints, bool &armorDamaged);

  struct TickResult {
    float damageDealt = 0.f;
    DamageSource damageSource = DamageSource::Generic;
    bool armorDamaged = false;
    bool diedThisTick = false;
  };

  // Advances vitals by `dt` seconds. `feet` uses -Y up.
  TickResult tick(float dt, bool creative, glm::vec3 feet, bool onGround, bool inWater, bool eyesUnderwater,
                  bool inLava, float horizontalDistMoved, bool sprinting, float armorPoints);
};

} // namespace lve
