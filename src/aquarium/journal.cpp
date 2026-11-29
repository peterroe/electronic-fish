#include "journal.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <memory>
#include <unistd.h>

namespace aquarium {
namespace {

constexpr uint32_t kLegacy = 0x31514641;       // AFQ1, little endian
constexpr uint32_t kHealthVersion = 0x32514641;  // AFQ2
constexpr uint32_t kPairVersion = 0x33514641;  // AFQ3
constexpr uint32_t kNameVersion = 0x34514641;  // AFQ4
constexpr uint32_t kMagic = 0x35514641;        // AFQ5
constexpr unsigned kNarrowSize = 1024;
constexpr unsigned kRecordSize = 2048;
constexpr unsigned kNarrowEventLimit = 12;
using Block = std::array<uint8_t, kRecordSize>;
using File = std::unique_ptr<std::FILE, decltype(&std::fclose)>;

bool wideVersion(uint32_t version) {
  return version == kNameVersion || version == kMagic;
}

bool knownVersion(uint32_t version) {
  return version == kLegacy || version == kHealthVersion || version == kPairVersion ||
         wideVersion(version);
}

struct Writer {
  Block& bytes;
  unsigned pos = 0;
  void put(uint64_t value, unsigned size) {
    for (unsigned i = 0; i < size; ++i) {
      bytes[pos++] = value & 255;
      value >>= 8;
    }
  }
  void fish(const Resident& f) {
    put(f.id, 4); put(f.first_parent, 4); put(f.second_parent, 4);
    put(f.born, 8); put(static_cast<uint8_t>(f.health), 1); put(f.phase_days, 1);
    put(f.tail, 1); put(f.legacy_growth, 1);
    put(f.colors.body, 2); put(f.colors.accent, 2); put(f.bred_on, 4);
    put(f.generation, 2); put(f.palette, 1); put(f.sex, 1);
    for (char c : f.name) put(static_cast<uint8_t>(c), 1);
    put(static_cast<uint8_t>(f.colors.origin), 1);
  }
};

struct Reader {
  const Block& bytes;
  unsigned pos = 0;
  uint64_t get(unsigned size) {
    uint64_t value = 0;
    for (unsigned i = 0; i < size; ++i) value |= uint64_t{bytes[pos++]} << (8 * i);
    return value;
  }
  Resident fish(uint32_t version) {
    Resident f;
    f.id = get(4); f.first_parent = get(4); f.second_parent = get(4);
    f.born = get(8);
    if (version == kLegacy) {
      get(8);  // Keep the original birthday, but discard the old fixed expiry.
    } else {
      f.health = static_cast<Health>(get(1)); f.phase_days = get(1);
      if (version == kPairVersion || wideVersion(version)) {
        f.tail = get(1); f.legacy_growth = get(1);
        if (version == kMagic) {
          f.colors.body = get(2); f.colors.accent = get(2);
        } else {
          get(4);
        }
      } else {
        get(6);
      }
    }
    f.bred_on = get(4);
    f.generation = get(2); f.palette = get(1); f.sex = get(1);
    if (version == kLegacy || version == kHealthVersion) {
      f.tail = f.palette;
      f.legacy_growth = true;
    }
    if (wideVersion(version))
      for (char& c : f.name) c = get(1);
    if (version == kMagic) f.colors.origin = static_cast<ColorOrigin>(get(1));
    return f;
  }
};

// The selected colors use the old reserved fields; the origin adds one byte.
constexpr unsigned kFishBytes = 37 + Nickname{}.size();
static_assert(29 + kFishBytes * kFishLimit + (kFishBytes + 9) * kEventsLimit + 17 <
              kRecordSize - 4);

uint32_t crc(const Block& data, unsigned length) {
  uint32_t value = ~0u;
  for (unsigned i = 0; i < length; ++i) {
    value ^= data[i];
    for (int bit = 0; bit < 8; ++bit) value = (value >> 1) ^ (0xedb88320u & -(value & 1));
  }
  return ~value;
}

Block encode(uint32_t seq, const Tank& state, const Events& events) {
  Block b{};
  Writer w{b};
  w.put(kMagic, 4); w.put(seq, 4); w.put(state.through, 8);
  w.put(state.seed, 4); w.put(state.next_id, 4);
  w.put(state.count, 1); w.put(state.missed, 1); w.put(state.cared_run, 1);
  w.put(state.fed, 1); w.put(events.count, 1);
  for (int i = 0; i < state.count; ++i) w.fish(state.fish[i]);
  for (int i = 0; i < events.count; ++i) {
    const auto& event = events.items[i];
    w.put(event.at, 8); w.put(static_cast<uint8_t>(event.kind), 1);
    w.fish(event.fish);
  }
  w.put(state.pair.due, 8); w.put(state.pair.first, 4); w.put(state.pair.second, 4);
  w.put(state.pair_wait, 1);
  w.pos = kRecordSize - 4;
  w.put(crc(b, w.pos), 4);
  return b;
}

bool validFish(const Resident& f, const Tank& s) {
  Nickname parsed;
  const auto& colors = f.colors;
  const bool has_accent = colors.accent != 0;
  const bool valid_colors = colors.origin <= ColorOrigin::kNew &&
      (!has_accent || (colors.body && colors.body != colors.accent)) &&
      (colors.origin != ColorOrigin::kMixed || has_accent) &&
      (colors.origin != ColorOrigin::kNew || (colors.body && !has_accent));
  return f.id && f.id < s.next_id && f.born > 0 && f.born <= s.through &&
         f.health <= Health::kRecovering && f.phase_days <= 2 &&
         f.palette < 3 && f.tail < 3 && f.sex < 2 && f.generation &&
         f.first_parent < f.id && f.second_parent < f.id && valid_colors &&
         !f.name.back() && parseNickname(f.name.data(), parsed) && parsed == f.name;
}

bool decode(const Block& b, unsigned size, uint32_t seq, Tank& state, Events& events) {
  Reader r{b, size - 4};
  if (r.get(4) != crc(b, size - 4)) return false;
  r.pos = 0;
  const auto version = r.get(4);
  if (!knownVersion(version) || wideVersion(version) != (size == kRecordSize) ||
      r.get(4) != seq) return false;
  Tank s;
  s.through = r.get(8);
  s.seed = r.get(4); s.next_id = r.get(4);
  s.count = r.get(1); s.missed = r.get(1); s.cared_run = r.get(1);
  const auto fed = r.get(1);
  const auto count = r.get(1);
  if (s.through <= 0 || !s.seed || !s.next_id || s.count > kFishLimit ||
      s.missed > 3 || s.cared_run > 2 || fed > 1 ||
      count > (wideVersion(version) ? kEventsLimit : kNarrowEventLimit)) return false;
  s.fed = fed;
  for (int i = 0; i < s.count; ++i) {
    s.fish[i] = r.fish(version);
    if (!validFish(s.fish[i], s) ||
        (i && s.fish[i - 1].id >= s.fish[i].id)) return false;
  }
  events.count = count;
  for (int i = 0; i < events.count; ++i) {
    auto& e = events.items[i];
    e.at = r.get(8); e.kind = static_cast<EventKind>(r.get(1)); e.fish = r.fish(version);
    if (e.at <= 0 || e.at > s.through || e.kind < EventKind::kAdopted ||
        e.kind > (version == kLegacy ? EventKind::kHunger :
                  wideVersion(version) ? EventKind::kFirstChild : EventKind::kIllness) ||
        (e.kind != EventKind::kFed && !validFish(e.fish, s))) return false;
  }
  if (version == kPairVersion || wideVersion(version)) {
    s.pair.due = r.get(8); s.pair.first = r.get(4); s.pair.second = r.get(4);
    s.pair_wait = r.get(1);
    if (s.pair_wait > 2) return false;
    if (s.pair.due) {
      if (s.pair_wait || s.pair.due <= s.through ||
          s.pair.due - s.through > kCourtshipTime ||
          (s.pair.due + kZone) % kDay != 12 * 3600) return false;
      bool first = false, second = false;
      for (int i = 0; i < s.count; ++i) {
        first |= s.fish[i].id == s.pair.first && s.fish[i].sex == 0;
        second |= s.fish[i].id == s.pair.second && s.fish[i].sex == 1;
      }
      if (!first || !second) return false;
    } else if (s.pair.first || s.pair.second) {
      return false;
    }
  }
  state = s;
  return true;
}

long recordOffset(uint32_t index, uint32_t narrow_records) {
  const auto narrow = std::min(index, narrow_records);
  return static_cast<long>(narrow) * kNarrowSize +
         static_cast<long>(index - narrow) * kRecordSize;
}

bool readRecord(std::FILE* file, uint32_t seq, uint32_t narrow_records, Block& block,
                Tank& tank, Events& events) {
  const unsigned size = seq <= narrow_records ? kNarrowSize : kRecordSize;
  return std::fseek(file, recordOffset(seq - 1, narrow_records), SEEK_SET) == 0 &&
      std::fread(block.data(), 1, size, file) == size &&
      decode(block, size, seq, tank, events);
}

}  // namespace

Recovery Journal::load(Tank& state) {
  state = {};
  records_ = narrow_records_ = 0;
  writable_ = false;
  File file(std::fopen(path_, "rb"), std::fclose);
  if (!file) {
    if (errno != ENOENT) return Recovery::kIo;
    writable_ = true;
    return Recovery::kOk;
  }
  Block b;
  Tank candidate;
  Events events;
  for (;;) {
    const auto got = std::fread(b.data(), 1, kNarrowSize, file.get());
    if (got < kNarrowSize) {
      if (std::ferror(file.get())) return Recovery::kIo;
      writable_ = true;
      return got ? Recovery::kTail : Recovery::kOk;
    }
    Reader header{b};
    const auto version = header.get(4);
    if (!knownVersion(version) || (!wideVersion(version) && narrow_records_ != records_))
      return Recovery::kDamaged;
    const unsigned size = wideVersion(version) ? kRecordSize : kNarrowSize;
    const unsigned remaining = size - kNarrowSize;
    if (remaining && std::fread(b.data() + kNarrowSize, 1, remaining, file.get()) != remaining) {
      if (std::ferror(file.get())) return Recovery::kIo;
      writable_ = true;
      return Recovery::kTail;
    }
    if (!decode(b, size, records_ + 1, candidate, events)) {
      Reader trailer{b, size - 4};
      if (header.get(4) == records_ + 1 && trailer.get(4) != crc(b, size - 4) &&
          std::fgetc(file.get()) == EOF && !std::ferror(file.get())) {
        writable_ = true;
        return Recovery::kTail;
      }
      return Recovery::kDamaged;
    }
    if (candidate.through < state.through) return Recovery::kDamaged;
    state = candidate;
    if (!wideVersion(version)) ++narrow_records_;
    ++records_;
  }
}

bool Journal::append(const Tank& state, const Events& events) {
  if (!writable_) return false;
  File file(std::fopen(path_, "r+b"), std::fclose);
  if (!file && !records_ && errno == ENOENT) {
    file.reset(std::fopen(path_, "w+b"));
  }
  if (!file) return false;
  const auto offset = recordOffset(records_, narrow_records_);
  if (std::fseek(file.get(), offset, SEEK_SET) != 0) return false;
  const auto b = encode(records_ + 1, state, events);
  Block verify;
  if (std::fwrite(b.data(), 1, b.size(), file.get()) != b.size() ||
      std::fflush(file.get()) != 0 || ::fsync(::fileno(file.get())) != 0 ||
      std::fseek(file.get(), offset, SEEK_SET) != 0 ||
      std::fread(verify.data(), 1, verify.size(), file.get()) != verify.size() ||
      verify != b ||
      std::fclose(file.release()) != 0) {
    writable_ = false;
    return false;
  }
  ++records_;
  return true;
}

bool Journal::copyVerified(const char* temporary_path) const {
  if (!writable_ || !records_ || std::strcmp(path_, temporary_path) == 0) return false;
  File source(std::fopen(path_, "rb"), std::fclose);
  if (!source) return false;
  File copy(std::fopen(temporary_path, "wb"), std::fclose);
  if (!copy) return false;
  Block buffer;
  auto remaining = recordOffset(records_, narrow_records_);
  while (remaining > 0) {
    const auto n = std::min(static_cast<size_t>(remaining), buffer.size());
    if (std::fread(buffer.data(), 1, n, source.get()) != n ||
        std::fwrite(buffer.data(), 1, n, copy.get()) != n) return false;
    remaining -= n;
  }
  source.reset();
  if (std::fflush(copy.get()) != 0 || ::fsync(::fileno(copy.get())) != 0 ||
      std::fclose(copy.release()) != 0) return false;

  Journal snapshot(temporary_path);
  Tank saved;
  return snapshot.load(saved) == Recovery::kOk && snapshot.recordCount() == records_;
}

bool Journal::history(unsigned page, History& out) const {
  out = {};
  if (!records_) return true;
  File file(std::fopen(path_, "rb"), std::fclose);
  if (!file) return false;
  uint64_t skip = static_cast<uint64_t>(page) * kHistorySize;
  Block b;
  Tank state;
  Events events;
  for (auto seq = records_; seq > 0; --seq) {
    if (!readRecord(file.get(), seq, narrow_records_, b, state, events)) return false;
    for (int i = events.count - 1; i >= 0; --i) {
      if (skip) {
        --skip;
      } else if (out.count == kHistorySize) {
        out.older = true;
        return true;
      } else {
        out.rows[out.count++] = events.items[i];
      }
    }
  }
  return true;
}

bool Journal::findFish(uint32_t id, Event& out) const {
  if (!id || !records_) return false;
  File file(std::fopen(path_, "rb"), std::fclose);
  if (!file) return false;
  Block b;
  Tank state;
  Events events;
  for (auto seq = records_; seq > 0; --seq) {
    if (!readRecord(file.get(), seq, narrow_records_, b, state, events)) return false;
    for (int i = events.count - 1; i >= 0; --i) {
      if (events.items[i].fish.id == id) {
        out = events.items[i];
        return true;
      }
    }
  }
  return false;
}

}  // namespace aquarium
