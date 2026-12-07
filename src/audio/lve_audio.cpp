#include "lve_audio.hpp"

#ifdef _WIN32
#define NOMINMAX // miniaudio includes windows.h
#endif
#define MA_NO_ENCODING // the implementation is compiled once, in miniaudio_impl.cpp
#include "miniaudio/miniaudio.h"
#undef near
#undef far

// std
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <random>
#include <vector>

namespace lve {

namespace {

constexpr uint32_t SAMPLE_RATE = 48000;
constexpr uint32_t CHANNELS = 2;

using Buffer = std::vector<float>; // interleaved stereo

// One-pole low/high-pass helpers (per channel state).
struct OnePole {
  float a = 0.f, y = 0.f;
  explicit OnePole(float cutoffHz) : a{1.f - std::exp(-2.f * 3.14159265f * cutoffHz / SAMPLE_RATE)} {}
  float lowpass(float x) { return y += a * (x - y); }
  float highpass(float x) { return x - lowpass(x); }
};

void normalize(Buffer &b, float peak) {
  float m = 1e-6f;
  for (float s : b)
    m = std::max(m, std::abs(s));
  for (float &s : b)
    s *= peak / m;
}

// Thunder: a sum of overlapping "rolls" of low-passed brown noise, plus (near) a sharp crack.
Buffer makeThunder(uint32_t seed, bool isNear) {
  std::mt19937 rng{seed};
  std::uniform_real_distribution<float> u{0.f, 1.f};
  const float seconds = isNear ? 7.5f : 9.f;
  const size_t frames = static_cast<size_t>(seconds * SAMPLE_RATE);
  Buffer out(frames * CHANNELS, 0.f);

  struct Roll {
    float start, attack, decay, gain;
  };
  std::vector<Roll> rolls;
  const int count = isNear ? 6 : 5;
  for (int i = 0; i < count; i++) {
    const float start = (isNear ? 0.05f : 0.2f) + std::pow(u(rng), 1.6f) * (isNear ? 3.5f : 4.5f);
    rolls.push_back({start, isNear ? 0.04f + 0.2f * u(rng) : 0.3f + 0.5f * u(rng), 0.9f + 1.8f * u(rng),
                     (i == 0 ? 1.f : 0.35f + 0.65f * u(rng))});
  }

  for (int c = 0; c < static_cast<int>(CHANNELS); c++) {
    std::mt19937 noise{seed * 7919u + static_cast<uint32_t>(c) * 104729u};
    std::uniform_real_distribution<float> white{-1.f, 1.f};
    float brown = 0.f;
    OnePole low1{isNear ? 220.f : 110.f}, low2{isNear ? 260.f : 140.f}, crackHp{900.f}, crackLp{7000.f};
    for (size_t f = 0; f < frames; f++) {
      const float t = static_cast<float>(f) / SAMPLE_RATE;
      brown = 0.985f * brown + 0.06f * white(noise);
      const float rumble = low2.lowpass(low1.lowpass(brown));
      float env = 0.f;
      for (const Roll &r : rolls) {
        if (t < r.start)
          continue;
        const float x = t - r.start;
        env += r.gain * std::min(1.f, x / r.attack) * std::exp(-x / r.decay);
      }
      float s = rumble * env * 4.f;
      if (isNear) {
        // The crack: bright noise burst over the first ~0.3 s with a couple of re-strikes.
        const float w = white(noise);
        float crackEnv = std::exp(-t * 16.f) + 0.5f * (t > 0.09f ? std::exp(-(t - 0.09f) * 22.f) : 0.f);
        s += crackLp.lowpass(crackHp.highpass(w)) * crackEnv * 1.6f;
      }
      const float fadeOut = std::min(1.f, (seconds - t) / 1.2f);
      out[f * CHANNELS + c] = s * fadeOut;
    }
  }
  // Slight stereo decorrelation is already there (independent noise); mix a bit for a wide but
  // centred image.
  for (size_t f = 0; f < frames; f++) {
    const float l = out[f * 2], r = out[f * 2 + 1];
    out[f * 2] = 0.75f * l + 0.25f * r;
    out[f * 2 + 1] = 0.75f * r + 0.25f * l;
  }
  normalize(out, isNear ? 0.95f : 0.8f);
  return out;
}

// Rain: band-passed hiss plus many tiny droplet ticks, crossfaded into a seamless loop.
Buffer makeRain() {
  const float seconds = 6.f, fade = 0.5f;
  const size_t frames = static_cast<size_t>(seconds * SAMPLE_RATE);
  const size_t fadeFrames = static_cast<size_t>(fade * SAMPLE_RATE);
  Buffer raw((frames + fadeFrames) * CHANNELS, 0.f);
  for (int c = 0; c < static_cast<int>(CHANNELS); c++) {
    std::mt19937 rng{1234u + static_cast<uint32_t>(c)};
    std::uniform_real_distribution<float> white{-1.f, 1.f}, u{0.f, 1.f};
    OnePole hp{700.f}, lp{5500.f}, dropLp{3000.f};
    float drop = 0.f;
    for (size_t f = 0; f < frames + fadeFrames; f++) {
      const float hiss = lp.lowpass(hp.highpass(white(rng))) * 0.35f;
      if (u(rng) < 320.f / SAMPLE_RATE)
        drop += (0.2f + 0.8f * u(rng)) * (u(rng) < 0.5f ? 1.f : -1.f);
      drop *= 0.992f;
      raw[f * CHANNELS + c] = hiss + dropLp.lowpass(drop * white(rng)) * 0.6f;
    }
  }
  Buffer out(frames * CHANNELS);
  for (size_t f = 0; f < frames; f++) {
    for (size_t c = 0; c < CHANNELS; c++) {
      float s = raw[f * CHANNELS + c];
      if (f < fadeFrames) { // blend in the tail so the loop point is continuous
        const float t = static_cast<float>(f) / fadeFrames;
        s = s * t + raw[(frames + f) * CHANNELS + c] * (1.f - t);
      }
      out[f * CHANNELS + c] = s;
    }
  }
  normalize(out, 0.6f);
  return out;
}

} // namespace

struct LveAudio::Impl {
  ma_engine engine{};
  bool ok = false;

  std::array<Buffer, 3> nearThunder, farThunder;
  Buffer rainPcm;

  // Thunder voices: each plays a reference to a shared PCM buffer.
  struct Voice {
    ma_audio_buffer_ref ref{};
    ma_sound sound{};
    bool initialized = false;
  };
  std::array<Voice, 6> voices{};
  size_t nextVoice = 0;

  ma_audio_buffer_ref rainRef{};
  ma_sound rain{};
  bool rainInitialized = false;
  float rainVolume = 0.f, rainTarget = 0.f;

  ~Impl() {
    if (!ok)
      return;
    for (Voice &v : voices)
      if (v.initialized) {
        ma_sound_uninit(&v.sound);
        ma_audio_buffer_ref_uninit(&v.ref);
      }
    if (rainInitialized) {
      ma_sound_uninit(&rain);
      ma_audio_buffer_ref_uninit(&rainRef);
    }
    ma_engine_uninit(&engine);
  }
};

LveAudio::LveAudio() : impl{std::make_unique<Impl>()} {
  if (std::getenv("VOXEL_MUTE"))
    return;
  ma_engine_config config = ma_engine_config_init();
  config.channels = CHANNELS;
  config.sampleRate = SAMPLE_RATE;
  if (ma_engine_init(&config, &impl->engine) != MA_SUCCESS) {
    std::cerr << "Audio: no output device, sound disabled" << std::endl;
    return;
  }
  impl->ok = true;
  for (uint32_t i = 0; i < 3; i++) {
    impl->nearThunder[i] = makeThunder(100u + i, true);
    impl->farThunder[i] = makeThunder(200u + i, false);
  }
  impl->rainPcm = makeRain();
  if (ma_audio_buffer_ref_init(ma_format_f32, CHANNELS, impl->rainPcm.data(), impl->rainPcm.size() / CHANNELS,
                               &impl->rainRef) == MA_SUCCESS &&
      ma_sound_init_from_data_source(&impl->engine, &impl->rainRef, MA_SOUND_FLAG_NO_SPATIALIZATION, nullptr,
                                     &impl->rain) == MA_SUCCESS) {
    impl->rainInitialized = true;
    ma_sound_set_looping(&impl->rain, MA_TRUE);
    ma_sound_set_volume(&impl->rain, 0.f);
  }
}

LveAudio::~LveAudio() = default;

bool LveAudio::available() const { return impl->ok; }

void LveAudio::setMasterVolume(float volume) {
  if (impl->ok)
    ma_engine_set_volume(&impl->engine, std::clamp(volume, 0.f, 1.f));
}

void LveAudio::playThunder(float distance, uint32_t seed) {
  if (!impl->ok)
    return;
  const bool isNear = distance < 90.f;
  const Buffer &pcm = (isNear ? impl->nearThunder : impl->farThunder)[seed % 3];
  Impl::Voice &v = impl->voices[impl->nextVoice];
  impl->nextVoice = (impl->nextVoice + 1) % impl->voices.size();
  if (v.initialized) {
    ma_sound_uninit(&v.sound);
    ma_audio_buffer_ref_uninit(&v.ref);
    v.initialized = false;
  }
  if (ma_audio_buffer_ref_init(ma_format_f32, CHANNELS, pcm.data(), pcm.size() / CHANNELS, &v.ref) != MA_SUCCESS)
    return;
  if (ma_sound_init_from_data_source(&impl->engine, &v.ref, MA_SOUND_FLAG_NO_SPATIALIZATION, nullptr, &v.sound) !=
      MA_SUCCESS) {
    ma_audio_buffer_ref_uninit(&v.ref);
    return;
  }
  v.initialized = true;
  const float loudness = std::clamp(70.f / (distance + 30.f), 0.12f, 1.f);
  ma_sound_set_volume(&v.sound, loudness);
  ma_sound_set_pitch(&v.sound, 0.9f + 0.2f * static_cast<float>((seed >> 4) % 100) / 100.f);
  ma_sound_start(&v.sound);
}

void LveAudio::setRain(float volume) {
  if (!impl->ok || !impl->rainInitialized)
    return;
  impl->rainTarget = std::clamp(volume, 0.f, 1.f);
  impl->rainVolume += (impl->rainTarget - impl->rainVolume) * 0.05f;
  if (impl->rainVolume < 0.002f && impl->rainTarget <= 0.f) {
    if (ma_sound_is_playing(&impl->rain))
      ma_sound_stop(&impl->rain);
    return;
  }
  if (!ma_sound_is_playing(&impl->rain))
    ma_sound_start(&impl->rain);
  ma_sound_set_volume(&impl->rain, impl->rainVolume * 0.7f);
}

} // namespace lve
