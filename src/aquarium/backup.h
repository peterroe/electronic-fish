#pragma once

#include "journal.h"

namespace aquarium {

constexpr int kBackupDays = 7;
using BackupPath = std::array<char, 128>;

bool backupJournal(const Journal& journal, const char* directory, Instant now,
                   BackupPath& published);

}  // namespace aquarium
