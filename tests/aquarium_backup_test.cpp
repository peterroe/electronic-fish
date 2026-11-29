#include "aquarium/backup.h"

#include <array>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <unistd.h>

using namespace aquarium;
namespace fs = std::filesystem;

int main() {
  char directory[] = "/tmp/aquarium-backup-XXXXXX";
  assert(mkdtemp(directory));
  const std::string live = (fs::path(directory) / "tank.afq").string();
  const std::string backups = (fs::path(directory) / "backups").string();
  const auto unrelated = fs::path(backups) / "keep-this.txt";
  constexpr auto start = localMidnight(20786) + 9 * 3600;
  Journal journal(live.c_str());
  Tank tank;
  assert(journal.load(tank) == Recovery::kOk);
  Events adopted;
  assert(adopt(tank, start, 5, adopted));
  assert(journal.append(tank, adopted));
  assert(!journal.copyVerified(live.c_str()));

  BackupPath initial, newest;
  assert(backupJournal(journal, backups.c_str(), start, initial));
  assert(fs::is_regular_file(initial.data()));
  std::ofstream(unrelated) << "unmanaged";
  Events rename;
  Nickname name;
  assert(parseNickname("Pearl", name) && nameFish(tank, 1, name, rename));
  assert(journal.append(tank, rename));
  assert(backupJournal(journal, backups.c_str(), start, newest));
  assert(newest != initial && !fs::exists(initial.data()) && fs::exists(unrelated));
  Journal today(newest.data());
  Tank same_day;
  assert(today.load(same_day) == Recovery::kOk && same_day.fish[0].name == name);
  History log;
  assert(today.history(0, log) && log.count == 4 && log.rows[0].kind == EventKind::kNamed);

  std::array<BackupPath, 9> by_day;
  by_day[0] = newest;
  for (unsigned day = 1; day < by_day.size(); ++day) {
    Events events;
    assert(advance(tank, start + day * kDay, events));
    assert(recordMeal(tank, events));
    assert(journal.append(tank, events));
    assert(backupJournal(journal, backups.c_str(), start + day * kDay, by_day[day]));
  }
  for (unsigned i = 0; i < by_day.size(); ++i) {
    assert(fs::exists(by_day[i].data()) == (i >= by_day.size() - kBackupDays));
  }

  const auto clean_size = fs::file_size(live);
  std::ofstream(live, std::ios::binary | std::ios::app) << "interrupted write";
  Tank recoverable;
  assert(journal.load(recoverable) == Recovery::kTail);
  BackupPath tail;
  assert(backupJournal(journal, backups.c_str(), start + 8 * kDay + 1, tail));
  assert(fs::file_size(tail.data()) == clean_size && fs::file_size(live) > clean_size);
  Journal recovered(tail.data());
  Tank restored;
  assert(recovered.load(restored) == Recovery::kOk);
  assert(restored.fish[0].name == name && restored.fed && restored.count == tank.count);
  assert(recovered.recordCount() == journal.recordCount());
  assert(recovered.history(1, log) && log.count);

  // A disk error in the source must fail verification before rotating older files.
  {
    std::fstream corrupt(live, std::ios::binary | std::ios::in | std::ios::out);
    assert(corrupt);
    corrupt.seekp(30);
    corrupt.put(static_cast<char>(0xff));
  }
  BackupPath rejected;
  assert(!backupJournal(journal, backups.c_str(), start + 9 * kDay, rejected));
  assert(!rejected[0] && fs::exists(tail.data()) && fs::exists(by_day[2].data()));
  assert(!fs::exists(fs::path(backups) / ".tank-pending.part"));
  assert(fs::exists(unrelated));
  fs::remove_all(directory);
  std::puts("Aquarium backups: full journal, verified copies, rotation and torn-write recovery passed");
}
