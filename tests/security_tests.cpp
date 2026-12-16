// Regression tests for security boundaries. All fixtures are synthetic.
#include "document.h"
#include "formatting.h"
#include <QGuiApplication>
#include <QTemporaryDir>
#include <QtTest>

class SecurityTests : public QObject {
  Q_OBJECT
private slots:
  void malformedRichMetadataDoesNotCrash() {
    QTextDocument doc;
    const QJsonArray blocks = {
        QJsonObject{{"block", 0}, {"inline", QJsonArray{QJsonArray{0}}},
                    {"images", QJsonArray{QJsonArray{0, "assets/x.png"}}},
                    {"fontQueues", QJsonArray{QJsonArray{0, 1}}}},
        QJsonObject{{"block", 0},
                    {"inline", QJsonArray{QJsonArray{-5, 999999999}}},
                    {"images", QJsonArray{QJsonArray{99999, "a", 0.0}}},
                    {"fontQueues",
                     QJsonArray{QJsonArray{0, 999999999, QJsonArray{"X"},
                                           ""}}}}};
    const QString html =
        "<p>hello</p>\n<!--Guidance:" +
        QJsonDocument(blocks).toJson(QJsonDocument::Compact).toBase64() +
        "-->";
    QVERIFY(RichDocument::read(&doc, html));
    QCOMPARE(doc.toPlainText().trimmed(), QStringLiteral("hello"));
  }

  void malformedTableSizesDoNotCrash() {
    QTextDocument doc;
    Markdown::read(&doc, "# T\n\n| A | B |\n|---|---|\n| 1 | 2 |\n\n"
                         "<!--guidance-tables:[[]]-->\n");
    QCOMPARE(Markdown::tables(&doc).size(), 1);

    QTextDocument empty;
    Markdown::read(&empty, "| A |\n|---|\n| 1 |\n\n"
                           "<!--guidance-tables:[]-->\n");
    QCOMPARE(Markdown::tables(&empty).size(), 1);
  }

  void nonAssetImagesAreStripped() {
    QTextDocument doc;
    Markdown::read(&doc, "![x](/etc/passwd.png)\n\n![y](assets/ok.png)\n\n"
                         "![z](assets/../secret.png)\n");
    int images = 0;
    for (auto b = doc.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it)
        if (it.fragment().charFormat().isImageFormat())
          ++images;
    QCOMPARE(images, 1);
  }

  void invalidImageNamesAreStrippedFromDocument() {
    // Names containing '&', spaces, parent traversal or absolute
    // paths must not survive as image fragments, whatever entry
    // point produced them (Markdown, HTML or programmatic insert).
    QTextDocument doc;
    QTextCursor cursor(&doc);
    const QStringList invalid = {
        QStringLiteral("assets/a&b-desktop/secret.png"),
        QStringLiteral("/home/user/secret image.png"),
        QStringLiteral("assets/../secret.png"),
        QStringLiteral("C:\\secret.png"),
        QStringLiteral("assets/a b/../../secret.png")};
    for (const QString &name : invalid) {
      QTextImageFormat format;
      format.setName(name);
      cursor.insertImage(format);
      cursor.insertText(QStringLiteral(" "));
    }
    QTextImageFormat valid;
    valid.setName(QStringLiteral("assets/ok.png"));
    cursor.insertImage(valid);
    const auto removed = Markdown::stripInvalidImages(&doc);
    QCOMPARE(removed.size(), invalid.size());
    int images = 0;
    for (auto b = doc.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const auto format = it.fragment().charFormat();
        if (!format.isImageFormat())
          continue;
        ++images;
        QCOMPARE(format.toImageFormat().name(),
                 QStringLiteral("assets/ok.png"));
      }
    QCOMPARE(images, 1);
  }

  void exportCloneDropsInvalidImagePaths() {
    // The export path clones the document and strips invalid images
    // before serializing; neither Markdown nor HTML output may then
    // contain the original local paths.
    QTextDocument doc;
    QTextCursor cursor(&doc);
    for (const QString &name :
         {QStringLiteral("/srv/private/a&b.png"),
          QStringLiteral("/srv/private/has space.png")}) {
      QTextImageFormat format;
      format.setName(name);
      cursor.insertImage(format);
      cursor.insertText(QStringLiteral(" "));
    }
    QTextImageFormat valid;
    valid.setName(QStringLiteral("assets/ok.png"));
    cursor.insertImage(valid);

    std::unique_ptr<QTextDocument> cleaned(doc.clone());
    Markdown::stripInvalidImages(cleaned.get());
    const QString markdown = Markdown::write(cleaned.get());
    QVERIFY(!markdown.contains(QStringLiteral("/srv/private")));
    QVERIFY(markdown.contains(QStringLiteral("assets/ok.png")));
    const QString html = cleaned->toHtml();
    QVERIFY(!html.contains(QStringLiteral("/srv/private")));
    QVERIFY(!html.contains(QStringLiteral("a&amp;b")));
  }

  void downloadUrlPolicy() {
    QVERIFY(isAllowedDownloadUrl(QUrl("https://example.com/a.png")));
    QVERIFY(!isAllowedDownloadUrl(QUrl("http://example.com/a.png")));
    QVERIFY(!isAllowedDownloadUrl(QUrl("https://127.0.0.1/a.png")));
    QVERIFY(!isAllowedDownloadUrl(QUrl("https://10.0.0.5/a.png")));
    QVERIFY(!isAllowedDownloadUrl(QUrl("https://192.168.1.1/a.png")));
    QVERIFY(!isAllowedDownloadUrl(QUrl("https://[::1]/a.png")));
    QVERIFY(!isAllowedDownloadUrl(QUrl("https://[::ffff:10.0.0.1]/a.png")));
    QVERIFY(!isAllowedDownloadUrl(QUrl("https://foo.local/a.png")));
    QVERIFY(!isAllowedDownloadUrl(QUrl("https://user:pw@example.com/a.png")));
    QVERIFY(!isAllowedDownloadUrl(QUrl("file:///tmp/a.png")));
    // Unspecified addresses and IPv4-mapped IPv6 loopback.
    QVERIFY(!isAllowedDownloadUrl(QUrl("https://0.0.0.0/")));
    QVERIFY(!isAllowedDownloadUrl(QUrl("https://[::]/")));
    QVERIFY(!isAllowedDownloadUrl(QUrl("https://[::ffff:127.0.0.1]/")));
    QVERIFY(!isAllowedDownloadUrl(QUrl("https://[::ffff:0.0.0.0]/")));
    QVERIFY(downloadHostBlocked(QStringLiteral(":::")));
    QVERIFY(downloadHostBlocked(QStringLiteral("0.1.2.3")));
    QVERIFY(!downloadHostBlocked(QStringLiteral("8.8.8.8")));
    QVERIFY(!downloadHostBlocked(QStringLiteral("example.com")));
  }

  void externalUrlPolicy() {
    QVERIFY(isAllowedExternalUrl(QUrl("https://example.com/")));
    QVERIFY(isAllowedExternalUrl(QUrl("http://example.com/")));
    QVERIFY(isAllowedExternalUrl(QUrl("mailto:a@example.com")));
    QVERIFY(!isAllowedExternalUrl(QUrl("file:///etc/passwd")));
    QVERIFY(!isAllowedExternalUrl(QUrl("javascript:alert(1)")));
    QVERIFY(!isAllowedExternalUrl(QUrl("ms-word:foo")));
    QVERIFY(!isAllowedExternalUrl(QUrl("https://user:pw@example.com/")));
  }

  void externalHrefResolutionRejectsRelativeTargets() {
    // Document hrefs are parsed with plain QUrl, never
    // QUrl::fromUserInput(), so relative paths and bare domains
    // must not be guessed into http:// requests.
    const QStringList rejected = {
        QStringLiteral("notes/book.md"), QStringLiteral("foo/bar"),
        QStringLiteral("www.example.com"), QStringLiteral("/absolute/path"),
        QStringLiteral("//example.com/path"),
        QStringLiteral("file:///etc/passwd"), QStringLiteral("")};
    for (const QString &href : rejected)
      QVERIFY2(allowedExternalUrlFromHref(href).isEmpty(),
               qPrintable(href));
    QCOMPARE(allowedExternalUrlFromHref("https://example.com/x"),
             QUrl("https://example.com/x"));
    QCOMPARE(allowedExternalUrlFromHref("http://example.com/"),
             QUrl("http://example.com/"));
    QCOMPARE(allowedExternalUrlFromHref("mailto:a@example.com"),
             QUrl("mailto:a@example.com"));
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

  void entryFilenames() {
    QCOMPARE(entryBaseNameForTitle("关于 Foto"), QStringLiteral("Foto"));
    QCOMPARE(entryBaseNameForTitle("关于 CON"), QStringLiteral("CON_"));
    QCOMPARE(entryBaseNameForTitle("关于 con.txt"),
             QStringLiteral("con.txt_"));
    QSet<QString> used{QStringLiteral("entries/foto.json")};
    QCOMPARE(allocateEntryRelPath("Foto", used),
             QStringLiteral("entries/Foto-2.json"));
  }

  void pathContainment() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(pathInsideDirectory(dir.path(), dir.filePath("a/b.txt")));
    QVERIFY(!pathInsideDirectory(dir.path(), dir.filePath("../outside.txt")));
    QVERIFY(!pathInsideDirectory(dir.path(), QStringLiteral("/etc/passwd")));
    QCOMPARE(safeAssetRelativePath("assets/../secret.png"), QString());
    QCOMPARE(safeAssetRelativePath("assets/ok.png"),
             QStringLiteral("assets/ok.png"));
    QCOMPARE(safeAssetRelativePath("/tmp/ok.png"), QString());
  }

  void boundedDecodeRejectsOversizedHeader() {
    // Minimal PNG with a forged IHDR declaring 10000x10000 pixels.
    QByteArray png("\x89PNG\r\n\x1a\n", 8);
    auto put32 = [&png](quint32 v) {
      png.append(char(v >> 24));
      png.append(char(v >> 16));
      png.append(char(v >> 8));
      png.append(char(v));
    };
    put32(13);
    png.append("IHDR");
    put32(10000);
    put32(10000);
    png.append(char(8));
    png.append(char(6));
    png.append(char(0));
    png.append(char(0));
    png.append(char(0));
    png.append(QByteArray(4, '\0')); // CRC not reached before size check.
    QImage image;
    QVERIFY(!decodeBoundedImageData(png, false, image));
  }

  void boundedDecodeAcceptsValidPng() {
    QImage source(16, 16, QImage::Format_ARGB32);
    source.fill(Qt::red);
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    QVERIFY(source.save(&buffer, "PNG"));
    QImage decoded;
    QVERIFY(decodeBoundedImageData(buffer.data(), false, decoded));
    QCOMPARE(decoded.size(), QSize(16, 16));
  }
};

int main(int argc, char **argv) {
  // Platform is chosen by the environment (offscreen on headless CI,
  // native elsewhere); forcing offscreen here breaks when the plugin
  // is not deployed next to the test binary.
  QGuiApplication app(argc, argv);
  SecurityTests tests;
  return QTest::qExec(&tests, argc, argv);
}
#include "security_tests.moc"
