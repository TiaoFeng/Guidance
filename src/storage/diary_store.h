#pragma once
#include "entry_record.h"
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QString>

// On-disk diary storage, independent of UI item types. DiaryStore owns
// the data directory, the index path, the set of entry files this
// session has loaded or written, and the cache of normalized entry
// hashes known to match disk; the Diary window keeps dialogs and UI
// dispatch. Failures are reported through return values and error strings
// (for Diary to show), never through message boxes here.
// The storage format is unchanged by this extraction.
class DiaryStore {
public:
  struct SaveStats {
    int entriesWritten = 0;
    qint64 bytesWritten = 0;
    int entriesSkipped = 0;
  };

  explicit DiaryStore(const QString &dir);

  const QString &directory() const;
  const QString &indexPath() const;
  const QSet<QString> &trackedEntryFiles() const;
  int cachedEntryCount() const;

  // Load the index into `root->children`; the root itself is only a
  // container. On failure the output is cleared and `failure` explains why.
  bool loadIndexFile(EntryRecord *root, QString *failure = nullptr);

  bool loadIndexFile(EntryRecord *root, const QString &indexPath,
                     QString *failure = nullptr);

  // Save the whole entry tree: back up the existing index first, write
  // every entry file, then the index, then delete stale tracked files.
  // Untracked files under entries/ are never touched. On success (and
  // for entries written before a later failure) `file`/`savedTitle` on
  // the records are updated with the allocated path and stored title.
  bool save(EntryRecord *root, SaveStats *stats = nullptr,
            QString *error = nullptr);

  // Copy the current index aside before it is overwritten, at most
  // once per ten minutes: with no backup yet the first save creates
  // one immediately, afterwards a new backup is made only when the
  // newest backup's filename timestamp is at least ten minutes old
  // (by file mtime when a name carries no parseable stamp). The
  // decision reads only the directory, so it holds across restarts.
  // Keeps the newest five backups (ordered by timestamp, then
  // collision suffix).
  bool backupIndex(const QDateTime &now = QDateTime::currentDateTime());

  QString latestBackup(const QSet<QString> &tried) const;

  // Move the unreadable index aside before any auto-save can overwrite
  // it. Callers invoke this only after a recovery path has fully
  // succeeded and always before changed() starts the auto-save timer, so
  // backupIndex() can never treat the corrupt file as a new backup.
  // Returns false with `error` when the rename fails, so callers can
  // abort recovery instead of destroying the original file.
  bool preserveCorruptIndex(QString *error = nullptr);

  // Rebuild a flat entry index from entries/*.json into `root->children`.
  // Unreadable/malformed entry files are skipped and counted in `skipped`
  // when given; a symlinked entries directory or entry file still fails
  // the rebuild outright.
  bool rebuildFromEntries(EntryRecord *root, int *skipped = nullptr);

  int countUntrackedEntryFiles() const;

private:
  QString dataDir_;
  QString indexPath_;
  // Entry files this session has loaded or written (original case).
  QSet<QString> tracked_;
  // Normalized-content hashes of entry files known to match disk
  // (rel path -> SHA-256 of the canonical JSON bytes). An entry
  // enters the cache only once its write succeeded, and leaves it
  // when its file is deleted as stale, renamed away, or replaced by
  // a fresh load/rebuild.
  QHash<QString, QByteArray> entryHashCache_;

  static void clearEntries(EntryRecord *root);

  // The entries directory must be a real directory: when it
  // exists it may not be a symlink, and its canonical path must
  // stay inside the canonical data directory (the data directory
  // itself may be a user-chosen symlink path). A missing entries
  // directory is fine here; save() creates it and re-validates.
  // On failure *error (when given) carries the reason.
  bool validateEntriesDirectory(QString *error = nullptr) const;

  static QByteArray entryHash(const QByteArray &normalized);

  void pruneBackups() const;

  QJsonObject saveEntry(EntryRecord &entry, QSet<QString> &used,
                        const QSet<QString> &existingOnDisk, bool &ok,
                        QString *error, SaveStats *stats, int depth = 0,
                        QSet<QString> *written = nullptr);

  static bool decodeFiles(EntryRecord *parent, const QJsonArray &array,
                          const QString &dir, int depth = 0,
                          QSet<QString> *tracked = nullptr,
                          QString *failure = nullptr,
                          QHash<QString, QByteArray> *cache = nullptr);
};
