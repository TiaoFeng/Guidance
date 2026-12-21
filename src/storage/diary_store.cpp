#include "diary_store.h"
#include "entry_files.h"
#include "json_io.h"
#include "path_utils.h"
#include "size_limits.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>

DiaryStore::DiaryStore(const QString &dir)
    : dataDir_(QDir(dir).absolutePath()),
      indexPath_(QDir(dataDir_).filePath("diary.json")) {}

const QString &DiaryStore::directory() const { return dataDir_; }

const QString &DiaryStore::indexPath() const { return indexPath_; }

const QSet<QString> &DiaryStore::trackedEntryFiles() const { return tracked_; }

int DiaryStore::cachedEntryCount() const { return entryHashCache_.size(); }

bool DiaryStore::validateEntriesDirectory(QString *error) const {
    auto fail = [error](const QString &message) {
      if (error)
        *error = message;
      return false;
    };
    const QString entriesPath = QDir(dataDir_).filePath("entries");
    const QFileInfo info(entriesPath);
    if (info.isSymLink())
      return fail(QStringLiteral("词条目录是符号链接，已拒绝访问：\n") +
                  entriesPath);
    if (info.exists() && !info.isDir())
      return fail(QStringLiteral("词条目录不是目录：\n") + entriesPath);
    if (!info.exists())
      return true;
    // The entries directory must resolve canonically inside the data
    // directory (the data directory itself may be a user-chosen
    // symlink, but not entries/).
    if (!pathInsideCanonicalDirectory(dataDir_, entriesPath))
      return fail(QStringLiteral("词条目录越界，已拒绝访问：\n") + entriesPath);
    return true;
  }

bool DiaryStore::loadIndexFile(EntryRecord *root, QString *failure) {
    return loadIndexFile(root, indexPath_, failure);
  }

bool DiaryStore::loadIndexFile(EntryRecord *root, const QString &indexPath,
                     QString *failure) {
    auto fail = [failure](const QString &reason) {
      if (failure)
        *failure = reason;
      return false;
    };
    if (!root)
      return fail(QStringLiteral("无词条树"));
    // A symlinked index is never followed, here or in backups:
    // reading it would pull an outside file into the diary, and
    // copying it for backup would import the target's contents.
    if (QFileInfo(indexPath).isSymLink())
      return fail(QStringLiteral("索引文件是符号链接，已拒绝读取"));
    QString entriesError;
    if (!validateEntriesDirectory(&entriesError))
      return fail(entriesError);
    clearEntries(root);
    QFile file(indexPath);
    if (file.size() > kMaxIndexJsonBytes || !file.open(QIODevice::ReadOnly))
      return fail(QStringLiteral("无法读取索引文件（不存在、过大或不可读）"));
    QByteArray indexBytes;
    if (!readAllWithinLimit(file, kMaxIndexJsonBytes, &indexBytes))
      return fail(QStringLiteral("无法读取索引文件（不存在、过大或不可读）"));
    const QJsonDocument doc = QJsonDocument::fromJson(indexBytes);
    const auto obj = doc.object();
    const int format = obj["format"].toInt();
    if (!doc.isObject() || (format != 2 && format != 3) ||
        !obj["about"].isArray())
      return fail(QStringLiteral("索引 JSON 非法或格式不支持"));
    QSet<QString> loaded;
    QHash<QString, QByteArray> cache;
    QString decodeFailure;
    if (!decodeFiles(root, obj["about"].toArray(), dataDir_, 0, &loaded,
                     &decodeFailure, &cache)) {
      clearEntries(root);
      qWarning("Failed to load index %s: %s", qPrintable(indexPath),
               qPrintable(decodeFailure));
      return fail(decodeFailure);
    }
    tracked_ = loaded;
    entryHashCache_ = cache;
    return true;
  }

bool DiaryStore::save(EntryRecord *root, SaveStats *stats,
            QString *error) {
    if (stats)
      *stats = SaveStats{};
    auto fail = [error](const QString &message) {
      if (error)
        *error = message;
      return false;
    };
    if (!root)
      return fail(QStringLiteral("无词条树"));
    // Refuse to write through a symlinked entries directory;
    // re-validate after creation so a link planted or swapped in
    // around mkpath is caught before any entry file is written.
    QString entriesError;
    if (!validateEntriesDirectory(&entriesError))
      return fail(entriesError);
    if (!QDir().mkpath(QDir(dataDir_).filePath("entries")))
      return fail(QStringLiteral("无法创建目录：\n") +
                  QDir(dataDir_).filePath("entries"));
    if (!validateEntriesDirectory(&entriesError))
      return fail(entriesError);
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
    for (int i = 0; i < root->children.size() && ok; ++i)
      about.append(saveEntry(root->children[i], used, existingOnDisk, ok,
                             error, stats, 0, &written));
    if (!ok)
      return false;
    // Format 3 adds optional external-link metadata to entry payloads while
    // keeping the index node shape unchanged. Format 2 indexes remain readable
    // and are upgraded on the next save; older builds reject format 3.
    const QJsonObject index{{"format", 3}, {"about", about}};
    // Write-side mirror of the load cap: never produce an index
    // the next start would refuse as oversized.
    if (QJsonDocument(index).toJson().size() > kMaxIndexJsonBytes)
      return fail(QStringLiteral("索引内容超过 %1 字节上限，已停止保存。")
                      .arg(kMaxIndexJsonBytes));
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

bool DiaryStore::backupIndex(const QDateTime &now) {
    // Never copy through a symlinked index into the data
    // directory; loadIndexFile already refuses such an index, and
    // save() must not proceed on the strength of a backup either.
    if (QFileInfo(indexPath_).isSymLink())
      return false;
    if (!QFile::exists(indexPath_))
      return true;
    const QStringList backups = sortedBackupFiles(dataDir_);
    if (!backups.isEmpty()) {
      QDateTime latest = backupDateTime(backups.last());
      if (!latest.isValid())
        latest = QFileInfo(backups.last()).lastModified();
      if (latest.isValid() && now < latest.addSecs(kBackupIntervalSeconds))
        return true;
    }
    const QString stamp = now.toString(QLatin1String(kBackupStampFormat));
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

QString DiaryStore::latestBackup(const QSet<QString> &tried) const {
    return latestBackupFile(dataDir_, tried);
  }

bool DiaryStore::preserveCorruptIndex(QString *error) {
    return moveCorruptIndexAside(dataDir_, indexPath_, nullptr, error);
  }

bool DiaryStore::rebuildFromEntries(EntryRecord *root, int *skippedOut) {
    if (skippedOut)
      *skippedOut = 0;
    if (!root)
      return false;
    if (!validateEntriesDirectory())
      return false;
    clearEntries(root);
    QDir entries(QDir(dataDir_).filePath("entries"));
    const QFileInfoList infos =
        entries.entryInfoList({"*.json"}, QDir::AllEntries, QDir::Name);
    // A symlinked entry (file or directory) fails the rebuild
    // outright instead of being silently skipped or read through
    // to whatever it points at.
    for (const QFileInfo &info : infos)
      if (info.isSymLink())
        return false;
    int created = 0;
    int skipped = 0;
    QSet<QString> loaded;
    QHash<QString, QByteArray> cache;
    for (const QFileInfo &info : infos) {
      if (info.isDir())
        continue;
      const QString name = info.fileName();
      QFile file(entries.filePath(name));
      if (file.size() > kMaxEntryJsonBytes || !file.open(QIODevice::ReadOnly)) {
        ++skipped;
        continue;
      }
      QByteArray diskBytes;
      if (!readAllWithinLimit(file, kMaxEntryJsonBytes, &diskBytes)) {
        ++skipped;
        continue;
      }
      const QJsonDocument doc = QJsonDocument::fromJson(diskBytes);
      if (!doc.isObject()) {
        ++skipped;
        continue;
      }
      const auto entry = doc.object();
      EntryPayload payload;
      if (!parseEntryPayload(entry, &payload)) {
        ++skipped;
        continue;
      }
      QString title = payload.title;
      if (title.isEmpty())
        title = name.left(name.size() - 5);
      const QString rel = QStringLiteral("entries/") + name;
      EntryRecord record;
      record.title = title;
      record.body = payload.body;
      record.rich = payload.rich;
      record.file = rel;
      record.savedTitle = title;
      record.link = payload.link;
      root->children.append(record);
      loaded.insert(rel);
      const QByteArray normalized =
          canonicalEntryBytes({title, payload.body, payload.rich, payload.link});
      if (diskBytes == normalized)
        cache.insert(rel, entryHash(normalized));
      ++created;
    }
    tracked_ = loaded;
    entryHashCache_ = cache;
    if (skippedOut)
      *skippedOut = skipped;
    return created > 0;
  }

int DiaryStore::countUntrackedEntryFiles() const {
    return ::countUntrackedEntryFiles(dataDir_, tracked_);
  }

void DiaryStore::clearEntries(EntryRecord *root) {
    if (root)
      root->children.clear();
  }

QByteArray DiaryStore::entryHash(const QByteArray &normalized) {
    return QCryptographicHash::hash(normalized, QCryptographicHash::Sha256);
  }

void DiaryStore::pruneBackups() const {
    const QStringList backups = sortedBackupFiles(dataDir_);
    for (int i = 0; i + kMaxRetainedBackups < backups.size(); ++i)
      QFile::remove(backups.at(i));
  }

QJsonObject DiaryStore::saveEntry(EntryRecord &entry, QSet<QString> &used,
                        const QSet<QString> &existingOnDisk, bool &ok,
                        QString *error, SaveStats *stats, int depth,
                        QSet<QString> *written) {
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
    const QString title = entry.title;
    const QString storedFile = entry.file;
    const QString storedTitle = entry.savedTitle;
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
    // Re-validate the destination at write time. Entry files are
    // always a single level under entries/ (allocateEntryRelPath
    // never nests), so anything deeper is rejected outright --
    // a planted entries/sub symlink then has no path to hide
    // behind. The canonical parent must be the canonical entries
    // directory itself: comparing canonical forms (both sides
    // exist by now) keeps this working when the data directory
    // itself is a user-chosen symlink path, where a lexical
    // containment check on a not-yet-existing target would fail
    // spuriously. An existing target (or parent) must not be a
    // symlink -- a planted link must never be followed or
    // overwritten through.
    const QString cleanRel = QDir::cleanPath(rel);
    const QString entriesDir = QDir(dataDir_).filePath("entries");
    const QFileInfo targetInfo(absolute);
    const QString canonicalEntries = canonicalPath(entriesDir);
    const QString canonicalParent = canonicalPath(targetInfo.absolutePath());
    const bool parentIsEntries =
        !canonicalEntries.isEmpty() && canonicalParent == canonicalEntries;
    if (!isValidEntryRelPath(cleanRel) || !parentIsEntries ||
        targetInfo.isSymLink() ||
        (targetInfo.exists() && !targetInfo.isFile()) ||
        QFileInfo(targetInfo.absolutePath()).isSymLink())
      return fail(QStringLiteral("词条文件路径非法或为符号链接，已拒绝写入：\n") +
                  absolute);
    if (!QDir().mkpath(QFileInfo(absolute).absolutePath()))
      return fail(QStringLiteral("无法创建目录：\n") + absolute);
    const bool linked = !entry.link.isEmpty();
    const EntryPayload payload{title, linked ? QString() : entry.body,
                               linked ? QString() : entry.rich, entry.link};
    const QJsonObject entryJson = entryPayloadJson(payload);
    // Incremental write: skip entries whose normalized bytes still
    // match the cache (and whose file is still there at that size).
    // The cache is updated only after a successful write, so a
    // failed save never marks unwritten content as saved; entries
    // written before a later failure (or a failed index write)
    // stay cached and are skipped by the retry.
    const QByteArray normalized = canonicalEntryBytes(payload);
    // Write-side mirror of the load cap in decodeFiles(): refuse
    // here, before anything reaches disk, instead of writing a
    // file the next load would reject as oversized.
    if (normalized.size() > kMaxEntryJsonBytes)
      return fail(QStringLiteral("词条「%1」内容超过 %2 字节上限，已停止保存。")
                      .arg(title)
                      .arg(kMaxEntryJsonBytes));
    const QByteArray hash = entryHash(normalized);
    const auto cached = entryHashCache_.find(rel);
    const QFileInfo onDisk(absolute);
    if (cached != entryHashCache_.end() && cached.value() == hash &&
        onDisk.isFile() && onDisk.size() == normalized.size()) {
      if (stats)
        ++stats->entriesSkipped;
    } else {
      QString writeError;
      if (!writeJson(absolute, entryJson, &writeError))
        return fail(absolute + QStringLiteral("\n") + writeError);
      entryHashCache_.insert(rel, hash);
      if (stats) {
        ++stats->entriesWritten;
        stats->bytesWritten += normalized.size();
      }
    }
    entry.file = rel;
    entry.savedTitle = title;
    QJsonArray children;
    for (EntryRecord &child : entry.children) {
      const auto childJson = saveEntry(child, used, existingOnDisk, ok,
                                       error, stats, depth + 1, written);
      if (!ok)
        return {};
      children.append(childJson);
    }
    return QJsonObject{{"title", title}, {"file", rel}, {"children", children}};
  }

bool DiaryStore::decodeFiles(EntryRecord *parent, const QJsonArray &array,
                          const QString &dir, int depth,
                          QSet<QString> *tracked,
                          QString *failure,
                          QHash<QString, QByteArray> *cache) {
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
      if (rel.isEmpty() || QDir::isAbsolutePath(rel) ||
          rel == QStringLiteral("..") ||
          rel.startsWith(QStringLiteral("../")) ||
          !rel.startsWith(QStringLiteral("entries/")))
        return fail(QStringLiteral("索引引用了词条目录外的文件：%1").arg(rel));
      // Entry files are a single level under entries/; a nested
      // reference would let a planted entries/sub symlink steer
      // reads outside, so refuse it like any other bad path.
      if (!isValidEntryRelPath(rel))
        return fail(QStringLiteral("索引引用了嵌套词条文件：%1").arg(rel));
      const QString absolute = QDir(dir).filePath(rel);
      if (!pathInsideDirectory(dir, absolute))
        return fail(QStringLiteral("词条文件路径越界：%1").arg(rel));
      // Never follow a symlinked entry file into whatever it
      // points at (same policy as asset references).
      if (QFileInfo(absolute).isSymLink())
        return fail(QStringLiteral("词条文件是符号链接，已拒绝读取：%1")
                        .arg(rel));
      QFile file(absolute);
      if (file.size() > kMaxEntryJsonBytes || !file.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("词条文件缺失或无法读取：%1").arg(rel));
      QByteArray diskBytes;
      if (!readAllWithinLimit(file, kMaxEntryJsonBytes, &diskBytes))
        return fail(QStringLiteral("词条文件缺失或无法读取：%1").arg(rel));
      const auto doc = QJsonDocument::fromJson(diskBytes);
      if (!doc.isObject())
        return fail(QStringLiteral("词条文件 JSON 非法：%1").arg(rel));
      const auto entry = doc.object();
      EntryPayload payload;
      if (!parseEntryPayload(entry, &payload))
        return fail(QStringLiteral("词条文件内容格式非法：%1").arg(rel));
      const QString title = obj["title"].toString();
      EntryRecord record;
      record.title = title;
      record.body = payload.body;
      record.rich = payload.rich;
      record.file = rel;
      record.savedTitle = title;
      record.link = payload.link;
      parent->children.append(record);
      if (tracked)
        tracked->insert(rel);
      if (cache) {
        // Prefill only when the bytes on disk are already the
        // canonical form a save would write, so the first save
        // after an upgrade does not rewrite every entry. The cache
        // is provisional until the whole load succeeds.
        const QByteArray normalized = canonicalEntryBytes(
            {title, payload.body, payload.rich, payload.link});
        if (diskBytes == normalized)
          cache->insert(rel, entryHash(normalized));
      }
      if (!decodeFiles(&parent->children.last(), obj["children"].toArray(),
                       dir, depth + 1, tracked, failure, cache))
        return false;
    }
    return true;
  }
