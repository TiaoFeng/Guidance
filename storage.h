#pragma once
#include "assetrefs.h"
#include "tree.h"
#include <QCryptographicHash>
#include <QDir>
#include <QHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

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

  explicit DiaryStore(const QString &dir)
      : dataDir_(QDir(dir).absolutePath()),
        indexPath_(QDir(dataDir_).filePath("diary.json")) {}

  const QString &directory() const { return dataDir_; }
  const QString &indexPath() const { return indexPath_; }
  const QSet<QString> &trackedEntryFiles() const { return tracked_; }
  int cachedEntryCount() const { return entryHashCache_.size(); }

  static Item *createEntry(Item *parent, const QString &title,
                           const QString &body = {}) {
    auto *item = new Entry(parent, title);
    item->setData(0, Body, body);
    return item;
  }

  bool loadIndexFile(Item *parent, QString *failure = nullptr) {
    return loadIndexFile(parent, indexPath_, failure);
  }

  bool loadIndexFile(Item *parent, const QString &indexPath,
                     QString *failure = nullptr) {
    auto fail = [failure](const QString &reason) {
      if (failure)
        *failure = reason;
      return false;
    };
    if (!parent)
      return fail(QStringLiteral("无词条树"));
    clearItems(parent);
    QFile file(indexPath);
    if (file.size() > 64 * 1024 * 1024 || !file.open(QIODevice::ReadOnly))
      return fail(QStringLiteral("无法读取索引文件（不存在、过大或不可读）"));
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    const auto obj = doc.object();
    if (!doc.isObject() || obj["format"].toInt() != 2 ||
        !obj["about"].isArray())
      return fail(QStringLiteral("索引 JSON 非法或格式不支持"));
    QSet<QString> loaded;
    QHash<QString, QByteArray> cache;
    QString decodeFailure;
    if (!decodeFiles(parent, obj["about"].toArray(), dataDir_, 0, &loaded,
                     &decodeFailure, &cache)) {
      clearItems(parent);
      qWarning("Failed to load index %s: %s", qPrintable(indexPath),
               qPrintable(decodeFailure));
      return fail(decodeFailure);
    }
    tracked_ = loaded;
    entryHashCache_ = cache;
    return true;
  }

  // Save the whole entry tree: back up the existing index first,
  // write every entry file, then the index, then delete stale
  // tracked files. Untracked files under entries/ are never touched.
  bool save(Item *root, SaveStats *stats = nullptr,
            QString *error = nullptr) {
    if (stats)
      *stats = SaveStats{};
    auto fail = [error](const QString &message) {
      if (error)
        *error = message;
      return false;
    };
    if (!root)
      return fail(QStringLiteral("无词条树"));
    if (!QDir().mkpath(QDir(dataDir_).filePath("entries")))
      return fail(QStringLiteral("无法创建目录：\n") +
                  QDir(dataDir_).filePath("entries"));
    if (!backupIndex())
      return fail(QStringLiteral("无法备份现有索引，已停止保存：\n") +
                  indexPath_);
    // Snapshot entry files already on disk (case-folded) before any
    // allocation writes. Fresh names must avoid these so an
    // untracked file (e.g. created after a restored backup) is
    // never overwritten; storedFile reuse is unaffected (see
    // saveEntry) and the snapshot is not merged into `used`.
    QSet<QString> existingOnDisk;
    const QStringList diskEntries =
        QDir(QDir(dataDir_).filePath("entries")).entryList({"*.json"},
                                                             QDir::Files);
    for (const QString &name : diskEntries)
      existingOnDisk.insert(
          (QStringLiteral("entries/") + name).toCaseFolded());
    QSet<QString> used, written;
    bool ok = true;
    QJsonArray about;
    for (int i = 0; i < root->childCount() && ok; ++i)
      about.append(saveEntry(root->child(i), used, existingOnDisk, ok, error,
                             stats, 0, &written));
    if (!ok)
      return false;
    const QJsonObject index{{"format", 2}, {"about", about}};
    QString writeError;
    if (!writeJson(indexPath_, index, &writeError))
      return fail(indexPath_ + QStringLiteral("\n") + writeError);
    // Only delete files this session loaded/wrote that are no longer
    // referenced. Untracked files under entries/ (e.g. entries created
    // after a restored backup) are left for a later rebuild/manual
    // recovery instead of being silently removed.
    for (const QString &rel : staleTrackedEntryFiles(tracked_, used)) {
      QFile::remove(QDir(dataDir_).filePath(rel));
      entryHashCache_.remove(rel);
    }
    tracked_ = written;
    return true;
  }

  // Copy the current index aside before it is overwritten, at most
  // once per ten minutes: with no backup yet the first save creates
  // one immediately, afterwards a new backup is made only when the
  // newest backup's filename timestamp is at least ten minutes old
  // (by file mtime when a name carries no parseable stamp). The
  // decision reads only the directory, so it holds across restarts.
  // Keeps the newest five backups (ordered by timestamp, then
  // collision suffix).
  bool backupIndex(const QDateTime &now = QDateTime::currentDateTime()) {
    if (!QFile::exists(indexPath_))
      return true;
    const QStringList backups = sortedBackupFiles(dataDir_);
    if (!backups.isEmpty()) {
      QDateTime latest = backupDateTime(backups.last());
      if (!latest.isValid())
        latest = QFileInfo(backups.last()).lastModified();
      if (latest.isValid() && now < latest.addSecs(600))
        return true;
    }
    const QString stamp = now.toString("yyyyMMdd-HHmmss-zzz");
    // Two saves in the same millisecond must not collide on (or
    // fail because of) an existing backup name.
    const QString dest =
        uniqueStampedPath(dataDir_, QStringLiteral("diary.before-"), stamp,
                          QStringLiteral(".json"));
    if (!QFile::copy(indexPath_, dest))
      return false;
    pruneBackups();
    return true;
  }

  QString latestBackup(const QSet<QString> &tried) const {
    return latestBackupFile(dataDir_, tried);
  }

  // Move the unreadable index aside before any auto-save can overwrite
  // it. Callers invoke this only after a recovery path has fully
  // succeeded and always before changed() starts the auto-save timer, so
  // backupIndex() can never treat the corrupt file as a new backup.
  // Returns false with `error` when the rename fails, so callers can
  // abort recovery instead of destroying the original file.
  bool preserveCorruptIndex(QString *error = nullptr) {
    return moveCorruptIndexAside(dataDir_, indexPath_, nullptr, error);
  }

  bool rebuildFromEntries(Item *parent) {
    if (!parent)
      return false;
    clearItems(parent);
    QDir entries(QDir(dataDir_).filePath("entries"));
    const QStringList names =
        entries.entryList({"*.json"}, QDir::Files, QDir::Name);
    int created = 0;
    QSet<QString> loaded;
    QHash<QString, QByteArray> cache;
    for (const QString &name : names) {
      QFile file(entries.filePath(name));
      if (file.size() > 64 * 1024 * 1024 || !file.open(QIODevice::ReadOnly))
        continue;
      const QByteArray diskBytes = file.readAll();
      const QJsonDocument doc = QJsonDocument::fromJson(diskBytes);
      if (!doc.isObject())
        continue;
      const auto entry = doc.object();
      if (!entry["body"].isString() ||
          (entry.contains("rich") && !entry["rich"].isString()))
        continue;
      QString title = entry["title"].toString();
      if (title.isEmpty())
        title = name.left(name.size() - 5);
      auto *item = createEntry(parent, title, entry["body"].toString());
      item->setData(0, Rich, entry["rich"].toString());
      item->setData(0, EntryFile, "entries/" + name);
      item->setData(0, EntryTitle, title);
      loaded.insert(QStringLiteral("entries/") + name);
      const QJsonObject canonical{{"title", title},
                                  {"body", entry["body"].toString()},
                                  {"rich", entry["rich"].toString()}};
      const QByteArray normalized = normalizedEntryBytes(canonical);
      if (diskBytes == normalized)
        cache.insert(QStringLiteral("entries/") + name,
                     entryHash(normalized));
      ++created;
    }
    tracked_ = loaded;
    entryHashCache_ = cache;
    return created > 0;
  }

  int countUntrackedEntryFiles() const {
    return ::countUntrackedEntryFiles(dataDir_, tracked_);
  }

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

  static void clearItems(Item *parent) {
    if (!parent)
      return;
    while (parent->childCount()) {
      auto *item = parent->takeChild(0);
      delete item;
    }
  }

  static QByteArray normalizedEntryBytes(const QJsonObject &entry) {
    return QJsonDocument(entry).toJson();
  }

  static QByteArray entryHash(const QByteArray &normalized) {
    return QCryptographicHash::hash(normalized, QCryptographicHash::Sha256);
  }

  void pruneBackups() const {
    const QStringList backups = sortedBackupFiles(dataDir_);
    for (int i = 0; i + 5 < backups.size(); ++i)
      QFile::remove(backups.at(i));
  }

  QJsonObject saveEntry(Item *item, QSet<QString> &used,
                        const QSet<QString> &existingOnDisk, bool &ok,
                        QString *error, SaveStats *stats, int depth = 0,
                        QSet<QString> *written = nullptr) {
    if (!ok)
      return {};
    auto fail = [&](const QString &message) {
      if (error)
        *error = message;
      ok = false;
      return QJsonObject{};
    };
    if (depth > 64)
      return fail(QStringLiteral("词条嵌套层级过深。"));
    const QString title = item->text(0);
    const QString storedFile = item->data(0, EntryFile).toString();
    const QString storedTitle = item->data(0, EntryTitle).toString();
    QString rel;
    // storedFile reuse deliberately ignores existingOnDisk: it is
    // this entry's own already-tracked file. Only fresh allocations
    // must avoid overwriting untracked files left on disk (e.g.
    // after restoring an older backup).
    if (!storedFile.isEmpty() && storedTitle == title &&
        storedFile.startsWith(QStringLiteral("entries/")) &&
        !used.contains(storedFile.toCaseFolded()))
      rel = storedFile;
    else
      rel = allocateEntryRelPath(entryBaseNameForTitle(title), used,
                                 existingOnDisk);
    used.insert(rel.toCaseFolded());
    if (written)
      written->insert(rel);
    const QString absolute = QDir(dataDir_).filePath(rel);
    if (!QDir().mkpath(QFileInfo(absolute).absolutePath()))
      return fail(QStringLiteral("无法创建目录：\n") + absolute);
    const QJsonObject entry{{"title", title},
                            {"body", item->data(0, Body).toString()},
                            {"rich", item->data(0, Rich).toString()}};
    // Incremental write: skip entries whose normalized bytes still
    // match the cache (and whose file is still there at that size).
    // The cache is updated only after a successful write, so a
    // failed save never marks unwritten content as saved; entries
    // written before a later failure (or a failed index write)
    // stay cached and are skipped by the retry.
    const QByteArray normalized = normalizedEntryBytes(entry);
    const QByteArray hash = entryHash(normalized);
    const auto cached = entryHashCache_.find(rel);
    const QFileInfo onDisk(absolute);
    if (cached != entryHashCache_.end() && cached.value() == hash &&
        onDisk.isFile() && onDisk.size() == normalized.size()) {
      if (stats)
        ++stats->entriesSkipped;
    } else {
      QString writeError;
      if (!writeJson(absolute, entry, &writeError))
        return fail(absolute + QStringLiteral("\n") + writeError);
      entryHashCache_.insert(rel, hash);
      if (stats) {
        ++stats->entriesWritten;
        stats->bytesWritten += normalized.size();
      }
    }
    item->setData(0, EntryFile, rel);
    item->setData(0, EntryTitle, title);
    QJsonArray children;
    for (int i = 0; i < item->childCount(); ++i) {
      const auto child = saveEntry(item->child(i), used, existingOnDisk, ok,
                                   error, stats, depth + 1, written);
      if (!ok)
        return {};
      children.append(child);
    }
    return QJsonObject{{"title", title}, {"file", rel}, {"children", children}};
  }

  static bool decodeFiles(Item *parent, const QJsonArray &array,
                          const QString &dir, int depth = 0,
                          QSet<QString> *tracked = nullptr,
                          QString *failure = nullptr,
                          QHash<QString, QByteArray> *cache = nullptr) {
    auto fail = [failure](const QString &reason) {
      if (failure)
        *failure = reason;
      return false;
    };
    if (depth > 64)
      return fail(QStringLiteral("词条嵌套层级过深"));
    for (const auto &value : array) {
      const auto obj = value.toObject();
      if (!obj["title"].isString() || !obj["file"].isString() ||
          !obj["children"].isArray())
        return fail(QStringLiteral("索引中的词条记录格式非法"));
      const QString rel = QDir::cleanPath(obj["file"].toString());
      if (rel.isEmpty() || QDir::isAbsolutePath(rel) || rel == ".." ||
          rel.startsWith("../") || !rel.startsWith(QStringLiteral("entries/")))
        return fail(QStringLiteral("索引引用了词条目录外的文件：%1").arg(rel));
      const QString absolute = QDir(dir).filePath(rel);
      if (!pathInsideDirectory(dir, absolute))
        return fail(QStringLiteral("词条文件路径越界：%1").arg(rel));
      QFile file(absolute);
      if (file.size() > 64 * 1024 * 1024 || !file.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("词条文件缺失或无法读取：%1").arg(rel));
      const QByteArray diskBytes = file.readAll();
      const auto doc = QJsonDocument::fromJson(diskBytes);
      if (!doc.isObject())
        return fail(QStringLiteral("词条文件 JSON 非法：%1").arg(rel));
      const auto entry = doc.object();
      if (!entry["body"].isString() ||
          (entry.contains("rich") && !entry["rich"].isString()))
        return fail(QStringLiteral("词条文件内容格式非法：%1").arg(rel));
      auto *item = createEntry(parent, obj["title"].toString(),
                               entry["body"].toString());
      item->setData(0, Rich, entry["rich"].toString());
      item->setData(0, EntryFile, rel);
      item->setData(0, EntryTitle, obj["title"].toString());
      if (tracked)
        tracked->insert(rel);
      if (cache) {
        // Prefill only when the bytes on disk are already the
        // canonical form a save would write, so the first save
        // after an upgrade does not rewrite every entry. The cache
        // is provisional until the whole load succeeds.
        const QJsonObject canonical{{"title", obj["title"].toString()},
                                    {"body", entry["body"].toString()},
                                    {"rich", entry["rich"].toString()}};
        const QByteArray normalized = normalizedEntryBytes(canonical);
        if (diskBytes == normalized)
          cache->insert(rel, entryHash(normalized));
      }
      if (!decodeFiles(item, obj["children"].toArray(), dir, depth + 1,
                       tracked, failure, cache))
        return false;
    }
    return true;
  }
};
