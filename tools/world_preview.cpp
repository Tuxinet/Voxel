// WorldPreview: top-down map of the world generator's biomes for a seed, without the engine.
//
//   ./WorldPreview <seed> [size_blocks=4096] [blocks_per_pixel=8] [out=world_preview.ppm]
//
// Writes a PPM image (biome colours shaded by terrain height; rivers and floating islands
// highlighted) centred on the origin, and prints each biome's share of the area plus an
// example coordinate near the origin for each (handy for VOXEL_CAMERA / teleporting).

#include "systems/world_generator.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

using namespace lve;

int main(int argc, char **argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <seed> [size_blocks] [blocks_per_pixel] [out.ppm]\n", argv[0]);
    return 1;
  }
  const int seed = std::atoi(argv[1]);
  const int size = argc > 2 ? std::atoi(argv[2]) : 4096;
  const int scale = argc > 3 ? std::atoi(argv[3]) : 8;
  const std::string out = argc > 4 ? argv[4] : "world_preview.ppm";
  const int pixels = size / scale;

  const WorldGenerator generator{seed};
  std::vector<unsigned char> image(static_cast<size_t>(pixels) * pixels * 3);
  std::vector<long> counts(static_cast<size_t>(Biome::Count), 0);
  std::vector<glm::ivec2> example(static_cast<size_t>(Biome::Count), glm::ivec2{0});
  std::vector<float> exampleDistance(static_cast<size_t>(Biome::Count), 1e30f);
  long islands = 0;
  glm::ivec2 islandExample{0};
  float islandTop = 0.f, islandDistance = 1e30f;

  for (int py = 0; py < pixels; py++) {
    for (int px = 0; px < pixels; px++) {
      const int x = (px - pixels / 2) * scale;
      const int z = (py - pixels / 2) * scale;
      const ColumnInfo info = generator.describeColumn(x, z);
      const int b = static_cast<int>(info.biome);
      counts[b]++;
      const float distance = std::sqrt(static_cast<float>(x) * x + static_cast<float>(z) * z);
      if (distance < exampleDistance[b]) {
        exampleDistance[b] = distance;
        example[b] = {x, z};
      }

      glm::vec3 color = biomeMapColor(info.biome);
      // Shade land by height (hillshade-ish), deepen water with depth.
      const float h = info.shape.baseHeight;
      if (h >= SEA_LEVEL)
        color *= 0.65f + 0.35f * std::min((h - SEA_LEVEL) / 120.f, 1.f) + 0.1f;
      else
        color *= 0.55f + 0.45f * std::max(1.f - (SEA_LEVEL - h) / 60.f, 0.f);
      if (info.shape.islandMask > 0.f) {
        color = glm::mix(color, glm::vec3{1.f, 1.f, 1.f}, 0.45f); // floating island overhead
        islands++;
        if (distance < islandDistance && info.shape.islandMask > 0.1f) {
          islandDistance = distance;
          islandExample = {x, z};
          islandTop = info.shape.islandTop;
        }
      }
      unsigned char *p = &image[(static_cast<size_t>(py) * pixels + px) * 3];
      for (int c = 0; c < 3; c++)
        p[c] = static_cast<unsigned char>(std::clamp(color[c], 0.f, 1.f) * 255.f);
    }
  }

  std::ofstream file{out, std::ios::binary};
  file << "P6\n" << pixels << " " << pixels << "\n255\n";
  file.write(reinterpret_cast<const char *>(image.data()), static_cast<std::streamsize>(image.size()));

  const double total = static_cast<double>(pixels) * pixels;
  std::printf("seed %d, %dx%d blocks at %d blocks/pixel -> %s\n", seed, size, size, scale, out.c_str());
  for (int b = 0; b < static_cast<int>(Biome::Count); b++) {
    std::printf("  %-16s %5.1f%%", biomeName(static_cast<Biome>(b)), 100.0 * counts[b] / total);
    if (counts[b]) {
      const ColumnInfo info = generator.describeColumn(example[b].x, example[b].y);
      // Camera pose hint: eye ~20 blocks above the terrain, in chunk-local y (-Y up).
      std::printf("   e.g. x=%d z=%d height~%.0f (VOXEL_CAMERA y~%.0f)", example[b].x, example[b].y,
                  info.shape.baseHeight, CHUNK_SIZE_Y - std::max(info.shape.baseHeight, float(SEA_LEVEL)) - 20.f);
    }
    std::printf("\n");
  }
  std::printf("  floating islands overhead: %.2f%%", 100.0 * islands / total);
  if (islandDistance < 1e30f)
    std::printf("   e.g. x=%d z=%d top~%.0f (VOXEL_CAMERA y~%.0f)", islandExample.x, islandExample.y, islandTop,
                CHUNK_SIZE_Y - islandTop - 15.f);
  std::printf("\n");
  return 0;
}
