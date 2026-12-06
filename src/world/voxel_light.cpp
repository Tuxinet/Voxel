#include "voxel_light.hpp"

// std
#include <algorithm>
#include <array>

namespace lve {

namespace {
constexpr int OFFSETS[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {0, 1, 0}, {0, -1, 0}};
}

void LightVolume::compute() {
  std::vector<uint32_t> queue;
  queue.reserve(1 << 16);
  // Per-block lookup tables (the property structs are big; this loop touches ~1M cells).
  static const auto tables = [] {
    struct Tables {
      std::array<uint8_t, BLOCK_STATE_COUNT> opacity{};
      std::array<uint16_t, BLOCK_STATE_COUNT> emission{};
    } t;
    for (size_t s = 0; s < static_cast<size_t>(BlockState::BLOCK_STATE_COUNT); s++) {
      const BlockProperties &p = blockProperties(static_cast<BlockState>(s));
      t.opacity[s] = p.lightOpacity;
      t.emission[s] = static_cast<uint16_t>(p.lightEmission.r | (p.lightEmission.g << 4) | (p.lightEmission.b << 8));
    }
    return t;
  }();
  auto opacityAt = [&](size_t i) { return tables.opacity[static_cast<size_t>(blocks[i])]; };

  // --- Sky light: straight down from the top until something blocks it. Above the first cell
  // (over all columns) that isn't plain full sky, nothing can change, so the spread below
  // only scans from there.
  int firstDimmed = HEIGHT;
  for (int lx = 0; lx < SIZE; lx++) {
    for (int lz = 0; lz < SIZE; lz++) {
      int level = 15;
      for (int y = 0; y < HEIGHT && level > 0; y++) {
        const size_t i = index(lx, y, lz);
        const uint8_t opacity = opacityAt(i);
        if (opacity >= 15 || (opacity > 0 && y < firstDimmed))
          firstDimmed = std::min(firstDimmed, y);
        if (opacity >= 15)
          break;
        level = std::max(0, level - opacity); // clear blocks keep full sky light going down
        sky[i] = static_cast<uint8_t>(level);
      }
    }
  }
  const int seedStart = std::max(firstDimmed - 1, 0);
  // Seed the spread from sky-lit cells next to a darker see-through cell (cave mouths, overhangs,
  // under trees): everything else is already at its final level.
  for (int lx = 0; lx < SIZE; lx++)
    for (int lz = 0; lz < SIZE; lz++)
      for (int y = seedStart; y < HEIGHT; y++) {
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
    if (const uint16_t e = tables.emission[static_cast<size_t>(blocks[i])]) {
      block[i] = e;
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
