#include "player_vitals.hpp"

// std
#include <algorithm>
#include <cmath>

namespace lve {

const char *damageCauseText(DamageSource source) {
  switch (source) {
  case DamageSource::Fall:
    return "fell from a high place";
  case DamageSource::Lava:
    return "tried to swim in lava";
  case DamageSource::Drown:
    return "drowned";
  case DamageSource::Starve:
    return "starved to death";
  case DamageSource::Combat:
    return "was slain";
  default:
    return "died";
  }
}

void PlayerVitals::reset() {
  health = MAX_HEALTH;
  hunger = MAX_HUNGER;
  saturation = 5.f;
  exhaustion = 0.f;
  breath = MAX_BREATH;
  invulnTimer = 0.f;
  hurtFlashTimer = 0.f;
  regenTimer = 0.f;
  starveTimer = 0.f;
  drownTimer = 0.f;
  lavaTimer = 0.f;
  trackingFall = false;
  highestY = 0.f;
  dead = false;
  lastDamageSource = DamageSource::Generic;
}

void PlayerVitals::addExhaustion(float amount) {
  if (dead || amount <= 0.f)
    return;
  exhaustion = std::min(exhaustion + amount, 40.f);
  while (exhaustion >= 4.f) {
    exhaustion -= 4.f;
    if (saturation > 0.f)
      saturation = std::max(0.f, saturation - 1.f);
    else if (hunger > 0.f)
      hunger = std::max(0.f, hunger - 1.f);
  }
}

bool PlayerVitals::eat(const ItemDef &food) {
  if (dead || food.category != ItemCategory::Food || food.hungerRestore <= 0.f)
    return false;
  if (hunger >= MAX_HUNGER && food.id != ItemId::GOLDEN_APPLE)
    return false;
  hunger = std::min(MAX_HUNGER, hunger + food.hungerRestore);
  saturation = std::min(hunger, saturation + food.saturationRestore);
  if (food.id == ItemId::GOLDEN_APPLE)
    health = std::min(MAX_HEALTH, health + 6.f);
  return true;
}

float PlayerVitals::applyDamage(float amount, DamageSource source, float armorPoints, bool &armorDamaged) {
  armorDamaged = false;
  if (dead || amount <= 0.f)
    return 0.f;
  if (invulnTimer > 0.f && source != DamageSource::Fall)
    return 0.f;

  float finalDmg = amount;
  const bool armorApplies =
      (source == DamageSource::Combat || source == DamageSource::Lava || source == DamageSource::Generic);
  if (armorApplies && armorPoints > 0.f) {
    const float reduction = std::clamp(armorPoints, 0.f, 20.f) * 0.04f; // up to 80%
    finalDmg *= (1.f - reduction);
    armorDamaged = true;
  }

  health = std::max(0.f, health - finalDmg);
  invulnTimer = 0.5f;
  hurtFlashTimer = 0.35f;
  lastDamageSource = source;
  if (health <= 0.f)
    dead = true;
  return finalDmg;
}

PlayerVitals::TickResult PlayerVitals::tick(float dt, bool creative, glm::vec3 feet, bool onGround, bool inWater,
                                            bool eyesUnderwater, bool inLava, float horizontalDistMoved, bool sprinting,
                                            float armorPoints) {
  TickResult res{};
  invulnTimer = std::max(0.f, invulnTimer - dt);
  hurtFlashTimer = std::max(0.f, hurtFlashTimer - dt);

  if (creative || dead) {
    trackingFall = false;
    breath = MAX_BREATH;
    return res;
  }

  auto hurt = [&](float dmg, DamageSource src) {
    bool arm = false;
    const float dealt = applyDamage(dmg, src, armorPoints, arm);
    if (dealt > 0.f) {
      res.damageDealt += dealt;
      res.damageSource = src;
      res.armorDamaged |= arm;
      if (dead)
        res.diedThisTick = true;
    }
  };

  // Movement exhaustion (Minecraft rates).
  if (horizontalDistMoved > 0.f) {
    if (inWater)
      addExhaustion(0.015f * horizontalDistMoved);
    else if (sprinting && onGround)
      addExhaustion(0.10f * horizontalDistMoved);
  }

  // Fall damage (-Y is up, so smaller y = higher elevation).
  if (inWater) {
    trackingFall = false;
  } else if (!onGround) {
    if (!trackingFall) {
      trackingFall = true;
      highestY = feet.y;
    } else {
      highestY = std::min(highestY, feet.y);
    }
  } else if (trackingFall) {
    const float fallDist = feet.y - highestY;
    trackingFall = false;
    if (fallDist > 3.5f) {
      const float dmg = std::floor(fallDist - 3.f);
      if (dmg >= 1.f)
        hurt(dmg, DamageSource::Fall);
    }
  }

  // Lava hazard.
  if (inLava) {
    lavaTimer += dt;
    if (lavaTimer >= 0.5f) {
      lavaTimer -= 0.5f;
      hurt(4.f, DamageSource::Lava);
    }
  } else {
    lavaTimer = 0.f;
  }

  // Underwater breath / drowning.
  if (eyesUnderwater) {
    breath = std::max(0.f, breath - dt * (MAX_BREATH / 15.f)); // 15 seconds of air
    if (breath <= 0.f) {
      drownTimer += dt;
      if (drownTimer >= 1.f) {
        drownTimer -= 1.f;
        hurt(2.f, DamageSource::Drown);
      }
    }
  } else {
    breath = std::min(MAX_BREATH, breath + dt * 8.f);
    drownTimer = 0.f;
  }

  // Natural health regeneration (hunger >= 18).
  if (!dead && health < MAX_HEALTH && hunger >= 18.f) {
    const bool fastRegen = (hunger >= MAX_HUNGER && saturation > 0.f);
    const float interval = fastRegen ? 0.8f : 3.5f;
    regenTimer += dt;
    if (regenTimer >= interval) {
      regenTimer -= interval;
      health = std::min(MAX_HEALTH, health + 1.f);
      addExhaustion(fastRegen ? 3.f : 4.f);
    }
  } else {
    regenTimer = 0.f;
  }

  // Starvation when hunger == 0 (leaves player at 1 HP in normal survival, like Minecraft Normal).
  if (!dead && hunger <= 0.f && health > 1.f) {
    starveTimer += dt;
    if (starveTimer >= 4.f) {
      starveTimer -= 4.f;
      hurt(1.f, DamageSource::Starve);
    }
  } else {
    starveTimer = 0.f;
  }

  return res;
}

} // namespace lve
