#include "test_support.h"
#include <QtTest>

class TreeOrderTests : public QObject {
  Q_OBJECT

private slots:

  void pronunciationFullPinyin() {
    QCOMPARE(pronunciation(QStringLiteral("平安")),
             QStringLiteral("PING AN"));
    QCOMPARE(pronunciation(QStringLiteral("苹果")),
             QStringLiteral("PING GUO"));
    QCOMPARE(pronunciation(QStringLiteral("ABC")), QStringLiteral("ABC"));
    QCOMPARE(pronunciation(QStringLiteral("ACD")), QStringLiteral("ACD"));
    QCOMPARE(pronunciation(QStringLiteral("平")), QStringLiteral("PING"));
    QCOMPARE(pronunciation(QStringLiteral("平方")),
             QStringLiteral("PING FANG"));
    QCOMPARE(pronunciation(QStringLiteral("平方根")),
             QStringLiteral("PING FANG GEN"));
    QCOMPARE(pronunciation(QStringLiteral(" 关于 Alpha ")),
             QStringLiteral("GUAN YU ALPHA"));
    // NFKD folds accented Latin letters; the remaining Latin-ASCII
    // folds are covered by the small explicit table.
    QCOMPARE(pronunciation(QStringLiteral("École")), QStringLiteral("ECOLE"));
    QCOMPARE(pronunciation(QStringLiteral("über")), QStringLiteral("UBER"));
    QCOMPARE(pronunciation(QStringLiteral("Straße")),
             QStringLiteral("STRASSE"));
    QCOMPARE(pronunciation(QStringLiteral("ＡＢＣ")), QStringLiteral("ABC"));
    // Each Han character uses its default reading; polyphonic words are
    // not disambiguated without a phrase table.
    QCOMPARE(pronunciation(QStringLiteral("重庆")),
             QStringLiteral("ZHONG QING"));
    QCOMPARE(pronunciation(QStringLiteral("重要")),
             QStringLiteral("ZHONG YAO"));
  }

  void pronunciationBottomBucket() {
    const QStringList titles = {
        QStringLiteral("1. 苹果"), QStringLiteral("《书》"),
        QStringLiteral("😀 smile"), QStringLiteral("こんにちは"),
        QStringLiteral("—"), QStringLiteral(""), QStringLiteral("   ")};
    for (const QString &title : titles) {
      const QString key = pronunciation(title);
      QVERIFY2(key.startsWith(QChar('~')), qPrintable(title));
    }
    QCOMPARE(pronunciation(QString()), QStringLiteral("~"));
    QCOMPARE(pronunciation(QStringLiteral("1. 苹果")),
             QStringLiteral("~1. 苹果"));
    QCOMPARE(pronunciation(QStringLiteral("😀 smile")),
             QStringLiteral("~😀 SMILE"));
  }

  void entryOrderingByPinyin() {
    Tree tree;
    auto *root = tree.invisibleRootItem();
    for (const QString &title :
         {QStringLiteral("平方根"), QStringLiteral("苹果"), QStringLiteral("平"),
          QStringLiteral("平安"), QStringLiteral("ABC"), QStringLiteral("ACD"),
          QStringLiteral("平方"), QStringLiteral("1. 苹果"),
          QStringLiteral("Zeta"), QStringLiteral("白酒"), QStringLiteral("北京"),
          QStringLiteral("本"), QStringLiteral("西安"), QStringLiteral("现"),
          QStringLiteral("重庆"), QStringLiteral("重要")}) {
      new Entry(root, title);
    }
    tree.sortAbout();
    const QStringList expected = {
        QStringLiteral("ABC"), QStringLiteral("ACD"), QStringLiteral("白酒"),
        QStringLiteral("北京"), QStringLiteral("本"), QStringLiteral("平"),
        QStringLiteral("平安"), QStringLiteral("平方"), QStringLiteral("平方根"),
        QStringLiteral("苹果"), QStringLiteral("西安"), QStringLiteral("现"),
        QStringLiteral("Zeta"), QStringLiteral("重庆"), QStringLiteral("重要"),
        QStringLiteral("1. 苹果")};
    QStringList actual;
    for (int i = 0; i < tree.topLevelItemCount(); ++i)
      actual.append(tree.topLevelItem(i)->text(0));
    QCOMPARE(actual, expected);
  }

  void naturalNumberOrdering() {
    // Digit runs stay in the key as separate tokens so naturalCompare
    // can compare them by value.
    QCOMPARE(pronunciation(QStringLiteral("第1章")),
             QStringLiteral("DI 1 ZHANG"));
    QCOMPARE(pronunciation(QStringLiteral("报告10")),
             QStringLiteral("BAO GAO 10"));
    QCOMPARE(pronunciation(QStringLiteral("ＡＢＣ１２")),
             QStringLiteral("ABC 12"));

    Tree tree;
    auto *root = tree.invisibleRootItem();
    for (const QString &title :
         {QStringLiteral("第10章"), QStringLiteral("第2章"),
          QStringLiteral("第1章"), QStringLiteral("第一章"),
          QStringLiteral("报告10"), QStringLiteral("报告2"),
          QStringLiteral("报告1"), QStringLiteral("报告三"),
          QStringLiteral("报告一"), QStringLiteral("报告二"),
          QStringLiteral("AA"), QStringLiteral("A1B"),
          QStringLiteral("1. 报告10"), QStringLiteral("1. 报告9")}) {
      new Entry(root, title);
    }
    tree.sortAbout();
    const QStringList expected = {
        QStringLiteral("A1B"), QStringLiteral("AA"),
        QStringLiteral("报告1"), QStringLiteral("报告2"),
        QStringLiteral("报告10"), QStringLiteral("报告二"),
        QStringLiteral("报告三"), QStringLiteral("报告一"),
        QStringLiteral("第1章"), QStringLiteral("第2章"),
        QStringLiteral("第10章"), QStringLiteral("第一章"),
        QStringLiteral("1. 报告9"), QStringLiteral("1. 报告10")};
    QStringList actual;
    for (int i = 0; i < tree.topLevelItemCount(); ++i)
      actual.append(tree.topLevelItem(i)->text(0));
    QCOMPARE(actual, expected);

    // Numerically equal digit runs fall back to the raw title.
    Tree padded;
    auto *paddedRoot = padded.invisibleRootItem();
    for (const QString &title :
         {QStringLiteral("报告10"), QStringLiteral("报告09"),
          QStringLiteral("报告9")}) {
      new Entry(paddedRoot, title);
    }
    padded.sortAbout();
    actual.clear();
    for (int i = 0; i < padded.topLevelItemCount(); ++i)
      actual.append(padded.topLevelItem(i)->text(0));
    QCOMPARE(actual,
             QStringList({QStringLiteral("报告09"), QStringLiteral("报告9"),
                          QStringLiteral("报告10")}));
  }

  void jumpSelectsLetterAndBottomBucket() {
    Tree tree;
    auto *root = tree.invisibleRootItem();
    new Entry(root, QStringLiteral("苹果"));
    new Entry(root, QStringLiteral("Beta"));
    new Entry(root, QStringLiteral("1. 苹果"));
    new Entry(root, QStringLiteral("平安"));
    tree.sortAbout();

    tree.jump(QChar('P'));
    QVERIFY(tree.currentItem() != nullptr);
    QCOMPARE(tree.currentItem()->text(0), QStringLiteral("平安"));
    tree.jump(QChar('B'));
    QCOMPARE(tree.currentItem()->text(0), QStringLiteral("Beta"));
    tree.jump(QChar('~'));
    QCOMPARE(tree.currentItem()->text(0), QStringLiteral("1. 苹果"));
  }
};

QObject *createTreeOrderTests() { return new TreeOrderTests; }

#include "test_tree_order.moc"
