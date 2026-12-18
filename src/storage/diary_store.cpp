#include "diary_store.h"
#include "assetrefs.h"
#include "entry_files.h"
#include "path_utils.h"
#include "preferences.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>

namespace {
// The default entry node: a plain tree item (tests and any
// headless use). The Diary window installs a factory instead so
// loaded/created entries are its UI Entry subclass.
Item *makePlainEntry(Item *parent, const QString &title) {
  auto *item = new Item(parent);
  item->setText(0, title);
  return item;
}

Item *makeEntryWithFactory(const DiaryStore::EntryFactory *factory,
                           Item *parent, const QString &title) {
  Item *item = factory && *factory ? (*factory)(parent, title) : nullptr;
  return item ? item : makePlainEntry(parent, title);
}
} // namespace

DiaryStore::DiaryStore(const QString &dir, EntryFactory factory)
    : dataDir_(QDir(dir).absolutePath()),
      indexPath_(QDir(dataDir_).filePath("diary.json")),
      entryFactory_(std::move(factory)) {}

void DiaryStore::setEntryFactory(EntryFactory factory) {
  entryFactory_ = std::move(factory);
}

const QString &DiaryStore::directory() const { return dataDir_; }

const QString &DiaryStore::indexPath() const { return indexPath_; }

const QSet<QString> &DiaryStore::trackedEntryFiles() const { return tracked_; }

int DiaryStore::cachedEntryCount() const { return entryHashCache_.size(); }

Item *DiaryStore::createEntry(Item *parent, const QString &title,
                              const QString &body) const {
  auto *item = makeEntryWithFactory(&entryFactory_, parent, title);
  item->setData(0, Body, body);
  return item;
}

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
    // Canonical containment: the data directory itself may be a
    // user-chosen symlink, but the entries directory must resolve
    // to somewhere inside its canonical form.
    const QString canonicalData =
        normalizedPathSeparators(QFileInfo(dataDir_).canonicalFilePath());
    const QString canonicalEntries =
        normalizedPathSeparators(info.canonicalFilePath());
    QString dataPrefix = canonicalData;
    while (dataPrefix.size() > 1 && dataPrefix.endsWith(QChar('/')))
      dataPrefix.chop(1);
    if (!dataPrefix.endsWith(QChar('/')))
      dataPrefix += QChar('/');
    if (canonicalData.isEmpty() || canonicalEntries.isEmpty() ||
        !canonicalEntries.startsWith(dataPrefix))
      return fail(QStringLiteral("词条目录越界，已拒绝访问：\n") + entriesPath);
    return true;
  }

bool DiaryStore::loadIndexFile(Item *parent, QString *failure) {
    return loadIndexFile(parent, indexPath_, failure);
  }

bool DiaryStore::loadIndexFile(Item *parent, const QString &indexPath,
                     QString *failure) {
    auto fail = [failure](const QString &reason) {
      if (failure)
        *failure = reason;
      return false;
    };
    if (!parent)
      return fail(QStringLiteral("无词条树"));
    // A symlinked index is never followed, here or in backups:
    // reading it would pull an outside file into the diary, and
    // copying it for backup would import the target's contents.
    if (QFileInfo(indexPath).isSymLink())
      return fail(QStringLiteral("索引文件是符号链接，已拒绝读取"));
    QString entriesError;
    if (!validateEntriesDirectory(&entriesError))
      return fail(entriesError);
    clearItems(parent);
    QFile file(indexPath);
    if (file.size() > kMaxIndexJsonBytes || !file.open(QIODevice::ReadOnly))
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
                     &decodeFailure, &cache, &entryFactory_)) {
      clearItems(parent);
      qWarning("Failed to load index %s: %s", qPrintable(indexPath),
               qPrintable(decodeFailure));
      return fail(decodeFailure);
    }
    tracked_ = loaded;
    entryHashCache_ = cache;
    return true;
  }

bool DiaryStore::save(Item *root, SaveStats *stats,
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
    for (int i = 0; i < root->childCount() && ok; ++i)
      about.append(saveEntry(root->child(i), used, existingOnDisk, ok, error,
                             stats, 0, &written));
    if (!ok)
      return false;
    const QJsonObject index{{"format", 2}, {"about", about}};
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

QString DiaryStore::latestBackup(const QSet<QString> &tried) const {
    return latestBackupFile(dataDir_, tried);
  }

bool DiaryStore::preserveCorruptIndex(QString *error) {
    return moveCorruptIndexAside(dataDir_, indexPath_, nullptr, error);
  }

bool DiaryStore::rebuildFromEntries(Item *parent) {
    if (!parent)
      return false;
    if (!validateEntriesDirectory())
      return false;
    clearItems(parent);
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
    QSet<QString> loaded;
    QHash<QString, QByteArray> cache;
    for (const QFileInfo &info : infos) {
      if (info.isDir())
        continue;
      const QString name = info.fileName();
      QFile file(entries.filePath(name));
      if (file.size() > kMaxEntryJsonBytes || !file.open(QIODevice::ReadOnly))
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

int DiaryStore::countUntrackedEntryFiles() const {
    return ::countUntrackedEntryFiles(dataDir_, tracked_);
  }

void DiaryStore::clearItems(Item *parent) {
    if (!parent)
      return;
    while (parent->childCount()) {
      auto *item = parent->takeChild(0);
      delete item;
    }
  }

QByteArray DiaryStore::normalizedEntryBytes(const QJsonObject &entry) {
    return QJsonDocument(entry).toJson();
  }

QByteArray DiaryStore::entryHash(const QByteArray &normalized) {
    return QCryptographicHash::hash(normalized, QCryptographicHash::Sha256);
  }

void DiaryStore::pruneBackups() const {
    const QStringList backups = sortedBackupFiles(dataDir_);
    for (int i = 0; i + kMaxRetainedBackups < backups.size(); ++i)
      QFile::remove(backups.at(i));
  }

QJsonObject DiaryStore::saveEntry(Item *item, QSet<QString> &used,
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
    const QString canonicalEntries = normalizedPathSeparators(
        QFileInfo(entriesDir).canonicalFilePath());
    const QString canonicalParent = normalizedPathSeparators(
        QFileInfo(targetInfo.absolutePath()).canonicalFilePath());
    const bool parentIsEntries =
        !canonicalEntries.isEmpty() && canonicalParent == canonicalEntries;
    if (!cleanRel.startsWith(QStringLiteral("entries/")) ||
        cleanRel.size() <= QStringLiteral("entries/").size() ||
        cleanRel.mid(QStringLiteral("entries/").size())
            .contains(QChar('/')) ||
        !parentIsEntries || targetInfo.isSymLink() ||
        (targetInfo.exists() && !targetInfo.isFile()) ||
        QFileInfo(targetInfo.absolutePath()).isSymLink())
      return fail(QStringLiteral("词条文件路径非法或为符号链接，已拒绝写入：\n") +
                  absolute);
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

bool DiaryStore::decodeFiles(Item *parent, const QJsonArray &array,
                          const QString &dir, int depth,
                          QSet<QString> *tracked,
                          QString *failure,
                          QHash<QString, QByteArray> *cache,
                          const EntryFactory *factory) {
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
      // Entry files are a single level under entries/; a nested
      // reference would let a planted entries/sub symlink steer
      // reads outside, so refuse it like any other bad path.
      if (rel.mid(QStringLiteral("entries/").size()).contains(QChar('/')))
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
      const QByteArray diskBytes = file.readAll();
      const auto doc = QJsonDocument::fromJson(diskBytes);
      if (!doc.isObject())
        return fail(QStringLiteral("词条文件 JSON 非法：%1").arg(rel));
      const auto entry = doc.object();
      if (!entry["body"].isString() ||
          (entry.contains("rich") && !entry["rich"].isString()))
        return fail(QStringLiteral("词条文件内容格式非法：%1").arg(rel));
      auto *item = makeEntryWithFactory(factory, parent,
                                        obj["title"].toString());
      item->setData(0, Body, entry["body"].toString());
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
                       tracked, failure, cache, factory))
        return false;
    }
    return true;
  }
