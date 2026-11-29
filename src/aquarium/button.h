#pragma once

#include <cstdint>

namespace aquarium {

class Button {
 public:
  void begin(bool pressed, uint32_t now) {
    raw_ = stable_ = pressed;
    changed_at_ = now;
  }

  bool pressed(bool raw, uint32_t now) {
    if (raw != raw_) {
      raw_ = raw;
      changed_at_ = now;
    }
    if (raw_ == stable_ || now - changed_at_ < 26) return false;
    stable_ = raw_;
    return stable_;
  }

 private:
  uint32_t changed_at_ = 0;
  bool raw_ = false;
  bool stable_ = false;
};

}  // namespace aquarium
