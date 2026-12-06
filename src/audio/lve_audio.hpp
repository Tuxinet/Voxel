#pragma once

// std
#include <cstdint>
#include <memory>

namespace lve {

// Game audio (miniaudio, external/miniaudio). All sounds are synthesised at startup, so there are
// no audio assets: thunder (near claps with a crack, distant rumbles) and a rain loop.
// Main thread only. If no audio device is available (or VOXEL_MUTE is set) every call is a no-op.
class LveAudio {
public:
  LveAudio();
  ~LveAudio();
  LveAudio(const LveAudio &) = delete;
  LveAudio &operator=(const LveAudio &) = delete;

  bool available() const;
  void setMasterVolume(float volume); // 0..1

  // A thunder clap reaching the listener now. `distance` in blocks (1 block = 1 m): near strikes
  // crack, far ones only rumble, and loudness falls off with distance. `seed` picks a variant.
  void playThunder(float distance, uint32_t seed);
  // Continuous rain loop volume (0 = silent), eased internally to avoid clicks.
  void setRain(float volume);

private:
  struct Impl;
  std::unique_ptr<Impl> impl;
};

} // namespace lve
