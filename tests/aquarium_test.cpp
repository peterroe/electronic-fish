#include "aquarium/aquarium_ui.h"
#include "aquarium/button.h"
#include "aquarium/scene.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <vector>

using namespace aquarium;

namespace {

void advance(Scene& scene, int frames) {
  for (int i = 0; i < frames; ++i) scene.step(0.033f);
}

void writePreview(const char* path, const std::vector<Pixel>& pixels) {
  FILE* file = std::fopen(path, "wb");
  assert(file);
  std::fprintf(file, "P6\n%d %d\n255\n", kWidth, kHeight);
  for (const Pixel pixel : pixels) {
    const unsigned char rgb[] = {
        static_cast<unsigned char>(((pixel >> 11) & 31) * 255 / 31),
        static_cast<unsigned char>(((pixel >> 5) & 63) * 255 / 63),
        static_cast<unsigned char>((pixel & 31) * 255 / 31),
    };
    assert(std::fwrite(rgb, 1, sizeof(rgb), file) == sizeof(rgb));
  }
  assert(std::fclose(file) == 0);
}

}  // namespace

int main(int argc, char** argv) {
  AquariumUi ui;
  ui.noteInteraction(400);
  assert(ui.tankHeaderVisible(5399));
  assert(!ui.tankHeaderVisible(5400));
  assert(!ui.tankHeaderVisible(30000));
  ui.noteInteraction(30001);
  assert(ui.tankHeaderVisible(30001));
  ui.hideTankHeader();
  assert(!ui.tankHeaderVisible(30002));
  ui.noteInteraction(UINT32_MAX - 2499);
  assert(ui.tankHeaderVisible(2499));
  assert(!ui.tankHeaderVisible(2500));
  assert(!ui.tankHeaderVisible(UINT32_MAX - 2499));

  PowerPolicy power;
  const BatteryStatus normal{42, true, false, false};
  const BatteryStatus above_reserve{6, true, false, false};
  const BatteryStatus low{5, true, false, false};
  const BatteryStatus usb{5, true, true, true};
  const BatteryStatus invalid{};
  power.noteActivity(200);
  assert(!power.shouldDim(normal, 15199) && power.shouldDim(normal, 15200));
  assert(!power.shouldDim(usb, 15200));
  assert(power.canStandby(normal, false) && !power.canStandby(normal, true));
  assert(power.canStandby(above_reserve, false));
  assert(!power.canStandby(usb, false) && !power.canStandby(invalid, false) &&
         !power.canStandby(low, false));
  power.observeBattery(low, 10);
  power.observeBattery(low, 5010);
  assert(!power.reservePending());
  power.observeBattery(usb, 10010);
  assert(!power.reservePending());
  power.observeBattery(low, 15010);
  power.observeBattery(low, 20010);
  power.observeBattery(low, 25010);
  assert(power.reservePending() && power.reserveDue(25010, false));
  assert(!power.reserveDue(27009, true) && power.reserveDue(27010, true));
  power.observeBattery(invalid, 27011);
  assert(!power.reservePending());

  Button button;
  button.begin(false, 0);
  assert(!button.pressed(true, 10));
  assert(!button.pressed(false, 17));
  assert(!button.pressed(true, 23));
  assert(!button.pressed(true, 48));
  assert(button.pressed(true, 49));
  assert(!button.pressed(true, 1000));
  assert(!button.pressed(false, 1001));
  assert(!button.pressed(false, 1030));
  assert(!button.pressed(true, 1050));
  assert(button.pressed(true, 1080));

  Scene scene;
  std::vector<Pixel> backdrop(kPixelCount), idle(kPixelCount), frame(kPixelCount);
  scene.makeBackdrop(backdrop.data());
  scene.draw(idle.data(), backdrop.data());
  advance(scene, 24);
  scene.draw(frame.data(), backdrop.data());
  assert(idle != frame);
  if (argc > 1) writePreview(argv[1], idle);

  Scene control = scene;
  assert(scene.feed());
  assert(scene.pelletsInWater() == 6);
  advance(scene, 18);
  advance(control, 18);
  scene.draw(frame.data(), backdrop.data());
  control.draw(idle.data(), backdrop.data());
  assert(!std::equal(frame.begin(), frame.begin() + 16 * kWidth, idle.begin()));
  if (argc > 2) writePreview(argv[2], frame);
  advance(scene, 120);
  assert(scene.pelletsEaten() > 0);
  advance(scene, 400);
  assert(scene.pelletsInWater() == 0);

  Scene crowded;
  assert(crowded.feed() && crowded.feed() && crowded.feed());
  assert(crowded.pelletsInWater() == 18 && !crowded.feed());
  advance(crowded, 400);
  assert(crowded.pelletsInWater() == 0);
  assert(crowded.feed());

  Scene full;
  Tank population;
  population.count = kFishLimit;
  constexpr Instant now = 1795860000;
  for (int i = 0; i < population.count; ++i) {
    const auto born = now - (i % 4) * kDay;
    population.fish[i] = {static_cast<uint32_t>(20 + i), 1, 2, born, 0, 2,
                          static_cast<uint8_t>(i % 3), static_cast<uint8_t>(i % 2),
                          Health::kWell, 0, static_cast<uint8_t>((i + 1) % 3)};
  }
  full.setPopulation(population, now);
  std::vector<Pixel> night(kPixelCount);
  full.makeBackdrop(night.data(), Light::kNight);
  assert(backdrop != night);
  full.draw(frame.data(), night.data());
  advance(full, 30);
  full.draw(idle.data(), night.data());
  assert(frame != idle && frame != night);

  Scene partners, independent;
  Tank adults;
  Events adopted;
  assert(adopt(adults, now, 7, adopted));
  independent.setPopulation(adults, now);
  adults.pair = {now + kCourtshipTime, 1, 2};
  partners.setPopulation(adults, now);
  advance(partners, 160);
  advance(independent, 160);
  partners.draw(idle.data(), backdrop.data());
  independent.draw(frame.data(), backdrop.data());
  assert(frame != idle);
  if (argc > 3) writePreview(argv[3], idle);

  Scene infant, adult;
  Tank growing;
  growing.count = 1;
  growing.fish[0] = population.fish[0];
  infant.setPopulation(growing, now);
  adult.setPopulation(growing, now + kGrowthTime);
  infant.draw(frame.data(), backdrop.data());
  adult.draw(idle.data(), backdrop.data());
  assert(frame != idle);
  if (argc > 4) writePreview(argv[4], frame);

  Scene female, male;
  Tank appearance = growing;
  female.setPopulation(appearance, now);
  appearance.fish[0].sex = 1;
  male.setPopulation(appearance, now);
  female.draw(idle.data(), backdrop.data());
  male.draw(frame.data(), backdrop.data());
  assert(frame == idle);  // The dorsal fin changes as the fish grows.
  male.setPopulation(appearance, now + kGrowthTime);
  appearance.fish[0].sex = 0;
  female.setPopulation(appearance, now + kGrowthTime);
  female.draw(idle.data(), backdrop.data());
  male.draw(frame.data(), backdrop.data());
  assert(frame != idle);
  if (argc > 6) writePreview(argv[6], idle);
  if (argc > 7) writePreview(argv[7], frame);

  const auto base_image = idle;
  appearance.fish[0].colors = {kBaseBodyColors[0], kBaseBodyColors[1], ColorOrigin::kMixed};
  female.setPopulation(appearance, now + kGrowthTime);
  female.draw(idle.data(), backdrop.data());
  assert(idle != base_image);
  if (argc > 8) writePreview(argv[8], idle);
  appearance.fish[0].colors = {bodyRgb(230, 204, 73), 0, ColorOrigin::kNew};
  female.setPopulation(appearance, now + kGrowthTime);
  female.draw(frame.data(), backdrop.data());
  assert(frame != base_image && frame != idle);
  if (argc > 9) writePreview(argv[9], frame);

  Scene rippling, quiet;
  rippling.setPopulation(adults, now);
  quiet.setPopulation(adults, now);
  rippling.tapWater(110, 118);
  rippling.draw(frame.data(), backdrop.data());
  quiet.draw(idle.data(), backdrop.data());
  assert(frame != idle);
  advance(rippling, 8);
  advance(quiet, 8);
  rippling.draw(frame.data(), backdrop.data());
  quiet.draw(idle.data(), backdrop.data());
  assert(frame != idle);
  if (argc > 5) writePreview(argv[5], frame);
  advance(rippling, 32);
  advance(quiet, 32);
  rippling.draw(frame.data(), backdrop.data());
  quiet.draw(idle.data(), backdrop.data());
  assert(frame != idle);  // The fish still react after the local shimmer fades.

  Scene empty;
  empty.setPopulation(Tank{}, now);
  Scene empty_control;
  empty_control.setPopulation(Tank{}, now);
  empty.tapWater(120, 110);
  for (int i = 0; i <= 28; ++i) {
    empty.draw(frame.data(), backdrop.data());
    empty_control.draw(idle.data(), backdrop.data());
    unsigned changed = 0;
    for (int index = 0; index < kPixelCount; ++index) {
      if (frame[index] == idle[index]) continue;
      ++changed;
      assert(std::abs(index % kWidth - 120) <= 24);
      assert(std::abs(index / kWidth - 110) <= 11);
    }
    if (i == 0 || i == 8) assert(changed > 0);
    if (i >= 25) assert(changed == 0);
    advance(empty, 1);
    advance(empty_control, 1);
  }
  empty.tapWater(0, 24);
  empty.draw(frame.data(), backdrop.data());
  advance(empty, 6);
  empty.tapWater(kWidth - 1, kHeight - 1);
  empty.draw(frame.data(), backdrop.data());
  std::puts("Aquarium: animation, pairing, growth, ripples, eight residents and feeding passed");
}
