#include "aquarium/journal.h"
#include "aquarium/life.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>

using namespace aquarium;

namespace {

constexpr auto kStart = localMidnight(20800);
constexpr auto kEvening = 20 * 3600;

Tank starter(uint32_t seed) {
  Tank tank;
  Events events;
  assert(adopt(tank, kStart + 654, seed, events));
  assert(tank.count == 3 && tank.fed && events.count == 3);
  return tank;
}

Events tick(Tank& tank, Instant t) {
  Events events;
  advance(tank, t, events);
  return events;
}

void feed(Tank& tank) {
  Events events;
  assert(recordMeal(tank, events) && events.count == 1);
  assert(!recordMeal(tank, events) && events.count == 1);
}

void testHunger() {
  Tank risky;
  for (uint32_t seed = 1; seed <= 100; ++seed) {
    Tank t = starter(seed);
    const auto events = tick(t, kStart + 2 * kDay + kEvening);
    if (events.count && events.items[0].kind == EventKind::kHunger) {
      risky = starter(seed);
      break;
    }
  }
  assert(risky.seed != 0);
  const auto cutoff = kStart + 2 * kDay + kEvening;
  assert(!tick(risky, cutoff - 1).count && hungry(risky) && risky.missed == 1);
  Tank rescued = risky, repeat = risky;
  feed(rescued);
  assert(!tick(rescued, cutoff).count && rescued.count == 3 && !hungry(rescued));
  auto late = tick(risky, cutoff);
  auto repeat_events = tick(repeat, cutoff);
  assert(late.count == 1 && risky.count == 2);
  assert(repeat_events.items[0].fish.id == late.items[0].fish.id);
  assert(!tick(risky, cutoff + 10).count);
  feed(risky);
  assert(risky.count == 2);
  const unsigned old_id = risky.next_id;
  const auto offline = tick(risky, cutoff + 80 * kDay);
  assert(risky.count == 0 && offline.count == 2);
  Events adopted;
  assert(adopt(risky, risky.through, 2, adopted));
  assert(risky.fish[0].id == old_id && risky.seed == repeat.seed);
}

void testBirth() {
  bool saw_birth = false;
  for (uint32_t seed : {3u, 7u, 17u, 21u}) {
    Tank tank = starter(seed);
    for (int day = 1; day <= 35; ++day) {
      tick(tank, kStart + day * kDay + 3600);
      if (!tank.count) break;
      feed(tank);
      const auto noon = kStart + day * kDay + 12 * 3600;
      const auto prior_pair = tank.pair;
      const auto events = tick(tank, noon);
      if (!prior_pair.due && tank.pair.due) {
        assert(noon + kCourtshipTime == tank.pair.due && events.count == 0);
      }
      unsigned births = 0;
      for (int i = 0; i < events.count; ++i) {
        const auto& event = events.items[i];
        if (event.kind != EventKind::kBorn) continue;
        saw_birth = true;
        ++births;
        const auto& f = event.fish;
        assert(day >= 5 && f.generation >= 2 && growingFor(f) == 14 * kDay);
        assert(prior_pair.due == f.born && prior_pair.first == f.first_parent && prior_pair.second == f.second_parent);
        const Resident* first = nullptr;
        const Resident* second = nullptr;
        for (int j = 0; j < tank.count; ++j) {
          const auto& parent = tank.fish[j];
          if (parent.id == f.first_parent) first = &parent;
          if (parent.id == f.second_parent) second = &parent;
          if (parent.id == f.first_parent || parent.id == f.second_parent) {
            assert(parent.bred_on == localDay(tank.through));
            assert(f.born - parent.born >= growingFor(parent));
          }
        }
        assert(first && second);
        assert((f.palette == first->palette && f.tail == second->tail) ||
               (f.palette == second->palette && f.tail == first->tail));
      }
      assert(tank.count <= kFishLimit && births <= 1);
    }
  }
  assert(saw_birth);
}

Events deliver(Tank& tank) {
  const auto noon = kStart + 12 * 3600;
  tank.through = noon - 1;
  tank.pair = {noon, tank.fish[0].id, tank.fish[1].id};
  const auto events = tick(tank, noon);
  assert(events.count && events.items[0].kind == EventKind::kBorn);
  return events;
}

void testColorMutation() {
  std::array<unsigned, 3> counts{};
  bool inherited_mixed = false, inherited_new = false;
  for (uint32_t seed = 1; seed <= 4096; ++seed) {
    auto tank = starter(seed);
    tank.count = 2;
    const auto a = bodyColor(tank.fish[0]), b = bodyColor(tank.fish[1]);
    const auto events = deliver(tank);
    const auto& baby = events.items[0].fish;
    ++counts[static_cast<unsigned>(baby.colors.origin)];
    if (baby.colors.origin == ColorOrigin::kMixed) {
      assert((baby.colors.body == a && baby.colors.accent == b) ||
             (baby.colors.body == b && baby.colors.accent == a));
    } else if (baby.colors.origin == ColorOrigin::kNew) {
      assert(bodyColor(baby) != a && bodyColor(baby) != b && !baby.colors.accent);
    } else {
      assert(bodyColor(baby) == a || bodyColor(baby) == b);
    }

    if (seed > 200) continue;
    auto same = starter(seed);
    same.count = 2;
    same.fish[1].palette = same.fish[0].palette;
    assert(deliver(same).items[0].fish.colors.origin != ColorOrigin::kMixed);

    auto descendants = starter(seed);
    descendants.count = 2;
    descendants.fish[0].colors = {a, b, ColorOrigin::kMixed};
    descendants.fish[1].colors = {bodyRgb(230, 204, 73), 0, ColorOrigin::kNew};
    const auto inherited = deliver(descendants).items[0].fish.colors;
    if (inherited.origin == ColorOrigin::kInherited) {
      inherited_mixed |= inherited.body == a && inherited.accent == b;
      inherited_new |= inherited.body == descendants.fish[1].colors.body && !inherited.accent;
    }
  }
  assert(counts[1] >= 265 && counts[1] <= 390);
  assert(counts[2] >= 55 && counts[2] <= 110);
  assert(inherited_mixed && inherited_new);
  std::printf("Birth colors: %u inherited, %u mixed, %u new (4096 simulations)\n",
              counts[0], counts[1], counts[2]);
}

void testLifespanAndRecovery() {
  std::array<unsigned, 1024> lifetimes{};
  bool saw_recovery = false;
  for (uint32_t seed = 1; seed <= lifetimes.size(); ++seed) {
    Tank t = starter(seed);
    t.count = 1;
    const auto born = t.fish[0].born;
    for (int days = 1; days <= 800; ++days) {
      const auto previous_health = t.fish[0].health;
      const auto critical_days = t.fish[0].phase_days;
      const auto events = tick(t, kStart + days * kDay);
      if (!t.count) {
        assert(events.count && events.items[events.count - 1].kind == EventKind::kIllness);
        assert(previous_health == Health::kCritical && critical_days >= 1);
        lifetimes[seed - 1] = (t.through - born) / kDay;
        break;
      }
      if (previous_health == Health::kRecovering && t.fish[0].health == Health::kWell)
        saw_recovery = true;
      feed(t);
    }
    assert(lifetimes[seed - 1]);
  }
  std::sort(lifetimes.begin(), lifetimes.end());
  const auto median = lifetimes[lifetimes.size() / 2];
  assert(saw_recovery && median >= 345 && median <= 395);
  assert(lifetimes[lifetimes.size() / 4] < 365 && lifetimes[3 * lifetimes.size() / 4] > 390);
  std::printf("Fed daily: lifespan P25=%u median=%u P75=%u days (%zu simulations)\n",
              lifetimes[lifetimes.size() / 4], median,
              lifetimes[3 * lifetimes.size() / 4], lifetimes.size());
}

void writeLegacy(const char* path, const Tank& tank, unsigned version = 1) {
  std::array<uint8_t, 2048> record{};
  const unsigned size = version >= 4 ? 2048 : 1024;
  unsigned pos = 0;
  const auto put = [&](uint64_t val, unsigned size) {
    for (unsigned i = 0; i < size; ++i) record[pos++] = val >> (i * 8);
  };
  const auto legacyFish = [&](const Resident& fish) {
    put(fish.id, 4); put(fish.first_parent, 4); put(fish.second_parent, 4);
    put(fish.born, 8);
    if (version >= 2) {
      put(static_cast<uint8_t>(fish.health), 1); put(fish.phase_days, 1);
      if (version >= 3) {
        put(fish.tail, 1); put(fish.legacy_growth, 1); put(0, 4);
      } else {
        put(0, 6);
      }
    } else {
      put(fish.born + 21 * kDay, 8);
    }
    put(fish.bred_on, 4);
    put(fish.generation, 2); put(fish.palette, 1); put(fish.sex, 1);
    if (version >= 4)
      for (char c : fish.name) put(static_cast<uint8_t>(c), 1);
  };
  put(0x30514641 + (version << 24), 4); put(1, 4); put(tank.through, 8);
  put(tank.seed, 4); put(tank.next_id, 4);
  put(tank.count, 1); put(tank.missed, 1); put(tank.cared_run, 1);
  put(tank.fed, 1); put(tank.count, 1);
  for (int i = 0; i < tank.count; ++i) legacyFish(tank.fish[i]);
  for (int i = 0; i < tank.count; ++i) {
    put(tank.through, 8); put(static_cast<uint8_t>(EventKind::kAdopted), 1);
    legacyFish(tank.fish[i]);
  }
  if (version >= 3) {
    put(tank.pair.due, 8); put(tank.pair.first, 4); put(tank.pair.second, 4); put(tank.pair_wait, 1);
  }
  uint32_t crc = ~0u;
  for (pos = 0; pos < size - 4; ++pos) {
    crc ^= record[pos];
    for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320u & -(crc & 1));
  }
  put(~crc, 4);
  auto* file = std::fopen(path, "wb");
  assert(file && std::fwrite(record.data(), 1, size, file) == size);
  assert(std::fclose(file) == 0);
}

void testMutationArchive() {
  char file[] = "/tmp/aquarium-color-XXXXXX";
  const int fd = mkstemp(file);
  assert(fd >= 0 && close(fd) == 0);
  Tank old = starter(12);
  assert(parseNickname("Blue", old.fish[1].name));
  writeLegacy(file, old, 4);
  Journal log(file);
  Tank tank;
  assert(log.load(tank) == Recovery::kOk && tank.fish[1].name == old.fish[1].name);
  assert(bodyColor(tank.fish[1]) == kBaseBodyColors[1] && !tank.fish[1].colors.accent);
  Events birth;
  for (uint32_t seed = 1; seed < 200; ++seed) {
    auto candidate = tank;
    candidate.seed = seed;
    auto events = deliver(candidate);
    if (events.items[0].fish.colors.origin != ColorOrigin::kMixed) continue;
    tank = candidate;
    birth = events;
    break;
  }
  assert(birth.count && log.append(tank, birth));
  Tank reloaded;
  assert(log.load(reloaded) == Recovery::kOk && reloaded.count == old.count + 1);
  const auto& colors = reloaded.fish[old.count].colors;
  assert(colors.origin == ColorOrigin::kMixed && colors.body && colors.accent);
  assert(colors.body == birth.items[0].fish.colors.body &&
         colors.accent == birth.items[0].fish.colors.accent);
  Event found;
  assert(log.findFish(reloaded.fish[old.count].id, found) && found.fish.colors.accent == colors.accent);
  History page;
  assert(log.history(1, page) && page.count && page.rows[0].kind == EventKind::kAdopted);
  assert(unlink(file) == 0);
}

void testLegacyUpgrade() {
  char file[] = "/tmp/aquarium-legacy-XXXXXX";
  const int fd = mkstemp(file);
  assert(fd >= 0 && close(fd) == 0);
  const Tank old = starter(17);
  writeLegacy(file, old);
  Journal log(file);
  Tank saved;
  History archive;
  assert(log.load(saved) == Recovery::kOk && saved.count == old.count);
  assert(log.history(0, archive) && archive.count == old.count);
  for (int i = 0; i < old.count; ++i) {
    assert(saved.fish[i].id == old.fish[i].id && saved.fish[i].born == old.fish[i].born);
    assert(saved.fish[i].health == Health::kWell);
  }
  for (int day = 1; day <= 33; ++day) {
    const auto events = tick(saved, kStart + day * kDay);
    for (int j = 0; j < events.count; ++j) assert(!isDeath(events.items[j].kind));
    feed(saved);
  }
  saved.fish[0].health = Health::kCritical;
  saved.fish[0].phase_days = 1;
  assert(log.append(saved, {}));
  Tank reopened;
  assert(log.load(reopened) == Recovery::kOk && reopened.count == saved.count);
  assert(reopened.fish[0].health == Health::kCritical && reopened.fish[0].phase_days == 1);
  assert(log.history(0, archive) && archive.count == old.count);
  assert(unlink(file) == 0);
}

void testPairingArchive() {
  char file[] = "/tmp/aquarium-pair-XXXXXX";
  const int fd = mkstemp(file);
  assert(fd >= 0 && close(fd) == 0);
  auto old = starter(7);
  old.fish[2].health = Health::kRecovering;
  old.fish[2].phase_days = 1;
  writeLegacy(file, old, 2);
  Journal log(file);
  Tank tank;
  assert(log.load(tank) == Recovery::kOk && tank.count == old.count && !tank.pair.due);
  assert(tank.fish[2].health == Health::kRecovering && tank.fish[2].phase_days == 1);
  assert(tank.fish[2].tail == old.fish[2].palette && tank.fish[2].legacy_growth);
  for (int day = 1; day <= 4 && !tank.pair.due; ++day) {
    tick(tank, kStart + day * kDay + 3600);
    feed(tank);
    const auto events = tick(tank, kStart + day * kDay + 12 * 3600);
    assert(!events.count && tank.count == 3);
  }
  const auto pair = tank.pair;
  assert(pair.due && log.append(tank, {}));

  Tank restored;
  assert(log.load(restored) == Recovery::kOk && restored.count == 3);
  assert(restored.pair.first == pair.first && restored.pair.second == pair.second &&
         restored.pair.due == pair.due);
  Tank neglected = restored;
  assert(tick(neglected, pair.due).count <= 1 && !neglected.pair.due);
  assert(neglected.count <= 3);
  for (auto t = localMidnight(localDay(restored.through) + 1); t < pair.due; t += kDay) {
    assert(!tick(restored, t).count);
    feed(restored);
  }
  assert(!tick(restored, pair.due - 1).count && restored.count == 3);
  const auto birth = tick(restored, pair.due);
  assert(!restored.pair.due && restored.count == 4 && birth.count == 3);
  assert(birth.items[1].kind == EventKind::kFirstChild && birth.items[1].fish.id == pair.first);
  assert(birth.items[2].kind == EventKind::kFirstChild && birth.items[2].fish.id == pair.second);
  assert(birth.items[0].kind == EventKind::kBorn && log.append(restored, birth));
  assert(!tick(restored, pair.due).count);
  History history;
  assert(log.history(0, history) && history.count == kHistorySize);
  assert(history.rows[2].fish.tail == birth.items[0].fish.tail);
  assert(unlink(file) == 0);
}

void testNamesAndMilestones() {
  char file[] = "/tmp/aquarium-diary-XXXXXX";
  const int fd = mkstemp(file);
  assert(fd >= 0 && close(fd) == 0);
  Tank old = starter(12);
  old.fish[0].born = kStart - 99 * kDay - 3600;
  auto& fry = old.fish[2];
  fry.id = 4; fry.first_parent = 1; fry.second_parent = 2; fry.generation = 2;
  fry.born = kStart - 6 * kDay - 3600;
  fry.palette = 1; fry.tail = 2;
  old.next_id = 5;
  writeLegacy(file, old, 3);
  Journal log(file);
  Tank tank;
  assert(log.load(tank) == Recovery::kOk && tank.fish[2].tail == 2);
  assert(temperament(tank.seed, 1) != temperament(tank.seed, 2));
  assert(temperament(tank.seed, 2) != temperament(tank.seed, 3));
  assert(temperament(tank.seed, 3) != temperament(tank.seed, 1));
  Nickname name;
  assert(!parseNickname(" too-long", name) && !parseNickname("123456789", name));
  assert(!parseNickname("\xe4\xb8", name));
  assert(parseNickname("\xe5\xb0\x8f\xe8\x93\x9d", name));  // UTF-8 nickname
  Events change;
  assert(!nameFish(tank, 99, name, change));
  assert(nameFish(tank, 1, name, change) && change.count == 1);
  assert(nameFish(tank, 1, name, change) && change.count == 1);
  assert(log.append(tank, change));
  const auto midnight = kStart + kDay;
  const auto events = tick(tank, midnight);
  assert(events.count == 2 && events.items[0].kind == EventKind::kHundredDays);
  assert(events.items[0].fish.name == name && events.items[1].kind == EventKind::kColor);
  assert(log.append(tank, events));
  Tank restored;
  assert(log.load(restored) == Recovery::kOk && restored.fish[0].name == name);
  assert(!tick(restored, midnight).count);
  feed(restored);
  assert(!tick(restored, midnight + kDay).count);
  History history;
  assert(log.history(0, history) && history.count == kHistorySize && history.older);
  assert(history.rows[1].fish.name == name);
  Event last;
  assert(log.findFish(1, last) && last.kind == EventKind::kHundredDays && last.fish.name == name);
  assert(unlink(file) == 0);
}

void testStorage() {
  char file[] = "/tmp/aquarium-journal-XXXXXX";
  const int fd = mkstemp(file);
  assert(fd >= 0 && close(fd) == 0);
  Journal log(file);
  Tank saved, tank;
  Events history;
  assert(log.load(saved) == Recovery::kOk && !saved.count);
  assert(adopt(tank, kStart + 654, 7, history) && log.append(tank, history));
  history = {};
  assert(advance(tank, kStart + kDay, history));
  assert(recordMeal(tank, history) && log.append(tank, history));
  auto* f = std::fopen(file, "ab");
  assert(f && std::fwrite("torn", 1, 4, f) == 4 && std::fclose(f) == 0);
  assert(log.load(saved) == Recovery::kTail && saved.fed && saved.count == 3);
  History page;
  assert(log.history(0, page) && page.count == 4 && !page.older);
  assert(page.rows[0].kind == EventKind::kFed && page.rows[1].fish.id == 3);
  const auto deaths = tick(saved, kStart + 70 * kDay);
  assert(deaths.count == 3 && log.append(saved, deaths));
  assert(log.load(saved) == Recovery::kOk && saved.count == 0 && saved.next_id == 4);
  assert(log.history(0, page) && page.count == kHistorySize && page.older);
  assert(log.history(1, page) && page.count == 7 - kHistorySize && !page.older);
  Event fish;
  assert(log.findFish(1, fish) && fish.fish.id == 1 && fish.kind == EventKind::kHunger);
  assert(!log.findFish(99, fish));

  f = std::fopen(file, "r+b");
  assert(f && std::fseek(f, -1, SEEK_END) == 0);
  const int last = std::fgetc(f);
  assert(last >= 0 && std::fseek(f, -1, SEEK_END) == 0);
  assert(std::fputc(last ^ 0xff, f) >= 0 && std::fclose(f) == 0);
  assert(log.load(saved) == Recovery::kTail && saved.fed && saved.count == 3);
  f = std::fopen(file, "r+b");
  assert(f && std::fseek(f, 10, SEEK_SET) == 0 && std::fputc(0xff, f) >= 0 &&
         std::fclose(f) == 0);
  assert(log.load(saved) == Recovery::kDamaged && !log.append(tank, history));
  assert(unlink(file) == 0);
}

}  // namespace

int main() {
  testHunger();
  testBirth();
  testColorMutation();
  testLifespanAndRecovery();
  testLegacyUpgrade();
  testPairingArchive();
  testNamesAndMilestones();
  testMutationArchive();
  testStorage();
  std::puts("Aquarium life: feeding, breeding, illness, nicknames, milestones and legacy journal passed");
}
