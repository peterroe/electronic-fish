#pragma once

#include <cstdint>

namespace aquarium {

struct BatteryStatus {
  int percent = -1;
  bool present = false;
  bool charging = false;
  bool usb = false;
};

constexpr uint32_t kAquariumFrameUs = 16667;
constexpr uint32_t kDimAfterMs = 15000;
constexpr uint32_t kReserveNoticeMs = 2000;
constexpr uint32_t kStandbyWakeMs = 8000;

constexpr bool batteryOnly(const BatteryStatus& battery) {
  return battery.present && !battery.usb && !battery.charging &&
      battery.percent >= 0 && battery.percent <= 100;
}

constexpr bool lowBatteryReserve(const BatteryStatus& battery) {
  return batteryOnly(battery) && battery.percent <= 5;
}

class PowerPolicy {
 public:
  void noteActivity(uint32_t now) { last_activity_ = now; }

  void observeBattery(const BatteryStatus& battery, uint32_t now) {
    if (!lowBatteryReserve(battery)) {
      low_readings_ = 0;
    } else if (low_readings_ < kReserveReadings && ++low_readings_ == kReserveReadings) {
      reserve_since_ = now;
    }
  }

  bool reservePending() const { return low_readings_ == kReserveReadings; }

  bool reserveDue(uint32_t now, bool screen_on) const {
    return reservePending() && (!screen_on || now - reserve_since_ >= kReserveNoticeMs);
  }

  bool canStandby(const BatteryStatus& battery, bool screen_on) const {
    return !screen_on && batteryOnly(battery) && !lowBatteryReserve(battery) &&
        !reservePending();
  }

  bool shouldDim(const BatteryStatus& battery, uint32_t now) const {
    return batteryOnly(battery) && now - last_activity_ >= kDimAfterMs;
  }

 private:
  static constexpr uint8_t kReserveReadings = 3;
  uint8_t low_readings_ = 0;
  uint32_t last_activity_ = 0;
  uint32_t reserve_since_ = 0;
};

}  // namespace aquarium
