#pragma once

#include "life.h"

namespace aquarium {

constexpr int kHistorySize = 5;
struct History {
  std::array<Event, kHistorySize> rows{};
  uint8_t count = 0;
  bool older = false;
};

enum class Recovery { kOk, kTail, kDamaged, kIo };

class Journal {
 public:
  explicit Journal(const char* path) : path_(path) {}
  Recovery load(Tank& state);
  bool append(const Tank& state, const Events& events);
  bool history(unsigned page, History& out) const;
  bool findFish(uint32_t id, Event& out) const;
  uint32_t recordCount() const { return records_; }
  bool copyVerified(const char* temporary_path) const;

 private:
  const char* path_;
  uint32_t records_ = 0;
  uint32_t narrow_records_ = 0;
  bool writable_ = false;
};

}  // namespace aquarium
