#include "life.h"

#include <algorithm>
#include <iterator>

namespace aquarium {
namespace {

uint32_t mix(uint32_t value) {
  value ^= value >> 16;
  value *= 0x7feb352d;
  value ^= value >> 15;
  value *= 0x846ca68b;
  return value ^ (value >> 16);
}

uint32_t roll(const Tank& tank, int32_t day, uint32_t a, uint32_t b) {
  return mix(tank.seed ^ mix(day) ^ mix(a + 53) ^ mix(b + 173)) % 100;
}

Resident makeFish(Tank& tank, Instant born, uint8_t sex, uint8_t palette, uint8_t tail,
                  const Resident& mother = {}, const Resident& father = {}) {
  const auto id = tank.next_id++;
  return {id, mother.id, father.id, born, 0,
          static_cast<uint16_t>(1 + std::max(mother.generation, father.generation)),
          palette, sex, Health::kWell, 0, tail};
}

void removeFish(Tank& tank, int index, EventKind kind, Events& events) {
  if (tank.pair.includes(tank.fish[index].id)) tank.pair = {};
  events.add(tank.through, kind, tank.fish[index]);
  for (int i = index + 1; i < tank.count; ++i) tank.fish[i - 1] = tank.fish[i];
  tank.fish[--tank.count] = {};
}

int weakness(const Resident& fish, Instant now) {
  if (fish.health == Health::kCritical) return 3;
  if (now - fish.born < 3 * kDay) return 2;
  if (fish.health != Health::kWell || now - fish.born >= 318 * kDay) return 1;
  return 0;
}

struct Risk {
  int onset, mild_recovery, worsening, critical_recovery, death;
};

// Daily rates per thousand. Healthy, well-fed fish have a simulated median near one year.
Risk riskAt(Instant age) {
  const auto days = age / kDay;
  if (days < 180) return {1, 450, 8, 200, 3};
  if (days < 260) return {5, 370, 25, 165, 20};
  if (days < 318) return {19, 262, 100, 110, 90};
  if (days < 377) return {45, 158, 180, 75, 175};
  if (days < 438) return {62, 110, 245, 60, 220};
  return {85, 85, 270, 45, 265};
}

void setHealth(Resident& fish, Health health) {
  fish.health = health;
  fish.phase_days = 0;
}

void updateHealth(Tank& tank, bool fed, Events& events) {
  const auto day = localDay(tank.through);
  for (int i = tank.count - 1; i >= 0; --i) {
    auto& f = tank.fish[i];
    const auto risk = riskAt(tank.through - f.born);
    const int chance = mix(tank.seed ^ mix(day ^ 0x5c5a) ^ mix(f.id ^ 0x9715)) % 1000;
    const auto recovery = [fed](int rate) { return fed ? rate : rate * 3 / 4; };
    const auto harm = [fed](int rate) { return fed ? rate : rate * 5 / 4; };
    switch (f.health) {
      case Health::kWell:
        if (chance < harm(risk.onset)) setHealth(f, Health::kIll);
        break;
      case Health::kIll: {
        const int recover = recovery(risk.mild_recovery);
        if (chance < recover) setHealth(f, Health::kRecovering);
        else if (chance < recover + harm(risk.worsening)) setHealth(f, Health::kCritical);
        break;
      }
      case Health::kCritical: {
        const int recover = recovery(risk.critical_recovery);
        f.phase_days = std::min(2, f.phase_days + 1);
        if (chance < recover) setHealth(f, Health::kRecovering);
        else if (f.phase_days >= 2 && chance < recover + harm(risk.death))
          removeFish(tank, i, EventKind::kIllness, events);
        break;
      }
      case Health::kRecovering:
        if (fed && ++f.phase_days >= 2) setHealth(f, Health::kWell);
        break;
    }
  }
}

bool hungerCheck(Tank& tank, Events& events) {
  if (tank.fed || tank.missed == 0 || tank.count == 0) return false;
  if (tank.missed >= 3) {
    while (tank.count) removeFish(tank, 0, EventKind::kHunger, events);
    return true;
  }
  int weakest = 0;
  for (int i = 1; i < tank.count; ++i) {
    const auto& a = tank.fish[i];
    const auto& b = tank.fish[weakest];
    const int w = weakness(a, tank.through), v = weakness(b, tank.through);
    if (w > v || (w == v && a.born < b.born)) weakest = i;
  }
  const auto& fish = tank.fish[weakest];
  if (tank.missed == 1 &&
      roll(tank, localDay(tank.through), fish.id, 0) >=
          (weakness(fish, tank.through) ? 40u : 15u)) return false;
  removeFish(tank, weakest, EventKind::kHunger, events);
  return true;
}

Resident* findResident(Tank& tank, uint32_t id) {
  for (int i = 0; i < tank.count; ++i)
    if (tank.fish[i].id == id) return &tank.fish[i];
  return nullptr;
}

ColorGene newbornColors(const Resident& base, const Resident& other, uint32_t genes) {
  constexpr unsigned kNewColorChance = 2;
  constexpr unsigned kMixedColorChance = 8;
  constexpr uint16_t kNovel[]{
      bodyRgb(230, 204, 73), bodyRgb(136, 202, 105), bodyRgb(86, 133, 226),
      bodyRgb(174, 116, 223), bodyRgb(225, 233, 207), bodyRgb(225, 76, 103),
  };
  const auto variation = mix(genes ^ 0xbf928c2d);
  const auto roll = variation % 100;
  if (roll < kNewColorChance) {
    const auto start = mix(variation ^ 0x29ac) % std::size(kNovel);
    for (unsigned offset = 0; offset < std::size(kNovel); ++offset) {
      const auto candidate = kNovel[(start + offset) % std::size(kNovel)];
      if (candidate != bodyColor(base) && candidate != base.colors.accent &&
          candidate != bodyColor(other) && candidate != other.colors.accent) {
        return {candidate, 0, ColorOrigin::kNew};
      }
    }
  } else if (roll < kNewColorChance + kMixedColorChance) {
    auto primary = bodyColor(base), accent = bodyColor(other);
    if (primary == accent && other.colors.accent) accent = other.colors.accent;
    if (primary == accent && base.colors.accent) primary = base.colors.accent;
    if (primary != accent) return {primary, accent, ColorOrigin::kMixed};
  }
  return {base.colors.body, base.colors.accent, ColorOrigin::kInherited};
}

bool advancePairing(Tank& tank, Events& events) {
  const int32_t day = localDay(tank.through);
  if (tank.pair.due) {
    if (tank.through < tank.pair.due) return false;
    auto* first = findResident(tank, tank.pair.first);
    auto* second = findResident(tank, tank.pair.second);
    tank.pair = {};
    if (!first || !second || tank.count >= kFishLimit || hungry(tank) ||
        first->health == Health::kCritical || second->health == Health::kCritical) return true;
    const bool first_fry = !first->bred_on, second_fry = !second->bred_on;
    first->bred_on = second->bred_on = day;
    const Resident* parents[] = {first, second};
    const uint32_t genes = mix(tank.seed ^ mix(tank.next_id));
    const auto color_side = (genes >> 1) & 1;
    auto child = makeFish(tank, tank.through, genes & 1, parents[color_side]->palette,
                          parents[1 - color_side]->tail, *first, *second);
    child.colors = newbornColors(*parents[color_side], *parents[1 - color_side], genes);
    tank.fish[tank.count++] = child;
    events.add(tank.through, EventKind::kBorn, child);
    if (first_fry) events.add(tank.through, EventKind::kFirstChild, *first);
    if (second_fry) events.add(tank.through, EventKind::kFirstChild, *second);
    return true;
  }

  const auto wait = tank.pair_wait;
  if (tank.count >= kFishLimit || tank.cared_run < 2 || hungry(tank)) {
    tank.pair_wait = 0;
    return wait != 0;
  }
  Resident* parents[2]{};
  for (int i = 0; i < tank.count; ++i) {
    auto& fish = tank.fish[i];
    if (fish.health != Health::kWell || tank.through - fish.born < growingFor(fish) ||
        day - fish.bred_on < 3) continue;
    auto*& best = parents[fish.sex];
    if (!best || fish.bred_on < best->bred_on) best = &fish;
  }
  if (!parents[0] || !parents[1]) {
    tank.pair_wait = 0;
    return wait != 0;
  }
  if (wait < 2 && roll(tank, day, parents[0]->id, parents[1]->id) >= 45) {
    ++tank.pair_wait;
    return true;
  }
  tank.pair_wait = 0;
  tank.pair = {tank.through + kCourtshipTime, parents[0]->id, parents[1]->id};
  return true;
}

}  // namespace

Temperament temperament(uint32_t seed, uint32_t id) {
  const auto value = id >= 1 && id <= 3 ? (mix(seed) % 3 + id - 1) :
      mix(seed ^ mix(id ^ 0x349e));
  return static_cast<Temperament>(value % 3);
}

bool parseNickname(const char* text, Nickname& out) {
  Nickname name{};
  const auto* p = reinterpret_cast<const unsigned char*>(text);
  if (*p == ' ') return false;
  unsigned count = 0, length = 0;
  while (*p) {
    if (++count > 8) return false;
    const unsigned c = *p;
    const auto continuation = [](unsigned b) { return (b & 0xc0) == 0x80; };
    unsigned size = 1;
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '_') {
      if (c == ' ' && !p[1]) return false;
    } else if (c >= 0xe4 && c <= 0xe9 && continuation(p[1]) && continuation(p[2])) {
      const unsigned cp = ((c & 15) << 12) | ((p[1] & 63) << 6) | (p[2] & 63);
      if (cp < 0x4e00 || cp > 0x9fff) return false;
      size = 3;
    } else {
      return false;
    }
    for (unsigned i = 0; i < size; ++i) name[length++] = *p++;
  }
  out = name;
  return true;
}

void Events::add(Instant at, EventKind kind, const Resident& fish) {
  if (count < items.size()) items[count++] = {at, kind, fish};
}

bool hungry(const Tank& tank) { return tank.missed && !tank.fed; }

bool advance(Tank& tank, Instant until, Events& events) {
  if (until <= tank.through) return false;
  bool changed = false;
  while (tank.count && tank.through < until) {
    const auto midnight = localMidnight(localDay(tank.through));
    const auto noon = midnight + 12 * 3600;
    const auto evening = midnight + 20 * 3600;
    const auto boundary = tank.through < noon ? noon :
        (tank.through < evening ? evening : midnight + kDay);
    const Instant next = std::min(until, boundary);
    tank.through = next;
    if (next == midnight + kDay) {
      for (int i = 0; i < tank.count; ++i) {
        const auto& fish = tank.fish[i];
        const auto age = next - fish.born;
        if (fish.first_parent && !fish.legacy_growth && age >= kColorTime && age < kColorTime + kDay)
          events.add(next, EventKind::kColor, fish);
        if (age >= 100 * kDay && age < 101 * kDay)
          events.add(next, EventKind::kHundredDays, fish);
      }
      updateHealth(tank, tank.fed, events);
      if (tank.fed) {
        tank.missed = 0;
        tank.cared_run = std::min(2, tank.cared_run + 1);
      } else {
        tank.missed = std::min(3, tank.missed + 1);
        tank.cared_run = 0;
      }
      tank.fed = false;
      changed = true;
    } else if (next == noon) {
      changed = advancePairing(tank, events) || changed;
    } else if (next == evening) {
      changed = hungerCheck(tank, events) || changed;
    }
  }
  tank.through = until;
  return changed;
}

bool recordMeal(Tank& tank, Events& events) {
  if (!tank.count || tank.fed) return false;
  tank.fed = true;
  tank.missed = 0;
  events.add(tank.through, EventKind::kFed);
  return true;
}

bool nameFish(Tank& tank, uint32_t id, const Nickname& name, Events& events) {
  auto* fish = findResident(tank, id);
  Nickname validated;
  if (!fish || name.back() || !parseNickname(name.data(), validated) || name != validated) return false;
  if (fish->name != name) {
    fish->name = name;
    events.add(tank.through, EventKind::kNamed, *fish);
  }
  return true;
}

bool adopt(Tank& tank, Instant at, uint32_t seed, Events& events) {
  if (tank.count || !seed || at < tank.through) return false;
  if (!tank.seed) tank.seed = seed;
  tank.through = at;
  tank.fed = true;
  tank.missed = tank.cared_run = 0;
  tank.pair = {};
  tank.pair_wait = 0;
  for (uint8_t i = 0; i < 3; ++i) {
    // Adoption brings in adults; retain the existing age offset used by the tank.
    const auto fish = makeFish(tank, at - 4 * kDay, i % 2, i, i);
    tank.fish[tank.count++] = fish;
    events.add(at, EventKind::kAdopted, fish);
  }
  return true;
}

}  // namespace aquarium
