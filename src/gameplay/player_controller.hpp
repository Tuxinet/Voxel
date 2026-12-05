#pragma once

#include "keyboard_movement_controller.hpp"
#include "engine/lve_game_object.hpp"
#include "world/lve_raycast.hpp"
#include "engine/lve_window.hpp"
#include "ui/lve_settings.hpp"
#include "world/lve_world.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <ostream>

namespace lve {

// First-person player: mouse look, and two movement modes.
//   Survival (default): walk/sprint/jump with gravity, an AABB hitbox colliding with the
//                       voxel world, and simple swimming.
//   Creative:           the original free flight (fast, no collision).
// Controls: WASD move, mouse/arrow keys look, Space jump/swim up, Left Ctrl sprint,
// E/Q fly up/down (creative), C toggle creative, left click capture mouse, Esc release it.
//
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

  // The debug UI owns input while open: no mouse capture/look (cursor released), and no
  // keyboard movement/toggles while it's typing into a widget.
  void setUiInput(bool uiOpen, bool uiWantsKeyboard) {
    uiBlocksMouse = uiOpen;
    uiBlocksKeyboard = uiWantsKeyboard;
  }

  glm::vec3 getFeet() const { return feet; }
  glm::vec3 getVelocity() const { return velocity; }
  bool isOnGround() const { return onGround; }
  bool isInWater() const { return bodyInWater(); }

  // The block under the crosshair (updated every frame), if any is within reach.
  const std::optional<BlockHit> &getTarget() const { return target; }
  // A block the player asked to break this frame (left click while the mouse is captured;
  // holding repeats). Cleared by reading it.
  std::optional<glm::ivec3> takeBreakRequest() {
    auto request = breakRequest;
    breakRequest.reset();
    return request;
  }
  // A position the player asked to place a block at this frame (right click on a block face;
  // holding repeats): the cell in front of the targeted face. Cleared by reading it.
  std::optional<glm::ivec3> takePlaceRequest() {
    auto request = placeRequest;
    placeRequest.reset();
    return request;
  }
  // True once per left-button press while playing (attacks mobs). Cleared by reading it.
  bool takeAttack() {
    const bool attack = attackRequest;
    attackRequest = false;
    return attack;
  }
  // True if the hitbox overlaps the unit cube of `block`.
  bool overlapsBlock(glm::ivec3 block) const;
  bool isMouseCaptured() const { return cursorCaptured; }
  glm::vec3 lookDirection() const;

  // Places the player so its eyes are at `eye`, looking along `rotation` (pitch, yaw, roll).
  void setPose(glm::vec3 eye, glm::vec3 rotation);
  // Places the player standing on the topmost solid block (or water) of column (x, z).
  void spawnOnSurface(int32_t x, int32_t z);
  void setRotation(glm::vec3 newRotation) { rotation = newRotation; }
  void translate(glm::vec3 offset) { feet += offset; } // no collision (dev aid for autofly)
  void setMode(Mode newMode);
  Mode getMode() const { return mode; }

  // Reads input, simulates `dt` seconds and writes the eye pose into `viewer`.
  void update(float dt, LveGameObject &viewer);

  // Dev aid: replaces WASD/Space in survival with a fixed world-space wish velocity
  // (blocks/s, x/z) and jump state, to test physics without a keyboard.
  void setScriptedInput(glm::vec2 wishVelocity, bool jump) {
    scripted = true;
    scriptedWish = wishVelocity;
    scriptedJump = jump;
  }
  // Dev aid: break the targeted block every `interval` seconds, as if holding the button.
  void setScriptedBreak(float interval) { scriptedBreakInterval = interval; }
  void printState(std::ostream &out) const;

private:
  void handleToggles(GLFWwindow *glfwWindow);
  void handleMouseLook(GLFWwindow *glfwWindow);
  void updateSurvival(GLFWwindow *glfwWindow, float dt);
  void step(float h, glm::vec2 wishVelocity, bool jumpHeld);
  // Moves along one axis; on collision snaps against the blocking face. Returns true if blocked.
  bool moveAxis(int axis, float delta);
  bool collides(glm::vec3 feetPosition) const;
  bool bodyInWater() const;
  bool feetInWater() const;

  LveWindow &window;
  LveWorld &world;
  const PlayerTuning &tuning;
  KeyboardMovementController flyController{};
  bool uiBlocksMouse = false;
  bool uiBlocksKeyboard = false;

  bool keyDown(GLFWwindow *glfwWindow, int key) const {
    return !uiBlocksKeyboard && glfwGetKey(glfwWindow, key) == GLFW_PRESS;
  }
  void releaseCursor(GLFWwindow *glfwWindow);

  Mode mode = Mode::Survival;
  glm::vec3 feet{0.f};
  glm::vec3 velocity{0.f};
  glm::vec3 rotation{0.f};
  bool onGround = false;
  bool blockedHorizontally = false;
  float stepAccumulator = 0.f;

  bool cursorCaptured = false;
  double lastCursorX = 0.0;
  double lastCursorY = 0.0;
  bool toggleKeyWasDown = false;

  void updateTargetAndBreaking(GLFWwindow *glfwWindow, float dt);

  std::optional<BlockHit> target;
  std::optional<glm::ivec3> breakRequest;
  std::optional<glm::ivec3> placeRequest;
  bool attackRequest = false;
  bool leftWasDown = false;
  float placeCooldown = 0.f;
  float breakCooldown = 0.f;
  bool ignoreMouseUntilRelease = false; // the click that captured the mouse doesn't break

  float scriptedBreakInterval = 0.f;
  float scriptedBreakTimer = 0.f;

  bool scripted = false;
  glm::vec2 scriptedWish{0.f};
  bool scriptedJump = false;
};

} // namespace lve
