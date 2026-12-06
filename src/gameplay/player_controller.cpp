#include "player_controller.hpp"

#include "game/mining_system.hpp"
#include "world/lve_block.hpp"

// libs
#include <glm/gtc/constants.hpp>

// std
#include <algorithm>
#include <cmath>
#include <iostream>

namespace lve {

namespace {
constexpr float TERMINAL_VELOCITY = 78.f;
constexpr float WATER_GRAVITY = 4.f;
constexpr float WATER_DRAG = 2.5f;
constexpr float SWIM_UP_SPEED = 3.5f;
constexpr float GROUND_ACCEL = 25.f;
constexpr float AIR_ACCEL = 5.f;
constexpr float PHYSICS_STEP = 1.f / 240.f;
constexpr float MAX_FRAME_TIME = 0.1f;
constexpr float SKIN = 1e-3f;
constexpr float BREAK_REPEAT = 0.25f;
constexpr float CREATIVE_EXTRA_REACH = 0.5f;

int blockIndex(float coordinate) { return static_cast<int>(std::floor(coordinate + 0.5f)); }
bool isSolid(BlockState state) { return blockProperties(state).solid; }
} // namespace

void PlayerController::setPose(glm::vec3 eye, glm::vec3 newRotation) {
  feet = eye + glm::vec3{0.f, EYE_HEIGHT, 0.f};
  rotation = newRotation;
  velocity = glm::vec3{0.f};
}

void PlayerController::setFeetPose(glm::vec3 newFeet, glm::vec3 newRotation) {
  feet = newFeet;
  rotation = newRotation;
  velocity = glm::vec3{0.f};
}

void PlayerController::spawnOnSurface(int32_t x, int32_t z) {
  for (int32_t y = 0; y < CHUNK_SIZE_Y; y++) {
    const BlockState b = world.getBlock(x, y, z);
    if (b != BlockState::AIR && !isPlant(b)) {
      feet = glm::vec3{static_cast<float>(x), y - 0.5f - SKIN, static_cast<float>(z)};
      velocity = glm::vec3{0.f};
      return;
    }
  }
}

void PlayerController::setMode(Mode newMode) {
  if (mode == newMode)
    return;
  mode = newMode;
  velocity = glm::vec3{0.f};
  sprinting = false;
  mineElapsed = 0.f;
  mineProgress = 0.f;
  miningBlock.reset();
  std::cout << (mode == Mode::Creative ? "Creative mode (fly, no collision)" : "Survival mode") << std::endl;
}

void PlayerController::update(float dt, LveGameObject &viewer) {
  GLFWwindow *glfwWindow = window.getGLFWwindow();
  handleToggles(glfwWindow);
  handleMouseLook(glfwWindow);

  if (movementFrozen) {
    sprinting = false;
    if (allowInteraction) {
      updateTargetAndInteraction(glfwWindow, dt);
    } else {
      mineElapsed = 0.f;
      mineProgress = 0.f;
      miningBlock.reset();
    }
    viewer.transform.translation = feet - glm::vec3{0.f, EYE_HEIGHT, 0.f};
    viewer.transform.rotation = rotation;
    return;
  }

  if (mode == Mode::Creative) {
    sprinting = false;
    viewer.transform.translation = feet - glm::vec3{0.f, EYE_HEIGHT, 0.f};
    viewer.transform.rotation = rotation;
    flyController.moveSpeed = tuning.flySpeed;
    if (!uiBlocksKeyboard)
      flyController.moveInPlaneXZ(glfwWindow, dt, viewer);
    rotation = viewer.transform.rotation;
    feet = viewer.transform.translation + glm::vec3{0.f, EYE_HEIGHT, 0.f};
    updateTargetAndInteraction(glfwWindow, dt);
    return;
  }

  // Arrow-key look (same as creative).
  glm::vec2 look{0.f};
  if (keyDown(glfwWindow, GLFW_KEY_RIGHT))
    look.y += 1.f;
  if (keyDown(glfwWindow, GLFW_KEY_LEFT))
    look.y -= 1.f;
  if (keyDown(glfwWindow, GLFW_KEY_UP))
    look.x += 1.f;
  if (keyDown(glfwWindow, GLFW_KEY_DOWN))
    look.x -= 1.f;
  rotation.x += look.x * flyController.lookSpeed * dt;
  rotation.y += look.y * flyController.lookSpeed * dt;
  rotation.x = glm::clamp(rotation.x, -1.5f, 1.5f);
  rotation.y = glm::mod(rotation.y, glm::two_pi<float>());

  updateSurvival(glfwWindow, dt);
  updateTargetAndInteraction(glfwWindow, dt);

  viewer.transform.translation = feet - glm::vec3{0.f, EYE_HEIGHT, 0.f};
  viewer.transform.rotation = rotation;
}

glm::vec3 PlayerController::lookDirection() const {
  const float c1 = std::cos(rotation.y), s1 = std::sin(rotation.y);
  const float c2 = std::cos(rotation.x), s2 = std::sin(rotation.x);
  return {c2 * s1, -s2, c1 * c2};
}

void PlayerController::updateTargetAndInteraction(GLFWwindow *glfwWindow, float dt) {
  const float reach = tuning.reach + (mode == Mode::Creative ? CREATIVE_EXTRA_REACH : 0.f);
  const glm::vec3 eye = feet - glm::vec3{0.f, EYE_HEIGHT, 0.f};
  // Breakable or interactable blocks can be targeted; air and fluids are looked through.
  target = raycastBlocks(world, eye, lookDirection(), reach, [](BlockState state) {
    const auto &bp = blockProperties(state);
    return bp.breakable || bp.interactable;
  });

  if (scriptedBreakInterval > 0.f && (scriptedBreakTimer += dt) >= scriptedBreakInterval) {
    scriptedBreakTimer = 0.f;
    if (target)
      breakRequest = target->block;
  }

  // Right-click (interact with workstation / eat food / place block).
  rightCooldown = std::max(rightCooldown - dt, 0.f);
  const bool rightDown = glfwGetMouseButton(glfwWindow, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS;
  if (!rightDown || !cursorCaptured || uiBlocksMouse) {
    rightCooldown = 0.f;
  } else if (rightCooldown <= 0.f) {
    const bool shiftHeld = glfwGetKey(glfwWindow, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
                           glfwGetKey(glfwWindow, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;
    rightClickRequest = RightClickRequest{target, shiftHeld};
    rightCooldown = BREAK_REPEAT;
  }

  // Left-click (attack mob edge, creative instant break, or timed survival mining).
  breakCooldown = std::max(breakCooldown - dt, 0.f);
  const bool buttonDown = glfwGetMouseButton(glfwWindow, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
  if (ignoreMouseUntilRelease) {
    ignoreMouseUntilRelease = buttonDown;
    leftWasDown = buttonDown;
    mineElapsed = 0.f;
    mineProgress = 0.f;
    miningBlock.reset();
    return;
  }
  if (buttonDown && !leftWasDown && cursorCaptured && !uiBlocksMouse)
    attackRequest = true;
  leftWasDown = buttonDown;

  if (!cursorCaptured || uiBlocksMouse || !buttonDown || !target) {
    breakCooldown = 0.f;
    mineElapsed = 0.f;
    mineProgress = 0.f;
    miningBlock.reset();
    return;
  }

  if (mode == Mode::Creative) {
    mineProgress = 0.f;
    if (breakCooldown <= 0.f) {
      breakRequest = target->block;
      breakCooldown = BREAK_REPEAT;
    }
    return;
  }

  // Survival timed mining.
  if (breakCooldown > 0.f) {
    mineProgress = 0.f;
    return;
  }
  const BlockState block = world.getBlock(target->block.x, target->block.y, target->block.z);
  const float breakTime = computeBreakTime(block, equippedItem);
  if (breakTime < 0.f) {
    mineElapsed = 0.f;
    mineProgress = 0.f;
    miningBlock.reset();
    return;
  }
  if (!miningBlock || *miningBlock != target->block) {
    miningBlock = target->block;
    mineElapsed = 0.f;
  }
  if (breakTime <= 0.01f) {
    breakRequest = target->block;
    breakCooldown = 0.16f;
    mineElapsed = 0.f;
    mineProgress = 0.f;
    miningBlock.reset();
    return;
  }
  mineElapsed += dt;
  mineProgress = std::clamp(mineElapsed / breakTime, 0.f, 1.f);
  if (mineElapsed >= breakTime) {
    breakRequest = target->block;
    breakCooldown = 0.15f;
    mineElapsed = 0.f;
    mineProgress = 0.f;
    miningBlock.reset();
  }
}

void PlayerController::handleToggles(GLFWwindow *glfwWindow) {
  const bool toggleDown = keyDown(glfwWindow, GLFW_KEY_C);
  if (toggleDown && !toggleKeyWasDown)
    modeToggleRequest = true;
  toggleKeyWasDown = toggleDown;

  const bool dropDown = keyDown(glfwWindow, GLFW_KEY_Q);
  if (dropDown && !dropKeyWasDown) {
    dropRequest = true;
    dropAllFlag = glfwGetKey(glfwWindow, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS;
  }
  dropKeyWasDown = dropDown;

  const bool focused = glfwGetWindowAttrib(glfwWindow, GLFW_FOCUSED) == GLFW_TRUE;
  const bool escDown = glfwGetKey(glfwWindow, GLFW_KEY_ESCAPE) == GLFW_PRESS;
  if (ignoreEscUntilRelease)
    ignoreEscUntilRelease = escDown;

  if (!cursorCaptured && !uiBlocksMouse && focused) {
    if (wasCapturedBeforeUi) {
      wasCapturedBeforeUi = false;
      captureCursor(glfwWindow);
      ignoreEscUntilRelease = escDown;
    } else if (glfwGetMouseButton(glfwWindow, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS) {
      captureCursor(glfwWindow);
    }
  } else if (cursorCaptured && (uiBlocksMouse || !focused || (escDown && !ignoreEscUntilRelease))) {
    if (uiBlocksMouse && focused)
      wasCapturedBeforeUi = true;
    releaseCursor(glfwWindow);
  }
}

void PlayerController::captureCursor(GLFWwindow *glfwWindow) {
  glfwSetCursor(glfwWindow, nullptr);
  glfwSetInputMode(glfwWindow, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
  if (glfwRawMouseMotionSupported())
    glfwSetInputMode(glfwWindow, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);
  glfwGetCursorPos(glfwWindow, &lastCursorX, &lastCursorY);
  cursorCaptured = true;
  ignoreMouseUntilRelease = true;
}

void PlayerController::releaseCursor(GLFWwindow *glfwWindow) {
  glfwSetInputMode(glfwWindow, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
  cursorCaptured = false;
}

void PlayerController::handleMouseLook(GLFWwindow *glfwWindow) {
  if (!cursorCaptured)
    return;
  double x = 0.0, y = 0.0;
  glfwGetCursorPos(glfwWindow, &x, &y);
  const double dx = x - lastCursorX;
  const double dy = y - lastCursorY;
  lastCursorX = x;
  lastCursorY = y;

  const float invert = tuning.invertMouseY ? -1.f : 1.f;
  rotation.y += static_cast<float>(dx) * tuning.mouseSensitivity;
  rotation.x -= invert * static_cast<float>(dy) * tuning.mouseSensitivity;
  rotation.x = glm::clamp(rotation.x, -1.5f, 1.5f);
  rotation.y = glm::mod(rotation.y, glm::two_pi<float>());
}

void PlayerController::updateSurvival(GLFWwindow *glfwWindow, float dt) {
  const float yaw = rotation.y;
  const glm::vec2 forward{std::sin(yaw), std::cos(yaw)};
  const glm::vec2 right{forward.y, -forward.x};
  glm::vec2 wish{0.f};
  const bool forwardPressed = keyDown(glfwWindow, GLFW_KEY_W);
  if (forwardPressed)
    wish += forward;
  if (keyDown(glfwWindow, GLFW_KEY_S))
    wish -= forward;
  if (keyDown(glfwWindow, GLFW_KEY_D))
    wish += right;
  if (keyDown(glfwWindow, GLFW_KEY_A))
    wish -= right;

  sprinting = false;
  if (glm::dot(wish, wish) > 0.f) {
    const bool wantSprint =
        sprintAllowed && forwardPressed && !bodyInWater() && keyDown(glfwWindow, GLFW_KEY_LEFT_CONTROL);
    sprinting = wantSprint;
    float speed = wantSprint ? tuning.sprintSpeed : tuning.walkSpeed;
    if (bodyInWater())
      speed = tuning.swimSpeed;
    wish = glm::normalize(wish) * speed;
  }
  bool jumpHeld = keyDown(glfwWindow, GLFW_KEY_SPACE);
  if (scripted) {
    wish = scriptedWish;
    jumpHeld = scriptedJump;
  }

  stepAccumulator += std::min(dt, MAX_FRAME_TIME);
  while (stepAccumulator >= PHYSICS_STEP) {
    step(PHYSICS_STEP, wish, jumpHeld);
    stepAccumulator -= PHYSICS_STEP;
  }
}

void PlayerController::step(float h, glm::vec2 wishVelocity, bool jumpHeld) {
  const bool inWater = bodyInWater();

  const float accel = onGround ? GROUND_ACCEL : AIR_ACCEL;
  const float blend = 1.f - std::exp(-accel * h);
  velocity.x += (wishVelocity.x - velocity.x) * blend;
  velocity.z += (wishVelocity.y - velocity.z) * blend;

  if (inWater) {
    velocity.y += WATER_GRAVITY * h;
    velocity.y *= std::exp(-WATER_DRAG * h);
  } else if (onGround && velocity.y >= 0.f) {
    velocity.y = 0.f;
  } else {
    velocity.y = std::min(velocity.y + tuning.gravity * h, TERMINAL_VELOCITY);
  }
  if (jumpHeld) {
    if (onGround) {
      velocity.y = -tuning.jumpSpeed;
      jumpedThisFrame = true;
    } else if (feetInWater()) {
      velocity.y = blockedHorizontally ? -tuning.jumpSpeed : std::min(velocity.y, -SWIM_UP_SPEED);
    }
  }

  blockedHorizontally = false;
  if (moveAxis(0, velocity.x * h)) {
    velocity.x = 0.f;
    blockedHorizontally = true;
  }
  if (moveAxis(2, velocity.z * h)) {
    velocity.z = 0.f;
    blockedHorizontally = true;
  }
  const float dy = velocity.y * h;
  if (moveAxis(1, dy)) {
    onGround = dy > 0.f;
    velocity.y = 0.f;
  } else {
    onGround = velocity.y >= 0.f && collides(feet + glm::vec3{0.f, 2.f * SKIN, 0.f});
    if (onGround)
      velocity.y = 0.f;
  }
}

bool PlayerController::moveAxis(int axis, float delta) {
  if (delta == 0.f)
    return false;
  const float previous = feet[axis];
  feet[axis] += delta;
  if (!collides(feet))
    return false;

  const float halfWidth = WIDTH / 2.f;
  if (axis == 1) {
    if (delta > 0.f)
      feet.y = blockIndex(feet.y) - 0.5f - SKIN;
    else
      feet.y = blockIndex(feet.y - HEIGHT) + 0.5f + SKIN + HEIGHT;
  } else if (delta > 0.f) {
    feet[axis] = blockIndex(feet[axis] + halfWidth) - 0.5f - SKIN - halfWidth;
  } else {
    feet[axis] = blockIndex(feet[axis] - halfWidth) + 0.5f + SKIN + halfWidth;
  }

  if (collides(feet))
    feet[axis] = previous;
  return true;
}

bool PlayerController::collides(glm::vec3 p) const {
  const float halfWidth = WIDTH / 2.f;
  const float eps = 1e-4f;
  const int x0 = blockIndex(p.x - halfWidth), x1 = blockIndex(p.x + halfWidth - eps);
  const int z0 = blockIndex(p.z - halfWidth), z1 = blockIndex(p.z + halfWidth - eps);
  const int y0 = blockIndex(p.y - HEIGHT), y1 = blockIndex(p.y - eps);
  for (int x = x0; x <= x1; x++)
    for (int y = y0; y <= y1; y++)
      for (int z = z0; z <= z1; z++)
        if (isSolid(world.getBlock(x, y, z)))
          return true;
  return false;
}

void PlayerController::printState(std::ostream &out) const {
  out << "player: " << (mode == Mode::Creative ? "creative" : "survival") << " feet=(" << feet.x << ", " << feet.y
      << ", " << feet.z << ") vel=(" << velocity.x << ", " << velocity.y << ", " << velocity.z
      << ") onGround=" << onGround << " inWater=" << bodyInWater();
  if (target)
    out << " target=(" << target->block.x << ", " << target->block.y << ", " << target->block.z << ")";
  out << std::endl;
}

bool PlayerController::feetInWater() const {
  const glm::vec3 probe = feet - glm::vec3{0.f, 0.1f, 0.f};
  return world.getBlock(blockIndex(probe.x), blockIndex(probe.y), blockIndex(probe.z)) == BlockState::WATER;
}

bool PlayerController::bodyInWater() const {
  const glm::vec3 centre = feet - glm::vec3{0.f, HEIGHT / 2.f, 0.f};
  return world.getBlock(blockIndex(centre.x), blockIndex(centre.y), blockIndex(centre.z)) == BlockState::WATER;
}

bool PlayerController::overlapsBlock(glm::ivec3 block) const {
  constexpr float HALF_WIDTH = WIDTH * 0.5f;
  const glm::vec3 lo{feet.x - HALF_WIDTH, feet.y - HEIGHT, feet.z - HALF_WIDTH};
  const glm::vec3 hi{feet.x + HALF_WIDTH, feet.y, feet.z + HALF_WIDTH};
  const glm::vec3 blo = glm::vec3(block) - 0.5f, bhi = glm::vec3(block) + 0.5f;
  return lo.x < bhi.x && hi.x > blo.x && lo.y < bhi.y && hi.y > blo.y && lo.z < bhi.z && hi.z > blo.z;
}

} // namespace lve
