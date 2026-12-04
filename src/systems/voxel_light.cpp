#include "voxel_light.hpp"

// std
#include <algorithm>

namespace lve {

namespace {
constexpr int OFFSETS[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {0, 1, 0}, {0, -1, 0}};
}

void LightVolume::compute() {
  std::vector<uint32_t> queue;
  queue.reserve(1 << 16);
  auto opacityAt = [&](size_t i) { return blockProperties(blocks[i]).lightOpacity; };

  // --- Sky light: straight down from the top until something blocks it.
  for (int lx = 0; lx < SIZE; lx++) {
    for (int lz = 0; lz < SIZE; lz++) {
      int level = 15;
      for (int y = 0; y < HEIGHT && level > 0; y++) {
        const size_t i = index(lx, y, lz);
        const uint8_t opacity = opacityAt(i);
        if (opacity >= 15)
          break;
        level = std::max(0, level - opacity); // clear blocks keep full sky light going down
        sky[i] = static_cast<uint8_t>(level);
      }
    }
  }
  // Seed the spread from sky-lit cells next to a darker see-through cell (cave mouths, overhangs,
  // under trees): everything else is already at its final level.
  for (int lx = 0; lx < SIZE; lx++)
    for (int lz = 0; lz < SIZE; lz++)
      for (int y = 0; y < HEIGHT; y++) {
        const size_t i = index(lx, y, lz);
        if (sky[i] <= 1)
          continue;
        for (const auto &o : OFFSETS) {
          const int nx = lx + o[0], ny = y + o[1], nz = lz + o[2];
          if (nx < 0 || nz < 0 || nx >= SIZE || nz >= SIZE || ny < 0 || ny >= HEIGHT)
            continue;
          const size_t n = index(nx, ny, nz);
          if (opacityAt(n) < 15 && sky[n] + 1 < sky[i]) {
            queue.push_back(static_cast<uint32_t>(i));
            break;
          }
        }
      }
  for (size_t head = 0; head < queue.size(); head++) {
    const size_t i = queue[head];
    const int y = static_cast<int>(i % HEIGHT);
    const int lz = static_cast<int>((i / HEIGHT) % SIZE);
    const int lx = static_cast<int>(i / (static_cast<size_t>(HEIGHT) * SIZE));
    for (const auto &o : OFFSETS) {
      const int nx = lx + o[0], ny = y + o[1], nz = lz + o[2];
      if (nx < 0 || nz < 0 || nx >= SIZE || nz >= SIZE || ny < 0 || ny >= HEIGHT)
        continue;
      const size_t n = index(nx, ny, nz);
      const uint8_t opacity = opacityAt(n);
      if (opacity >= 15)
        continue;
      const int level = static_cast<int>(sky[i]) - 1 - opacity;
      if (level > sky[n]) {
        sky[n] = static_cast<uint8_t>(level);
        queue.push_back(static_cast<uint32_t>(n));
      }
    }
  }

  // --- Block light (RGB): spread from emitters.
  queue.clear();
  for (size_t i = 0; i < blocks.size(); i++) {
    const glm::u8vec3 e = blockProperties(blocks[i]).lightEmission;
    if (e.r | e.g | e.b) {
      block[i] = static_cast<uint16_t>(e.r | (e.g << 4) | (e.b << 8));
      queue.push_back(static_cast<uint32_t>(i));
    }
  }
  for (size_t head = 0; head < queue.size(); head++) {
    const size_t i = queue[head];
    const int y = static_cast<int>(i % HEIGHT);
    const int lz = static_cast<int>((i / HEIGHT) % SIZE);
    const int lx = static_cast<int>(i / (static_cast<size_t>(HEIGHT) * SIZE));
    const int r = block[i] & 15, g = (block[i] >> 4) & 15, b = block[i] >> 8;
    for (const auto &o : OFFSETS) {
      const int nx = lx + o[0], ny = y + o[1], nz = lz + o[2];
      if (nx < 0 || nz < 0 || nx >= SIZE || nz >= SIZE || ny < 0 || ny >= HEIGHT)
        continue;
      const size_t n = index(nx, ny, nz);
      const uint8_t opacity = opacityAt(n);
      if (opacity >= 15)
        continue;
      const int loss = 1 + opacity;
      const int cr = block[n] & 15, cg = (block[n] >> 4) & 15, cb = block[n] >> 8;
      const int nr = std::max(cr, r - loss), ng = std::max(cg, g - loss), nb = std::max(cb, b - loss);
      if (nr != cr || ng != cg || nb != cb) {
        block[n] = static_cast<uint16_t>(nr | (ng << 4) | (nb << 8));
        queue.push_back(static_cast<uint32_t>(n));
      }
    }
  }
}

} // namespace lve
