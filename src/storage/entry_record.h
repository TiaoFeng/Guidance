#pragma once
#include <QList>
#include <QString>

// UI-independent entry tree node used by storage and its callers.
// `file` is the relative path under the data directory (entries/<name>.json)
// and is empty for a new entry that has not been saved yet. `savedTitle`
// records the title last written under `file`, so renaming an entry
// allocates a new file and makes the old one stale; both are updated by
// DiaryStore::save().
struct EntryRecord {
  QString title;
  QString body;
  QString rich;
  QString file;
  QString savedTitle;
  QList<EntryRecord> children;
};
