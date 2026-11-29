#include "backup.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace aquarium {
namespace {

constexpr unsigned kNameLength = sizeof("tank-2000-01-01-000000-000.afq") - 1;

bool backupName(const char* name) {
  if (std::strlen(name) != kNameLength || std::strncmp(name, "tank-", 5) != 0 ||
      name[9] != '-' || name[12] != '-' || name[15] != '-' || name[22] != '-' ||
      std::strcmp(name + 26, ".afq") != 0) return false;
  for (int i = 5; i < 26; ++i) {
    if (i == 9 || i == 12 || i == 15 || i == 22) continue;
    if (name[i] < '0' || name[i] > '9') return false;
  }
  return true;
}

bool joinPath(BackupPath& path, const char* directory, const char* name) {
  const int n = std::snprintf(path.data(), path.size(), "%s/%s", directory, name);
  return n >= 0 && static_cast<unsigned>(n) < path.size();
}

void pruneBackups(const char* directory, const std::string& published) {
  std::unique_ptr<DIR, decltype(&closedir)> dir(opendir(directory), closedir);
  if (!dir) return;
  std::vector<std::string> files;
  for (;;) {
    errno = 0;
    const auto* entry = readdir(dir.get());
    if (!entry) {
      if (errno) return;
      break;
    }
    BackupPath path;
    struct stat st{};
    if (backupName(entry->d_name) && joinPath(path, directory, entry->d_name) &&
        ::stat(path.data(), &st) == 0 && S_ISREG(st.st_mode)) files.emplace_back(entry->d_name);
  }
  dir.reset();
  std::sort(files.rbegin(), files.rend());
  const auto today = published.substr(5, 10);
  int days = 1;
  std::string last;
  for (const auto& name : files) {
    if (name == published) continue;
    const auto date = name.substr(5, 10);
    if (date != today && date != last && days < kBackupDays) {
      last = date;
      ++days;
      continue;
    }
    BackupPath path;
    if (joinPath(path, directory, name.c_str())) ::unlink(path.data());
  }
}

}  // namespace

bool backupJournal(const Journal& journal, const char* directory, Instant now,
                   BackupPath& published) {
  published = {};
  if (!journal.recordCount() || now <= 0) return false;
  const time_t local = now + kZone;
  tm date{};
  char timestamp[20];
  if (!gmtime_r(&local, &date) ||
      std::strftime(timestamp, sizeof(timestamp), "%Y-%m-%d-%H%M%S", &date) != 17)
    return false;

  if (::mkdir(directory, 0775) != 0 && errno != EEXIST) return false;
  char name[kNameLength + 1];
  BackupPath destination, temporary;
  unsigned suffix = 0;
  for (; suffix < 1000; ++suffix) {
    const int written = std::snprintf(name, sizeof(name), "tank-%.17s-%03u.afq", timestamp, suffix);
    if (written != static_cast<int>(kNameLength)) return false;
    if (!joinPath(destination, directory, name)) return false;
    struct stat existing{};
    if (::stat(destination.data(), &existing) == 0) continue;
    if (errno != ENOENT) return false;
    break;
  }
  if (suffix == 1000 || !joinPath(temporary, directory, ".tank-pending.part")) return false;

  if (!journal.copyVerified(temporary.data()) ||
      std::rename(temporary.data(), destination.data()) != 0) {
    ::unlink(temporary.data());
    return false;
  }
  published = destination;
  pruneBackups(directory, name);
  return true;
}

}  // namespace aquarium
