#pragma once

#include "journal.h"

namespace aquarium {

enum class Storage : uint8_t { kChecking, kReady, kMissing, kFault };
enum class Action : uint8_t { kFeed, kAdopt, kHistory, kFish, kName, kSetTime, kRetryCard, kTestCard };

struct KeeperView {
  Tank tank{};
  History history{};
  Event fish_record{};
  Instant now = 0;
  Instant backup_at = 0;
  Storage storage = Storage::kChecking;
  bool clock = false, history_loaded = false, backup_failed = false;
  unsigned page = 0, feed_pulse = 0;
};

bool startKeeper();
bool sendAction(Action action, Instant argument = 0);
bool sendName(uint32_t id, const char* name);
bool readKeeper(KeeperView& view);
bool tryPauseKeeper();
void resumeKeeper();
bool tryLockBus();
void unlockBus();

}  // namespace aquarium
