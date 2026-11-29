#pragma once

#include "keeper.h"
#include "power_policy.h"
#include "scene.h"

namespace aquarium {

class AquariumUi {
 public:
  void noteInteraction(uint32_t now) {
    last_interaction_ = now;
    header_visible_ = true;
  }
  void hideTankHeader() { header_visible_ = false; }
  bool tankHeaderVisible(uint32_t now) {
    if (now - last_interaction_ >= kHeaderTimeoutMs) header_visible_ = false;
    return page_ == Page::kTank && header_visible_;
  }
  void paint(Pixel* pixels, const KeeperView& view, const BatteryStatus& battery,
             uint32_t now, bool reserve_notice);
  void tap(int x, int y, const KeeperView& view, Scene& scene, uint32_t now);

 private:
  static constexpr uint32_t kHeaderTimeoutMs = 5000;
  enum class Page { kTank, kDiary, kFish, kName };
  Page page_ = Page::kTank;
  Page fish_back_ = Page::kTank;
  Resident selected_{};
  Instant selected_death_ = 0;
  unsigned diary_page_ = 0;
  uint32_t last_interaction_ = 0;
  bool header_visible_ = true;
};

}  // namespace aquarium
