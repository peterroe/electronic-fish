#pragma once

#include <array>
#include <cstdint>

#include "life.h"

namespace aquarium {

constexpr int kWidth = 240;
constexpr int kHeight = 240;
constexpr int kPixelCount = kWidth * kHeight;
using Pixel = uint16_t;
enum class Light { kDawn, kDay, kDusk, kNight };

class Scene {
 public:
  void makeBackdrop(Pixel* pixels, Light light = Light::kDay) const;
  void setPopulation(const Tank& tank, Instant now);
  uint32_t fishAt(int x, int y) const;
  void tapWater(int x, int y);
  bool feed();
  void step(float seconds);
  void draw(Pixel* pixels, const Pixel* backdrop) const;
  int pelletsInWater() const;
  unsigned pelletsEaten() const { return eaten_; }

 private:
  struct Fish {
    float x = 0, y = 0, vx = 0, vy = 0, size = 0, phase = 0;
    int facing = 1, palette = 0;
    uint32_t id = 0;
    bool young = false, older = false, male = false;
    Health health = Health::kWell;
    uint8_t tail = 0;
    float markings = 1.0f;
    Temperament mood = Temperament::kBold;
    bool home_right = false;
    ColorGene colors{};
    float tail_phase = phase;
  };
  struct Pellet {
    float x = 0, y = 0, speed = 0, phase = 0;
    bool active = false;
  };
  struct Bite {
    float x = 0, y = 0, life = 0;
  };
  std::array<Fish, kFishLimit> fish_{{
      {100, 102, 24, 3, 1.14f, 0, 1, 0, 1},
      {161, 161, -19, -2, 0.74f, 1.6f, -1, 1, 2},
      {154, 67, -20, 1, 0.54f, 3.4f, -1, 2, 3},
  }};
  bool hungry_ = false;
  Pairing pair_{};
  float ripple_x_ = 0, ripple_y_ = 0, ripple_left_ = 0;
  std::array<Pellet, 18> pellets_{};
  std::array<Bite, 8> bites_{};
  unsigned feedings_ = 0;
  unsigned eaten_ = 0;
  float time_ = 0;
};

}  // namespace aquarium
