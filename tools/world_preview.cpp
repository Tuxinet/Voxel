// WorldPreview: top-down map of the world generator's biomes for a seed, without the engine.
//
//   ./WorldPreview <seed> [size_blocks=4096] [blocks_per_pixel=8] [out=world_preview.ppm]
//
// Writes a PPM image (biome colours shaded by terrain height; rivers and floating islands
// highlighted) centred on the origin, and prints each biome's share of the area plus an
// example coordinate near the origin for each (handy for VOXEL_CAMERA / teleporting).

#include "world/world_generator.hpp"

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
  // Optional map centre (default: the origin).
  const int centreX = argc > 6 ? std::atoi(argv[5]) : 0, centreZ = argc > 6 ? std::atoi(argv[6]) : 0;
  const int pixels = size / scale;

  const WorldGenerator generator{seed};
  std::vector<unsigned char> image(static_cast<size_t>(pixels) * pixels * 3);
  std::vector<long> counts(static_cast<size_t>(Biome::Count), 0);
  std::vector<glm::ivec2> example(static_cast<size_t>(Biome::Count), glm::ivec2{0});
  std::vector<float> exampleDistance(static_cast<size_t>(Biome::Count), 1e30f);
  long islands = 0, lakes = 0;
  glm::ivec2 islandExample{0};
  float islandTop = 0.f, islandDistance = 1e30f;

  for (int py = 0; py < pixels; py++) {
    for (int px = 0; px < pixels; px++) {
      const int x = centreX + (px - pixels / 2) * scale;
      const int z = centreZ + (py - pixels / 2) * scale;
      const ColumnInfo info = generator.describeColumn(x, z);
      const int b = static_cast<int>(info.biome);
      counts[b]++;
      const float distance = std::sqrt(static_cast<float>(x) * x + static_cast<float>(z) * z);
      if (distance < exampleDistance[b]) {
        exampleDistance[b] = distance;
        example[b] = {x, z};
      }

      glm::vec3 color = biomeMapColor(info.biome);
      // Land: hillshade (light from the north-west) + a little height brightening, so landforms
      // (mesas, dunes, plateaus, ridges) show. Water deepens with depth; lakes are drawn as water.
      const float h = info.shape.baseHeight;
      const bool lake = info.shape.lakeLevel >= 0 && info.shape.lakeEdge < LAKE_WATER_EDGE && h < info.shape.lakeLevel;
      if (lake) {
        color = glm::vec3{0.20f, 0.42f, 0.86f};
        lakes++;
      } else if (h >= SEA_LEVEL) {
        const int step = std::max(1, scale / 2);
        const float hx = generator.describeColumn(x + step, z).shape.baseHeight - h;
        const float hz = generator.describeColumn(x, z + step).shape.baseHeight - h;
        const glm::vec3 n = glm::normalize(glm::vec3{-hx / step, 1.f, -hz / step});
        const float light = std::max(glm::dot(n, glm::normalize(glm::vec3{-1.f, 1.2f, -1.f})), 0.f);
        color *= (0.35f + 0.75f * light) * (0.85f + 0.3f * std::min((h - SEA_LEVEL) / 120.f, 1.f));
      } else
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

  // Settlements: streets grey, building plots dark brown, listed nearest first.
  std::vector<std::shared_ptr<const Settlement>> villages;
  generator.settlements().overlapping({centreX - size / 2, centreZ - size / 2, centreX + size / 2, centreZ + size / 2},
                                      villages);
  auto paint = [&](const IRect &r, glm::vec3 c) {
    for (int x = r.x0; x <= r.x1; x += std::max(1, scale / 2))
      for (int z = r.z0; z <= r.z1; z += std::max(1, scale / 2)) {
        const int px = (x - centreX) / scale + pixels / 2, py = (z - centreZ) / scale + pixels / 2;
        if (px < 0 || py < 0 || px >= pixels || py >= pixels)
          continue;
        unsigned char *p = &image[(static_cast<size_t>(py) * pixels + px) * 3];
        for (int k = 0; k < 3; k++)
          p[k] = static_cast<unsigned char>(c[k] * 255.f);
      }
  };
  for (const auto &v : villages) {
    if (v->airport.width() > 0)
      paint(v->airport, {0.62f, 0.66f, 0.50f});
    for (const IRect &r : v->runways)
      paint(r, {0.25f, 0.25f, 0.27f});
    for (const Road &r : v->roads)
      paint(r.rect(), {0.55f, 0.55f, 0.55f});
    for (const Building &b : v->buildings) {
      glm::vec3 c{0.36f, 0.20f, 0.10f};
      switch (b.type) {
      case BuildingType::Park:
        c = {0.20f, 0.55f, 0.20f};
        break;
      case BuildingType::Tower:
        c = {0.30f, 0.45f, 0.70f};
        break;
      case BuildingType::Shop:
      case BuildingType::MarketHall:
      case BuildingType::Cinema:
        c = {0.85f, 0.55f, 0.20f};
        break;
      case BuildingType::Warehouse:
      case BuildingType::Factory:
        c = {0.45f, 0.45f, 0.50f};
        break;
      case BuildingType::Plaza:
        c = {0.95f, 0.95f, 0.90f};
        break;
      default:
        break;
      }
      paint(b.plot, c);
    }
    for (const auto &t : v->terminals)
      paint(t.platform, {0.70f, 0.10f, 0.10f});
  }
  std::vector<std::shared_ptr<const RailLine>> rails;
  generator.settlements().railLines({centreX - size / 2, centreZ - size / 2, centreX + size / 2, centreZ + size / 2}, rails);
  for (const auto &line : rails)
    for (size_t i = 1; i < line->line.points.size(); i++) {
      const glm::vec3 a = line->line.points[i - 1], b = line->line.points[i];
      paint(IRect{static_cast<int>(std::min(a.x, b.x)) - 2, static_cast<int>(std::min(a.z, b.z)) - 2,
                  static_cast<int>(std::max(a.x, b.x)) + 2, static_cast<int>(std::max(a.z, b.z)) + 2},
            {0.75f, 0.10f, 0.10f});
    }
  std::sort(villages.begin(), villages.end(), [](const auto &a, const auto &b) {
    return glm::length(glm::vec2(a->centre)) < glm::length(glm::vec2(b->centre));
  });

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
  std::printf("  lakes             %5.2f%%\n", 100.0 * lakes / total);
  std::printf("  villages: %zu in the map\n", villages.size());
  for (size_t i = 0; i < villages.size() && i < 5; i++) {
    const Settlement &v = *villages[i];
    int residents = 0;
    for (const Building &b : v.buildings)
      for (const Spot &spot : b.spots)
        residents += spot.kind == SpotKind::Bed;
    const ColumnInfo c = generator.describeColumn(v.centre.x, v.centre.y);
    std::printf("    village at x=%d z=%d: %zu buildings, %zu streets, %d beds (VOXEL_CAMERA \"%d,%.0f,%d,-0.45,0.8\")\n",
                v.centre.x, v.centre.y, v.buildings.size(), v.roads.size(), residents, v.centre.x - 30,
                CHUNK_SIZE_Y - c.shape.baseHeight - 28.f, v.centre.y - 30);
  }
  std::printf("  floating islands overhead: %.2f%%", 100.0 * islands / total);
  if (islandDistance < 1e30f)
    std::printf("   e.g. x=%d z=%d top~%.0f (VOXEL_CAMERA y~%.0f)", islandExample.x, islandExample.y, islandTop,
                CHUNK_SIZE_Y - islandTop - 15.f);
  std::printf("\n");
  return 0;
}
