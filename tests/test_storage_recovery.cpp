#include "test_support.h"
#include "diary_window.h"
#include <QtTest>

namespace {
EntryRecord makeEntry(const QString &title, const QString &body = {},
                      const QString &rich = {}) {
  EntryRecord record;
  record.title = title;
  record.body = body;
  record.rich = rich;
  return record;
}
} // namespace

class StorageRecoveryTests : public QObject {
  Q_OBJECT

private slots:


  void recoveryPreservesIndexOnlyAfterSuccess() {
    QStringList calls;
    const auto failed = recoverThenPreserve(
        [&] {
          calls << QStringLiteral("recover");
          return false;
        },
        [&] {
          calls << QStringLiteral("preserve");
          return true;
        });
    QVERIFY(!failed.recovered);
    QVERIFY(!failed.preserved);
    QCOMPARE(calls, QStringList{QStringLiteral("recover")});

    calls.clear();
    const auto succeeded = recoverThenPreserve(
        [&] {
          calls << QStringLiteral("recover");
          return true;
        },
        [&] {
          calls << QStringLiteral("preserve");
          return true;
        });
    QVERIFY(succeeded.recovered);
    QVERIFY(succeeded.preserved);
    QCOMPARE(calls, QStringList({QStringLiteral("recover"),
                                 QStringLiteral("preserve")}));

    calls.clear();
    const auto preserveFailed = recoverThenPreserve(
        [&] {
          calls << QStringLiteral("recover");
          return true;
        },
        [&] {
          calls << QStringLiteral("preserve");
          return false;
        });
    QVERIFY(preserveFailed.recovered);
    QVERIFY(!preserveFailed.preserved);
    QCOMPARE(calls, QStringList({QStringLiteral("recover"),
                                 QStringLiteral("preserve")}));
  }



  void moveCorruptIndexAsideKeepsContent() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString indexPath = QDir(dir.path()).filePath("diary.json");
    QString dest = QStringLiteral("unchanged");
    QVERIFY(moveCorruptIndexAside(dir.path(), indexPath, &dest));
    QVERIFY(dest.isEmpty());

    QFile original(indexPath);
    QVERIFY(original.open(QIODevice::WriteOnly));
    const QByteArray content = QByteArrayLiteral("{\"format\":2}");
    QCOMPARE(original.write(content), qint64(content.size()));
    original.close();

    QString error;
    QVERIFY2(moveCorruptIndexAside(dir.path(), indexPath, &dest, &error),
             qPrintable(error));
    QVERIFY(!QFile::exists(indexPath));
    QVERIFY(dest.startsWith(QDir(dir.path()).filePath("diary.corrupt-")));
    QVERIFY(dest.endsWith(QStringLiteral(".json")));
    QFile preserved(dest);
    QVERIFY(preserved.open(QIODevice::ReadOnly));
    QCOMPARE(preserved.readAll(), content);
    preserved.close();

    dest = QStringLiteral("stale");
    QVERIFY(moveCorruptIndexAside(dir.path(), indexPath, &dest));
    QVERIFY(dest.isEmpty());
  }



  void trackedEntryCleanupOnlyRemovesTrackedStaleFiles() {
    const QSet<QString> tracked{QStringLiteral("entries/A.json"),
                                QStringLiteral("entries/B.json"),
                                QStringLiteral("entries/c.json")};
    // entries/E.json exists on disk but was never tracked (created
    // after a restored backup): it is not part of `tracked`, so the
    // cleanup rule can never select it for deletion.
    const QSet<QString> used{QStringLiteral("entries/a.json")};
    QCOMPARE(staleTrackedEntryFiles(tracked, used),
             QSet<QString>({QStringLiteral("entries/B.json"),
                            QStringLiteral("entries/c.json")}));
    QCOMPARE(staleTrackedEntryFiles(tracked, {}), tracked);
    QCOMPARE(staleTrackedEntryFiles(
                 tracked,
                 QSet<QString>{QStringLiteral("entries/a.json"),
                               QStringLiteral("entries/b.json"),
                               QStringLiteral("entries/c.json")}),
             QSet<QString>());
  }



  void backupNamesAreUniqueAndUntrackedEntriesCounted() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString stamp = QStringLiteral("20260102-030405-006");
    QCOMPARE(uniqueStampedPath(dir.path(), QStringLiteral("diary.before-"),
                               stamp, QStringLiteral(".json")),
             QDir(dir.path()).filePath("diary.before-" + stamp + ".json"));
    auto touch = [](const QString &path) {
      QFile file(path);
      return file.open(QIODevice::WriteOnly) && file.write("x") > 0;
    };
    QVERIFY(touch(QDir(dir.path()).filePath("diary.before-" + stamp +
                                            ".json")));
    QCOMPARE(uniqueStampedPath(dir.path(), QStringLiteral("diary.before-"),
                               stamp, QStringLiteral(".json")),
             QDir(dir.path()).filePath("diary.before-" + stamp + "-1.json"));
    QVERIFY(touch(QDir(dir.path()).filePath("diary.before-" + stamp +
                                            "-1.json")));
    QCOMPARE(uniqueStampedPath(dir.path(), QStringLiteral("diary.before-"),
                               stamp, QStringLiteral(".json")),
             QDir(dir.path()).filePath("diary.before-" + stamp + "-2.json"));
    QVERIFY(touch(QDir(dir.path()).filePath("diary.before-" + stamp +
                                            "-2.json")));
    // Ordering is (timestamp, suffix), not lexicographic: '-'
    // sorts before '.', so name order would rank -1/-2 *before*
    // the plain file and pick the wrong "latest" backup.
    const QString plain = QDir(dir.path()).filePath("diary.before-" + stamp +
                                                    ".json");
    const QString minus1 = QDir(dir.path()).filePath("diary.before-" + stamp +
                                                     "-1.json");
    const QString minus2 = QDir(dir.path()).filePath("diary.before-" + stamp +
                                                     "-2.json");
    QCOMPARE(sortedBackupFiles(dir.path()),
             QStringList({plain, minus1, minus2}));
    QCOMPARE(latestBackupFile(dir.path(), {}), minus2);
    QCOMPARE(latestBackupFile(dir.path(), {minus2}), minus1);
    QCOMPARE(latestBackupFile(dir.path(), {minus2, minus1}), plain);
    QVERIFY(latestBackupFile(dir.path(), {plain, minus1, minus2}).isEmpty());

    QCOMPARE(backupTimestampText("diary.before-20260102-030405-006.json"),
             QStringLiteral("2026-01-02 03:04:05.006"));
    QCOMPARE(backupTimestampText("/some/dir/diary.before-20260102-030405-006-2.json"),
             QStringLiteral("2026-01-02 03:04:05.006"));
    QVERIFY(backupTimestampText("diary.before-x.json").isEmpty());
    QVERIFY(backupTimestampText("diary.before-20261340-030405-006.json")
                .isEmpty());
    QVERIFY(backupTimestampText(QString()).isEmpty());

    QVERIFY(writeEntryFile(dir.path(), "A.json", QStringLiteral("a")));
    QVERIFY(writeEntryFile(dir.path(), "B.json", QStringLiteral("b")));
    QVERIFY(writeEntryFile(dir.path(), "E.json", QStringLiteral("e")));
    // Case differs from disk; B and E were created after the backup.
    QCOMPARE(countUntrackedEntryFiles(
                 dir.path(), QSet<QString>{QStringLiteral("entries/a.json")}),
             2);
    QCOMPARE(countUntrackedEntryFiles(
                 dir.path(),
                 QSet<QString>{QStringLiteral("entries/A.json"),
                               QStringLiteral("entries/b.json"),
                               QStringLiteral("entries/E.json")}),
             0);
    QCOMPARE(countUntrackedEntryFiles(QDir(dir.path()).filePath("missing"),
                                      {}),
             0);
  }



  void failedRecoveryPreservesIndexAndUntrackedEntries() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkpath("entries"));
    const QString indexPath = QDir(dir.path()).filePath("diary.json");
    const QByteArray indexContent = QByteArrayLiteral("{\"format\":2}");
    {
      QFile index(indexPath);
      QVERIFY(index.open(QIODevice::WriteOnly));
      QCOMPARE(index.write(indexContent), qint64(indexContent.size()));
    }
    QVERIFY(writeEntryFile(dir.path(), "A.json", QStringLiteral("a")));
    QVERIFY(writeEntryFile(dir.path(), "E.json", QStringLiteral("e")));

    // A failed recovery attempt must leave the original index byte
    // for byte intact and create no corrupt-index copy.
    const auto failed = recoverThenPreserve(
        [] { return false; },
        [&] { return moveCorruptIndexAside(dir.path(), indexPath); });
    QVERIFY(!failed.recovered);
    QVERIFY(!failed.preserved);
    QVERIFY(QFile::exists(indexPath));
    {
      QFile index(indexPath);
      QVERIFY(index.open(QIODevice::ReadOnly));
      QCOMPARE(index.readAll(), indexContent);
    }
    QVERIFY(QDir(dir.path())
                .entryList({QStringLiteral("diary.corrupt-*.json")})
                .isEmpty());

    // Successful recovery moves the original aside unchanged; the
    // untracked entry file (never loaded this session) survives the
    // stale-tracked cleanup that removes A.json.
    QString preservedPath;
    const auto succeeded = recoverThenPreserve(
        [] { return true; }, [&] {
          return moveCorruptIndexAside(dir.path(), indexPath,
                                       &preservedPath);
        });
    QVERIFY(succeeded.recovered);
    QVERIFY(succeeded.preserved);
    QVERIFY(!QFile::exists(indexPath));
    {
      QFile preserved(preservedPath);
      QVERIFY(preserved.open(QIODevice::ReadOnly));
      QCOMPARE(preserved.readAll(), indexContent);
    }
    const QSet<QString> tracked{QStringLiteral("entries/A.json")};
    const QSet<QString> used;
    for (const QString &rel : staleTrackedEntryFiles(tracked, used))
      QVERIFY(QFile::remove(QDir(dir.path()).filePath(rel)));
    QVERIFY(!QFile::exists(QDir(dir.path()).filePath("entries/A.json")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("entries/E.json")));
  }



  void diaryStoreRoundTripStaleAndUntracked() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // An entry file this session never loaded (e.g. created after a
    // restored backup): saves must leave it alone and count it.
    QVERIFY(writeEntryFile(dir.path(), "untracked.json",
                           QStringLiteral("keep me")));
    DiaryStore store(dir.path());
    EntryRecord root;
    root.children.append(makeEntry(QStringLiteral("关于 Alpha"),
                                   QStringLiteral("body-a"),
                                   QStringLiteral("<p>a</p>")));
    root.children[0].children.append(makeEntry(
        QStringLiteral("Child"), QStringLiteral("body-child"),
        QStringLiteral("<p>child</p>")));
    root.children.append(makeEntry(QStringLiteral("Beta"),
                                   QStringLiteral("body-b")));
    DiaryStore::SaveStats stats;
    QString error;
    QVERIFY2(store.save(&root, &stats, &error), qPrintable(error));
    QCOMPARE(stats.entriesWritten, 3);
    QVERIFY(stats.bytesWritten > 0);
    QCOMPARE(store.countUntrackedEntryFiles(), 1);
    QCOMPARE(store.trackedEntryFiles().size(), 3);
    {
      QFile index(store.indexPath());
      QVERIFY(index.open(QIODevice::ReadOnly));
      const auto parsed = QJsonDocument::fromJson(index.readAll()).object();
      QCOMPARE(parsed["format"].toInt(), 2);
      const auto about = parsed["about"].toArray();
      QCOMPARE(about.size(), 2);
      QCOMPARE(about.at(0).toObject()["children"].toArray().size(), 1);
    }
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("entries/Alpha.json")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("entries/Child.json")));

    // Round trip through a fresh store and record tree.
    DiaryStore store2(dir.path());
    EntryRecord root2;
    QVERIFY2(store2.loadIndexFile(&root2, &error), qPrintable(error));
    QCOMPARE(root2.children.size(), 2);
    QCOMPARE(root2.children.at(0).title, QStringLiteral("关于 Alpha"));
    QCOMPARE(root2.children.at(0).body, QStringLiteral("body-a"));
    QCOMPARE(root2.children.at(0).rich, QStringLiteral("<p>a</p>"));
    QCOMPARE(root2.children.at(0).children.size(), 1);
    QCOMPARE(root2.children.at(0).children.at(0).body,
             QStringLiteral("body-child"));

    // Renaming writes the new file and deletes the stale tracked
    // one; deleting the child does the same; the untracked file and
    // the untouched entry survive.
    root.children[1].title = QStringLiteral("Gamma");
    root.children[0].children.clear();
    QVERIFY2(store.save(&root, &stats, &error), qPrintable(error));
    QVERIFY(!QFile::exists(QDir(dir.path()).filePath("entries/Beta.json")));
    QVERIFY(!QFile::exists(QDir(dir.path()).filePath("entries/Child.json")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("entries/Gamma.json")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("entries/Alpha.json")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("entries/untracked.json")));
    QCOMPARE(store.countUntrackedEntryFiles(), 1);

    DiaryStore store3(dir.path());
    EntryRecord root3;
    QVERIFY2(store3.loadIndexFile(&root3, &error), qPrintable(error));
    QCOMPARE(root3.children.size(), 2);
    QCOMPARE(root3.children.at(0).children.size(), 0);
  }



  void diaryStoreBackupRotationAndRecovery() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    DiaryStore store(dir.path());
    EntryRecord root;
    root.children.append(makeEntry(QStringLiteral("Alpha"),
                                   QStringLiteral("body-a")));
    root.children.append(makeEntry(QStringLiteral("Beta"),
                                   QStringLiteral("body-b")));
    QString error;
    QVERIFY2(store.save(&root, nullptr, &error), qPrintable(error));

    // Five ancient backups with the same stamp: the plain name is
    // the oldest (not the -1 sibling), so rotation removes it first
    // and keeps the newest five.
    const QString stamp = QStringLiteral("20200101-000000-000");
    auto touch = [](const QString &path) {
      QFile file(path);
      return file.open(QIODevice::WriteOnly) && file.write("x") > 0;
    };
    QVERIFY(touch(QDir(dir.path()).filePath("diary.before-" + stamp +
                                            ".json")));
    for (int n = 1; n <= 4; ++n)
      QVERIFY(touch(QDir(dir.path()).filePath(
          QStringLiteral("diary.before-%1-%2.json").arg(stamp).arg(n))));
    QVERIFY(store.backupIndex());
    QCOMPARE(sortedBackupFiles(dir.path()).size(), 5);
    QVERIFY(!QFile::exists(QDir(dir.path()).filePath("diary.before-" +
                                                     stamp + ".json")));
    QVERIFY(QFile::exists(
        QDir(dir.path()).filePath("diary.before-" + stamp + "-4.json")));
    const QString newest = store.latestBackup({});
    QVERIFY(!newest.isEmpty());
    QVERIFY(!newest.contains(stamp));

    // Corrupt the index: loading fails and leaves it byte-for-byte
    // intact; a failed backup load must not touch it either.
    {
      QFile index(store.indexPath());
      QVERIFY(index.open(QIODevice::WriteOnly | QIODevice::Truncate));
      QVERIFY(index.write("not json{") > 0);
    }
    DiaryStore store2(dir.path());
    EntryRecord root2;
    QString failure;
    QVERIFY(!store2.loadIndexFile(&root2, &failure));
    QVERIFY(!failure.isEmpty());
    {
      QFile index(store.indexPath());
      QVERIFY(index.open(QIODevice::ReadOnly));
      QCOMPARE(index.readAll(), QByteArrayLiteral("not json{"));
    }
    const QString badBackup =
        QDir(dir.path()).filePath("diary.before-19990101-000000-000.json");
    QVERIFY(touch(badBackup));
    {
      QFile bad(badBackup);
      QVERIFY(bad.open(QIODevice::WriteOnly | QIODevice::Truncate));
      QVERIFY(bad.write("broken[") > 0);
    }
    QVERIFY(!store2.loadIndexFile(&root2, badBackup, &failure));
    QVERIFY(QFile::exists(store.indexPath()));

    // The newest good backup loads; only then may the corrupt index
    // be moved aside, contents intact.
    EntryRecord root3;
    QVERIFY2(store2.loadIndexFile(&root3, newest, &failure),
             qPrintable(failure));
    QCOMPARE(root3.children.size(), 2);
    QVERIFY2(store2.preserveCorruptIndex(&error), qPrintable(error));
    QVERIFY(!QFile::exists(store.indexPath()));
    const QStringList corrupt =
        QDir(dir.path()).entryList({"diary.corrupt-*.json"});
    QCOMPARE(corrupt.size(), 1);
    {
      QFile preserved(QDir(dir.path()).filePath(corrupt.first()));
      QVERIFY(preserved.open(QIODevice::ReadOnly));
      QCOMPARE(preserved.readAll(), QByteArrayLiteral("not json{"));
    }

    // Rebuild flattens the entries that remain on disk.
    DiaryStore store3(dir.path());
    EntryRecord root4;
    QVERIFY2(store3.rebuildFromEntries(&root4), qPrintable(error));
    QCOMPARE(root4.children.size(), 2);
    QCOMPARE(store3.countUntrackedEntryFiles(), 0);
    QVERIFY(!store3.rebuildFromEntries(nullptr));
  }

  void rebuildReportsSkippedInvalidEntriesAndReadsUseBoundedLimit() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkpath("entries"));
    QVERIFY(writeEntryFile(dir.path(), QStringLiteral("good.json"),
                           QStringLiteral("good")));
    auto writeRaw = [&](const QString &name, const QByteArray &content) {
      QFile file(QDir(dir.path()).filePath("entries/" + name));
      return file.open(QIODevice::WriteOnly) &&
             file.write(content) == content.size();
    };
    QVERIFY(writeRaw(QStringLiteral("bad-json.json"),
                     QByteArrayLiteral("not json{")));
    QVERIFY(writeRaw(QStringLiteral("bad-shape.json"),
                     QByteArrayLiteral("[1,2,3]")));
    QVERIFY(writeRaw(QStringLiteral("bad-body.json"),
                     QByteArrayLiteral("{\"body\":7}")));

    DiaryStore store(dir.path());
    EntryRecord root;
    int skipped = -1;
    QVERIFY(store.rebuildFromEntries(&root, &skipped));
    QCOMPARE(root.children.size(), 1);
    QCOMPARE(root.children.at(0).title, QStringLiteral("t"));
    QCOMPARE(skipped, 3);

    // The public bounded-read helper rejects content over its limit and
    // succeeds exactly at the limit, independent of a prior size check.
    QFile file(QDir(dir.path()).filePath("entries/good.json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const qint64 exact = file.size();
    QByteArray bytes;
    QVERIFY(readAllWithinLimit(file, exact, &bytes));
    QCOMPARE(bytes.size(), exact);
    QVERIFY(file.seek(0));
    QVERIFY(!readAllWithinLimit(file, exact - 1, &bytes));

    // Content spanning several internal read chunks round-trips at the
    // exact limit and is rejected one byte short.
    const QByteArray multiChunk(70 * 1024, 'x');
    QVERIFY(writeRaw(QStringLiteral("large.bin"), multiChunk));
    QFile large(QDir(dir.path()).filePath("entries/large.bin"));
    QVERIFY(large.open(QIODevice::ReadOnly));
    QVERIFY(readAllWithinLimit(large, large.size(), &bytes));
    QCOMPARE(bytes, multiChunk);
    QVERIFY(large.seek(0));
    QVERIFY(!readAllWithinLimit(large, large.size() - 1, &bytes));
  }



  void diaryStoreWritesOnlyChangedEntries() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    DiaryStore store(dir.path());
    EntryRecord root;
    root.children.append(makeEntry(QStringLiteral("Alpha"),
                                   QStringLiteral("body-a")));
    root.children.append(makeEntry(QStringLiteral("Beta"),
                                   QStringLiteral("body-b")));
    root.children.append(makeEntry(QStringLiteral("Gamma"),
                                   QStringLiteral("body-c")));
    DiaryStore::SaveStats stats;
    QString error;
    QVERIFY2(store.save(&root, &stats, &error), qPrintable(error));
    QCOMPARE(stats.entriesWritten, 3);
    QCOMPARE(stats.entriesSkipped, 0);
    QVERIFY(stats.bytesWritten > 0);
    QCOMPARE(store.cachedEntryCount(), 3);

    // Unchanged: nothing rewritten, index still written.
    QVERIFY2(store.save(&root, &stats, &error), qPrintable(error));
    QCOMPARE(stats.entriesWritten, 0);
    QCOMPARE(stats.entriesSkipped, 3);
    QCOMPARE(stats.bytesWritten, qint64(0));

    // One changed entry: only it is written.
    root.children[1].body = QStringLiteral("body-b2");
    QVERIFY2(store.save(&root, &stats, &error), qPrintable(error));
    QCOMPARE(stats.entriesWritten, 1);
    QCOMPARE(stats.entriesSkipped, 2);

    // Rename: new file written, old tracked file and its cache entry gone.
    root.children[1].title = QStringLiteral("Beta2");
    QVERIFY2(store.save(&root, &stats, &error), qPrintable(error));
    QCOMPARE(stats.entriesWritten, 1);
    QVERIFY(!QFile::exists(QDir(dir.path()).filePath("entries/Beta.json")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("entries/Beta2.json")));
    QCOMPARE(store.cachedEntryCount(), 3);

    // Delete Gamma: no writes, stale file and cache entry removed.
    root.children.removeAt(2);
    QVERIFY2(store.save(&root, &stats, &error), qPrintable(error));
    QCOMPARE(stats.entriesWritten, 0);
    QCOMPARE(stats.entriesSkipped, 2);
    QVERIFY(!QFile::exists(QDir(dir.path()).filePath("entries/Gamma.json")));
    QCOMPARE(store.cachedEntryCount(), 2);

    // A fresh store prefills the cache from canonical on-disk
    // bytes, so its first save rewrites nothing; an externally
    // deleted entry file is rewritten despite the cache hit.
    DiaryStore store2(dir.path());
    EntryRecord root2;
    QVERIFY2(store2.loadIndexFile(&root2, &error), qPrintable(error));
    QCOMPARE(store2.cachedEntryCount(), 2);
    QVERIFY2(store2.save(&root2, &stats, &error), qPrintable(error));
    QCOMPARE(stats.entriesWritten, 0);
    QCOMPARE(stats.entriesSkipped, 2);
    QVERIFY(QFile::remove(QDir(dir.path()).filePath("entries/Alpha.json")));
    QVERIFY2(store2.save(&root2, &stats, &error), qPrintable(error));
    QCOMPARE(stats.entriesWritten, 1);
    QCOMPARE(stats.entriesSkipped, 1);
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("entries/Alpha.json")));

    // A failed entry write must not pollute the cache: after the
    // blocker (a directory squatting on the target path) is
    // removed, the entry is written, not skipped.
    root2.children.append(makeEntry(QStringLiteral("Delta"),
                                    QStringLiteral("body-d")));
    QVERIFY(QDir(dir.path()).mkpath("entries/Delta.json"));
    QVERIFY(!store2.save(&root2, &stats, &error));
    QCOMPARE(store2.cachedEntryCount(), 2);
    QVERIFY(QDir(dir.path()).rmdir(QStringLiteral("entries/Delta.json")));
    QVERIFY2(store2.save(&root2, &stats, &error), qPrintable(error));
    QCOMPARE(stats.entriesWritten, 1);
    QCOMPARE(store2.cachedEntryCount(), 3);
  }



  void diaryStoreBackupThrottledToTenMinutes() {
    const QDateTime now(QDate(2026, 1, 2), QTime(12, 34, 56));
    const auto stampOf = [](const QDateTime &dt) {
      return dt.toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
    };
    auto countBackups = [](const QString &dir) {
      return QDir(dir).entryList({"diary.before-*.json"}).size();
    };
    auto writeIndex = [](const QString &dir) {
      QFile index(QDir(dir).filePath("diary.json"));
      return index.open(QIODevice::WriteOnly) && index.write("{}") > 0;
    };
    auto touchBackup = [&](const QString &dir, const QDateTime &dt) {
      QFile file(QDir(dir).filePath("diary.before-" + stampOf(dt) + ".json"));
      return file.open(QIODevice::WriteOnly) && file.write("x") > 0;
    };

    // No backup yet: created immediately, even back to back.
    {
      QTemporaryDir dir;
      QVERIFY(dir.isValid());
      QVERIFY(writeIndex(dir.path()));
      DiaryStore store(dir.path());
      QVERIFY(store.backupIndex(now));
      QCOMPARE(countBackups(dir.path()), 1);
      QVERIFY(QFile::exists(QDir(dir.path()).filePath(
          "diary.before-" + stampOf(now) + ".json")));
      // Within ten minutes a second call creates nothing.
      QVERIFY(store.backupIndex(now.addSecs(60)));
      QCOMPARE(countBackups(dir.path()), 1);
      QVERIFY(store.backupIndex(now.addSecs(9 * 60)));
      QCOMPARE(countBackups(dir.path()), 1);
      // At the ten-minute boundary a new backup is made.
      QVERIFY(store.backupIndex(now.addSecs(600)));
      QCOMPARE(countBackups(dir.path()), 2);
    }
    // A recent planted backup (e.g. from a previous run) throttles.
    {
      QTemporaryDir dir;
      QVERIFY(dir.isValid());
      QVERIFY(writeIndex(dir.path()));
      QVERIFY(touchBackup(dir.path(), now.addSecs(-5 * 60)));
      DiaryStore store(dir.path());
      QVERIFY(store.backupIndex(now));
      QCOMPARE(countBackups(dir.path()), 1);
    }
    // An eleven-minute-old latest backup no longer throttles.
    {
      QTemporaryDir dir;
      QVERIFY(dir.isValid());
      QVERIFY(writeIndex(dir.path()));
      QVERIFY(touchBackup(dir.path(), now.addSecs(-11 * 60)));
      DiaryStore store(dir.path());
      QVERIFY(store.backupIndex(now));
      QCOMPARE(countBackups(dir.path()), 2);
    }
    // Rotation still prunes oldest-first by (timestamp, suffix):
    // five ancient backups keep the suffix-newest, lose the plain.
    {
      QTemporaryDir dir;
      QVERIFY(dir.isValid());
      QVERIFY(writeIndex(dir.path()));
      const QString old = QStringLiteral("20200101-000000-000");
      auto touchName = [](const QString &path) {
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write("x") > 0;
      };
      QVERIFY(touchName(QDir(dir.path()).filePath("diary.before-" + old +
                                                  ".json")));
      for (int n = 1; n <= 4; ++n)
        QVERIFY(touchName(QDir(dir.path()).filePath(
            QStringLiteral("diary.before-%1-%2.json").arg(old).arg(n))));
      DiaryStore store(dir.path());
      QVERIFY(store.backupIndex(now));
      QCOMPARE(countBackups(dir.path()), 5);
      QVERIFY(!QFile::exists(QDir(dir.path()).filePath("diary.before-" +
                                                       old + ".json")));
      QVERIFY(QFile::exists(QDir(dir.path()).filePath(
          "diary.before-" + old + "-4.json")));
      QVERIFY(QFile::exists(QDir(dir.path()).filePath(
          "diary.before-" + stampOf(now) + ".json")));
    }
    // Through save(): the first save that finds an index backs it
    // up, immediate repeats do not pile up backups.
    {
      QTemporaryDir dir;
      QVERIFY(dir.isValid());
      DiaryStore store(dir.path());
      EntryRecord root;
      root.children.append(makeEntry(QStringLiteral("Alpha"),
                                     QStringLiteral("body")));
      QString error;
      QVERIFY2(store.save(&root, nullptr, &error), qPrintable(error));
      QCOMPARE(countBackups(dir.path()), 0);
      QVERIFY2(store.save(&root, nullptr, &error), qPrintable(error));
      QCOMPARE(countBackups(dir.path()), 1);
      QVERIFY2(store.save(&root, nullptr, &error), qPrintable(error));
      QCOMPARE(countBackups(dir.path()), 1);
    }
  }



  void lastSelectedEntryRestoresTopAndChild() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkpath("entries"));

    Tree tree;
    Branch branch(&tree);
    auto *top = new Entry(tree.invisibleRootItem(), QStringLiteral("Alpha"));
    top->setData(0, EntryFile, QStringLiteral("entries/alpha.json"));
    auto *child = new Entry(top, QStringLiteral("Beta"));
    child->setData(0, EntryFile, QStringLiteral("entries/beta.json"));
    auto *second = new Entry(tree.invisibleRootItem(),
                             QStringLiteral("Gamma"));
    second->setData(0, EntryFile, QStringLiteral("entries/gamma.json"));
    tree.expandAll();

    // A second-level entry is selected again after a restart, with
    // the first-level entry current in the tree and the child current
    // in the branch column.
    QVERIFY(persistLastSelectedEntryFile(
        true, QStringLiteral("entries/beta.json"), dir.path()));
    Item *restored = restoredLastSelectedEntry(tree.invisibleRootItem(),
                                               dir.path());
    QCOMPARE(restored, child);
    selectRestoredEntry(&tree, &branch, restored);
    QCOMPARE(tree.currentItem(), top);
    QCOMPARE(branch.current(), child);

    // A first-level entry restores with no branch selection.
    QVERIFY(persistLastSelectedEntryFile(
        true, QStringLiteral("entries/alpha.json"), dir.path()));
    restored = restoredLastSelectedEntry(tree.invisibleRootItem(),
                                         dir.path());
    QCOMPARE(restored, top);
    selectRestoredEntry(&tree, &branch, restored);
    QCOMPARE(tree.currentItem(), top);
    QVERIFY(branch.current() == nullptr);

    QVERIFY(persistLastSelectedEntryFile(
        true, QStringLiteral("entries/gamma.json"), dir.path()));
    restored = restoredLastSelectedEntry(tree.invisibleRootItem(),
                                         dir.path());
    QCOMPARE(restored, second);
    selectRestoredEntry(&tree, &branch, restored);
    QCOMPARE(tree.currentItem(), second);
  }



  void lastSelectedEntryRejectsInvalidOrUnloadedIdentifiers() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeEntryFile(dir.path(), "ghost.json",
                           QStringLiteral("ghost")));

    Tree tree;
    auto *top = new Entry(tree.invisibleRootItem(), QStringLiteral("Alpha"));
    top->setData(0, EntryFile, QStringLiteral("entries/alpha.json"));

    const QStringList invalid = {
        QString(),
        QStringLiteral("."),
        QStringLiteral("entries"),
        QStringLiteral("entries/"),
        QStringLiteral("entries/../secret.json"),
        QStringLiteral("../entries/alpha.json"),
        QStringLiteral("../../etc/passwd"),
        QStringLiteral("/absolute/entries/alpha.json"),
        QStringLiteral("C:/temp/entries/alpha.json"),
        QStringLiteral("//server/share/entries/alpha.json"),
        QDir(dir.path()).filePath("entries/alpha.json"),
        QStringLiteral("assets/alpha.json"),
        QStringLiteral("entries\\alpha.json"),
        QStringLiteral("entries/../../etc/passwd"),
    };
    for (const QString &saved : invalid) {
      QCOMPARE(validatedLastSelectedEntryFile(saved, dir.path()),
               QString());
      preferences().setValue(lastSelectedEntryPreferenceKey(dir.path()),
                             saved);
      QVERIFY2(restoredLastSelectedEntry(tree.invisibleRootItem(),
                                         dir.path()) == nullptr,
               qPrintable(saved));
    }

    // A well-formed identifier whose file exists on disk but which
    // was never loaded into the tree must not be selected: restore
    // only ever looks inside the loaded set, never at the saved path.
    QCOMPARE(validatedLastSelectedEntryFile(
                 QStringLiteral("entries/ghost.json"), dir.path()),
             QStringLiteral("entries/ghost.json"));
    preferences().setValue(lastSelectedEntryPreferenceKey(dir.path()),
                           QStringLiteral("entries/ghost.json"));
    QVERIFY(restoredLastSelectedEntry(tree.invisibleRootItem(),
                                      dir.path()) == nullptr);
    preferences().setValue(lastSelectedEntryPreferenceKey(dir.path()),
                           QStringLiteral("entries/missing.json"));
    QVERIFY(restoredLastSelectedEntry(tree.invisibleRootItem(),
                                      dir.path()) == nullptr);

    // An empty index has nothing to restore.
    preferences().setValue(lastSelectedEntryPreferenceKey(dir.path()),
                           QStringLiteral("entries/alpha.json"));
    Tree emptyTree;
    QVERIFY(restoredLastSelectedEntry(emptyTree.invisibleRootItem(),
                                      dir.path()) == nullptr);
    QVERIFY(restoredLastSelectedEntry(nullptr, dir.path()) == nullptr);
    preferences().remove(lastSelectedEntryPreferenceKey(dir.path()));
  }



  void lastSelectedEntryIsPerDirectoryAndSavedOnlyAfterDiarySave() {
    QTemporaryDir dirA;
    QTemporaryDir dirB;
    QVERIFY(dirA.isValid());
    QVERIFY(dirB.isValid());

    Tree tree;
    auto *top = new Entry(tree.invisibleRootItem(), QStringLiteral("Alpha"));
    top->setData(0, EntryFile, QStringLiteral("entries/alpha.json"));
    auto *second = new Entry(tree.invisibleRootItem(),
                             QStringLiteral("Gamma"));
    second->setData(0, EntryFile, QStringLiteral("entries/gamma.json"));

    const QString keyA = lastSelectedEntryPreferenceKey(dirA.path());
    const QString keyB = lastSelectedEntryPreferenceKey(dirB.path());
    QVERIFY(!keyA.isEmpty());
    QVERIFY(keyA != keyB);
    // Trailing separators spell the same directory.
    QCOMPARE(lastSelectedEntryPreferenceKey(dirA.path() + QStringLiteral("/")),
             keyA);
    QCOMPARE(lastSelectedEntryPreferenceKey(dirA.path() + QStringLiteral("/.")),
             keyA);

    QVERIFY(persistLastSelectedEntryFile(
        true, QStringLiteral("entries/alpha.json"), dirA.path()));
    QCOMPARE(preferences().value(keyA).toString(),
             QStringLiteral("entries/alpha.json"));
    QVERIFY(preferences().value(keyB).isNull());
    // Switching data directory must not apply the old directory's
    // selection there, even when the same relative entry exists.
    QVERIFY(restoredLastSelectedEntry(tree.invisibleRootItem(),
                                      dirB.path()) == nullptr);
    QCOMPARE(restoredLastSelectedEntry(tree.invisibleRootItem(),
                                       dirA.path()),
             top);

    // A failed diary save must not replace the recorded selection.
    QVERIFY(!persistLastSelectedEntryFile(
        false, QStringLiteral("entries/gamma.json"), dirA.path()));
    QCOMPARE(preferences().value(keyA).toString(),
             QStringLiteral("entries/alpha.json"));

    // Each directory keeps its own record after both have been used.
    QVERIFY(persistLastSelectedEntryFile(
        true, QStringLiteral("entries/gamma.json"), dirB.path()));
    QCOMPARE(restoredLastSelectedEntry(tree.invisibleRootItem(),
                                       dirB.path()),
             second);
    QCOMPARE(restoredLastSelectedEntry(tree.invisibleRootItem(),
                                       dirA.path()),
             top);

    // Saving no selection (or an invalid one) clears only that key.
    QVERIFY(!persistLastSelectedEntryFile(true, QString(), dirA.path()));
    QVERIFY(preferences().value(keyA).isNull());
    QCOMPARE(preferences().value(keyB).toString(),
             QStringLiteral("entries/gamma.json"));
    QVERIFY(!persistLastSelectedEntryFile(
        true, QStringLiteral("../evil.json"), dirB.path()));
    QVERIFY(preferences().value(keyB).isNull());
  }

  void nestedEntryPathsAreRejected() {
    // Entry files live in a single level under entries/; nested
    // references are refused on both save and load, so a planted
    // entries/sub symlink can never steer reads or writes.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    {
      DiaryStore store(dir.path());
      EntryRecord root;
      root.children.append(makeEntry(QStringLiteral("Alpha"),
                                     QStringLiteral("body-a")));
      root.children[0].file = QStringLiteral("entries/sub/deep.json");
      root.children[0].savedTitle = QStringLiteral("Alpha");
      DiaryStore::SaveStats stats;
      QString error;
      QVERIFY2(!store.save(&root, &stats, &error), "nested save must fail");
      QVERIFY(!error.isEmpty());
      QVERIFY(!QFile::exists(
          QDir(dir.path()).filePath("entries/sub/deep.json")));
    }
    {
      // A hand-crafted index pointing at a nested (valid) entry
      // file must not load either.
      QVERIFY(QDir(dir.path()).mkpath("entries/sub"));
      QVERIFY(writeEntryFile(dir.path(), "sub/deep.json",
                             QStringLiteral("deep")));
      const QJsonObject index{
          {"format", 2},
          {"about",
           QJsonArray{QJsonObject{{"title", QStringLiteral("Deep")},
                                  {"file",
                                   QStringLiteral("entries/sub/deep.json")},
                                  {"children", QJsonArray()}}}}};
      QString writeError;
      QVERIFY2(writeJson(QDir(dir.path()).filePath("diary.json"), index,
                         &writeError),
               qPrintable(writeError));
      DiaryStore fresh(dir.path());
      EntryRecord root;
      QString failure;
      QVERIFY(!fresh.loadIndexFile(&root, &failure));
      QVERIFY(failure.contains(QStringLiteral("嵌套")));
    }
  }



  void symlinkedStoragePathsAreRejected() {
    // One valid saved diary as the control, then each symlinked
    // variant of its on-disk layout must be refused without
    // following or writing through the link.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    DiaryStore store(dir.path());
    EntryRecord root;
    root.children.append(makeEntry(QStringLiteral("Alpha"),
                                   QStringLiteral("body-a")));
    DiaryStore::SaveStats stats;
    QString error;
    QVERIFY2(store.save(&root, &stats, &error), qPrintable(error));
    const QString indexPath = store.indexPath();
    const QString entriesDir = QDir(dir.path()).filePath("entries");
    const QString entryFile = QDir(entriesDir).filePath("Alpha.json");
    QVERIFY(QFileInfo(entryFile).isFile());

    // (a) Symlinked index: load refuses, backup refuses.
    const QString realIndex = QDir(dir.path()).filePath("real.json");
    QVERIFY(QFile::rename(indexPath, realIndex));
    CREATE_SYMLINK_OR_SKIP(realIndex, indexPath, false);
    QVERIFY(QFileInfo(indexPath).isSymLink());
    {
      DiaryStore fresh(dir.path());
      EntryRecord freshRoot;
      QString failure;
      QVERIFY(!fresh.loadIndexFile(&freshRoot, &failure));
      QVERIFY(failure.contains(QStringLiteral("符号链接")));
      QVERIFY(!fresh.backupIndex());
    }
    QVERIFY(QFile::remove(indexPath));
    QVERIFY(QFile::rename(realIndex, indexPath));

    // (b) Symlinked entry file: load (decodeFiles) refuses.
    const QString outsideEntry = QDir(dir.path()).filePath("outside.json");
    QVERIFY(writeEntryFile(dir.path(), "outside.json",
                           QStringLiteral("outside"), {}));
    // writeEntryFile put it under entries/; move it out, then link
    // the real entry path to it.
    const QString movedEntry = QDir(entriesDir).filePath("outside.json");
    QVERIFY(QFile::rename(movedEntry, outsideEntry));
    QVERIFY(QFile::remove(entryFile));
    CREATE_SYMLINK_OR_SKIP(outsideEntry, entryFile, false);
    {
      DiaryStore fresh(dir.path());
      EntryRecord freshRoot;
      QString failure;
      QVERIFY(!fresh.loadIndexFile(&freshRoot, &failure));
      QVERIFY(failure.contains(QStringLiteral("符号链接")));
    }
    QVERIFY(QFile::remove(entryFile));

    // (c) Symlinked entries directory: save refuses and writes
    // nothing outside; rebuild refuses too.
    QTemporaryDir outsideDir;
    QVERIFY(outsideDir.isValid());
    QVERIFY(QDir(entriesDir).removeRecursively());
    CREATE_SYMLINK_OR_SKIP(outsideDir.path(), entriesDir, true);
    SymlinkCleanup entriesCleanup(entriesDir, true);
    {
      DiaryStore fresh(dir.path());
      EntryRecord freshRoot;
      freshRoot.children.append(makeEntry(QStringLiteral("Beta"),
                                          QStringLiteral("body-b")));
      QVERIFY(!fresh.save(&freshRoot, &stats, &error));
      QVERIFY(QDir(outsideDir.path())
                  .entryList(QStringList() << "*.json", QDir::Files)
                  .isEmpty());
      QVERIFY(!fresh.rebuildFromEntries(&freshRoot));
    }
    QVERIFY(entriesCleanup.removeNow());

    // (d) Rebuild with a symlinked entry file among real ones fails
    // outright; without the link the normal rebuild succeeds.
    QVERIFY(QDir(dir.path()).mkpath("entries"));
    QVERIFY(writeEntryFile(dir.path(), "one.json",
                           QStringLiteral("one")));
    QVERIFY(writeEntryFile(dir.path(), "two.json",
                           QStringLiteral("two")));
    CREATE_SYMLINK_OR_SKIP(outsideEntry,
                           QDir(entriesDir).filePath("link.json"), false);
    {
      DiaryStore fresh(dir.path());
      EntryRecord freshRoot;
      QVERIFY(!fresh.rebuildFromEntries(&freshRoot));
      QVERIFY(QFile::remove(QDir(entriesDir).filePath("link.json")));
      QVERIFY(fresh.rebuildFromEntries(&freshRoot));
      QCOMPARE(freshRoot.children.size(), 2);
    }

    // (e) The data directory itself may be a symlink (user-chosen
    // location): saving a brand-new entry there must work, while
    // a symlinked entries/ inside it is still refused.
    QTemporaryDir realDir;
    QTemporaryDir linkParent;
    QVERIFY(realDir.isValid());
    QVERIFY(linkParent.isValid());
    const QString dataLink =
        QDir(linkParent.path()).filePath("data-link");
    CREATE_SYMLINK_OR_SKIP(realDir.path(), dataLink, true);
    SymlinkCleanup dataLinkCleanup(dataLink, true);
    {
      DiaryStore linked(dataLink);
      EntryRecord linkedRoot;
      linkedRoot.children.append(makeEntry(QStringLiteral("Linked"),
                                           QStringLiteral("body-linked")));
      QVERIFY2(linked.save(&linkedRoot, &stats, &error), qPrintable(error));
      QVERIFY(QFileInfo(QDir(realDir.path())
                            .filePath("entries/Linked.json"))
                  .isFile());
      DiaryStore fresh(realDir.path());
      EntryRecord freshRoot;
      QVERIFY2(fresh.loadIndexFile(&freshRoot, &error), qPrintable(error));
      QCOMPARE(freshRoot.children.size(), 1);
    }
    {
      const QString realEntries =
          QDir(realDir.path()).filePath("entries");
      QVERIFY(QDir(realEntries).removeRecursively());
      QTemporaryDir outside2;
      QVERIFY(outside2.isValid());
      CREATE_SYMLINK_OR_SKIP(outside2.path(), realEntries, true);
      SymlinkCleanup realEntriesCleanup(realEntries, true);
      DiaryStore linked(dataLink);
      EntryRecord blockedRoot;
      blockedRoot.children.append(makeEntry(QStringLiteral("Blocked"),
                                            QStringLiteral("body-blocked")));
      QVERIFY(!linked.save(&blockedRoot, &stats, &error));
      QVERIFY(QDir(outside2.path())
                  .entryList(QStringList() << "*.json", QDir::Files)
                  .isEmpty());
      QVERIFY(realEntriesCleanup.removeNow());
    }
    QVERIFY(dataLinkCleanup.removeNow());
  }


  void diaryStoreRefusesOversizedEntryOnWrite() {
    // Entry body of control characters: each one expands to a
    // six-byte JSON escape, so the normalized entry passes the
    // 64 MiB cap with a much smaller in-memory body. The save
    // must refuse before anything reaches disk.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    DiaryStore store(dir.path());
    EntryRecord root;
    root.children.append(
        makeEntry(QStringLiteral("Huge"),
                  QString(12 * 1024 * 1024, QChar(0x01))));
    QString error;
    QVERIFY(!store.save(&root, nullptr, &error));
    QVERIFY2(error.contains(QStringLiteral("上限")), qPrintable(error));
    QVERIFY(!QFile::exists(store.indexPath()));
    QVERIFY(QDir(QDir(dir.path()).filePath("entries"))
                .entryList(QStringList() << "*.json", QDir::Files)
                .isEmpty());
    QCOMPARE(store.cachedEntryCount(), 0);
  }


  void diaryStoreRefusesOversizedIndexOnWrite() {
    // Index: 1000 entries sharing one long title string (shared
    // QString data, so the items themselves stay cheap) put the
    // serialized index itself over the cap while every single
    // entry file stays far below it. The index must not be
    // written at all.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    DiaryStore store(dir.path());
    EntryRecord root;
    const QString longTitle(80000, QChar('t'));
    // Records share the long title implicitly; no Pronunciation/ICU
    // work is involved at this layer.
    for (int i = 0; i < 1000; ++i)
      root.children.append(makeEntry(longTitle, QStringLiteral("body")));
    QString error;
    QVERIFY(!store.save(&root, nullptr, &error));
    QVERIFY2(error.contains(QStringLiteral("索引")), qPrintable(error));
    QVERIFY2(error.contains(QStringLiteral("上限")), qPrintable(error));
    QVERIFY(!QFile::exists(store.indexPath()));
  }


  void staleLockFileDecision() {
    // Known-live owner: never stale, however old the file looks.
    QVERIFY(!lockFileIsStale(true, true, true, 999999, 30000));
    // Known-dead owner (the Linux /proc fast path): stale at once.
    QVERIFY(lockFileIsStale(true, true, false, 0, 30000));
    QVERIFY(lockFileIsStale(true, true, false, 999999, 30000));
    // Lock info present but no liveness knowledge (non-Linux):
    // the owner is presumed alive.
    QVERIFY(!lockFileIsStale(true, false, false, 999999, 30000));
    // No lock info: a fresh lock file belongs to a process that
    // is starting up (it has not written its pid yet) and must
    // not be removed from under it.
    QVERIFY(!lockFileIsStale(false, false, false, 0, 30000));
    QVERIFY(!lockFileIsStale(false, false, false, 1000, 30000));
    QVERIFY(!lockFileIsStale(false, false, false, 30000, 30000));
    QVERIFY(lockFileIsStale(false, false, false, 30001, 30000));
    // Missing/unreadable lock file (negative age): nothing left
    // to protect, the retry after removal decides.
    QVERIFY(lockFileIsStale(false, false, false, -1, 30000));
  }


  void entryRecordAdapterRoundTripsTree() {
    Tree tree;
    auto *root = tree.invisibleRootItem();
    auto *alpha = new Entry(root, QStringLiteral("关于 Alpha"));
    alpha->setData(0, Body, QStringLiteral("body-a"));
    alpha->setData(0, Rich, QStringLiteral("<p>a</p>"));
    alpha->setData(0, EntryFile, QStringLiteral("entries/Alpha.json"));
    alpha->setData(0, EntryTitle, QStringLiteral("关于 Alpha"));
    auto *child = new Entry(alpha, QStringLiteral("Child"));
    child->setData(0, Body, QStringLiteral("body-child"));
    child->setData(0, EntryFile, QStringLiteral("entries/Child.json"));
    child->setData(0, EntryTitle, QStringLiteral("Child"));
    auto *beta = new Entry(root, QStringLiteral("Beta"));
    beta->setData(0, EntryFile, QStringLiteral("entries/Beta.json"));
    beta->setData(0, EntryTitle, QStringLiteral("Beta"));

    const EntryRecord records = collectEntryRecords(root);
    QCOMPARE(records.children.size(), 2);
    QCOMPARE(records.children.at(0).title, QStringLiteral("关于 Alpha"));
    QCOMPARE(records.children.at(0).body, QStringLiteral("body-a"));
    QCOMPARE(records.children.at(0).rich, QStringLiteral("<p>a</p>"));
    QCOMPARE(records.children.at(0).file, QStringLiteral("entries/Alpha.json"));
    QCOMPARE(records.children.at(0).savedTitle, QStringLiteral("关于 Alpha"));
    QCOMPARE(records.children.at(0).children.size(), 1);
    QCOMPARE(records.children.at(0).children.at(0).title,
             QStringLiteral("Child"));
    QCOMPARE(records.children.at(1).title, QStringLiteral("Beta"));

    // Simulate save() assigning a renamed file, then sync back.
    EntryRecord saved = records;
    saved.children[0].title = QStringLiteral("Renamed Alpha");
    saved.children[0].file = QStringLiteral("entries/Renamed.json");
    saved.children[0].savedTitle = QStringLiteral("Renamed Alpha");
    syncSavedEntryFields(saved, root);
    QCOMPARE(alpha->data(0, EntryFile).toString(),
             QStringLiteral("entries/Renamed.json"));
    QCOMPARE(alpha->data(0, EntryTitle).toString(),
             QStringLiteral("Renamed Alpha"));

    // Populate a fresh tree: Entry subclass, roles and children survive.
    Tree copy;
    populateTreeFromRecords(saved, copy.invisibleRootItem());
    QCOMPARE(copy.topLevelItemCount(), 2);
    auto *copyAlpha = copy.topLevelItem(0);
    QVERIFY(dynamic_cast<Entry *>(copyAlpha) != nullptr);
    QCOMPARE(copyAlpha->text(0), QStringLiteral("Renamed Alpha"));
    QCOMPARE(copyAlpha->data(0, Body).toString(), QStringLiteral("body-a"));
    QCOMPARE(copyAlpha->data(0, Rich).toString(), QStringLiteral("<p>a</p>"));
    QCOMPARE(copyAlpha->data(0, EntryFile).toString(),
             QStringLiteral("entries/Renamed.json"));
    QCOMPARE(copyAlpha->data(0, EntryTitle).toString(),
             QStringLiteral("Renamed Alpha"));
    QVERIFY(!copyAlpha->data(0, Pinyin).toString().isEmpty());
    QCOMPARE(copyAlpha->childCount(), 1);
    auto *copyChild = copyAlpha->child(0);
    QVERIFY(dynamic_cast<Entry *>(copyChild) != nullptr);
    QCOMPARE(copyChild->text(0), QStringLiteral("Child"));
    QCOMPARE(copyChild->data(0, Body).toString(), QStringLiteral("body-child"));
    QCOMPARE(copyChild->data(0, EntryFile).toString(),
             QStringLiteral("entries/Child.json"));

    // Populating an existing tree replaces its old contents.
    populateTreeFromRecords(EntryRecord{}, copy.invisibleRootItem());
    QCOMPARE(copy.topLevelItemCount(), 0);
  }

  void startupLoadDoesNotDirtyOrAutoSave() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    const QString indexPath = QDir(dir.path()).filePath("diary.json");
    QVERIFY(writeEntryFile(dir.path(), QStringLiteral("A.json"),
                           QStringLiteral("hello")));
    const QJsonObject index{
        {"format", 2},
        {"about",
         QJsonArray{QJsonObject{{"title", QStringLiteral("A")},
                                {"file", QStringLiteral("entries/A.json")},
                                {"children", QJsonArray()}}}}};
    QVERIFY(writeJson(indexPath, index));
    QFile before(indexPath);
    QVERIFY(before.open(QIODevice::ReadOnly));
    const QByteArray original = before.readAll();
    before.close();

    Diary diary(dir.path());
    QVERIFY(diary.start());
    // Normal startup load is not a user edit: it must not schedule the
    // debounced auto-save (which would create a backup/rewrite the index).
    QTest::qWait(500);
    QCoreApplication::processEvents();
    QVERIFY2(QDir(dir.path())
                 .entryList(QStringList() << QStringLiteral("diary.before-*.json"),
                            QDir::Files)
                 .isEmpty(),
             "startup load triggered an auto-save backup");
    QFile after(indexPath);
    QVERIFY(after.open(QIODevice::ReadOnly));
    QCOMPARE(after.readAll(), original);
  }

};

QObject *createStorageRecoveryTests() { return new StorageRecoveryTests; }

#include "test_storage_recovery.moc"
