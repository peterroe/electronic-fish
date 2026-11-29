#include "keeper.h"
#include "backup.h"

#include <Arduino.h>
#include <SD_MMC.h>
#include <Wire.h>
#include <esp_random.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <ctime>

#include "../board_config.h"

namespace aquarium {
namespace {

constexpr uint8_t kRtc = 0x51;
constexpr uint8_t kTimeRegister = 0x04;
constexpr uint8_t kClockToken = 0xa6;
constexpr Instant kMinTime = 1704067200;  // 2024-01-01 UTC
constexpr Instant kMaxTime = 4102444800;  // 2100-01-01 UTC
constexpr auto kMount = "/sdcard";
constexpr auto kFolder = "/sdcard/aquarium";
constexpr auto kJournal = "/sdcard/aquarium/tank.afq";
constexpr auto kBackups = "/sdcard/aquarium/backups";
constexpr uint32_t kBackupIntervalMs = 60000;
constexpr uint32_t kBackupRetryMs = 5 * 60000;

struct Command {
  Action action;
  Instant argument;
  Nickname name{};
};

QueueHandle_t commands = nullptr, messages = nullptr;
SemaphoreHandle_t i2c = nullptr;
SemaphoreHandle_t keeper_work = nullptr;
KeeperView view;
Journal journal(kJournal);
bool mounted = false, jump_latched = false;
Instant last_clock = 0, durable_through = 0;
uint32_t last_sample_ms = 0, next_card_poll = 0, next_time_poll = 0;
uint32_t saved_backup_records = 0, last_backup_attempt = 0, backup_delay = 0;

bool rtcRead(uint8_t reg, uint8_t* out, size_t size) {
  Wire.beginTransmission(kRtc);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(kRtc, size) != size)
    return false;
  for (size_t i = 0; i < size; ++i) out[i] = Wire.read();
  return true;
}

bool rtcWrite(uint8_t reg, const uint8_t* input, size_t size) {
  Wire.beginTransmission(kRtc);
  Wire.write(reg);
  Wire.write(input, size);
  return Wire.endTransmission() == 0;
}

int fromBcd(uint8_t x) {
  return (x >> 4) <= 9 && (x & 15) <= 9 ? (x >> 4) * 10 + (x & 15) : -1;
}

uint8_t toBcd(int n) { return (n / 10) * 16 + n % 10; }

Instant rtcTime() {
  uint8_t data[8]{}, control = 0;
  xSemaphoreTake(i2c, portMAX_DELAY);
  const bool ok = rtcRead(0, &control, 1) && rtcRead(kTimeRegister - 1, data, sizeof(data));
  xSemaphoreGive(i2c);
  if (!ok || (control & 0x22) || data[0] != kClockToken || (data[1] & 0x80)) return 0;
  tm dt{};
  dt.tm_sec = fromBcd(data[1] & 0x7f); dt.tm_min = fromBcd(data[2] & 0x7f);
  dt.tm_hour = fromBcd(data[3] & 0x3f); dt.tm_mday = fromBcd(data[4] & 0x3f);
  dt.tm_mon = fromBcd(data[6] & 0x1f) - 1; dt.tm_year = 100 + fromBcd(data[7]);
  if (dt.tm_sec < 0 || dt.tm_sec > 59 || dt.tm_min < 0 || dt.tm_min > 59 ||
      dt.tm_hour < 0 || dt.tm_hour > 23 || dt.tm_mday < 1 || dt.tm_mday > 31 ||
      dt.tm_mon < 0 || dt.tm_mon > 11 || dt.tm_year < 124) return 0;
  const int day = dt.tm_mday, month = dt.tm_mon;
  const auto epoch = std::mktime(&dt);
  return dt.tm_mday == day && dt.tm_mon == month &&
                 epoch >= kMinTime && epoch < kMaxTime ? epoch : 0;
}

bool writeTime(Instant epoch) {
  if (epoch < kMinTime || epoch >= kMaxTime || epoch < durable_through) return false;
  const time_t t = epoch;
  tm dt{};
  if (!gmtime_r(&t, &dt)) return false;
  const uint8_t fields[] = {toBcd(dt.tm_sec), toBcd(dt.tm_min), toBcd(dt.tm_hour),
      toBcd(dt.tm_mday), toBcd(dt.tm_wday), toBcd(dt.tm_mon + 1), toBcd(dt.tm_year - 100)};
  uint8_t control = 0;
  xSemaphoreTake(i2c, portMAX_DELAY);
  bool ok = rtcRead(0, &control, 1);
  control &= ~0x22;  // Start the clock and use 24-hour mode.
  const uint8_t unset = 0;
  ok = ok && rtcWrite(kTimeRegister - 1, &unset, 1) &&
      rtcWrite(0, &control, 1) && rtcWrite(kTimeRegister, fields, sizeof(fields)) &&
      rtcWrite(kTimeRegister - 1, &kClockToken, 1);
  xSemaphoreGive(i2c);
  const Instant readback = ok ? rtcTime() : 0;
  return readback >= epoch && readback <= epoch + 2;
}

void sampleTime() {
  const auto raw = rtcTime();
  const auto ms = millis();
  const Instant elapsed = (ms - last_sample_ms) / 1000;
  if (raw && last_clock &&
      (raw < last_clock || raw - last_clock > elapsed + 300)) jump_latched = true;
  if (!last_clock || raw) {
    last_clock = raw;
    last_sample_ms = ms;
  }
  view.clock = raw && raw >= durable_through && !jump_latched;
  view.now = view.clock ? raw : 0;
}

void loadHistory(unsigned page) {
  view.page = page;
  view.history_loaded = mounted &&
      (view.storage == Storage::kReady || view.storage == Storage::kFault) &&
      journal.history(page, view.history);
  if (!view.history_loaded) return;
  for (int row = 0; row < view.history.count; ++row) {
    auto& fish = view.history.rows[row].fish;
    if (!fish.id) continue;
    bool live = false;
    for (int i = 0; i < view.tank.count; ++i) {
      if (view.tank.fish[i].id != fish.id) continue;
      fish.name = view.tank.fish[i].name;
      live = true;
      break;
    }
    if (!live && !fish.name[0]) {
      Event last;
      if (journal.findFish(fish.id, last)) fish.name = last.fish.name;
    }
  }
}

void mountCard() {
  if (!mounted) {
    if (!SD_MMC.setPins(board::kSdClock, board::kSdCommand, board::kSdData0) ||
        !SD_MMC.begin(kMount, true, false, 20000)) {
      if (view.storage != Storage::kMissing) Serial.println("[fish] SD not mounted");
      view.storage = Storage::kMissing;
      return;
    }
    mounted = true;
    Serial.printf("[fish] SD mounted: %lu MiB, %lu MiB usable\n",
        static_cast<unsigned long>(SD_MMC.cardSize() >> 20),
        static_cast<unsigned long>(SD_MMC.totalBytes() >> 20));
  }
  if (::mkdir(kFolder, 0775) != 0 && errno != EEXIST) {
    view.storage = Storage::kFault;
    return;
  }
  Tank saved;
  const auto result = journal.load(saved);
  if (result != Recovery::kIo) {
    view.tank = saved;
    durable_through = saved.through;
  }
  view.storage = (result == Recovery::kOk || result == Recovery::kTail)
      ? Storage::kReady : Storage::kFault;
  view.backup_at = 0;
  view.backup_failed = false;
  saved_backup_records = 0;
  backup_delay = 0;
  loadHistory(0);
}

void pollCard() {
  if (!mounted) {
    mountCard();
    return;
  }
  alignas(4) uint8_t sector[512];
  if (!SD_MMC.readRAW(sector, 0)) {
    SD_MMC.end();
    mounted = false;
    view.storage = Storage::kMissing;
    view.history_loaded = false;
    view.backup_at = 0;
    view.backup_failed = false;
    Serial.println("[fish] SD removed or unreadable");
  }
}

bool commit(const Tank& state, const Events& events) {
  if (!journal.append(state, events)) {
    view.storage = Storage::kFault;
    Serial.println("[fish] journal write failed");
    return false;
  }
  durable_through = state.through;
  view.tank = state;
  if (events.count && view.history_loaded) loadHistory(view.page);
  return true;
}

bool settle() {
  if (view.storage != Storage::kReady || !view.clock) return false;
  Tank next = view.tank;
  Events events;
  if (advance(next, view.now, events)) return commit(next, events);
  if (view.now < next.through) return false;
  view.tank = next;
  return true;
}

void updateBackup() {
  const auto records = journal.recordCount();
  if (view.storage != Storage::kReady || !view.clock || !records ||
      records == saved_backup_records ||
      millis() - last_backup_attempt < backup_delay) return;
  BackupPath path;
  if (backupJournal(journal, kBackups, view.now, path)) {
    saved_backup_records = records;
    view.backup_at = view.now;
    view.backup_failed = false;
    backup_delay = kBackupIntervalMs;
    Serial.printf("[fish] Backup saved: %s\n", path.data());
  } else {
    view.backup_failed = true;
    backup_delay = kBackupRetryMs;
    Serial.println("[fish] Backup failed; live archive unchanged");
  }
  last_backup_attempt = millis();
}

// Exercise the card without touching the live tank or leaving a test archive.
bool testCard() {
  if (view.storage != Storage::kReady || !view.clock) return false;
  char path[72];
  std::snprintf(path, sizeof(path), "%s/test-%08lx.afq", kFolder,
                static_cast<unsigned long>(esp_random()));
  struct stat st{};
  if (::stat(path, &st) == 0 || errno != ENOENT) return false;
  Journal probe(path);
  Tank state, restored;
  Events events;
  History history;
  bool ok = probe.load(restored) == Recovery::kOk &&
      adopt(state, view.now, 1, events) && probe.append(state, events) &&
      probe.load(restored) == Recovery::kOk && restored.count == 3 &&
      probe.history(0, history) && history.count == 3;
  events = {};
  ok = ok && advance(state, localMidnight(localDay(view.now) + 1), events) &&
      recordMeal(state, events) && probe.append(state, events);
  events = {};
  Nickname name;
  ok = ok && parseNickname("Pearl", name) && nameFish(state, 1, name, events) &&
      probe.append(state, events);
  if (ok) {
    if (auto* file = std::fopen(path, "ab")) {
      const bool wrote = std::fwrite("partial", 1, 7, file) == 7;
      ok = std::fclose(file) == 0 && wrote;
    } else {
      ok = false;
    }
  }
  ok = ok && probe.load(restored) == Recovery::kTail && restored.fed &&
      restored.fish[0].name == name && probe.history(0, history) && history.count == 5 &&
      history.rows[0].kind == EventKind::kNamed && history.rows[1].kind == EventKind::kFed;
  return ::unlink(path) == 0 && ok;
}

void handle(const Command& command) {
  switch (command.action) {
    case Action::kSetTime: {
      const bool ok = writeTime(command.argument);
      if (ok) {
        jump_latched = false;
        last_clock = 0;
        if (view.tank.through > durable_through) view.tank.through = durable_through;
        sampleTime();
        settle();
      }
      Serial.println(ok ? "[fish] TIME OK" : "[fish] TIME ERROR");
      break;
    }
    case Action::kRetryCard:
      if (mounted) {
        SD_MMC.end();
        mounted = false;
      }
      mountCard();
      break;
    case Action::kHistory:
      loadHistory(command.argument);
      break;
    case Action::kFish:
      view.fish_record = {};
      if (mounted) journal.findFish(command.argument, view.fish_record);
      break;
    case Action::kTestCard:
      Serial.println(testCard() ? "[fish] SD TEST OK" : "[fish] SD TEST ERROR");
      break;
    case Action::kName: {
      sampleTime();
      if (!settle()) {
        Serial.println("[fish] NAME ERROR");
        break;
      }
      auto next = view.tank;
      Events events;
      const bool ok = nameFish(next, command.argument, command.name, events) &&
          (!events.count || commit(next, events));
      Serial.println(ok ? "[fish] NAME OK" : "[fish] NAME ERROR");
      break;
    }
    case Action::kFeed:
    case Action::kAdopt: {
      sampleTime();
      if (!settle()) break;
      auto next = view.tank;
      Events events;
      if (command.action == Action::kAdopt) {
        if (adopt(next, view.now, esp_random() | 1, events) && commit(next, events)) {
          Serial.println("[fish] adopted 3");
        }
      } else if (next.count &&
                 (!recordMeal(next, events) || commit(next, events))) {
        ++view.feed_pulse;
        Serial.println("[fish] feeding");
      }
      break;
    }
  }
}

void runKeeper(void*) {
  setenv("TZ", "UTC0", 1);
  tzset();
  pinMode(board::kSdData3, INPUT_PULLUP);
  for (;;) {
    Command command;
    // Do not remove queued work until the power-management guard is held.
    xQueuePeek(commands, &command, pdMS_TO_TICKS(100));
    xSemaphoreTake(keeper_work, portMAX_DELAY);
    if (xQueueReceive(commands, &command, 0) == pdTRUE) handle(command);
    const auto now = millis();
    if (static_cast<int32_t>(now - next_card_poll) >= 0) {
      pollCard();
      next_card_poll = millis() + 2000;
    }
    if (static_cast<int32_t>(now - next_time_poll) >= 0) {
      sampleTime();
      settle();
      updateBackup();
      next_time_poll = millis() + 1000;
    }
    xQueueOverwrite(messages, &view);
    xSemaphoreGive(keeper_work);
  }
}

}  // namespace

bool startKeeper() {
  commands = xQueueCreate(8, sizeof(Command));
  messages = xQueueCreate(1, sizeof(KeeperView));
  i2c = xSemaphoreCreateMutex();
  keeper_work = xSemaphoreCreateMutex();
  return commands && messages && i2c && keeper_work &&
      xTaskCreatePinnedToCore(runKeeper, "fish-keeper", 20480, nullptr, 1, nullptr, 0) == pdPASS;
}

bool sendAction(Action action, Instant argument) {
  const Command command{action, argument};
  return commands && xQueueSend(commands, &command, 0) == pdTRUE;
}

bool sendName(uint32_t id, const char* name) {
  Command command{Action::kName, id};
  return id && commands && parseNickname(name, command.name) &&
      xQueueSend(commands, &command, 0) == pdTRUE;
}

bool readKeeper(KeeperView& result) {
  return messages && xQueueReceive(messages, &result, 0) == pdTRUE;
}

bool tryPauseKeeper() {
  if (!keeper_work || xSemaphoreTake(keeper_work, 0) != pdTRUE) return false;
  if (!uxQueueMessagesWaiting(commands)) return true;
  xSemaphoreGive(keeper_work);
  return false;
}

void resumeKeeper() { xSemaphoreGive(keeper_work); }

bool tryLockBus() { return i2c && xSemaphoreTake(i2c, 0) == pdTRUE; }
void unlockBus() { xSemaphoreGive(i2c); }

}  // namespace aquarium
