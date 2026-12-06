#pragma once

#include "engine/lve_game_object.hpp"
#include "engine/lve_window.hpp"
#include "game/item_types.hpp"
#include "keyboard_movement_controller.hpp"
#include "ui/lve_settings.hpp"
#include "world/lve_raycast.hpp"
#include "world/lve_world.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <ostream>

namespace lve {

// First-person player: mouse look, Survival physics (walk/sprint/jump/swim) and Creative fly.
// Coordinates follow the engine: -Y is up. `feet` is the bottom centre of the hitbox,
// so the box spans y in [feet.y - HEIGHT, feet.y].
class PlayerController {
public:
  enum class Mode { Survival, Creative };

  static constexpr float WIDTH = 0.6f;
  static constexpr float HEIGHT = 1.8f;
  static constexpr float EYE_HEIGHT = 1.62f;

  PlayerController(LveWindow &window, LveWorld &world, const PlayerTuning &tuning)
      : window{window}, world{world}, tuning{tuning} {}

  void setUiInput(bool uiOpen, bool uiWantsKeyboard) {
    uiBlocksMouse = uiOpen;
    uiBlocksKeyboard = uiWantsKeyboard;
  }

  void setSurvivalState(bool canSprintNow, bool frozenNow, const ItemStack &heldItem, bool interactionAllowed = true) {
    sprintAllowed = canSprintNow;
    movementFrozen = frozenNow;
    equippedItem = heldItem;
    allowInteraction = interactionAllowed;
  }

  glm::vec3 getFeet() const { return feet; }
  glm::vec3 getRotation() const { return rotation; }
  glm::vec3 getVelocity() const { return velocity; }
  bool isOnGround() const { return onGround; }
  bool isInWater() const { return bodyInWater(); }
  bool isSprinting() const { return sprinting; }
  float getMiningProgress() const { return mineProgress; }

  const std::optional<BlockHit> &getTarget() const { return target; }

  std::optional<glm::ivec3> takeBreakRequest() {
    auto request = breakRequest;
    breakRequest.reset();
    return request;
  }

  struct RightClickRequest {
    std::optional<BlockHit> target;
    bool shiftHeld = false;
  };
  std::optional<RightClickRequest> takeRightClick() {
    auto req = rightClickRequest;
    rightClickRequest.reset();
    return req;
  }

  bool takeAttack() {
    const bool attack = attackRequest;
    attackRequest = false;
    return attack;
  }

  bool takeModeToggle() {
    const bool t = modeToggleRequest;
    modeToggleRequest = false;
    return t;
  }

  bool takeJumped() {
    const bool j = jumpedThisFrame;
    jumpedThisFrame = false;
    return j;
  }

  bool takeDropRequest(bool &dropAllOut) {
    if (!dropRequest)
      return false;
    dropRequest = false;
    dropAllOut = dropAllFlag;
    return true;
  }

  bool overlapsBlock(glm::ivec3 block) const;
  bool isMouseCaptured() const { return cursorCaptured; }
  glm::vec3 lookDirection() const;

  void setPose(glm::vec3 eye, glm::vec3 rotation);
  void setFeetPose(glm::vec3 newFeet, glm::vec3 newRotation);
  void spawnOnSurface(int32_t x, int32_t z);
  void setRotation(glm::vec3 newRotation) { rotation = newRotation; }
  void translate(glm::vec3 offset) { feet += offset; }
  void applyKnockback(glm::vec3 delta) {
    if (mode == Mode::Survival) {
      velocity += delta;
      if (delta.y < 0.f)
        onGround = false;
    }
  }
  void setMode(Mode newMode);
  Mode getMode() const { return mode; }

  void update(float dt, LveGameObject &viewer);

  void setScriptedInput(glm::vec2 wishVelocity, bool jump) {
    scripted = true;
    scriptedWish = wishVelocity;
    scriptedJump = jump;
  }
  void setScriptedBreak(float interval) { scriptedBreakInterval = interval; }
  void printState(std::ostream &out) const;

private:
  void handleToggles(GLFWwindow *glfwWindow);
  void handleMouseLook(GLFWwindow *glfwWindow);
  void updateSurvival(GLFWwindow *glfwWindow, float dt);
  void step(float h, glm::vec2 wishVelocity, bool jumpHeld);
  bool moveAxis(int axis, float delta);
  bool collides(glm::vec3 feetPosition) const;
  bool bodyInWater() const;
  bool feetInWater() const;
  void updateTargetAndInteraction(GLFWwindow *glfwWindow, float dt);

  LveWindow &window;
  LveWorld &world;
  const PlayerTuning &tuning;
  KeyboardMovementController flyController{};
  bool uiBlocksMouse = false;
  bool uiBlocksKeyboard = false;
  bool sprintAllowed = true;
  bool movementFrozen = false;
  bool allowInteraction = true;
  ItemStack equippedItem{};

  bool keyDown(GLFWwindow *glfwWindow, int key) const {
    return !uiBlocksKeyboard && glfwGetKey(glfwWindow, key) == GLFW_PRESS;
  }
  void captureCursor(GLFWwindow *glfwWindow);
  void releaseCursor(GLFWwindow *glfwWindow);

  Mode mode = Mode::Survival;
  glm::vec3 feet{0.f};
  glm::vec3 velocity{0.f};
  glm::vec3 rotation{0.f};
  bool onGround = false;
  bool sprinting = false;
  bool jumpedThisFrame = false;
  bool blockedHorizontally = false;
  float stepAccumulator = 0.f;

  bool cursorCaptured = false;
  bool wasCapturedBeforeUi = false;
  bool ignoreEscUntilRelease = false;
  double lastCursorX = 0.0;
  double lastCursorY = 0.0;
  bool toggleKeyWasDown = false;
  bool dropKeyWasDown = false;

  std::optional<BlockHit> target;
  std::optional<glm::ivec3> breakRequest;
  std::optional<RightClickRequest> rightClickRequest;
  bool attackRequest = false;
  bool modeToggleRequest = false;
  bool dropRequest = false;
  bool dropAllFlag = false;
  bool leftWasDown = false;
  float rightCooldown = 0.f;
  float breakCooldown = 0.f;
  bool ignoreMouseUntilRelease = false;

  // Timed survival mining state.
  std::optional<glm::ivec3> miningBlock;
  float mineElapsed = 0.f;
  float mineProgress = 0.f;

  float scriptedBreakInterval = 0.f;
  float scriptedBreakTimer = 0.f;

  bool scripted = false;
  glm::vec2 scriptedWish{0.f};
  bool scriptedJump = false;
};

} // namespace lve
