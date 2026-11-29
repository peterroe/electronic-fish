#pragma once

#include <array>
#include <cstdint>

namespace aquarium {

using Instant = int64_t;
constexpr Instant kDay = 86400;
constexpr Instant kZone = 8 * 3600;
constexpr Instant kGrowthTime = 14 * kDay;
constexpr Instant kColorTime = 7 * kDay;
constexpr Instant kCourtshipTime = 3 * kDay;
constexpr int kFishLimit = 8;
constexpr int kEventsLimit = 2 * kFishLimit + 4;
using Nickname = std::array<char, 25>;

constexpr int32_t localDay(Instant t) { return (t + kZone) / kDay; }
constexpr Instant localMidnight(int32_t day) { return day * kDay - kZone; }
constexpr int localHour(Instant t) { return (t + kZone) % kDay / 3600; }

enum class Health : uint8_t { kWell, kIll, kCritical, kRecovering };
enum class Temperament : uint8_t { kBold, kCautious, kHomebody };
enum class ColorOrigin : uint8_t { kInherited, kMixed, kNew };

struct ColorGene {
  uint16_t body = 0, accent = 0;
  ColorOrigin origin = ColorOrigin::kInherited;
};

constexpr uint16_t bodyRgb(unsigned r, unsigned g, unsigned b) {
  return ((r & 248) << 8) | ((g & 252) << 3) | (b >> 3);
}

constexpr std::array<uint16_t, 3> kBaseBodyColors{
    bodyRgb(247, 125, 66), bodyRgb(47, 190, 191), bodyRgb(225, 122, 163)};

Temperament temperament(uint32_t seed, uint32_t id);
bool parseNickname(const char* text, Nickname& out);

struct Resident {
  uint32_t id = 0, first_parent = 0, second_parent = 0;
  Instant born = 0;
  int32_t bred_on = 0;
  uint16_t generation = 0;
  uint8_t palette = 0, sex = 0;
  Health health = Health::kWell;
  uint8_t phase_days = 0;
  uint8_t tail = 0;
  bool legacy_growth = false;
  Nickname name{};
  ColorGene colors{};

  bool isMale() const { return sex == 1; }
};

constexpr uint16_t bodyColor(const Resident& fish) {
  return fish.colors.body ? fish.colors.body : kBaseBodyColors[fish.palette];
}

constexpr Instant growingFor(const Resident& fish) {
  return !fish.first_parent ? 0 : fish.legacy_growth ? 3 * kDay : kGrowthTime;
}

struct Pairing {
  Instant due = 0;
  uint32_t first = 0, second = 0;

  bool includes(uint32_t id) const { return due && (id == first || id == second); }
};

struct Tank {
  std::array<Resident, kFishLimit> fish{};
  Instant through = 0;
  uint32_t seed = 0, next_id = 1;
  uint8_t count = 0, missed = 0, cared_run = 0;
  bool fed = false;
  Pairing pair{};
  uint8_t pair_wait = 0;
};

enum class EventKind : uint8_t {
  kAdopted = 1, kFed, kBorn, kAge, kHunger, kIllness,
  kNamed, kColor, kHundredDays, kFirstChild
};
constexpr bool isDeath(EventKind kind) {
  return kind == EventKind::kAge || kind == EventKind::kHunger || kind == EventKind::kIllness;
}

struct Event {
  Instant at = 0;
  EventKind kind = EventKind::kFed;
  Resident fish{};
};

struct Events {
  std::array<Event, kEventsLimit> items{};
  uint8_t count = 0;
  void add(Instant at, EventKind kind, const Resident& fish = {});
};

// The caller advances first, then applies input at that timestamp.
bool advance(Tank& tank, Instant until, Events& events);
bool recordMeal(Tank& tank, Events& events);
bool adopt(Tank& tank, Instant at, uint32_t seed, Events& events);
bool nameFish(Tank& tank, uint32_t id, const Nickname& name, Events& events);
bool hungry(const Tank& tank);

}  // namespace aquarium
