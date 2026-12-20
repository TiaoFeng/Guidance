#include "test_support.h"
#include <QtTest>

class NamingTests : public QObject {
  Q_OBJECT

private slots:


  void entryFilenames() {
    QCOMPARE(entryBaseNameForTitle("关于 Foto"), QStringLiteral("Foto"));
    QCOMPARE(entryBaseNameForTitle("关于 CON"), QStringLiteral("CON_"));
    // The underscore rewrites the stem before the first dot, not
    // the end of the name: con.txt_ would still be reserved.
    QCOMPARE(entryBaseNameForTitle("关于 con.txt"),
             QStringLiteral("con_.txt"));
    QCOMPARE(entryBaseNameForTitle("关于 CON.txt"),
             QStringLiteral("CON_.txt"));
    QCOMPARE(entryBaseNameForTitle("关于 NUL.tar.gz"),
             QStringLiteral("NUL_.tar.gz"));
    QCOMPARE(entryBaseNameForTitle("关于 COM1"), QStringLiteral("COM1_"));
    QCOMPARE(entryBaseNameForTitle("关于 lpt9.txt"),
             QStringLiteral("lpt9_.txt"));
    QCOMPARE(entryBaseNameForTitle("关于 aux.tar.gz"),
             QStringLiteral("aux_.tar.gz"));
    // Trailing dot/space titles are trimmed, then still reserved.
    QCOMPARE(entryBaseNameForTitle("关于 con."), QStringLiteral("con_"));
    QCOMPARE(entryBaseNameForTitle("关于 con "), QStringLiteral("con_"));
    QCOMPARE(entryBaseNameForTitle("关于 con .txt"),
             QStringLiteral("con_.txt"));
    // Near-reserved names are untouched.
    QCOMPARE(entryBaseNameForTitle("关于 console.txt"),
             QStringLiteral("console.txt"));
    QCOMPARE(entryBaseNameForTitle("关于 con2.txt"),
             QStringLiteral("con2.txt"));
    QCOMPARE(entryBaseNameForTitle("关于 com10"), QStringLiteral("com10"));
    QSet<QString> used{QStringLiteral("entries/foto.json")};
    QCOMPARE(allocateEntryRelPath("Foto", used),
             QStringLiteral("entries/Foto-2.json"));
    QVERIFY(isValidEntryRelPath(QStringLiteral("entries/a.json")));
    QVERIFY(!isValidEntryRelPath(QString()));
    QVERIFY(!isValidEntryRelPath(QStringLiteral("entries/")));
    QVERIFY(!isValidEntryRelPath(QStringLiteral("entries/.")));
    QVERIFY(!isValidEntryRelPath(QStringLiteral("entries/..")));
    QVERIFY(!isValidEntryRelPath(QStringLiteral("entries/sub/a.json")));
    QVERIFY(!isValidEntryRelPath(QStringLiteral("entries/../a.json")));
    QVERIFY(!isValidEntryRelPath(QStringLiteral("a.json")));
    QVERIFY(!isValidEntryRelPath(QStringLiteral("assets/a.json")));
    QVERIFY(!isValidEntryRelPath(QStringLiteral("entries/a\\b.json")));
  }



  void allocateEntryRelPathAvoidsOnDiskUntrackedFiles() {
    const QSet<QString> used;
    // A file left on disk after a restored backup must not be
    // overwritten by a newly allocated entry with the same base.
    const QSet<QString> onDisk{QStringLiteral("entries/foto.json")};
    QCOMPARE(allocateEntryRelPath("Foto", used, onDisk),
             QStringLiteral("entries/Foto-2.json"));
    // Case-insensitive filesystems: folding applies to the disk set
    // even when the caller did not pre-fold it.
    const QSet<QString> onDiskUpper{QStringLiteral("entries/FOTO.JSON")};
    QCOMPARE(allocateEntryRelPath("Foto", used, onDiskUpper),
             QStringLiteral("entries/Foto-2.json"));
    // Both the in-memory used set and the disk set are avoided.
    const QSet<QString> used2{QStringLiteral("entries/foto-2.json")};
    QCOMPARE(allocateEntryRelPath("Foto", used2, onDisk),
             QStringLiteral("entries/Foto-3.json"));
  }



  void entryAllocationAvoidsUnicodeAndCollidingNames() {
    QCOMPARE(entryBaseNameForTitle(QStringLiteral("关于 照片")),
             QStringLiteral("照片"));
    QCOMPARE(entryBaseNameForTitle(QStringLiteral("关于 笔记  ")),
             QStringLiteral("笔记"));
    QCOMPARE(entryBaseNameForTitle(QStringLiteral("关于 笔记.")),
             QStringLiteral("笔记"));
    // Overlong titles truncate to 80 characters; two different long
    // titles sharing that prefix must not allocate the same file.
    const QString longBase = entryBaseNameForTitle(
        QStringLiteral("关于 ") + QString(100, QChar(0x6807)) +
        QStringLiteral("尾巴"));
    QCOMPARE(longBase.size(), 80);
    const QSet<QString> longUsed{
        (QStringLiteral("entries/") + longBase + QStringLiteral(".json"))
            .toCaseFolded()};
    QCOMPARE(allocateEntryRelPath(longBase, longUsed),
             QStringLiteral("entries/") + longBase +
                 QStringLiteral("-2.json"));
    // Unicode names collide with their case-folded forms and with
    // untracked files already on disk.
    const QSet<QString> photoUsed{QStringLiteral("entries/照片.json")};
    QCOMPARE(allocateEntryRelPath(QStringLiteral("照片"), photoUsed),
             QStringLiteral("entries/照片-2.json"));
    const QSet<QString> disk{QStringLiteral("entries/照片.json")};
    QCOMPARE(allocateEntryRelPath(QStringLiteral("照片"), {}, disk),
             QStringLiteral("entries/照片-2.json"));
    const QSet<QString> folded{QStringLiteral("entries/ä.json")};
    QCOMPARE(allocateEntryRelPath(QStringLiteral("Ä"), folded),
             QStringLiteral("entries/Ä-2.json"));
  }



  void entryNamesDoNotSplitSurrogatePairs() {
    const QString emoji =
        QString(QChar(0xD83D)) + QChar(0xDE00); // U+1F600
    auto hasLoneSurrogate = [](const QString &text) {
      for (int i = 0; i < text.size(); ++i) {
        const QChar ch = text.at(i);
        if (ch.isHighSurrogate() &&
            (i + 1 >= text.size() || !text.at(i + 1).isLowSurrogate()))
          return true;
        if (ch.isLowSurrogate() &&
            (i == 0 || !text.at(i - 1).isHighSurrogate()))
          return true;
      }
      return false;
    };
    // 79 ASCII + emoji: cutting at 80 would keep only the high
    // surrogate, so the name backs off to 79.
    const QString split = entryBaseNameForTitle(
        QStringLiteral("关于 ") + QString(79, QChar('a')) + emoji +
        QStringLiteral("tail"));
    QCOMPARE(split, QString(79, QChar('a')));
    QVERIFY(!hasLoneSurrogate(split));

    // 78 ASCII + emoji is exactly 80 units: the pair stays intact.
    const QString intact = entryBaseNameForTitle(
        QStringLiteral("关于 ") + QString(78, QChar('a')) + emoji +
        QStringLiteral("tail"));
    QCOMPARE(intact.size(), 80);
    QVERIFY(intact.endsWith(emoji));

    // Multiple emoji at the boundary: 77 ASCII + emoji + emoji
    // cuts after the first pair, at 79 units.
    const QString multi = entryBaseNameForTitle(
        QStringLiteral("关于 ") + QString(77, QChar('a')) + emoji + emoji +
        emoji);
    QCOMPARE(multi.size(), 79);
    QVERIFY(multi.endsWith(emoji));
    QVERIFY(!hasLoneSurrogate(multi));
    QCOMPARE(multi.count(emoji), 1);

    // A title of exactly 80 units ending in a pair is untouched.
    const QString exact = QString(78, QChar('a')) + emoji;
    QCOMPARE(entryBaseNameForTitle(exact), exact);
  }

};

QObject *createNamingTests() { return new NamingTests; }

#include "test_naming.moc"
