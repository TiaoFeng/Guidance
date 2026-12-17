#pragma once
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <functional>

inline QString entryBaseNameForTitle(const QString &title) {
  QString name = title.trimmed();
  name.remove(QRegularExpression(QStringLiteral("^关于\\s*")));
  name.replace(QRegularExpression(QStringLiteral(R"([/\\:*?"<>|\x00-\x1f])")),
               "_");
  name.remove(QRegularExpression(QStringLiteral(R"(\.+$)")));
  name = name.trimmed();
  while (name.startsWith('.'))
    name.remove(0, 1);
  if (name.size() > 80) {
    int cut = 80;
    // Do not split a surrogate pair at the boundary (e.g. 79 ASCII
    // units followed by an emoji): backing off one unit keeps the
    // file name free of a lone high surrogate.
    if (name.at(cut - 1).isHighSurrogate() &&
        name.at(cut).isLowSurrogate())
      --cut;
    name.truncate(cut);
  }
  name = name.trimmed();
  static const QSet<QString> reserved = [] {
    QSet<QString> names = {"con", "prn", "aux", "nul"};
    for (int i = 1; i <= 9; ++i) {
      names.insert("com" + QString::number(i));
      names.insert("lpt" + QString::number(i));
    }
    return names;
  }();
  // Windows reserves the stem before the first dot as well, so
  // the underscore goes before that dot: con.txt -> con_.txt,
  // nul.tar.gz -> nul_.tar.gz. Trailing spaces/dots on the stem
  // itself are stripped first ("con .txt" is still reserved).
  const int dot = name.indexOf('.');
  QString stem = (dot < 0 ? name : name.left(dot)).trimmed();
  while (stem.endsWith('.'))
    stem.chop(1);
  if (reserved.contains(stem.toLower())) {
    name = stem + "_" + (dot < 0 ? QString() : name.mid(dot));
  }
  return name.isEmpty() ? QStringLiteral("未命名") : name;
}

// Tracked entry files that are no longer referenced. `tracked` keeps
// the original case of the paths as loaded from disk; `used` holds
// case-folded paths (as in allocateEntryRelPath), so membership is
// tested case-insensitively. Files that were never tracked (e.g.
// created after a restored backup) are never returned here.
inline QSet<QString> staleTrackedEntryFiles(const QSet<QString> &tracked,
                                            const QSet<QString> &used) {
  QSet<QString> stale;
  for (const QString &rel : tracked)
    if (!used.contains(rel.toCaseFolded()))
      stale.insert(rel);
  return stale;
}

// Entry files on disk that the tracked (loaded) set does not
// reference, e.g. entries created after the backup a restored
// index came from. Counted case-insensitively so recovery can
// tell the user about them instead of silently ignoring them;
// they are never deleted by tracked-only cleanup.
inline int countUntrackedEntryFiles(const QString &dir,
                                    const QSet<QString> &tracked) {
  QSet<QString> folded;
  for (const QString &rel : tracked)
    folded.insert(QDir::cleanPath(rel).toCaseFolded());
  int count = 0;
  const QStringList names =
      QDir(QDir(dir).filePath("entries")).entryList({"*.json"}, QDir::Files);
  for (const QString &name : names)
    if (!folded.contains(
            (QStringLiteral("entries/") + name).toCaseFolded()))
      ++count;
  return count;
}

// First free <prefix><stamp>[-n]<suffix> path in dir: timestamped
// backup/corrupt-index names stay unique even when two operations
// land in the same millisecond (a plain QFile::copy/rename to an
// existing destination would fail or overwrite instead).
inline QString uniqueStampedPath(const QString &dir, const QString &prefix,
                                 const QString &stamp,
                                 const QString &suffix) {
  QString dest = QDir(dir).filePath(prefix + stamp + suffix);
  for (int n = 1; QFile::exists(dest); ++n)
    dest = QDir(dir).filePath(
        QStringLiteral("%1%2-%3%4").arg(prefix, stamp).arg(n).arg(suffix));
  return dest;
}

// Backup files in dir, oldest first, ordered by (timestamp,
// numeric collision suffix). Plain lexicographic order is wrong
// here: '-' sorts before '.', so diary.before-<stamp>-1.json
// would precede the plain <stamp>.json from the same millisecond
// and "latest backup" / pruning would pick the older file.
inline QStringList sortedBackupFiles(const QString &dir) {
  static const QRegularExpression pattern(
      QStringLiteral(R"(^diary\.before-(\d{8}-\d{6}-\d{3})(?:-(\d+))?\.json$)"));
  struct Keyed {
    QString stamp;
    int suffix = 0;
    QString path;
  };
  QList<Keyed> keyed;
  const QStringList names =
      QDir(dir).entryList({"diary.before-*.json"}, QDir::Files);
  for (const QString &name : names) {
    const auto match = pattern.match(name);
    Keyed entry;
    entry.path = QDir(dir).filePath(name);
    if (match.hasMatch()) {
      entry.stamp = match.captured(1);
      entry.suffix = match.captured(2).toInt();
    }
    keyed << entry;
  }
  std::sort(keyed.begin(), keyed.end(), [](const Keyed &a, const Keyed &b) {
    if (a.stamp != b.stamp)
      return a.stamp < b.stamp;
    if (a.suffix != b.suffix)
      return a.suffix < b.suffix;
    return a.path < b.path;
  });
  QStringList result;
  for (const auto &entry : keyed)
    result << entry.path;
  return result;
}

// Newest backup not in `tried` (full paths), or empty.
inline QString latestBackupFile(const QString &dir,
                                const QSet<QString> &tried) {
  const QStringList backups = sortedBackupFiles(dir);
  for (int i = backups.size() - 1; i >= 0; --i)
    if (!tried.contains(backups.at(i)))
      return backups.at(i);
  return {};
}

// Timestamp parsed from a diary.before-<stamp>[-n].json backup
// file name; invalid when the name carries no parseable stamp.
// Backup throttling compares these stamps, so it survives process
// restarts and stays consistent across platforms.
inline QDateTime backupDateTime(const QString &backupPath) {
  static const QRegularExpression pattern(
      QStringLiteral(R"(^diary\.before-(\d{8})-(\d{6})-(\d{3})(?:-\d+)?\.json$)"));
  const QRegularExpressionMatch match =
      pattern.match(QFileInfo(backupPath).fileName());
  if (!match.hasMatch())
    return {};
  const QString date = match.captured(1), time = match.captured(2);
  const QDateTime stamp(
      QDate(date.left(4).toInt(), date.mid(4, 2).toInt(), date.right(2).toInt()),
      QTime(time.left(2).toInt(), time.mid(2, 2).toInt(), time.right(2).toInt(),
            match.captured(3).toInt()));
  return stamp.isValid() ? stamp : QDateTime{};
}

// Human-readable timestamp of a backup file, for showing in the
// recovery dialog. Empty when the name has no parseable stamp.
inline QString backupTimestampText(const QString &backupPath) {
  const QDateTime stamp = backupDateTime(backupPath);
  if (!stamp.isValid())
    return {};
  return stamp.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
}

// `used` holds case-folded relative paths so allocation stays unique
// on case-insensitive filesystems. `unavailable` is the set of files
// already present on disk (also case-folded by the caller, though
// this function folds defensively): a freshly restored backup must
// never allocate over an untracked entry file that happens to share
// the new title's base name. Callers keep storedFile reuse separate
// from allocation, so loaded entries can still reuse their own file.
inline QString allocateEntryRelPath(const QString &base,
                                    const QSet<QString> &used,
                                    const QSet<QString> &unavailable) {
  QSet<QString> blocked;
  blocked.reserve(unavailable.size());
  for (const QString &rel : unavailable)
    blocked.insert(rel.toCaseFolded());
  for (int n = 1;; ++n) {
    const QString stem = n == 1 ? base : base + "-" + QString::number(n);
    const QString rel = QStringLiteral("entries/") + stem + ".json";
    const QString folded = rel.toCaseFolded();
    if (!used.contains(folded) && !blocked.contains(folded))
      return rel;
  }
}
inline QString allocateEntryRelPath(const QString &base,
                                    const QSet<QString> &used) {
  static const QSet<QString> none;
  return allocateEntryRelPath(base, used, none);
}

struct RecoveryAttempt {
  bool recovered = false;
  bool preserved = false;
};

// Recovery must succeed before the corrupt index is moved aside, so a failed
// backup load or rebuild leaves the original diary.json in place.
inline RecoveryAttempt recoverThenPreserve(
    const std::function<bool()> &recover,
    const std::function<bool()> &preserve) {
  if (!recover())
    return {};
  return {true, preserve()};
}

// Move an unreadable index file to diary.corrupt-<timestamp>.json. A missing
// index is treated as already preserved. Returns false with `error` when the
// rename fails so callers can abort instead of overwriting the original.
inline bool moveCorruptIndexAside(const QString &dir, const QString &indexPath,
                                  QString *preservedPath = nullptr,
                                  QString *error = nullptr) {
  if (preservedPath)
    preservedPath->clear();
  if (!QFile::exists(indexPath))
    return true;
  const QString stamp =
      QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-zzz");
  const QString dest = uniqueStampedPath(dir, QStringLiteral("diary.corrupt-"),
                                         stamp, QStringLiteral(".json"));
  QFile file(indexPath);
  if (!file.rename(dest)) {
    if (error)
      *error = file.errorString();
    return false;
  }
  if (preservedPath)
    *preservedPath = dest;
  return true;
}

