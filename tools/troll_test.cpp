// TrollTest: headless run of Trollgeir's day at the nearest troll cave.
//
//   ./TrollTest [seed=1337]
//
// A (creative) player stands outside the cave mouth; MobSim spawns the troll at home. In the day
// he must leave the cave, catch one of the wild boars let loose below it, drag it home and grill it
// by the fire; at night he must go to bed. Prints his progress; exits non-zero if a step never
// happens.

#include "game/mob_sim.hpp"
#include "world/server_world.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace lve;

int main(int argc, char **argv) {
  const int seed = argc > 1 ? std::atoi(argv[1]) : 1337;
  ServerWorld world(seed, 2048);
  const WorldGenerator &gen = world.getGenerator();

  std::optional<TrollCave> cave;
  for (int ring = 0; ring <= 8 && !cave; ring++)
    for (int rx = -ring; rx <= ring && !cave; rx++)
      for (int rz = -ring; rz <= ring && !cave; rz++)
        if (std::max(std::abs(rx), std::abs(rz)) == ring)
          cave = gen.trollCaveInRegion(rx, rz);
  if (!cave) {
    std::printf("no troll cave found\n");
    return 1;
  }
  const TrollCave &c = *cave;
  std::printf("cave: room %d,%d floor %d dir %d,%d mouth %d ramp %d, troll %.1f blocks\n", c.centre.x, c.centre.y,
              c.floor, c.dir.x, c.dir.y, c.mouth, c.ramp, c.trollHeight);
  for (int d = -2; d <= c.ramp + 14; d += 2) {
    const glm::ivec2 p = c.cell(c.mouth + d, 0);
    std::printf("  u=%d ground y=%d\n", c.mouth + d, world.surfaceY(p.x, p.y));
  }

  const glm::vec2 out = c.point(static_cast<float>(c.mouth + c.ramp + 10), 0.f);
  auto ground = [&](float x, float z) {
    const int y = world.surfaceY(static_cast<int>(std::round(x)), static_cast<int>(std::round(z)));
    return glm::vec3{x, y - 0.5f - 1e-3f, z};
  };
  std::vector<MobPlayerTarget> players{{1, ground(out.x, out.y + 6.f), true}};

  MobSim mobs;
  auto troll = [&]() -> const MobSnapshot * {
    static std::vector<MobSnapshot> snaps;
    snaps = mobs.snapshots();
    for (const auto &s : snaps)
      if (s.kind == MobKind::Trollgeir)
        return &s;
    return nullptr;
  };
  auto boars = [&]() {
    int n = 0;
    for (const auto &s : mobs.snapshots())
      n += s.kind == MobKind::WildBoar && s.deathTimer < 0.f;
    return n;
  };

  constexpr float DT = 0.05f;
  bool wentOut = false, caught = false, grilled = false, slept = false;
  float t = 0.f;
  auto run = [&](float seconds, float daylight, auto &&check) {
    for (float end = t + seconds; t < end; t += DT) {
      mobs.update(DT, world, players, daylight);
      const MobSnapshot *s = troll();
      if (s) {
        const glm::vec2 l = c.local({s->feet.x, s->feet.z});
        const auto pose = static_cast<TrollPose>(s->pose & 7);
        const bool carrying = (s->pose & TROLL_CARRYING) != 0;
        if (std::fmod(t, 5.f) < DT)
          std::printf("t=%5.1f u=%6.1f v=%6.1f y=%6.1f pose=%d carrying=%d boars=%d\n", t, l.x, l.y, s->feet.y,
                      static_cast<int>(pose), carrying, boars());
        if (check(*s, l, pose, carrying))
          return true;
      }
    }
    return false;
  };

  // Morning: he goes out.
  wentOut = run(120.f, 1.f, [&](const MobSnapshot &, glm::vec2 l, TrollPose, bool) { return l.x > c.mouth + 4.f; });
  std::printf("went out: %s\n", wentOut ? "yes" : "NO");
  // Boars below the cave.
  for (int i = 0; i < 4; i++)
    mobs.spawnAt(MobKind::WildBoar, ground(out.x + 8.f * std::sin(i * 1.7f), out.y + 8.f * std::cos(i * 1.7f)), 0.f);
  caught = run(180.f, 1.f, [&](const MobSnapshot &, glm::vec2, TrollPose, bool carrying) { return carrying; });
  std::printf("caught a boar: %s\n", caught ? "yes" : "NO");
  grilled = run(240.f, 1.f, [&](const MobSnapshot &, glm::vec2, TrollPose pose, bool) { return pose == TrollPose::Grill; });
  std::printf("grilling at home: %s\n", grilled ? "yes" : "NO");
  // Evening (after the roast): to bed.
  run(70.f, 1.f, [&](const MobSnapshot &, glm::vec2, TrollPose, bool) { return false; });
  slept = run(200.f, 0.05f, [&](const MobSnapshot &, glm::vec2, TrollPose pose, bool) { return pose == TrollPose::Sleep; });
  std::printf("asleep in bed: %s\n", slept ? "yes" : "NO");
  return wentOut && caught && grilled && slept ? 0 : 1;
}
