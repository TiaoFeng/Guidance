#pragma once
#include "size_limits.h"
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QTreeWidgetItem>
#include <functional>

using Item = QTreeWidgetItem;
// Tree item data roles (shared by storage and UI).
enum { Body = Qt::UserRole, Pinyin, Rich, EntryFile, EntryTitle };


// On-disk diary storage, extracted from the Diary window so save,
// backup, recovery and rebuild can be tested end to end without
// dialogs. DiaryStore owns the data directory, the index path, the
// set of entry files this session has loaded or written, and the
// cache of normalized entry hashes known to match disk; the Diary
// window keeps only dialogs and UI dispatch. Failures are reported
// through return values and error strings (for Diary to show),
// never through message boxes here.
// The storage format is unchanged by this extraction.
class DiaryStore {
public:
  struct SaveStats {
    int entriesWritten = 0;
    qint64 bytesWritten = 0;
    int entriesSkipped = 0;
  };

  // Node factory for entry items. Storage stays below UI in the
  // layering (app -> ui -> storage), so it must not construct the
  // UI's Entry subclass itself: the Diary window installs a
  // factory that creates Entry nodes, and the default (and the
  // tests) use plain tree items. The factory must return a new
  // item parented as requested; a null return falls back to a
  // plain item.
  using EntryFactory =
      std::function<Item *(Item *parent, const QString &title)>;

  explicit DiaryStore(const QString &dir, EntryFactory factory = {});

  void setEntryFactory(EntryFactory factory);

  const QString &directory() const;
  const QString &indexPath() const;
  const QSet<QString> &trackedEntryFiles() const;
  int cachedEntryCount() const;

  // Create one entry node through the installed factory (plain
  // item by default) with its Body role preset.
  Item *createEntry(Item *parent, const QString &title,
                    const QString &body = {}) const;

  bool loadIndexFile(Item *parent, QString *failure = nullptr);

  bool loadIndexFile(Item *parent, const QString &indexPath,
                     QString *failure = nullptr);

  // Save the whole entry tree: back up the existing index first,
  // write every entry file, then the index, then delete stale
  // tracked files. Untracked files under entries/ are never touched.
  bool save(Item *root, SaveStats *stats = nullptr,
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

  bool rebuildFromEntries(Item *parent);

  int countUntrackedEntryFiles() const;

private:
  QString dataDir_;
  QString indexPath_;
  EntryFactory entryFactory_;
  // Entry files this session has loaded or written (original case).
  QSet<QString> tracked_;
  // Normalized-content hashes of entry files known to match disk
  // (rel path -> SHA-256 of the canonical JSON bytes). An entry
  // enters the cache only once its write succeeded, and leaves it
  // when its file is deleted as stale, renamed away, or replaced by
  // a fresh load/rebuild.
  QHash<QString, QByteArray> entryHashCache_;

  static void clearItems(Item *parent);

  // The entries directory must be a real directory: when it
  // exists it may not be a symlink, and its canonical path must
  // stay inside the canonical data directory (the data directory
  // itself may be a user-chosen symlink path). A missing entries
  // directory is fine here; save() creates it and re-validates.
  // On failure *error (when given) carries the reason.
  bool validateEntriesDirectory(QString *error = nullptr) const;

  static QByteArray normalizedEntryBytes(const QJsonObject &entry);

  static QByteArray entryHash(const QByteArray &normalized);

  void pruneBackups() const;

  QJsonObject saveEntry(Item *item, QSet<QString> &used,
                        const QSet<QString> &existingOnDisk, bool &ok,
                        QString *error, SaveStats *stats, int depth = 0,
                        QSet<QString> *written = nullptr);

  static bool decodeFiles(Item *parent, const QJsonArray &array,
                          const QString &dir, int depth = 0,
                          QSet<QString> *tracked = nullptr,
                          QString *failure = nullptr,
                          QHash<QString, QByteArray> *cache = nullptr,
                          const EntryFactory *factory = nullptr);
};
