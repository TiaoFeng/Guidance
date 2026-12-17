// Regression tests for security boundaries. All fixtures are synthetic.
#include "document.h"
#include "editor.h"
#include "entry_files.h"
#include "image_utils.h"
#include "path_utils.h"
#include "preferences.h"
#include "tree.h"
#include "assetrefs.h"
#include "formatting.h"
#include "diary_store.h"
#include "monometrics.h"
#include "undohistory.h"
// Undo-stack tests inspect QTextDocument internals directly.
#define private public
#include <QtGui/private/qtextdocument_p.h>
#undef private
#include <QApplication>
#include <QMimeData>
#include <QTemporaryDir>
#include <QtTest>
#include <limits>
#if defined(Q_OS_WIN)
#define NOMINMAX
#include <windows.h>
#endif

class SecurityTests : public QObject {
  Q_OBJECT
  bool writeEntryFile(const QString &dir, const QString &name,
                      const QString &body, const QString &rich = {}) {
    if (!QDir(dir).mkpath("entries"))
      return false;
    const QJsonObject entry{
        {"title", QStringLiteral("t")}, {"body", body}, {"rich", rich}};
    QString error;
    return writeJson(QDir(QDir(dir).filePath("entries")).filePath(name),
                     entry, &error);
  }
  bool writeAssetFile(const QString &dir, const QString &name) {
    if (!QDir(dir).mkpath("assets"))
      return false;
    QFile file(QDir(QDir(dir).filePath("assets")).filePath(name));
    return file.open(QIODevice::WriteOnly) && file.write("x") > 0;
  }
  QTextDocument *richDocumentOf(Editor &editor) {
    auto *view = editor.findChild<QTextEdit *>();
    return view ? view->document() : nullptr;
  }
  QTextDocument *sourceDocumentOf(Editor &editor) {
    auto *view = editor.findChild<QPlainTextEdit *>();
    return view ? view->document() : nullptr;
  }
  void setActivePosition(Editor &editor, int position) {
    QTextCursor cursor(editor.activeDocument());
    cursor.setPosition(position);
    editor.setActiveCursor(cursor);
  }
  QTextCharFormat charFormatAt(QTextDocument *doc, int position) {
    const auto block = doc->findBlock(position);
    if (!block.isValid())
      return {};
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const auto frag = it.fragment();
      if (position >= frag.position() &&
          position < frag.position() + frag.length())
        return frag.charFormat();
    }
    auto last = block.begin();
    for (auto it = block.begin(); !it.atEnd(); ++it)
      last = it;
    return last.fragment().charFormat();
  }
  // QFile::link() on Windows may create a shortcut/hardlink instead
  // of a symbolic link, so ask the OS directly for a true symlink.
  // Returns false when the platform cannot create one (tests skip).
  bool createSymlinkFile(const QString &target, const QString &linkPath,
                         bool directory = false) {
#if defined(Q_OS_WIN)
    return CreateSymbolicLinkW(
               reinterpret_cast<const wchar_t *>(linkPath.utf16()),
               reinterpret_cast<const wchar_t *>(target.utf16()),
               directory ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0) != 0;
#else
    Q_UNUSED(directory);
    return QFile::link(target, linkPath);
#endif
  }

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

  void embeddedImageSourceRejectsRemoteAndLocalPaths() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    // No source may trigger a network request or a local read
    // outside an existing assets/ file.
    for (const QString &src :
         {QStringLiteral("https://example.com/a.png"),
          QStringLiteral("http://example.com/a.png"),
          QStringLiteral("//example.com/a.png"),
          QStringLiteral("file:///tmp/a.png"),
          QStringLiteral("file:///etc/passwd.png"),
          QStringLiteral("../secret.png"),
          QStringLiteral("/etc/passwd.png"),
          QStringLiteral("data:image/png,not-base64-header")}) {
      QVERIFY2(saveEmbeddedImageSource(src).isEmpty(), qPrintable(src));
    }
    QFile existing(QDir(dir.path()).filePath("assets/existing.png"));
    QVERIFY(existing.open(QIODevice::WriteOnly));
    QVERIFY(existing.write("not really a png") > 0);
    existing.close();
    QCOMPARE(saveEmbeddedImageSource("assets/existing.png"),
             QStringLiteral("assets/existing.png"));
    QVERIFY(saveEmbeddedImageSource("assets/missing.png").isEmpty());
  }

  void embeddedImageSourceAcceptsValidDataImage() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage source(16, 16, QImage::Format_ARGB32);
    source.fill(Qt::red);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    QVERIFY(source.save(&buffer, "PNG"));
    const QString dataUrl = QStringLiteral("data:image/png;base64,") +
                            QString::fromLatin1(bytes.toBase64());
    const QString stored = saveEmbeddedImageSource(dataUrl);
    QVERIFY(!stored.isEmpty());
    QVERIFY(stored.startsWith(QStringLiteral("assets/")));
    QVERIFY(!resolveAssetFile(stored).isEmpty());
  }

  void embeddedImageSourceRejectsSvgOversizedAndInvalidBase64() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    const QByteArray svg =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"4\" "
        "height=\"4\"><rect width=\"4\" height=\"4\"/></svg>";
    QVERIFY(saveEmbeddedImageSource(
                QStringLiteral("data:image/svg+xml;base64,") +
                QString::fromLatin1(svg.toBase64()))
                .isEmpty());
    QVERIFY(saveEmbeddedImageSource(
                QStringLiteral("data:image/png;base64,!!!not-base64!!!"))
                .isEmpty());
    // Forged PNG header declaring 10000x10000 pixels (> pixel cap).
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
    png.append(QByteArray(4, '\0'));
    QVERIFY(saveEmbeddedImageSource(
                QStringLiteral("data:image/png;base64,") +
                QString::fromLatin1(png.toBase64()))
                .isEmpty());
  }

  void localizeEmbeddedImagesOnlyRewritesDataImages() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    auto dataUrlFor = [](const QColor &color) {
      QImage image(8, 8, QImage::Format_ARGB32);
      image.fill(color);
      QByteArray bytes;
      QBuffer buffer(&bytes);
      buffer.open(QIODevice::WriteOnly);
      if (!image.save(&buffer, "PNG"))
        return QString();
      return QStringLiteral("data:image/png;base64,") +
             QString::fromLatin1(bytes.toBase64());
    };
    const QString valid = dataUrlFor(QColor(Qt::blue));
    QVERIFY(!valid.isEmpty());
    const QString html =
        QStringLiteral("<p>x</p><img src=\"https://example.com/a.png\">"
                       "<img src=\"%1\">"
                       "<img src=\"file:///tmp/a.png\">")
            .arg(valid);
    const QString localized = localizeEmbeddedImagesInHtml(html);
    // The data: image is stored; remote/file images are untouched
    // here and are removed later by stripInvalidImages().
    QVERIFY(!localized.contains(valid));
    QVERIFY(localized.contains(QStringLiteral("src=\"assets/")));
    QVERIFY(localized.contains(QStringLiteral("https://example.com/a.png")));
    QVERIFY(localized.contains(QStringLiteral("file:///tmp/a.png")));
    // The per-paste cap bounds decoding work for oversized HTML.
    QString many;
    for (int i = 0; i < kMaxEmbeddedDataImagesPerPaste + 1; ++i)
      many += QStringLiteral("<img src=\"%1\">")
                  .arg(dataUrlFor(QColor(i, i * 3, i * 7)));
    const QString capped = localizeEmbeddedImagesInHtml(many);
    QCOMPARE(capped.count(QStringLiteral("data:image/png;base64,")), 1);
  }

  void guidanceDocumentOnlyLoadsAssetImages() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage assetImage(12, 12, QImage::Format_ARGB32);
    assetImage.fill(Qt::green);
    QVERIFY(assetImage.save(QDir(dir.path()).filePath("assets/ok.png"),
                            "PNG"));
    QImage secretImage(12, 12, QImage::Format_ARGB32);
    secretImage.fill(Qt::red);
    QVERIFY(
        secretImage.save(QDir(dir.path()).filePath("secret.png"), "PNG"));
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    QVERIFY(assetImage.save(&buffer, "PNG"));
    const QString dataUrl = QStringLiteral("data:image/png;base64,") +
                            QString::fromLatin1(bytes.toBase64());

    GuidanceDocument doc;
    doc.setBaseUrl(QUrl::fromLocalFile(dir.path() + "/"));
    const QVariant loaded = doc.loadResource(
        QTextDocument::ImageResource, QUrl(QStringLiteral("assets/ok.png")));
    QVERIFY(loaded.isValid());
    QVERIFY(!loaded.value<QImage>().isNull());
    QCOMPARE(loaded.value<QImage>().size(), QSize(12, 12));
    // Outside assets/, however it is spelled, must not load.
    for (const QUrl &url :
         {QUrl(QStringLiteral("secret.png")),
          QUrl(QStringLiteral("assets/../secret.png")),
          QUrl::fromLocalFile(QDir(dir.path()).filePath("secret.png")),
          QUrl(QStringLiteral("file:///tmp/secret.png")),
          QUrl(QStringLiteral("https://example.com/a.png")),
          QUrl(QStringLiteral("//example.com/a.png")), QUrl(dataUrl)}) {
      QVERIFY2(!doc.loadResource(QTextDocument::ImageResource, url)
                   .isValid(),
               qPrintable(url.toString()));
    }
    // Non-image resources never load through this path.
    QVERIFY(!doc.loadResource(QTextDocument::HtmlResource,
                               QUrl(QStringLiteral("assets/ok.png")))
                 .isValid());
    // The public resource() path must not fall back to Qt's data:/file loader.
    QVERIFY(doc.resource(QTextDocument::ImageResource,
                         QUrl(QStringLiteral("assets/ok.png")))
                .isValid());
    for (const QUrl &url :
         {QUrl(QStringLiteral("secret.png")),
          QUrl::fromLocalFile(QDir(dir.path()).filePath("secret.png")),
          QUrl(dataUrl)}) {
      QVERIFY2(!doc.resource(QTextDocument::ImageResource, url).isValid(),
               qPrintable(url.toString()));
    }
  }

  void htmlRemoteAndFileImagesAreStrippedFromDocument() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage image(8, 8, QImage::Format_ARGB32);
    image.fill(Qt::blue);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    QVERIFY(image.save(&buffer, "PNG"));
    const QString dataUrl = QStringLiteral("data:image/png;base64,") +
                            QString::fromLatin1(bytes.toBase64());
    const QString html =
        QStringLiteral("<p>hi</p>"
                       "<img src=\"https://example.com/a.png\">"
                       "<img src=\"http://example.com/b.png\">"
                       "<img src=\"//example.com/c.png\">"
                       "<img src=\"file:///tmp/secret.png\">"
                       "<img src=\"%1\">")
            .arg(dataUrl);
    auto imageCount = [](QTextDocument *document) {
      int count = 0;
      for (auto b = document->begin(); b.isValid(); b = b.next())
        for (auto it = b.begin(); !it.atEnd(); ++it)
          if (it.fragment().charFormat().isImageFormat())
            ++count;
      return count;
    };
    // Raw insertion (no localization): every image is invalid,
    // including the data: one, and all are stripped.
    GuidanceDocument raw;
    raw.setBaseUrl(QUrl::fromLocalFile(dir.path() + "/"));
    QTextCursor rawCursor(&raw);
    rawCursor.insertHtml(html);
    Markdown::stripInvalidImages(&raw);
    QCOMPARE(imageCount(&raw), 0);
    QVERIFY(raw.toPlainText().contains(QStringLiteral("hi")));
    // Unified paste pipeline: localize data: first, then insert
    // and strip. Only the localized assets/ image survives.
    GuidanceDocument doc;
    doc.setBaseUrl(QUrl::fromLocalFile(dir.path() + "/"));
    QTextCursor cursor(&doc);
    cursor.insertHtml(localizeEmbeddedImagesInHtml(html));
    Markdown::stripInvalidImages(&doc);
    QCOMPARE(imageCount(&doc), 1);
    for (auto b = doc.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const auto format = it.fragment().charFormat();
        if (format.isImageFormat())
          QVERIFY(format.toImageFormat()
                      .name()
                      .startsWith(QStringLiteral("assets/")));
      }
  }

  void writingPageInsertFromMimeDataStripsDisallowedImages() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage good(8, 8, QImage::Format_ARGB32);
    good.fill(Qt::green);
    QVERIFY(good.save(QDir(dir.path()).filePath("assets/ok.png"), "PNG"));
    QImage secret(8, 8, QImage::Format_ARGB32);
    secret.fill(Qt::red);
    QVERIFY(secret.save(QDir(dir.path()).filePath("secret.png"), "PNG"));

    WritingPage page;
    QVERIFY(dynamic_cast<GuidanceDocument *>(page.document()));
    QMimeData mime;
    mime.setHtml(QStringLiteral(
        "<p>hello</p>"
        "<img src=\"https://example.com/a.png\">"
        "<img src=\"file:///tmp/secret.png\">"
        "<img src=\"assets/../secret.png\">"
        "<img src=\"assets/ok.png\">"));
    page.insertFromMimeData(&mime);

    int images = 0;
    for (auto b = page.document()->begin(); b.isValid(); b = b.next()) {
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const auto format = it.fragment().charFormat();
        if (!format.isImageFormat())
          continue;
        ++images;
        QCOMPARE(format.toImageFormat().name(),
                 QStringLiteral("assets/ok.png"));
      }
    }
    QCOMPARE(images, 1);
    QVERIFY(page.toPlainText().contains(QStringLiteral("hello")));
    QVERIFY(!page.document()
                 ->resource(QTextDocument::ImageResource,
                            QUrl::fromLocalFile(
                                QDir(dir.path()).filePath("secret.png")))
                 .isValid());
  }

  void pasteReportsDroppedImages() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    auto dataUrlFor = [](const QColor &color) {
      QImage image(8, 8, QImage::Format_ARGB32);
      image.fill(color);
      QByteArray bytes;
      QBuffer buffer(&bytes);
      buffer.open(QIODevice::WriteOnly);
      if (!image.save(&buffer, "PNG"))
        return QString();
      return QStringLiteral("data:image/png;base64,") +
             QString::fromLatin1(bytes.toBase64());
    };
    auto countImages = [](QTextDocument *document) {
      int count = 0;
      for (auto b = document->begin(); b.isValid(); b = b.next())
        for (auto it = b.begin(); !it.atEnd(); ++it)
          if (it.fragment().charFormat().isImageFormat())
            ++count;
      return count;
    };
    const QString one = dataUrlFor(QColor(Qt::blue));
    QVERIFY(!one.isEmpty());

    // Under the cap with localization on: kept, nothing reported.
    {
      WritingPage page;
      int dropped = -1;
      page.droppedPasteImages = [&dropped](int n) { dropped = n; };
      QVERIFY(page.pasteHtml(
          QStringLiteral("<p>x</p><img src=\"%1\">").arg(one)));
      QCOMPARE(dropped, -1);
      QCOMPARE(countImages(page.document()), 1);
    }
    // Over the per-paste cap: the excess data: images are dropped
    // and the exact count is reported.
    {
      QString html = QStringLiteral("<p>x</p>");
      for (int i = 0; i < kMaxEmbeddedDataImagesPerPaste + 2; ++i)
        html += QStringLiteral("<img src=\"%1\">")
                    .arg(dataUrlFor(QColor(i, i * 3, i * 7)));
      WritingPage page;
      int dropped = -1;
      page.droppedPasteImages = [&dropped](int n) { dropped = n; };
      QVERIFY(page.pasteHtml(html));
      QCOMPARE(dropped, 2);
      QCOMPARE(countImages(page.document()),
               kMaxEmbeddedDataImagesPerPaste);
    }
    // Localization turned off: data: images are dropped instead of
    // being stored, and that is reported too.
    {
      preferences().setValue("copyPastedImages", false);
      WritingPage page;
      int dropped = -1;
      page.droppedPasteImages = [&dropped](int n) { dropped = n; };
      QVERIFY(page.pasteHtml(
          QStringLiteral("<p>x</p><img src=\"%1\"><img src=\"%1\">")
              .arg(one)));
      preferences().remove("copyPastedImages");
      QCOMPARE(dropped, 2);
      QCOMPARE(countImages(page.document()), 0);
      QVERIFY(page.toPlainText().contains(QStringLiteral("x")));
    }
    // Oversized paste is rejected wholesale and reported, not
    // silently dropped.
    {
      WritingPage page;
      bool tooLarge = false;
      int dropped = -1;
      page.pasteTooLarge = [&tooLarge] { tooLarge = true; };
      page.droppedPasteImages = [&dropped](int n) { dropped = n; };
      const QString huge = QStringLiteral("<p>") +
                           QString(16 * 1024 * 1024 + 1, QChar('x')) +
                           QStringLiteral("</p>");
      QVERIFY(!page.pasteHtml(huge));
      QVERIFY(tooLarge);
      QCOMPARE(dropped, -1);
      QVERIFY(page.toPlainText().isEmpty());
    }
    // Through the Editor the notices land on the status line.
    {
      Editor editor;
      editor.resize(900, 600);
      editor.edited = [](const QString &, const QString &) {};
      editor.load(QStringLiteral("start\n"), QString());
      auto *page = static_cast<WritingPage *>(
          editor.findChild<QTextEdit *>());
      QVERIFY(page);
      auto *office = editor.officeWidget();
      QVERIFY(office);
      QVERIFY(page->pasteHtml(
          QStringLiteral("<p>x</p><img src=\"https://example.com/a.png\">")));
      QVERIFY(office->statusText().contains(QStringLiteral("已丢弃")));
      const QString huge = QStringLiteral("<p>") +
                           QString(16 * 1024 * 1024 + 1, QChar('y')) +
                           QStringLiteral("</p>");
      QVERIFY(!page->pasteHtml(huge));
      QVERIFY(office->statusText().contains(QStringLiteral("过大")));
    }
  }

  void multiLineSelectionDoesNotSeedSearch() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));

    Editor editor;
    editor.resize(900, 600);
    editor.edited = [](const QString &, const QString &) {};
    editor.load(QStringLiteral("Alpha beta\n\nGamma delta\n"), QString());
    auto *office = editor.officeWidget();
    QVERIFY(office);
    auto selectRange = [&editor](int from, int to) {
      QTextCursor cursor(editor.activeDocument());
      cursor.setPosition(from);
      cursor.setPosition(to, QTextCursor::KeepAnchor);
      editor.setActiveCursor(cursor);
    };
    // Single-line selection seeds the find field as before.
    selectRange(6, 10);
    office->showSearch();
    QCOMPARE(office->searchText(), QStringLiteral("beta"));
    // A selection spanning paragraphs does not seed (and clears
    // whatever was there) instead of inserting line breaks.
    selectRange(6, 14);
    office->setSearchText(QStringLiteral("previous"));
    office->showSearch();
    QCOMPARE(office->searchText(), QString());
  }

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

  void writeJsonRestrictsPermissionsOnUnix() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString filePath = QDir(dir.path()).filePath("diary.json");
    const QJsonObject object{{"format", 2}, {"about", QJsonArray()}};
    QString error;
    QVERIFY2(writeJson(filePath, object, &error), qPrintable(error));
    QFile file(filePath);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QJsonDocument parsed = QJsonDocument::fromJson(file.readAll());
    QVERIFY(parsed.isObject());
    QCOMPARE(parsed.object()["format"].toInt(), 2);
    file.close();
#if defined(Q_OS_UNIX)
    const auto permissions = QFileInfo(filePath).permissions();
    QVERIFY(permissions & QFileDevice::ReadOwner);
    QVERIFY(permissions & QFileDevice::WriteOwner);
    const int groupOther = int(permissions &
                               (QFileDevice::ReadGroup |
                                QFileDevice::WriteGroup |
                                QFileDevice::ExeGroup | QFileDevice::ReadOther |
                                QFileDevice::WriteOther |
                                QFileDevice::ExeOther));
    QCOMPARE(groupOther, 0);
#else
    QSKIP("POSIX permission bits are not available on this platform");
#endif
  }

  void writeJsonReportsErrors() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString error;
    QVERIFY(!writeJson(QDir(dir.path()).filePath("missing/out.json"),
                       QJsonObject{{"format", 2}}, &error));
    QVERIFY(!error.isEmpty());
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

  void boundedDecodeRejectsCompressedSvg() {
    // gzip-compressed SVG (an "svgz" payload) for a 4x4 rect.
    const QByteArray svgz = QByteArray::fromBase64(
        "H4sIAAAAAAACCrMpLktXqMjNySu2VcooKSmw0tcvLy/XKzfWyy9K1zcyMDD"
        "QB6pQUijPTCnJsFUyUVLISM1MzygBMe1silKTS7BK6dvZgPTZAQAT6jFqXwAAAA==");
    QVERIFY(svgz.size() > 2);
    QCOMPARE(static_cast<uchar>(svgz.at(0)), 0x1f);
    QCOMPARE(static_cast<uchar>(svgz.at(1)), 0x8b);
    // Without an SVG-capable plugin this environment cannot
    // exercise the distinction at all.
    QImage probe;
    if (!decodeBoundedImageData(svgz, true, probe))
      QSKIP("SVG plugin unavailable in this environment");
    QImage image;
    QVERIFY(!decodeBoundedImageData(svgz, false, image));
    // The file path applies the same rejection.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString disguised = QDir(dir.path()).filePath("disguised.png");
    QFile file(disguised);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(svgz), qint64(svgz.size()));
    file.close();
    QVERIFY(!decodeBoundedImageFile(disguised, false, image));
    // Plain (uncompressed) SVG is rejected on the same terms.
    const QByteArray svg =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"4\" "
        "height=\"4\"><rect width=\"4\" height=\"4\"/></svg>";
    QVERIFY(!decodeBoundedImageData(svg, false, image));
  }

  void undoTrimKeepsMultiCommandBlockIntact() {
    // The middle edit block holds three commands (insertions at
    // disjoint positions, so Qt cannot merge them into one). Trimming
    // to two steps must drop only the oldest whole block, leaving the
    // multi-command block undoable/redoable as a single step. The old
    // per-command trimming cut that block in half.
    QTextDocument doc;
    QTextCursor cursor(&doc);
    cursor.beginEditBlock();
    cursor.insertText(QStringLiteral("A"));
    cursor.endEditBlock();
    cursor.beginEditBlock();
    cursor.insertText(QStringLiteral("B"));
    cursor.setPosition(0);
    cursor.insertText(QStringLiteral("X"));
    cursor.setPosition(2);
    cursor.insertText(QStringLiteral("Y"));
    cursor.endEditBlock();
    cursor.setPosition(4);
    cursor.beginEditBlock();
    cursor.insertText(QStringLiteral("E"));
    cursor.endEditBlock();
    QCOMPARE(doc.toPlainText(), QStringLiteral("XAYBE"));
    const int rawBefore =
        QTextDocumentPrivate::get(&doc)->undoStack.size();
    QVERIFY(rawBefore >= 5);

    trimUndoHistory(&doc, 2);
    // Only the oldest single-command block was removed.
    QCOMPARE(QTextDocumentPrivate::get(&doc)->undoStack.size(),
             rawBefore - 1);
    doc.undo();
    QCOMPARE(doc.toPlainText(), QStringLiteral("XAYB"));
    QVERIFY(doc.isUndoAvailable());
    doc.undo();
    QCOMPARE(doc.toPlainText(), QStringLiteral("A"));
    QVERIFY(!doc.isUndoAvailable());
    doc.redo();
    QCOMPARE(doc.toPlainText(), QStringLiteral("XAYB"));
    doc.redo();
    QCOMPARE(doc.toPlainText(), QStringLiteral("XAYBE"));
    QVERIFY(!doc.isRedoAvailable());
  }

  void undoTrimRemovesOldestWholeBlocks() {
    QTextDocument doc;
    QTextCursor cursor(&doc);
    for (const QString &text :
         {QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("3")}) {
      cursor.setPosition(0);
      cursor.beginEditBlock();
      cursor.insertText(text);
      cursor.endEditBlock();
    }
    QCOMPARE(doc.toPlainText(), QStringLiteral("321"));
    doc.setModified(false);
    QVERIFY(!doc.isModified());

    trimUndoHistory(&doc, 2);
    QCOMPARE(doc.availableUndoSteps(), 2);
    QVERIFY(!doc.isModified());
    doc.undo();
    QCOMPARE(doc.toPlainText(), QStringLiteral("21"));
    QVERIFY(doc.isModified());
    doc.undo();
    QCOMPARE(doc.toPlainText(), QStringLiteral("1"));
    QVERIFY(!doc.isUndoAvailable());
    doc.redo();
    QCOMPARE(doc.toPlainText(), QStringLiteral("21"));
    doc.redo();
    QCOMPARE(doc.toPlainText(), QStringLiteral("321"));
    QVERIFY(!doc.isRedoAvailable());
  }

  void undoTrimEdgeCases() {
    trimUndoHistory(nullptr, 5);
    QTextDocument empty;
    trimUndoHistory(&empty, 5);
    trimUndoHistory(&empty, 0);
    trimUndoHistory(&empty, -1);
    QVERIFY(!empty.isUndoAvailable());
    QVERIFY(empty.toPlainText().isEmpty());

    // Zero/negative limits are a no-op, and an oversized limit keeps
    // every step.
    QTextDocument doc;
    QTextCursor cursor(&doc);
    cursor.insertText(QStringLiteral("hi"));
    trimUndoHistory(&doc, 0);
    trimUndoHistory(&doc, -3);
    trimUndoHistory(&doc, 100);
    doc.undo();
    QVERIFY(doc.toPlainText().isEmpty());
    doc.redo();
    QCOMPARE(doc.toPlainText(), QStringLiteral("hi"));

    // Commands in the redo tail do not count towards the undo limit:
    // after undoing "C", trimming to one step drops only "A".
    QTextDocument redoDoc;
    QTextCursor redoCursor(&redoDoc);
    for (const QString &text :
         {QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("C")}) {
      redoCursor.setPosition(0);
      redoCursor.beginEditBlock();
      redoCursor.insertText(text);
      redoCursor.endEditBlock();
    }
    QCOMPARE(redoDoc.toPlainText(), QStringLiteral("CBA"));
    redoDoc.undo();
    QCOMPARE(redoDoc.toPlainText(), QStringLiteral("BA"));
    trimUndoHistory(&redoDoc, 1);
    QVERIFY(redoDoc.isUndoAvailable());
    QVERIFY(redoDoc.isRedoAvailable());
    redoDoc.undo();
    QCOMPARE(redoDoc.toPlainText(), QStringLiteral("A"));
    redoDoc.redo();
    QCOMPARE(redoDoc.toPlainText(), QStringLiteral("BA"));
    redoDoc.redo();
    QCOMPARE(redoDoc.toPlainText(), QStringLiteral("CBA"));
    QVERIFY(!redoDoc.isRedoAvailable());
  }

  void untrackedEntryRefsProtectAssetsOnDisk() {
    // entries/untracked.json was never loaded this session (e.g.
    // created after a restored backup), yet it references keep.png.
    // Closing cleanup must keep that asset while still deleting the
    // genuinely unreferenced one.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeEntryFile(dir.path(), "untracked.json",
                           QStringLiteral("![x](assets/keep.png)")));
    QVERIFY(writeAssetFile(dir.path(), "keep.png"));
    QVERIFY(writeAssetFile(dir.path(), "unused.png"));
    QVERIFY(removeUnreferencedAssets(dir.path(), {}));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/keep.png")));
    QVERIFY(!QFile::exists(QDir(dir.path()).filePath("assets/unused.png")));
  }

  void assetCleanupDeletesOnlyConfirmedUnreferenced() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeEntryFile(dir.path(), "a.json",
                           QStringLiteral("![a](assets/ondisk.png)")));
    QVERIFY(writeAssetFile(dir.path(), "ondisk.png"));
    QVERIFY(writeAssetFile(dir.path(), "inmem.png"));
    QVERIFY(writeAssetFile(dir.path(), "stale.png"));
    // Nested files are not direct assets/ children: never touched.
    QVERIFY(QDir(dir.path()).mkpath("assets/subdir"));
    QFile nested(QDir(dir.path()).filePath("assets/subdir/inner.png"));
    QVERIFY(nested.open(QIODevice::WriteOnly));
    QVERIFY(nested.write("x") > 0);
    nested.close();
    QVERIFY(removeUnreferencedAssets(
        dir.path(), QSet<QString>{QStringLiteral("assets/inmem.png")}));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/ondisk.png")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/inmem.png")));
    QVERIFY(!QFile::exists(QDir(dir.path()).filePath("assets/stale.png")));
    QVERIFY(QFile::exists(
        QDir(dir.path()).filePath("assets/subdir/inner.png")));
  }

  void assetCleanupSkipsOnCorruptEntryFile() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkpath("entries"));
    QFile bad(QDir(dir.path()).filePath("entries/bad.json"));
    QVERIFY(bad.open(QIODevice::WriteOnly));
    QVERIFY(bad.write("not json{") > 0);
    bad.close();
    QVERIFY(writeAssetFile(dir.path(), "victim.png"));
    QVERIFY(!removeUnreferencedAssets(dir.path(), {}));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/victim.png")));
  }

  void assetCleanupSkipsOnInvalidRichMetadata() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeEntryFile(
        dir.path(), "a.json", QString(),
        QStringLiteral("<p>x</p>\n<!--Guidance:!!!not-base64!!! -->")));
    QVERIFY(writeAssetFile(dir.path(), "victim.png"));
    QVERIFY(!removeUnreferencedAssets(dir.path(), {}));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/victim.png")));
  }

  void assetCleanupSkipsOnOversizedEntryFile() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkpath("entries"));
    QFile big(QDir(dir.path()).filePath("entries/big.json"));
    QVERIFY(big.open(QIODevice::WriteOnly));
    QVERIFY(big.write("x") > 0);
    QVERIFY(big.resize(kMaxEntryJsonBytes + 1));
    big.close();
    QVERIFY(writeAssetFile(dir.path(), "victim.png"));
    QVERIFY(!removeUnreferencedAssets(dir.path(), {}));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/victim.png")));
  }

  void assetCleanupSkipsOnSymlinkEntryFile() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkpath("entries"));
    const QString target = QDir(dir.path()).filePath("outside.json");
    const QJsonObject entry{{"title", QStringLiteral("t")},
                            {"body", QStringLiteral("assets/victim.png")}};
    QString error;
    QVERIFY2(writeJson(target, entry, &error), qPrintable(error));
    if (!createSymlinkFile(target,
                           QDir(dir.path()).filePath("entries/link.json")))
      QSKIP("cannot create symlinks on this platform");
    QVERIFY(QFileInfo(QDir(dir.path()).filePath("entries/link.json"))
                .isSymLink());
    QVERIFY(writeAssetFile(dir.path(), "victim.png"));
    QVERIFY(writeAssetFile(dir.path(), "stale.png"));
    QVERIFY(!removeUnreferencedAssets(dir.path(), {}));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/victim.png")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/stale.png")));
  }

  void richMetadataImageRefsAreCollected() {
    // The image name exists only inside the Base64 metadata tail, so
    // the plain text scan alone cannot find it.
    QJsonArray imageRun;
    imageRun << 0 << QStringLiteral("assets/meta-only.png") << 0.0;
    QJsonArray images;
    images << imageRun;
    QJsonObject blockObject;
    blockObject["block"] = 0;
    blockObject["images"] = images;
    QJsonArray blocks;
    blocks << blockObject;
    const QString rich =
        QStringLiteral("<p>x</p>\n<!--Guidance:") +
        QJsonDocument(blocks).toJson(QJsonDocument::Compact).toBase64() +
        QStringLiteral("-->");
    QSet<QString> refs;
    QVERIFY(collectAssetRefsFromRich(rich, refs));
    QVERIFY(refs.contains(QStringLiteral("assets/meta-only.png")));
    // Invalid Base64 in the tail is reported, not silently skipped.
    QVERIFY(!collectAssetRefsFromRich(
        QStringLiteral("<p>x</p>\n<!--Guidance:!!!not-base64!!! -->"),
        refs));

    // The same reference protects the asset when it comes from an
    // untracked entry file on disk.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeEntryFile(dir.path(), "meta.json", QString(), rich));
    QVERIFY(writeAssetFile(dir.path(), "meta-only.png"));
    QVERIFY(writeAssetFile(dir.path(), "stale.png"));
    QVERIFY(removeUnreferencedAssets(dir.path(), {}));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/meta-only.png")));
    QVERIFY(!QFile::exists(QDir(dir.path()).filePath("assets/stale.png")));
  }

  void assetCleanupDoesNotFollowAssetSymlink() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString precious = QDir(dir.path()).filePath("precious.png");
    QFile target(precious);
    QVERIFY(target.open(QIODevice::WriteOnly));
    QVERIFY(target.write("x") > 0);
    target.close();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    const QString linkPath = QDir(dir.path()).filePath("assets/link.png");
    if (!createSymlinkFile(precious, linkPath))
      QSKIP("cannot create symlinks on this platform");
    QVERIFY(QFileInfo(linkPath).isSymLink());
    QVERIFY(writeEntryFile(dir.path(), "a.json", QString()));
    QVERIFY(writeAssetFile(dir.path(), "stale.png"));
    QVERIFY(removeUnreferencedAssets(dir.path(), {}));
    QVERIFY(QFileInfo(linkPath).isSymLink());
    QVERIFY(QFile::exists(precious));
    QVERIFY(!QFile::exists(QDir(dir.path()).filePath("assets/stale.png")));
  }

  void richMetadataRelocatesByHash() {
    // Recorded block numbers are swapped relative to the parsed HTML
    // (as happens when an HTML round trip renumbers blocks); the
    // text hash must route each entry to its own block.
    QTextDocument reference;
    reference.setHtml(QStringLiteral("<p>alpha</p><p>beta</p>"));
    const QString alphaHash = RichDocument::blockTextHash(
        reference.findBlockByNumber(0));
    const QString betaHash = RichDocument::blockTextHash(
        reference.findBlockByNumber(1));
    QJsonObject alphaMeta;
    alphaMeta["block"] = 1;
    alphaMeta["text"] = alphaHash;
    alphaMeta["heading"] = 3;
    QJsonObject betaMeta;
    betaMeta["block"] = 0;
    betaMeta["text"] = betaHash;
    betaMeta["heading"] = 2;
    QJsonArray blocks;
    blocks << alphaMeta << betaMeta;
    const QString rich = QStringLiteral("<p>alpha</p><p>beta</p>"
                                        "\n<!--Guidance:") +
                         QJsonDocument(blocks)
                             .toJson(QJsonDocument::Compact)
                             .toBase64() +
                         QStringLiteral("-->");
    QTextDocument doc;
    QVERIFY(RichDocument::read(&doc, rich));
    QCOMPARE(doc.findBlockByNumber(0).blockFormat().headingLevel(), 3);
    QCOMPARE(doc.findBlockByNumber(1).blockFormat().headingLevel(), 2);
  }

  void richMetadataHashPicksNearestUnusedBlock() {
    // Three identical blocks share one hash. Entries all claim block
    // 2; each must consume a distinct block, nearest first.
    QTextDocument reference;
    reference.setHtml(QStringLiteral("<p>same</p><p>same</p><p>same</p>"));
    const QString hash = RichDocument::blockTextHash(
        reference.findBlockByNumber(0));
    QJsonArray blocks;
    for (int heading = 2; heading <= 4; ++heading) {
      QJsonObject meta;
      meta["block"] = 2;
      meta["text"] = hash;
      meta["heading"] = heading;
      blocks << meta;
    }
    const QString rich =
        QStringLiteral("<p>same</p><p>same</p><p>same</p>"
                       "\n<!--Guidance:") +
        QJsonDocument(blocks).toJson(QJsonDocument::Compact).toBase64() +
        QStringLiteral("-->");
    QTextDocument doc;
    QVERIFY(RichDocument::read(&doc, rich));
    QCOMPARE(doc.findBlockByNumber(2).blockFormat().headingLevel(), 2);
    QCOMPARE(doc.findBlockByNumber(1).blockFormat().headingLevel(), 3);
    QCOMPARE(doc.findBlockByNumber(0).blockFormat().headingLevel(), 4);
  }

  void richMetadataLegacyWithoutHashStillReadsByNumber() {
    QJsonObject meta;
    meta["block"] = 1;
    meta["heading"] = 2;
    QJsonObject outOfRange;
    outOfRange["block"] = 99;
    outOfRange["heading"] = 5;
    QJsonArray blocks;
    blocks << meta << outOfRange;
    const QString rich = QStringLiteral("<p>alpha</p><p>beta</p>"
                                        "\n<!--Guidance:") +
                         QJsonDocument(blocks)
                             .toJson(QJsonDocument::Compact)
                             .toBase64() +
                         QStringLiteral("-->");
    QTextDocument doc;
    QVERIFY(RichDocument::read(&doc, rich));
    QCOMPARE(doc.findBlockByNumber(0).blockFormat().headingLevel(), 0);
    QCOMPARE(doc.findBlockByNumber(1).blockFormat().headingLevel(), 2);
  }

  void richMetadataHashMismatchAndMaliciousRunsAreSkipped() {
    QJsonObject bogus;
    bogus["block"] = 0;
    bogus["text"] = QString(40, QChar('0'));
    bogus["heading"] = 5;
    QJsonArray inlineRuns;
    {
      QJsonArray run;
      run << 1e20 << 2;
      inlineRuns << run;
      QJsonArray stringRun;
      stringRun << QStringLiteral("0") << 2;
      inlineRuns << stringRun;
      QJsonArray negativeRun;
      negativeRun << 0 << -4;
      inlineRuns << negativeRun;
      QJsonArray truncated;
      truncated << 0;
      inlineRuns << truncated;
      QJsonArray hugeRun;
      hugeRun << 2 << 999999999;
      inlineRuns << hugeRun;
      QJsonArray fractionStart;
      fractionStart << 0.5 << 2;
      inlineRuns << fractionStart;
      QJsonArray fractionLength;
      fractionLength << 0 << 1.9;
      inlineRuns << fractionLength;
    }
    QJsonArray imageRuns;
    {
      QJsonArray run;
      run << 1e20 << QStringLiteral("assets/x.png") << 0.0;
      imageRuns << run;
      QJsonArray negativeRun;
      negativeRun << -1 << QStringLiteral("assets/x.png") << 0.0;
      imageRuns << negativeRun;
      QJsonArray truncated;
      truncated << 0;
      imageRuns << truncated;
      QJsonArray fractionRun;
      fractionRun << 0.5 << QStringLiteral("assets/x.png") << 0.0;
      imageRuns << fractionRun;
    }
    QJsonArray fontRuns;
    {
      QJsonArray truncated;
      truncated << 0 << 2;
      fontRuns << truncated;
      QJsonArray hugeRun;
      hugeRun << 1e20 << 1 << QJsonArray{QStringLiteral("X")}
              << QStringLiteral("");
      fontRuns << hugeRun;
      QJsonArray stringRun;
      stringRun << QStringLiteral("0") << 1 << QJsonArray()
                << QStringLiteral("");
      fontRuns << stringRun;
      QJsonArray fractionRun;
      fractionRun << 0.5 << 1.5 << QJsonArray{QStringLiteral("X")}
                  << QStringLiteral("");
      fontRuns << fractionRun;
    }
    QJsonObject meta;
    meta["block"] = 1;
    meta["heading"] = 2;
    meta["inline"] = inlineRuns;
    meta["images"] = imageRuns;
    meta["fontQueues"] = fontRuns;
    QJsonArray blocks;
    blocks << bogus << meta;
    const QString rich = QStringLiteral("<p>alpha</p><p>beta gamma</p>"
                                        "\n<!--Guidance:") +
                         QJsonDocument(blocks)
                             .toJson(QJsonDocument::Compact)
                             .toBase64() +
                         QStringLiteral("-->");
    QTextDocument doc;
    QVERIFY(RichDocument::read(&doc, rich));
    QVERIFY(doc.toPlainText().contains(QStringLiteral("beta gamma")));
    // Hash matching nothing: entry skipped, not applied to block 0.
    QCOMPARE(doc.findBlockByNumber(0).blockFormat().headingLevel(), 0);
    // The valid entry applies; every malformed run inside it is
    // skipped without marking any text as inline code.
    QCOMPARE(doc.findBlockByNumber(1).blockFormat().headingLevel(), 2);
    for (auto b = doc.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        QVERIFY(!it.fragment().charFormat().fontFixedPitch());
        QVERIFY(!it.fragment().charFormat().isImageFormat());
        QVERIFY(!it.fragment().charFormat().hasProperty(FontMeta::Queue));
      }
  }

  void richReadStripsInvalidImages() {
    const QString rich =
        QStringLiteral("<p>hi</p><p><img "
                       "src=\"https://example.com/a.png\"></p>"
                       "\n<!--Guidance:") +
        QJsonDocument(QJsonArray{}).toJson(QJsonDocument::Compact).toBase64() +
        QStringLiteral("-->");
    GuidanceDocument doc;
    QVERIFY(RichDocument::read(&doc, rich));
    QVERIFY(doc.toPlainText().contains(QStringLiteral("hi")));
    for (auto b = doc.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it)
        QVERIFY(!it.fragment().charFormat().isImageFormat());
  }

  void richWriteReadRoundTripKeepsHashAndHeading() {
    QTextDocument doc;
    doc.setPlainText(QStringLiteral("alpha\nbeta\n"));
    QTextCursor cursor(&doc);
    cursor.setPosition(doc.findBlockByNumber(1).position());
    QTextBlockFormat format;
    format.setHeadingLevel(2);
    cursor.setBlockFormat(format);

    const QString rich = RichDocument::write(&doc);
    QJsonArray blocks;
    QVERIFY(RichDocument::decodeGuidanceMetadata(rich, &blocks));
    QCOMPARE(blocks.size(), 1);
    QVERIFY(blocks.at(0).toObject().contains("text"));
    QCOMPARE(blocks.at(0).toObject()["block"].toInt(), 1);

    QTextDocument restored;
    QVERIFY(RichDocument::read(&restored, rich));
    QCOMPARE(restored.findBlockByNumber(1).blockFormat().headingLevel(), 2);
    QVERIFY(restored.toPlainText().contains(QStringLiteral("alpha")));
    QVERIFY(restored.toPlainText().contains(QStringLiteral("beta")));
  }

  void richWhitespaceHeavyRoundTripPreservesTextAndMetadata() {
    auto roundTrip = [](QTextDocument &doc, QTextDocument &out) {
      const QString rich = RichDocument::write(&doc);
      return RichDocument::read(&out, rich);
    };
    // Repeated spaces, tabs, leading/trailing spaces and
    // whitespace-only lines in plain paragraphs.
    {
      QTextDocument doc;
      doc.setPlainText(QStringLiteral("a   b\t\tc\n  leading\ntrailing   \n"
                                      "   \n\ttab lead\n"));
      QTextDocument restored;
      QVERIFY(roundTrip(doc, restored));
      QCOMPARE(restored.toPlainText(), doc.toPlainText());
      QCOMPARE(restored.blockCount(), doc.blockCount());
      for (int i = 0; i < doc.blockCount(); ++i)
        QCOMPARE(restored.findBlockByNumber(i).text(),
                 doc.findBlockByNumber(i).text());
      // A second cycle is a fixed point as well.
      QTextDocument again;
      QVERIFY(roundTrip(restored, again));
      QCOMPARE(again.toPlainText(), doc.toPlainText());
    }
    // Soft line breaks (U+2028) inside one block, with spaces and a
    // tab around them.
    {
      QTextDocument doc;
      QTextCursor cursor(&doc);
      cursor.insertText(
          QStringLiteral("x\u2028  ind\ty  \u2028\u2028z"));
      QTextDocument restored;
      QVERIFY(roundTrip(doc, restored));
      QCOMPARE(restored.blockCount(), 1);
      QCOMPARE(restored.begin().text(), doc.begin().text());
      QCOMPARE(restored.toPlainText(), doc.toPlainText());
    }
    // Leading spaces, tabs and trailing spaces inside a code block.
    {
      QTextDocument doc;
      Markdown::read(&doc, "```cpp\n  int   x\t= 1;  \n\tTabbed  \n```\n");
      QVERIFY(!doc.begin().text().isEmpty());
      QTextDocument restored;
      QVERIFY(roundTrip(doc, restored));
      QCOMPARE(restored.toPlainText(), doc.toPlainText());
      QCOMPARE(restored.blockCount(), doc.blockCount());
      for (auto b = restored.begin(); b.isValid(); b = b.next())
        QVERIFY(Markdown::code(b));
    }
    // Metadata (heading and an inline-code run sitting on the
    // spaces) must still land on the right characters after the
    // round trip: block hashes and run offsets are computed over
    // the whitespace-heavy text.
    {
      QTextDocument doc;
      doc.setPlainText(QStringLiteral("head   ing  x\nbody  text\n"));
      QTextCursor cursor(&doc);
      cursor.setPosition(0);
      QTextBlockFormat heading;
      heading.setHeadingLevel(2);
      cursor.setBlockFormat(heading);
      cursor.setPosition(4);
      cursor.setPosition(11, QTextCursor::KeepAnchor);
      QTextCharFormat code;
      code.setFontFixedPitch(true);
      code.setFontFamilies({QStringLiteral("Courier New")});
      cursor.setCharFormat(code);
      QTextDocument restored;
      QVERIFY(roundTrip(doc, restored));
      QCOMPARE(restored.toPlainText(), doc.toPlainText());
      QCOMPARE(restored.findBlockByNumber(0).blockFormat().headingLevel(), 2);
      const int base = restored.findBlockByNumber(0).position();
      QVERIFY(charFormatAt(&restored, base + 4).fontFixedPitch());
      QVERIFY(charFormatAt(&restored, base + 10).fontFixedPitch());
      QVERIFY(!charFormatAt(&restored, base + 0).fontFixedPitch());
      QVERIFY(!charFormatAt(&restored, base + 12).fontFixedPitch());
      QVERIFY(!charFormatAt(&restored, base + 12).hasProperty(
          InlineMeta::FamilySet));
    }
    // Whitespace inside table cells.
    {
      QTextDocument doc;
      Markdown::read(&doc, "| A  B | C |\n|---|---|\n|  1\t2  | 3 |\n");
      QTextDocument restored;
      QVERIFY(roundTrip(doc, restored));
      QCOMPARE(restored.toPlainText(), doc.toPlainText());
      QCOMPARE(Markdown::tables(&restored).size(),
               Markdown::tables(&doc).size());
    }
    // The stored body carries whitespace preservation itself.
    {
      QTextDocument doc;
      doc.setPlainText(QStringLiteral("  spaced  \n"));
      QVERIFY(RichDocument::write(&doc)
                  .contains(QStringLiteral("<body style=\"white-space: "
                                           "pre-wrap;\">")));
    }
  }

  void richSkippedMetadataIsCountedAndReported() {
    // A clean round trip skips nothing.
    {
      QTextDocument doc;
      doc.setPlainText(QStringLiteral("alpha\nbeta\n"));
      QTextCursor cursor(&doc);
      cursor.setPosition(doc.findBlockByNumber(1).position());
      QTextBlockFormat format;
      format.setHeadingLevel(2);
      cursor.setBlockFormat(format);
      QTextDocument restored;
      int skipped = -1;
      QVERIFY(RichDocument::read(&restored, RichDocument::write(&doc),
                                 &skipped));
      QCOMPARE(skipped, 0);
      QCOMPARE(restored.findBlockByNumber(1).blockFormat().headingLevel(), 2);
    }
    // One unmatched entry plus six malformed runs: every skip is
    // counted, a warning names the total, and no skipped run is
    // applied anywhere.
    QJsonObject bogus;
    bogus["block"] = 0;
    bogus["text"] = QString(40, QChar('0'));
    bogus["heading"] = 5;
    QJsonObject meta;
    meta["block"] = 1;
    meta["heading"] = 2;
    meta["inline"] = QJsonArray{QJsonArray{0}, QJsonArray{0.5, 2},
                                QJsonArray{0, 9999}};
    meta["images"] = QJsonArray{QJsonArray{0},
                                QJsonArray{-1, QStringLiteral("assets/x.png"),
                                           0.0}};
    {
      QJsonArray fontRuns;
      fontRuns << QJsonArray{0, 1};
      meta["fontQueues"] = fontRuns;
    }
    QJsonArray blocks{bogus, meta};
    const QString rich = QStringLiteral("<p>alpha</p><p>beta gamma</p>"
                                        "\n<!--Guidance:") +
                         QJsonDocument(blocks)
                             .toJson(QJsonDocument::Compact)
                             .toBase64() +
                         QStringLiteral("-->");
    static QStringList captured;
    captured.clear();
    const auto previous = qInstallMessageHandler(
        [](QtMsgType, const QMessageLogContext &, const QString &message) {
          captured << message;
        });
    QTextDocument doc;
    int skipped = -1;
    const bool ok = RichDocument::read(&doc, rich, &skipped);
    qInstallMessageHandler(previous);
    QVERIFY(ok);
    QCOMPARE(skipped, 7);
    bool reported = false;
    for (const QString &message : captured)
      if (message.contains(QStringLiteral("skipped 7")))
        reported = true;
    QVERIFY(reported);
    QCOMPARE(doc.findBlockByNumber(0).blockFormat().headingLevel(), 0);
    QCOMPARE(doc.findBlockByNumber(1).blockFormat().headingLevel(), 2);
    for (auto b = doc.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        QVERIFY(!it.fragment().charFormat().fontFixedPitch());
        QVERIFY(!it.fragment().charFormat().isImageFormat());
        QVERIFY(!it.fragment().charFormat().hasProperty(FontMeta::Queue));
      }
  }

  void monoMetricsWideClassification() {
    QVERIFY(!MonoMetrics::isWideCodePoint(U'a'));
    QVERIFY(!MonoMetrics::isWideCodePoint(U'1'));
    QVERIFY(!MonoMetrics::isWideCodePoint(0x00E9)); // e-acute, narrow
    QVERIFY(MonoMetrics::isWideCodePoint(0x4E2D));  // CJK ideograph
    QVERIFY(MonoMetrics::isWideCodePoint(0x3042));  // hiragana
    QVERIFY(MonoMetrics::isWideCodePoint(0x3002));  // fullwidth full stop
    QVERIFY(MonoMetrics::isWideCodePoint(0xFF21));  // fullwidth A
    QVERIFY(!MonoMetrics::isWideCodePoint(0xFF71)); // halfwidth kana
    QVERIFY(MonoMetrics::isWideCodePoint(0x1F600)); // emoji
    QVERIFY(!MonoMetrics::isWideCodePoint(0));
    QVERIFY(!MonoMetrics::isWideCodePoint(0xD83D)); // lone surrogate half
  }

  void monoMetricsClustersKeepSurrogatesAndCombining() {
    auto fromCps = [](std::initializer_list<char32_t> cps) {
      return QString::fromUcs4(cps.begin(), int(cps.size()));
    };
    // emoji is one surrogate pair, one wide cluster.
    const auto emoji = MonoMetrics::clusters(fromCps({0x1F600}));
    QCOMPARE(emoji.size(), 1);
    QCOMPARE(emoji.at(0).length, 2);
    QVERIFY(emoji.at(0).wide);
    // combining acute stays with its ASCII base, still one cell wide.
    const auto combined = MonoMetrics::clusters(QStringLiteral("e\u0301x"));
    QCOMPARE(combined.size(), 2);
    QCOMPARE(combined.at(0).start, 0);
    QCOMPARE(combined.at(0).length, 2);
    QVERIFY(!combined.at(0).wide);
    QCOMPARE(combined.at(1).start, 2);
    // skin-tone modifier joins the base emoji.
    const auto toned = MonoMetrics::clusters(fromCps({0x1F44D, 0x1F3FD}));
    QCOMPARE(toned.size(), 1);
    QVERIFY(toned.at(0).wide);
    // a regional-indicator pair is one flag glyph.
    const auto flag = MonoMetrics::clusters(fromCps({0x1F1E6, 0x1F1F7}));
    QCOMPARE(flag.size(), 1);
    QCOMPARE(flag.at(0).length, 4);
    QVERIFY(flag.at(0).wide);
    // ZWJ sequence is one glyph.
    const auto family =
        MonoMetrics::clusters(fromCps({0x1F468, 0x200D, 0x1F469, 0x200D,
                                       0x1F467}));
    QCOMPARE(family.size(), 1);
    QVERIFY(family.at(0).wide);
    // VS16 (and bare form) heart: presentation decides the width.
    const auto bareHeart = MonoMetrics::clusters(fromCps({0x2764}));
    QCOMPARE(bareHeart.size(), 1);
    QVERIFY(!bareHeart.at(0).wide);
    const auto emojiHeart = MonoMetrics::clusters(fromCps({0x2764, 0xFE0F}));
    QCOMPARE(emojiHeart.size(), 1);
    QVERIFY(emojiHeart.at(0).wide);
    // keycap sequence is one wide glyph.
    const auto keycap =
        MonoMetrics::clusters(fromCps({U'1', 0xFE0F, 0x20E3}));
    QCOMPARE(keycap.size(), 1);
    QVERIFY(keycap.at(0).wide);
  }

  void monoMetricsSegmentsGroupByWidth() {
    const char32_t cps[] = {U'a', U'b', 0x4E2D, 0xFF21, 0x3002,
                            U'x', 0x1F600, U'y'};
    const QString text = QString::fromUcs4(cps, 8);
    const auto segs = MonoMetrics::segments(text);
    QCOMPARE(segs.size(), 5);
    QVERIFY(!segs.at(0).wide);
    QCOMPARE(segs.at(0).start, 0);
    QCOMPARE(segs.at(0).length, 2);
    QVERIFY(segs.at(1).wide);
    QCOMPARE(segs.at(1).length, 3);
    QVERIFY(!segs.at(2).wide);
    QCOMPARE(segs.at(2).length, 1);
    QVERIFY(segs.at(3).wide);
    QCOMPARE(segs.at(3).length, 2); // surrogate pair, one glyph
    QVERIFY(!segs.at(4).wide);
    // A wide segment absorbs combining marks on its last glyph.
    const char32_t marked[] = {0x4E2D, 0x0301, U'x'};
    const auto withMark =
        MonoMetrics::segments(QString::fromUcs4(marked, 3));
    QCOMPARE(withMark.size(), 2);
    QVERIFY(withMark.at(0).wide);
    QCOMPARE(withMark.at(0).length, 2);
    QVERIFY(MonoMetrics::segments(QString()).isEmpty());
    QVERIFY(MonoMetrics::clusters(QString()).isEmpty());
  }

  void monoMetricsAdjustmentArithmetic() {
    const double ppi = 96.0 / 72.0;
    // cell 10px, wide glyph 16px at 12pt: spacing closes 4px.
    const auto adj = MonoMetrics::adjustmentFromAdvances(10, 16, 12, ppi);
    QVERIFY(adj.valid);
    QVERIFY(adj.needsAdjustment);
    QVERIFY(qAbs(adj.letterSpacingPixels - 4.0) < 1e-9);
    QVERIFY(qAbs(adj.letterSpacingPoints - 3.0) < 1e-9);
    QVERIFY(qAbs(adj.adjustedFontPointSize - 15.0) < 1e-9);
    QVERIFY(qAbs(16 + adj.letterSpacingPixels - 20) < 1e-9);
    // already two cells: nothing to do.
    const auto exact = MonoMetrics::adjustmentFromAdvances(10, 20, 12, ppi);
    QVERIFY(exact.valid);
    QVERIFY(!exact.needsAdjustment);
    QVERIFY(qAbs(exact.letterSpacingPixels) < 1e-9);
    QVERIFY(qAbs(exact.adjustedFontPointSize - 12.0) < 1e-9);
    // oversize wide glyph (emoji fallback): bounded negative spacing.
    const auto over = MonoMetrics::adjustmentFromAdvances(10, 22, 12, ppi);
    QVERIFY(over.valid);
    QVERIFY(over.needsAdjustment);
    QVERIFY(qAbs(over.letterSpacingPixels + 2.0) < 1e-9);
    QVERIFY(over.adjustedFontPointSize > 10.0 &&
            over.adjustedFontPointSize < 12.0);
    // absurd advances are capped, never amplified without bound.
    const auto tiny = MonoMetrics::adjustmentFromAdvances(10, 1, 12, ppi);
    QVERIFY(tiny.valid);
    QVERIFY(qAbs(tiny.letterSpacingPixels - 16.0) < 1e-9); // 1em cap
    QVERIFY(qAbs(tiny.adjustedFontPointSize - 24.0) < 1e-9); // 2x cap
    const auto huge = MonoMetrics::adjustmentFromAdvances(10, 1000, 12, ppi);
    QVERIFY(huge.valid);
    QVERIFY(qAbs(huge.letterSpacingPixels + 16.0) < 1e-9);
    QVERIFY(qAbs(huge.adjustedFontPointSize - 6.0) < 1e-9); // 0.5x cap
    // invariant: uncapped results land wide glyphs on two cells.
    for (double wide : {12.0, 16.0, 18.5, 20.0, 22.0}) {
      const auto a = MonoMetrics::adjustmentFromAdvances(10, wide, 12, ppi);
      QVERIFY(qAbs(wide + a.letterSpacingPixels - 20.0) < 1e-9);
    }
  }

  void monoMetricsAdjustmentRejectsDegenerateInputs() {
    const double ppi = 96.0 / 72.0;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    for (const auto &a : {
             MonoMetrics::adjustmentFromAdvances(0, 16, 12, ppi),
             MonoMetrics::adjustmentFromAdvances(10, 0, 12, ppi),
             MonoMetrics::adjustmentFromAdvances(10, 16, 0, ppi),
             MonoMetrics::adjustmentFromAdvances(10, 16, 12, 0),
             MonoMetrics::adjustmentFromAdvances(-10, 16, 12, ppi),
             MonoMetrics::adjustmentFromAdvances(10, -16, 12, ppi),
             MonoMetrics::adjustmentFromAdvances(10, 16, -12, ppi),
             MonoMetrics::adjustmentFromAdvances(10, 16, 12, -ppi),
             MonoMetrics::adjustmentFromAdvances(nan, 16, 12, ppi),
             MonoMetrics::adjustmentFromAdvances(10, inf, 12, ppi),
             MonoMetrics::adjustmentFromAdvances(10, 16, nan, ppi),
         }) {
      QVERIFY(!a.valid);
      QVERIFY(!a.needsAdjustment);
      QCOMPARE(a.letterSpacingPoints, 0.0);
      QCOMPARE(a.adjustedFontPointSize, 0.0);
    }
  }

  void monoMetricsFontAdjustmentInvariants() {
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (font.families().isEmpty())
      QSKIP("no fixed-pitch system font on this machine");
    font.setFixedPitch(true);
    font.setStyleHint(QFont::Monospace);
    font.setPointSizeF(12.0);
    const double cell = MonoMetrics::asciiAdvancePx(font);
    if (!(cell > 0))
      QSKIP("fixed-pitch font has no measurable ASCII advance");
    const double ppi = MonoMetrics::pixelsPerPointForFont(font);
    if (!(ppi > 0))
      QSKIP("fixed-pitch font has no usable point size");
    const double capPx = 12.0 * ppi * MonoMetrics::kMaxLetterSpacingEm;
    const char32_t emojiCp[] = {0x1F600};
    const QStringList glyphs = {
        QStringLiteral("中"), QStringLiteral("Ａ"), QStringLiteral("，"),
        QString::fromUcs4(emojiCp, 1)};
    for (const QString &glyph : glyphs) {
      const double wide = MonoMetrics::advancePx(font, glyph);
      QVERIFY(wide > 0);
      const auto adj = MonoMetrics::adjustmentForFont(font, glyph);
      QVERIFY(adj.valid);
      QVERIFY(adj.adjustedFontPointSize >= 12.0 * MonoMetrics::kMinFontScale &&
              adj.adjustedFontPointSize <=
                  12.0 * MonoMetrics::kMaxFontScale);
      QVERIFY(qAbs(adj.letterSpacingPixels) <= capPx + 1e-9);
      QVERIFY(qAbs(adj.letterSpacingPoints * ppi -
                   adj.letterSpacingPixels) < 1e-9);
      const double raw = 2.0 * cell - wide;
      if (qAbs(raw) <= capPx)
        QVERIFY2(qAbs(wide + adj.letterSpacingPixels - 2.0 * cell) < 1e-9,
                 qPrintable(glyph));
      else
        QCOMPARE(adj.letterSpacingPixels, raw > 0 ? capPx : -capPx);
    }
    QVERIFY(!MonoMetrics::adjustmentForFont(font, QString()).valid);
    QVERIFY(!MonoMetrics::adjustmentForCodePoint(font, 0).valid);
    QVERIFY(!MonoMetrics::adjustmentForCodePoint(font, 0xD800).valid);
    const auto byCp = MonoMetrics::adjustmentForCodePoint(font, 0x4E2D);
    const auto byText = MonoMetrics::adjustmentForFont(font, QStringLiteral("中"));
    QVERIFY(byCp.valid);
    QCOMPARE(byCp.letterSpacingPixels, byText.letterSpacingPixels);
  }

  void monoCodeBlockSpacingLayoutAndScope() {
    const char32_t emojiCp[] = {0x1F600};
    const QString emoji = QString::fromUcs4(emojiCp, 1);
    WritingPage page;
    page.resize(900, 400);
    page.show();
    QCoreApplication::processEvents();
    auto *doc = page.document();
    QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (fixed.families().isEmpty())
      QSKIP("no fixed-pitch system font on this machine");
    fixed.setFixedPitch(true);
    fixed.setStyleHint(QFont::Monospace);
    fixed.setPointSizeF(12.0);
    doc->setDefaultFont(fixed);
    if (!(MonoMetrics::asciiAdvancePx(fixed) > 0) ||
        !(MonoMetrics::pixelsPerPointForFont(fixed) > 0))
      QSKIP("fixed-pitch font cannot be measured on this machine");

    const QString code0 =
        QStringLiteral("MM") + QStringLiteral("中") +
        QStringLiteral("Ａ") + emoji + QStringLiteral("，") +
        QStringLiteral("MM");
    doc->setPlainText(code0 + QStringLiteral("\n中\nx") +
                      QStringLiteral("中") + QStringLiteral("y") +
                      QStringLiteral("中") + QStringLiteral("z"));
    QTextCursor all(doc);
    all.setPosition(doc->findBlockByNumber(0).position());
    all.setPosition(doc->findBlockByNumber(0).position() + code0.length(),
                    QTextCursor::KeepAnchor);
    {
      QTextCharFormat codeFormat;
      codeFormat.setFontFamilies(fixed.families());
      codeFormat.setFontFixedPitch(true);
      all.setCharFormat(codeFormat);
      QTextCursor block(doc->findBlockByNumber(0));
      auto bf = block.blockFormat();
      bf.setProperty(QTextFormat::BlockCodeLanguage, QStringLiteral("cpp"));
      bf.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`"));
      block.setBlockFormat(bf);
    }
    {
      // inline code over "y中" in the third block only.
      const int base = doc->findBlockByNumber(2).position();
      QTextCursor inlinePart(doc);
      inlinePart.setPosition(base + 2);
      inlinePart.setPosition(base + 4, QTextCursor::KeepAnchor);
      QTextCharFormat codeFormat;
      codeFormat.setFontFamilies(fixed.families());
      codeFormat.setFontFixedPitch(true);
      inlinePart.setCharFormat(codeFormat);
    }
    doc->clearUndoRedoStacks();
    doc->setModified(false);
    page.applyMonoSpacing();

    const int b0 = doc->findBlockByNumber(0).position();
    const auto format0 = charFormatAt(doc, b0);
    const QFont expectedFont = MonoMetrics::codeFontFor(format0, doc->defaultFont());
    const double cell = MonoMetrics::asciiAdvancePx(expectedFont);
    QVERIFY(cell > 0);
    // ASCII cells carry no derived spacing.
    QVERIFY(!format0.hasProperty(MonoMeta::CjkSpacing));
    QVERIFY(!charFormatAt(doc, b0 + 1).hasProperty(MonoMeta::CjkSpacing));
    // Every wide glyph carries exactly the MonoMetrics spacing.
    const struct {
      int offset;
      QString glyph;
    } wideGlyphs[] = {{2, QStringLiteral("中")},
                      {3, QStringLiteral("Ａ")},
                      {4, emoji},
                      {6, QStringLiteral("，")}};
    for (const auto &wide : wideGlyphs) {
      const auto f = charFormatAt(doc, b0 + wide.offset);
      QVERIFY2(f.hasProperty(MonoMeta::CjkSpacing), qPrintable(wide.glyph));
      QCOMPARE(f.fontLetterSpacingType(), QFont::AbsoluteSpacing);
      const auto adj =
          MonoMetrics::adjustmentForFont(expectedFont, wide.glyph);
      QVERIFY(adj.valid);
      QVERIFY(qAbs(f.fontLetterSpacing() - adj.letterSpacingPoints) < 1e-6);
    }
    // Layout: each wide glyph spans two ASCII cells.
    auto cursorX = [&page, doc](int position) {
      QTextCursor cursor(doc);
      cursor.setPosition(position);
      return page.cursorRect(cursor).x();
    };
    QCoreApplication::processEvents();
    const int widths[] = {cursorX(b0 + 3) - cursorX(b0 + 2),
                          cursorX(b0 + 4) - cursorX(b0 + 3),
                          cursorX(b0 + 6) - cursorX(b0 + 4),
                          cursorX(b0 + 7) - cursorX(b0 + 6)};
    for (int width : widths)
      QVERIFY2(qAbs(width - 2.0 * cell) <= 2.5,
               QStringLiteral("wide width %1 vs two cells %2")
                   .arg(width)
                   .arg(2.0 * cell)
                   .toLatin1());
    // Plain (non-code) text is untouched.
    const int b1 = doc->findBlockByNumber(1).position();
    QVERIFY(!charFormatAt(doc, b1).hasProperty(MonoMeta::CjkSpacing));
    // Inline code: only the inline segment is adjusted.
    const int b2 = doc->findBlockByNumber(2).position();
    QVERIFY(!charFormatAt(doc, b2 + 1).hasProperty(MonoMeta::CjkSpacing));
    QVERIFY(!charFormatAt(doc, b2 + 2).hasProperty(MonoMeta::CjkSpacing));
    QVERIFY(charFormatAt(doc, b2 + 3).hasProperty(MonoMeta::CjkSpacing));
    QVERIFY(!charFormatAt(doc, b2 + 4).hasProperty(MonoMeta::CjkSpacing));

    // A font-size change (the zoom path setDefaultFont + apply)
    // restabilises every wide glyph at the new size.
    QFont bigger = fixed;
    bigger.setPointSizeF(18.0);
    doc->setDefaultFont(bigger);
    page.applyMonoSpacing();
    const QFont expected18 =
        MonoMetrics::codeFontFor(charFormatAt(doc, b0), doc->defaultFont());
    const double cell18 = MonoMetrics::asciiAdvancePx(expected18);
    const auto adj18 =
        MonoMetrics::adjustmentForFont(expected18, QStringLiteral("中"));
    QVERIFY(adj18.valid);
    QVERIFY(qAbs(charFormatAt(doc, b0 + 2).fontLetterSpacing() -
                 adj18.letterSpacingPoints) < 1e-6);
    QCoreApplication::processEvents();
    QVERIFY(qAbs((cursorX(b0 + 3) - cursorX(b0 + 2)) - 2.0 * cell18) <= 3.5);
    QVERIFY(!doc->isModified());
  }

  void monoApplyPreservesUndoRedoModifiedAndSelection() {
    WritingPage page;
    page.resize(700, 300);
    page.show();
    QCoreApplication::processEvents();
    auto *doc = page.document();
    QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (fixed.families().isEmpty())
      QSKIP("no fixed-pitch system font on this machine");
    fixed.setFixedPitch(true);
    fixed.setPointSizeF(12.0);
    doc->setDefaultFont(fixed);
    if (!(MonoMetrics::asciiAdvancePx(fixed) > 0))
      QSKIP("fixed-pitch font cannot be measured on this machine");
    doc->setPlainText(QStringLiteral("中a"));
    {
      QTextCursor all(doc);
      all.select(QTextCursor::Document);
      QTextCharFormat codeFormat;
      codeFormat.setFontFamilies(fixed.families());
      codeFormat.setFontFixedPitch(true);
      all.setCharFormat(codeFormat);
      QTextCursor block(doc->begin());
      auto bf = block.blockFormat();
      bf.setProperty(QTextFormat::BlockCodeLanguage, QString());
      bf.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`"));
      block.setBlockFormat(bf);
    }
    {
      QTextCursor selection(doc);
      selection.setPosition(0);
      selection.setPosition(2, QTextCursor::KeepAnchor);
      page.setTextCursor(selection);
    }
    doc->clearUndoRedoStacks();
    doc->setModified(false);
    page.applyMonoSpacing();
    QCOMPARE(doc->toPlainText(), QStringLiteral("中a"));
    QCOMPARE(page.textCursor().position(), 2);
    QCOMPARE(page.textCursor().anchor(), 0);
    QVERIFY(!doc->isModified());
    QCOMPARE(doc->availableUndoSteps(), 0);
    const auto first = charFormatAt(doc, 0);
    QVERIFY(first.hasProperty(MonoMeta::CjkSpacing));
    // Idempotent: a second pass changes nothing at all.
    page.applyMonoSpacing();
    QCOMPARE(charFormatAt(doc, 0).fontLetterSpacing(),
             first.fontLetterSpacing());
    QVERIFY(!doc->isModified());
    QCOMPARE(doc->availableUndoSteps(), 0);
    QCOMPARE(page.textCursor().position(), 2);
    QCOMPARE(page.textCursor().anchor(), 0);

    // Typing a wide glyph into the code block spaces it through the
    // contentsChanged hook, as a single undo step (typing), without
    // an extra step for the derived spacing.
    {
      QTextCursor cursor(doc);
      cursor.setPosition(2);
      page.setTextCursor(cursor);
      cursor.insertText(QStringLiteral("中"));
      page.setTextCursor(cursor);
    }
    QCoreApplication::processEvents();
    QCOMPARE(doc->toPlainText(), QStringLiteral("中a中"));
    QCOMPARE(doc->availableUndoSteps(), 1);
    QVERIFY(doc->isModified());
    QVERIFY(charFormatAt(doc, 2).hasProperty(MonoMeta::CjkSpacing));

    doc->undo();
    QCOMPARE(doc->toPlainText(), QStringLiteral("中a"));
    QVERIFY(doc->isRedoAvailable());
    // A zoom-style recompute while a redo tail exists must neither
    // consume nor truncate it.
    page.applyMonoSpacing();
    QVERIFY(doc->isRedoAvailable());
    doc->redo();
    QCoreApplication::processEvents();
    QCOMPARE(doc->toPlainText(), QStringLiteral("中a中"));
    QVERIFY(charFormatAt(doc, 2).hasProperty(MonoMeta::CjkSpacing));
  }

  void monoNoCjkNoChange() {
    WritingPage page;
    auto *doc = page.document();
    QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (fixed.families().isEmpty())
      QSKIP("no fixed-pitch system font on this machine");
    fixed.setFixedPitch(true);
    fixed.setPointSizeF(12.0);
    doc->setDefaultFont(fixed);
    doc->setPlainText(QStringLiteral("abc 123"));
    QTextCursor all(doc);
    all.select(QTextCursor::Document);
    QTextCharFormat codeFormat;
    codeFormat.setFontFamilies(fixed.families());
    codeFormat.setFontFixedPitch(true);
    all.setCharFormat(codeFormat);
    QTextCursor block(doc->begin());
    auto bf = block.blockFormat();
    bf.setProperty(QTextFormat::BlockCodeLanguage, QString());
    bf.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`"));
    block.setBlockFormat(bf);
    doc->clearUndoRedoStacks();
    doc->setModified(false);
    page.applyMonoSpacing();
    for (auto b = doc->begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it)
        QVERIFY(!it.fragment().charFormat().hasProperty(
            MonoMeta::CjkSpacing));
    QVERIFY(!doc->isModified());
    QCOMPARE(doc->availableUndoSteps(), 0);
  }

  void monoEditorLoadZoomRestabilises() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));

    Editor editor;
    // Same rule as the table tests: showing may already emit
    // textChanged, so the edited callback must be in place first.
    QStringList edited;
    editor.edited = [&edited](const QString &body, const QString &) {
      edited << body;
    };
    editor.resize(900, 600);
    editor.show();
    QCoreApplication::processEvents();
    const QString body =
        QStringLiteral("普通中\n\n```\nMM中MM\n```\n\n行内 `x中y` 尾\n");
    editor.load(body, QString());
    auto *doc = richDocumentOf(editor);
    QVERIFY(doc);
    // code block 中 is spaced, plain 中 is not.
    int codePos = -1;
    int plainPos = -1;
    int inlinePos = -1;
    for (auto b = doc->begin(); b.isValid(); b = b.next()) {
      if (Markdown::code(b)) {
        const int at = b.text().indexOf(QStringLiteral("中"));
        if (at >= 0)
          codePos = b.position() + at;
      } else if (b.text().startsWith(QStringLiteral("普通"))) {
        plainPos = b.position() + 2;
      } else if (b.text().contains(QStringLiteral("x中y"))) {
        inlinePos = b.position() + b.text().indexOf(QStringLiteral("中"));
      }
    }
    QVERIFY(codePos >= 0);
    QVERIFY(plainPos >= 0);
    QVERIFY2(charFormatAt(doc, codePos).hasProperty(MonoMeta::CjkSpacing),
             "loaded code block was not mono-spaced");
    QVERIFY(!charFormatAt(doc, plainPos).hasProperty(MonoMeta::CjkSpacing));
    QVERIFY2(inlinePos >= 0 &&
                 charFormatAt(doc, inlinePos).hasProperty(
                     MonoMeta::CjkSpacing),
             "loaded inline code was not mono-spaced");
    const double spacingAtLoad =
        charFormatAt(doc, codePos).fontLetterSpacing();

    // One real edit, so undo/modified have something to preserve.
    {
      QTextCursor cursor(doc);
      cursor.setPosition(doc->characterCount() - 1);
      cursor.insertText(QStringLiteral("字"));
      editor.setActiveCursor(cursor);
    }
    const int stepsBeforeZoom = doc->availableUndoSteps();
    QVERIFY(stepsBeforeZoom > 0);
    QVERIFY(doc->isModified());
    edited.clear();

    auto triggerAction = [&editor](const QString &text) {
      for (auto *action : editor.findChildren<QAction *>())
        if (action->text() == text) {
          action->trigger();
          return true;
        }
      for (auto *bar : editor.toolbars() + editor.contextToolbars())
        for (auto *action : bar->actions())
          if (action->text() == text) {
            action->trigger();
            return true;
          }
      return false;
    };
    const double docPointAtLoad = doc->defaultFont().pointSizeF();
    QVERIFY(triggerAction(QStringLiteral("放大")));
    QCoreApplication::processEvents();
    const double spacingZoomed =
        charFormatAt(doc, codePos).fontLetterSpacing();
    // Zoom really happened at the document level...
    QVERIFY(doc->defaultFont().pointSizeF() != docPointAtLoad);
    // ...and the Markdown-loaded code fragment keeps its explicit
    // point size, so its spacing must still match that effective
    // font exactly (stability, not necessarily growth).
    const auto zoomedAdj = MonoMetrics::adjustmentForFont(
        MonoMetrics::codeFontFor(charFormatAt(doc, codePos),
                                   doc->defaultFont()), QStringLiteral("中"));
    QVERIFY(zoomedAdj.valid);
    QVERIFY(qAbs(spacingZoomed - zoomedAdj.letterSpacingPoints) < 1e-6);
    // Zoom preserves the user's undo step and dirty state, and does
    // not report an edit of its own.
    QCOMPARE(doc->availableUndoSteps(), stepsBeforeZoom);
    QVERIFY(doc->isModified());
    QVERIFY(edited.isEmpty());

    QVERIFY(triggerAction(QStringLiteral("恢复默认大小")));
    QCoreApplication::processEvents();
    QVERIFY(qFuzzyCompare(charFormatAt(doc, codePos).fontLetterSpacing(),
                          spacingAtLoad));
    QCOMPARE(doc->availableUndoSteps(), stepsBeforeZoom);

    // A toolbar-created code block inherits the document size, so
    // Editor zoom must visibly rescale its spacing (this proves the
    // zoom -> applyMonoSpacing wiring, not just stability).
    {
      QTextCursor selection(doc);
      selection.setPosition(0);
      selection.setPosition(3, QTextCursor::KeepAnchor);
      editor.setActiveCursor(selection);
    }
    QVERIFY(triggerAction(QStringLiteral("代码块")));
    QCoreApplication::processEvents();
    QVERIFY(charFormatAt(doc, 2).hasProperty(MonoMeta::CjkSpacing));
    const double toolbarSpacing =
        charFormatAt(doc, 2).fontLetterSpacing();
    const auto toolbarAdj = MonoMetrics::adjustmentForFont(
        MonoMetrics::codeFontFor(charFormatAt(doc, 2), doc->defaultFont()), QStringLiteral("中"));
    QVERIFY(toolbarAdj.valid);
    QVERIFY(qAbs(toolbarSpacing - toolbarAdj.letterSpacingPoints) < 1e-6);
    const int stepsAfterCodeBlock = doc->availableUndoSteps();
    QVERIFY(triggerAction(QStringLiteral("放大")));
    QCoreApplication::processEvents();
    QVERIFY(!qFuzzyCompare(charFormatAt(doc, 2).fontLetterSpacing(),
                           toolbarSpacing));
    const auto toolbarZoomAdj = MonoMetrics::adjustmentForFont(
        MonoMetrics::codeFontFor(charFormatAt(doc, 2), doc->defaultFont()), QStringLiteral("中"));
    QVERIFY(toolbarZoomAdj.valid);
    QVERIFY(qAbs(charFormatAt(doc, 2).fontLetterSpacing() -
                 toolbarZoomAdj.letterSpacingPoints) < 1e-6);
    QCOMPARE(doc->availableUndoSteps(), stepsAfterCodeBlock);
    QVERIFY(triggerAction(QStringLiteral("恢复默认大小")));
    QCoreApplication::processEvents();
    QVERIFY(qFuzzyCompare(charFormatAt(doc, 2).fontLetterSpacing(),
                          toolbarSpacing));

    // Toggling inline code on a plain wide glyph adds the derived
    // spacing; toggling it off clears it again.
    {
      int plainWide = -1;
      for (auto b = doc->begin(); b.isValid(); b = b.next())
        if (b.text().contains(QStringLiteral("x中y")))
          plainWide = b.position() + b.text().indexOf(QStringLiteral("中"));
      QVERIFY(plainWide > 0);
      // (this 中 sits in the `x中y` span loaded as inline code, so
      // first turn that span off by exiting inline code on it)
      QTextCursor selection(doc);
      selection.setPosition(plainWide);
      selection.setPosition(plainWide + 1, QTextCursor::KeepAnchor);
      editor.setActiveCursor(selection);
      QVERIFY(triggerAction(QStringLiteral("退出行内代码")));
      QCoreApplication::processEvents();
      QVERIFY(!charFormatAt(doc, plainWide).hasProperty(
          MonoMeta::CjkSpacing));
      selection.setPosition(plainWide);
      selection.setPosition(plainWide + 1, QTextCursor::KeepAnchor);
      editor.setActiveCursor(selection);
      QVERIFY(triggerAction(QStringLiteral("行内代码")));
      QCoreApplication::processEvents();
      QVERIFY(charFormatAt(doc, plainWide).hasProperty(
          MonoMeta::CjkSpacing));
    }

    // Source -> rich round trip recomputes the same spacing.
    editor.setSourceMode(true);
    QVERIFY(editor.isSourceMode());
    editor.setSourceMode(false);
    QVERIFY(!editor.isSourceMode());
    doc = richDocumentOf(editor);
    int codePosAgain = -1;
    for (auto b = doc->begin(); b.isValid(); b = b.next())
      if (Markdown::code(b) && b.text().contains(QStringLiteral("MM中MM")))
        codePosAgain = b.position() + b.text().indexOf(QStringLiteral("中"));
    QVERIFY(codePosAgain >= 0);
    QVERIFY(charFormatAt(doc, codePosAgain).hasProperty(
        MonoMeta::CjkSpacing));
    QVERIFY(qFuzzyCompare(
        charFormatAt(doc, codePosAgain).fontLetterSpacing(), spacingAtLoad));
  }

  void monoExportsStripDerivedSpacingAndRoundTripStable() {
    const char32_t emojiCp[] = {0x1F600};
    const QString emoji = QString::fromUcs4(emojiCp, 1);
    const QString codeLine = QStringLiteral("MM") +
                             QStringLiteral("中") + emoji +
                             QStringLiteral("MM");
    const QString markdownText =
        QStringLiteral("普通中\n\n```cpp\n") + codeLine +
        QStringLiteral("\n```\n\n行内 `x") + QStringLiteral("中") +
        QStringLiteral("y` 尾\n");
    WritingPage page;
    page.resize(900, 400);
    page.show();
    QCoreApplication::processEvents();
    auto *doc = page.document();
    QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (fixed.families().isEmpty())
      QSKIP("no fixed-pitch system font on this machine");
    fixed.setFixedPitch(true);
    fixed.setPointSizeF(12.0);
    doc->setDefaultFont(fixed);
    if (!(MonoMetrics::asciiAdvancePx(fixed) > 0))
      QSKIP("fixed-pitch font cannot be measured on this machine");
    Markdown::read(doc, markdownText);
    std::unique_ptr<QTextDocument> twin(doc->clone());
    page.applyMonoSpacing();
    QVERIFY(Markdown::hasMonoSpacing(doc));
    QVERIFY(!Markdown::hasMonoSpacing(twin.get()));

    auto codeWideWidth = [&page, doc](const QString &glyph) {
      for (auto b = doc->begin(); b.isValid(); b = b.next()) {
        if (!Markdown::code(b))
          continue;
        const int at = b.text().indexOf(glyph);
        if (at < 0)
          continue;
        QTextCursor from(doc), to(doc);
        from.setPosition(b.position() + at);
        to.setPosition(b.position() + at + glyph.length());
        return page.cursorRect(to).x() - page.cursorRect(from).x();
      }
      return -1;
    };
    QCoreApplication::processEvents();
    const int zhongWidth = codeWideWidth(QStringLiteral("中"));
    const int emojiWidth = codeWideWidth(emoji);
    QVERIFY(zhongWidth > 0 && emojiWidth > 0);

    // Exports from the spaced document are identical to exports
    // from its never-spaced twin: no derived state leaks.
    const QString markdownExport = Markdown::write(doc);
    QCOMPARE(markdownExport, Markdown::write(twin.get()));
    QString richExport = RichDocument::write(doc);
    const QString richTwin = RichDocument::write(twin.get());
    auto firstDifference = [](const QString &a, const QString &b) {
      const int n = qMin(a.size(), b.size());
      int at = 0;
      while (at < n && a.at(at) == b.at(at))
        ++at;
      return QStringLiteral("at %1: %2 !~= %3")
          .arg(at)
          .arg(a.mid(qMax(0, at - 20), 60))
          .arg(b.mid(qMax(0, at - 20), 60));
    };
    QVERIFY2(richExport == richTwin,
             qPrintable(firstDifference(richExport, richTwin)));
    QVERIFY(!richExport.contains(QStringLiteral("letter-spacing"),
                                  Qt::CaseInsensitive));

    // Repeated rich and Markdown round trips: loading drops the
    // derived spacing, applying recomputes it, and both the layout
    // width and the exported bytes are stable.
    for (int i = 0; i < 3; ++i) {
      QVERIFY(RichDocument::read(doc, richExport));
      for (auto b = doc->begin(); b.isValid(); b = b.next())
        if (Markdown::code(b))
          for (auto it = b.begin(); !it.atEnd(); ++it)
            QVERIFY(!it.fragment().charFormat().hasProperty(
                MonoMeta::CjkSpacing));
      page.applyMonoSpacing();
      QCoreApplication::processEvents();
      QCOMPARE(codeWideWidth(QStringLiteral("中")), zhongWidth);
      QCOMPARE(codeWideWidth(emoji), emojiWidth);
      const QString richAgain = RichDocument::write(doc);
      // Qt's HTML writer normalises its own output on the first
      // reload (e.g. table attributes); from then on the round
      // trip is a byte fixed point, and the widths above stay put.
      if (i == 0)
        richExport = richAgain;
      else
        QVERIFY2(richAgain == richExport,
                 qPrintable(firstDifference(richAgain, richExport)));

      Markdown::read(doc, markdownExport);
      page.applyMonoSpacing();
      QCoreApplication::processEvents();
      QCOMPARE(codeWideWidth(QStringLiteral("中")), zhongWidth);
      QCOMPARE(codeWideWidth(emoji), emojiWidth);
      QCOMPARE(Markdown::write(doc), markdownExport);
    }
  }

  void monoClipboardRichStripsDerivedSpacing() {
    WritingPage page;
    auto *doc = page.document();
    QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (fixed.families().isEmpty())
      QSKIP("no fixed-pitch system font on this machine");
    fixed.setFixedPitch(true);
    fixed.setPointSizeF(12.0);
    doc->setDefaultFont(fixed);
    if (!(MonoMetrics::asciiAdvancePx(fixed) > 0))
      QSKIP("fixed-pitch font cannot be measured on this machine");
    doc->setPlainText(QStringLiteral("中a中"));
    {
      QTextCursor all(doc);
      all.select(QTextCursor::Document);
      QTextCharFormat codeFormat;
      codeFormat.setFontFamilies(fixed.families());
      codeFormat.setFontFixedPitch(true);
      all.setCharFormat(codeFormat);
      QTextCursor block(doc->begin());
      auto bf = block.blockFormat();
      bf.setProperty(QTextFormat::BlockCodeLanguage, QString());
      bf.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`"));
      block.setBlockFormat(bf);
    }
    page.applyMonoSpacing();
    QVERIFY(charFormatAt(doc, 0).hasProperty(MonoMeta::CjkSpacing));
    {
      QTextCursor all(doc);
      all.select(QTextCursor::Document);
      page.setTextCursor(all);
    }
    page.copyRich();
    QCoreApplication::processEvents();
    const auto *mime = QApplication::clipboard()->mimeData();
    if (!mime ||
        !mime->hasFormat(QStringLiteral("application/x-guidance-rich")))
      QSKIP("native clipboard unavailable in this environment");
    QVERIFY(!mime->html().contains(QStringLiteral("letter-spacing"),
                                   Qt::CaseInsensitive));
    QTextDocument restored;
    QVERIFY(RichDocument::read(
        &restored,
        QString::fromUtf8(mime->data(
            QStringLiteral("application/x-guidance-rich")))));
    QVERIFY(restored.toPlainText().contains(QStringLiteral("中a中")));
    for (auto b = restored.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it)
        QVERIFY(!it.fragment().charFormat().hasProperty(
            MonoMeta::CjkSpacing));
  }

  void monoMaliciousDerivedAttributesAreBounded() {
    QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (fixed.families().isEmpty())
      QSKIP("no fixed-pitch system font on this machine");
    fixed.setFixedPitch(true);
    fixed.setPointSizeF(12.0);
    // Absurd point sizes are unmeasurable, never amplified.
    QFont absurd = fixed;
    absurd.setPointSizeF(100000.0);
    QVERIFY(!MonoMetrics::adjustmentForFont(absurd, QStringLiteral("中"))
                 .valid);

    WritingPage page;
    auto *doc = page.document();
    doc->setDefaultFont(fixed);
    if (!(MonoMetrics::asciiAdvancePx(fixed) > 0))
      QSKIP("fixed-pitch font cannot be measured on this machine");
    doc->setPlainText(QStringLiteral("中a"));
    {
      QTextCursor all(doc);
      all.select(QTextCursor::Document);
      QTextCharFormat codeFormat;
      codeFormat.setFontFamilies(fixed.families());
      codeFormat.setFontFixedPitch(true);
      codeFormat.setFontPointSize(100000.0);
      all.setCharFormat(codeFormat);
      QTextCursor block(doc->begin());
      auto bf = block.blockFormat();
      bf.setProperty(QTextFormat::BlockCodeLanguage, QString());
      bf.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`"));
      block.setBlockFormat(bf);
    }
    page.applyMonoSpacing();
    QVERIFY(!charFormatAt(doc, 0).hasProperty(MonoMeta::CjkSpacing));

    // Invented mono metadata keys are ignored by the strict rich
    // reader, and an absurd stored inline point size stays inert.
    QJsonArray inlineRuns;
    {
      QJsonArray run;
      run << 0 << 1 << true << QStringLiteral("Courier New") << 1e20;
      inlineRuns << run;
    }
    QJsonObject meta;
    meta["block"] = 0;
    meta["monoSpacing"] = QJsonArray{0, 999999};
    meta["mono"] = QJsonArray{1e20};
    meta["inline"] = inlineRuns;
    QJsonArray blocks{meta};
    const QString rich = QStringLiteral("<p>") + QStringLiteral("中") +
                         QStringLiteral("x</p>\n<!--Guidance:") +
                         QJsonDocument(blocks)
                             .toJson(QJsonDocument::Compact)
                             .toBase64() +
                         QStringLiteral("-->");
    QTextDocument plain;
    QVERIFY(RichDocument::read(&plain, rich));
    QCOMPARE(plain.toPlainText(), QStringLiteral("中x"));
    for (auto b = plain.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        QVERIFY(!it.fragment().charFormat().hasProperty(
            MonoMeta::CjkSpacing));
        QVERIFY(!it.fragment().charFormat().hasProperty(
            QTextFormat::FontLetterSpacing));
      }

    // A huge letter-spacing coming from HTML on a code glyph is
    // replaced by the bounded derived spacing when the editor
    // recomputes it (it carries no derived marker of ours).
    const QString hostile =
        QStringLiteral("<p><span style=\"letter-spacing:9999pt\">") +
        QStringLiteral("中") + QStringLiteral("</span></p>\n<!--Guidance:") +
        QJsonDocument(QJsonArray{}).toJson(QJsonDocument::Compact).toBase64() +
        QStringLiteral("-->");
    doc->setDefaultFont(fixed);
    QVERIFY(RichDocument::read(doc, hostile));
    {
      QTextCursor block(doc->begin());
      auto bf = block.blockFormat();
      bf.setProperty(QTextFormat::BlockCodeLanguage, QString());
      bf.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`"));
      block.setBlockFormat(bf);
      QTextCursor all(doc);
      all.setPosition(block.position());
      all.setPosition(block.position() + 1, QTextCursor::KeepAnchor);
      QTextCharFormat codeFormat;
      codeFormat.setFontFamilies(fixed.families());
      codeFormat.setFontFixedPitch(true);
      all.mergeCharFormat(codeFormat);
    }
    page.applyMonoSpacing();
    const auto applied = charFormatAt(doc, doc->begin().position());
    QVERIFY(applied.hasProperty(MonoMeta::CjkSpacing));
    QVERIFY(qAbs(applied.fontLetterSpacing()) <= 12.0);
  }

  void monoSourceModeSyncSpacingAndUndoRedo() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));

    Editor editor;
    QStringList edited;
    editor.edited = [&edited](const QString &body, const QString &) {
      edited << body;
    };
    editor.resize(900, 600);
    editor.show();
    QCoreApplication::processEvents();
    QString body = QStringLiteral("普通中\n\n```\nMM中MM\n```\n\n行内 `x") +
                   QStringLiteral("中") +
                   QStringLiteral("y` 尾\n\n```\n");
    for (int i = 0; i < 120; ++i)
      body += QStringLiteral("中\n");
    body += QStringLiteral("```\n");
    editor.load(body, QString());
    editor.setSourceMode(true);
    QVERIFY(editor.isSourceMode());
    QCoreApplication::processEvents();
    auto *sourceEdit = editor.findChild<QMarkdownTextEdit *>();
    QVERIFY(sourceEdit && sourceEdit->highlighter());
    sourceEdit->highlighter()->rehighlight();
    QCoreApplication::processEvents();
    auto *srcDoc = sourceDocumentOf(editor);
    QVERIFY(srcDoc);

    // Widget font, document default and rich default size agree.
    const double richPoint =
        richDocumentOf(editor)->defaultFont().pointSizeF();
    QVERIFY(richPoint > 0);
    QVERIFY(qFuzzyCompare(sourceEdit->font().pointSizeF(), richPoint));
    QVERIFY(qFuzzyCompare(srcDoc->defaultFont().pointSizeF(), richPoint));
    QVERIFY(sourceEdit->font().families().value(0) ==
            QFontDatabase::systemFont(QFontDatabase::FixedFont).family());

    auto forceSourceLayout = [&](int pos) {
      // The syntax highlighter formats a block when it is laid out;
      // cursorRect (and an explicit block layout for off-screen
      // lines) forces that like a paint would.
      QTextCursor cursor(srcDoc);
      cursor.setPosition(pos);
      sourceEdit->setTextCursor(cursor);
      sourceEdit->centerCursor();
      sourceEdit->cursorRect(cursor);
      const auto block = srcDoc->findBlock(pos);
      if (block.isValid() && block.layout())
        (void)block.layout()->boundingRect();
    };
    // Syntax-highlighter formats live in the block layout's
    // additional formats, not in document fragments.
    auto sourceFormatAt = [&](int pos) {
      forceSourceLayout(pos);
      const auto block = srcDoc->findBlock(pos);
      if (block.isValid() && block.layout()) {
        for (const auto &extra : block.layout()->formats()) {
          if (pos >= block.position() + extra.start &&
              pos < block.position() + extra.start + extra.length)
            return extra.format;
        }
      }
      return QTextCharFormat();
    };
    auto sourceSpacingMatches = [&](int pos, const QString &glyph) {
      const auto f = sourceFormatAt(pos);
      if (!f.hasProperty(MonoMeta::CjkSpacing))
        return false;
      const auto adj = MonoMetrics::adjustmentForFont(
          MonoMetrics::codeFontFor(f, srcDoc->defaultFont()), glyph);
      return adj.valid &&
             qAbs(f.fontLetterSpacing() - adj.letterSpacingPoints) < 1e-6;
    };
    int codeLinePos = -1;
    int plainPos = -1;
    int inlinePos = -1;
    int longLinePos = -1;
    int longLinesSeen = 0;
    for (auto b = srcDoc->begin(); b.isValid(); b = b.next()) {
      if (b.text() == QStringLiteral("MM中MM"))
        codeLinePos = b.position() + 2;
      else if (b.text().startsWith(QStringLiteral("普通")))
        plainPos = b.position() + 2;
      else if (b.text().contains(QStringLiteral("`x")))
        inlinePos = b.position() + b.text().indexOf(QStringLiteral("中"));
      else if (b.text() == QStringLiteral("中")) {
        ++longLinesSeen;
        if (longLinesSeen == 60)
          longLinePos = b.position();
      }
    }
    QVERIFY(codeLinePos > 0 && plainPos > 0 && inlinePos > 0 &&
            longLinePos > 0);
    QVERIFY(sourceSpacingMatches(codeLinePos, QStringLiteral("中")));
    QVERIFY(!sourceFormatAt(plainPos).hasProperty(MonoMeta::CjkSpacing));
    QVERIFY(sourceSpacingMatches(inlinePos, QStringLiteral("中")));
    QVERIFY(sourceSpacingMatches(longLinePos, QStringLiteral("中")));

    // Zoom in source mode resyncs font size and spacing together.
    bool zoomed = false;
    for (auto *action : editor.findChildren<QAction *>())
      if (action->text() == QStringLiteral("放大")) {
        action->trigger();
        zoomed = true;
        break;
      }
    QVERIFY(zoomed);
    QCoreApplication::processEvents();
    sourceEdit->highlighter()->rehighlight();
    QCoreApplication::processEvents();
    QVERIFY(qFuzzyCompare(sourceEdit->font().pointSizeF(),
                          richDocumentOf(editor)->defaultFont().pointSizeF()));
    QVERIFY(sourceSpacingMatches(codeLinePos, QStringLiteral("中")));

    // Typing a wide glyph in source code: one undo step, spacing
    // reapplied by the highlighter (also after a forced rehighlight).
    const int stepsBefore = srcDoc->availableUndoSteps();
    int codeLineEnd = -1;
    for (auto b = srcDoc->begin(); b.isValid(); b = b.next())
      if (b.text() == QStringLiteral("MM中MM"))
        codeLineEnd = b.position() + b.length() - 1;
    QVERIFY(codeLineEnd > 0);
    {
      QTextCursor cursor(srcDoc);
      cursor.setPosition(codeLineEnd);
      cursor.insertText(QStringLiteral("中"));
    }
    QCOMPARE(srcDoc->availableUndoSteps(), stepsBefore + 1);
    QCoreApplication::processEvents();
    sourceEdit->highlighter()->rehighlight();
    QCoreApplication::processEvents();
    QVERIFY(sourceSpacingMatches(codeLineEnd, QStringLiteral("中")));

    srcDoc->undo();
    QCoreApplication::processEvents();
    bool lineRestored = false;
    for (auto b = srcDoc->begin(); b.isValid(); b = b.next())
      if (b.text() == QStringLiteral("MM中MM"))
        lineRestored = true;
    QVERIFY(lineRestored);
    QVERIFY(srcDoc->isRedoAvailable());
    srcDoc->redo();
    QCoreApplication::processEvents();
    sourceEdit->highlighter()->rehighlight();
    QCoreApplication::processEvents();
    QVERIFY(sourceSpacingMatches(codeLineEnd, QStringLiteral("中")));

    // Back to rich: rendering recomputes the same spacing.
    editor.setSourceMode(false);
    QVERIFY(!editor.isSourceMode());
    auto *richDoc = richDocumentOf(editor);
    int richCodePos = -1;
    for (auto b = richDoc->begin(); b.isValid(); b = b.next())
      if (Markdown::code(b) && b.text().startsWith(QStringLiteral("MM")))
        richCodePos = b.position() + b.text().indexOf(QStringLiteral("中"));
    QVERIFY(richCodePos > 0);
    const auto richFormat = charFormatAt(richDoc, richCodePos);
    QVERIFY(richFormat.hasProperty(MonoMeta::CjkSpacing));
    const auto richAdj = MonoMetrics::adjustmentForFont(
        MonoMetrics::codeFontFor(richFormat, richDoc->defaultFont()), QStringLiteral("中"));
    QVERIFY(richAdj.valid);
    QVERIFY(qAbs(richFormat.fontLetterSpacing() -
                 richAdj.letterSpacingPoints) < 1e-6);
    // Undo/redo still operate on the rich document after the switch.
    richDoc->undo();
    richDoc->redo();
    QCoreApplication::processEvents();
  }

  void assetSymlinkOutsideAssetsIsRejected() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage image(12, 12, QImage::Format_ARGB32);
    image.fill(Qt::green);
    QVERIFY(image.save(QDir(dir.path()).filePath("assets/ok.png"), "PNG"));
    QVERIFY(image.save(QDir(dir.path()).filePath("secret.png"), "PNG"));
    const QString outsideLink =
        QDir(dir.path()).filePath("assets/link.png");
    const QString insideLink =
        QDir(dir.path()).filePath("assets/alias.png");
    if (!createSymlinkFile(QDir(dir.path()).filePath("secret.png"),
                           outsideLink) ||
        !createSymlinkFile(QDir(dir.path()).filePath("assets/ok.png"),
                           insideLink))
      QSKIP("cannot create symlinks on this platform");
    QVERIFY(QFileInfo(outsideLink).isSymLink());
    QVERIFY(QFileInfo(insideLink).isSymLink());

    // Export embeds images only through resolveAssetFile(); a link
    // leaving assets/ must not resolve, however it is reached.
    QVERIFY2(resolveAssetFile(QStringLiteral("assets/link.png")).isEmpty(),
             "symlink to outside assets/ must not resolve");
    QVERIFY(!resolveAssetFile(QStringLiteral("assets/ok.png")).isEmpty());
    QVERIFY(!resolveAssetFile(QStringLiteral("assets/alias.png")).isEmpty());

    GuidanceDocument doc;
    doc.setBaseUrl(QUrl::fromLocalFile(dir.path() + "/"));
    QVERIFY(!doc.loadResource(QTextDocument::ImageResource,
                              QUrl(QStringLiteral("assets/link.png")))
                 .isValid());
    QVERIFY(!doc.resource(QTextDocument::ImageResource,
                          QUrl(QStringLiteral("assets/link.png")))
                 .isValid());
    const QVariant loaded = doc.loadResource(
        QTextDocument::ImageResource, QUrl(QStringLiteral("assets/ok.png")));
    QVERIFY(loaded.isValid());
    QVERIFY(!loaded.value<QImage>().isNull());
    QVERIFY(doc.loadResource(QTextDocument::ImageResource,
                             QUrl(QStringLiteral("assets/alias.png")))
                .isValid());
  }

  void assetSymlinkedDirectoryIsRejected() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("realassets"));
    QImage image(12, 12, QImage::Format_ARGB32);
    image.fill(Qt::green);
    QVERIFY(image.save(QDir(dir.path()).filePath("realassets/ok.png"),
                       "PNG"));
    if (!createSymlinkFile(QDir(dir.path()).filePath("realassets"),
                           QDir(dir.path()).filePath("assets"), true))
      QSKIP("cannot create symlinks on this platform");
    QVERIFY(QFileInfo(QDir(dir.path()).filePath("assets")).isSymLink());
    QVERIFY(resolveAssetFile(QStringLiteral("assets/ok.png")).isEmpty());
    GuidanceDocument doc;
    doc.setBaseUrl(QUrl::fromLocalFile(dir.path() + "/"));
    QVERIFY(!doc.loadResource(QTextDocument::ImageResource,
                              QUrl(QStringLiteral("assets/ok.png")))
                 .isValid());
  }

  void resolveAssetFileMissingPathsReturnEmpty() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    // No assets/ directory at all.
    QVERIFY(resolveAssetFile(QStringLiteral("assets/missing.png")).isEmpty());
    GuidanceDocument doc;
    doc.setBaseUrl(QUrl::fromLocalFile(dir.path() + "/"));
    QVERIFY(!doc.loadResource(QTextDocument::ImageResource,
                              QUrl(QStringLiteral("assets/missing.png")))
                 .isValid());
    // assets/ present but the file is not; a broken symlink too.
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QVERIFY(resolveAssetFile(QStringLiteral("assets/missing.png")).isEmpty());
    const QString brokenLink = QDir(dir.path()).filePath("assets/broken.png");
    if (createSymlinkFile(QDir(dir.path()).filePath("assets/absent.png"),
                          brokenLink))
      QVERIFY(resolveAssetFile(QStringLiteral("assets/broken.png"))
                  .isEmpty());
    QFile::remove(brokenLink);
    // assets is a regular file, not a directory.
    QVERIFY(QDir(dir.path()).rmdir("assets"));
    QFile notDir(QDir(dir.path()).filePath("assets"));
    QVERIFY(notDir.open(QIODevice::WriteOnly));
    QVERIFY(notDir.write("x") > 0);
    notDir.close();
    QVERIFY(resolveAssetFile(QStringLiteral("assets/ok.png")).isEmpty());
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

  void richMetadataTruncatedAndOversizedDoNotCrash() {
    // Truncated JSON inside a valid Base64 tail: decodes to no
    // blocks, HTML is applied, no metadata is.
    const QString truncatedJson =
        QStringLiteral("<p>alpha</p>\n<!--Guidance:") +
        QByteArrayLiteral("[{\"block\":0,\"heading\":2").toBase64() +
        QStringLiteral("-->");
    QTextDocument truncated;
    QVERIFY(RichDocument::read(&truncated, truncatedJson));
    QVERIFY(truncated.toPlainText().contains(QStringLiteral("alpha")));
    QCOMPARE(truncated.findBlockByNumber(0).blockFormat().headingLevel(),
             0);
    // Invalid Base64: read refuses and leaves the document untouched.
    QTextDocument untouched;
    untouched.setPlainText(QStringLiteral("keep"));
    QVERIFY(!RichDocument::read(
        &untouched,
        QStringLiteral("<p>alpha</p>\n<!--Guidance:!!!abc-->"
                       )));
    QCOMPARE(untouched.toPlainText(), QStringLiteral("keep"));
    // Oversized encoded tail: refused by the 32 MiB cap, untouched.
    const QString oversized =
        QStringLiteral("<p>alpha</p>\n<!--Guidance:") +
        QString(32 * 1024 * 1024 + 1, QChar('A')) +
        QStringLiteral("-->");
    QVERIFY(!RichDocument::read(&untouched, oversized));
    QCOMPARE(untouched.toPlainText(), QStringLiteral("keep"));
  }

  void richHtmlBaseHrefStaysConfined() {
    // A <base href> in stored/clipboard HTML must not retarget image
    // resolution outside assets/: whatever survives parsing is
    // either the plain assets/ok.png fragment or nothing at all.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage image(8, 8, QImage::Format_ARGB32);
    image.fill(Qt::green);
    QVERIFY(image.save(QDir(dir.path()).filePath("assets/ok.png"), "PNG"));
    const QString rich =
        QStringLiteral("<base href=\"https://example.com/evil/\">"
                       "<p>hi</p><p><img src=\"assets/ok.png\"></p>"
                       "\n<!--Guidance:") +
        QJsonDocument(QJsonArray{}).toJson(QJsonDocument::Compact).toBase64() +
        QStringLiteral("-->");
    GuidanceDocument doc;
    doc.setBaseUrl(QUrl::fromLocalFile(dir.path() + "/"));
    QVERIFY(RichDocument::read(&doc, rich));
    QVERIFY(doc.toPlainText().contains(QStringLiteral("hi")));
    for (auto b = doc.begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const auto format = it.fragment().charFormat();
        if (!format.isImageFormat())
          continue;
        QCOMPARE(format.toImageFormat().name(),
                 QStringLiteral("assets/ok.png"));
      }
    QVERIFY(!doc.loadResource(QTextDocument::ImageResource,
                              QUrl(QStringLiteral("https://example.com/"
                                                  "evil/assets/ok.png")))
                 .isValid());
  }

  void exportEmbedGateUsesValidatedAssetsOnly() {
    // The HTML export embeds an image only when resolveAssetFile()
    // accepts the fragment name on the stripped clone (office.h).
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage image(8, 8, QImage::Format_ARGB32);
    image.fill(Qt::green);
    QVERIFY(image.save(QDir(dir.path()).filePath("assets/ok.png"), "PNG"));
    QImage secret(8, 8, QImage::Format_ARGB32);
    secret.fill(Qt::red);
    const QString secretPath = QDir(dir.path()).filePath("secret.png");
    QVERIFY(secret.save(secretPath, "PNG"));

    QTextDocument doc;
    QTextCursor cursor(&doc);
    QTextImageFormat invalid;
    invalid.setName(secretPath);
    cursor.insertImage(invalid);
    cursor.insertText(QStringLiteral(" "));
    QTextImageFormat valid;
    valid.setName(QStringLiteral("assets/ok.png"));
    cursor.insertImage(valid);
    // The embed gate itself rejects the outside file.
    QVERIFY(resolveAssetFile(secretPath).isEmpty());

    std::unique_ptr<QTextDocument> cleaned(doc.clone());
    QCOMPARE(Markdown::stripInvalidImages(cleaned.get()).size(), 1);
    int embedded = 0;
    for (auto b = cleaned->begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const auto format = it.fragment().charFormat();
        if (!format.isImageFormat())
          continue;
        ++embedded;
        QVERIFY(!resolveAssetFile(format.toImageFormat().name()).isEmpty());
      }
    QCOMPARE(embedded, 1);
    const QString markdown = Markdown::write(cleaned.get());
    QVERIFY(markdown.contains(QStringLiteral("assets/ok.png")));
    QVERIFY(!markdown.contains(secretPath));
  }

  void exportValidationStripsSymlinkOversizedUndecodableAndNonAsset() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage image(8, 8, QImage::Format_ARGB32);
    image.fill(Qt::green);
    QVERIFY(image.save(QDir(dir.path()).filePath("assets/ok.png"), "PNG"));
    const QString secretPath = QDir(dir.path()).filePath("secret.png");
    QVERIFY(image.save(secretPath, "PNG"));
    // Oversized asset: header size alone puts it over the byte cap.
    {
      QFile big(QDir(dir.path()).filePath("assets/big.png"));
      QVERIFY(big.open(QIODevice::WriteOnly));
      QVERIFY(big.write("x") > 0);
      QVERIFY(big.resize(kMaxImageBytes + 1));
      big.close();
    }
    // Undecodable asset: present in assets/ but not an image.
    {
      QFile bad(QDir(dir.path()).filePath("assets/bad.png"));
      QVERIFY(bad.open(QIODevice::WriteOnly));
      QVERIFY(bad.write("not really a png") > 0);
      bad.close();
    }
    const QString linkPath = QDir(dir.path()).filePath("assets/link.png");
    const bool linked = createSymlinkFile(secretPath, linkPath);

    QTextDocument doc;
    QTextCursor cursor(&doc);
    auto addImage = [&cursor](const QString &name) {
      QTextImageFormat format;
      format.setName(name);
      cursor.insertImage(format);
      cursor.insertText(QStringLiteral(" "));
    };
    addImage(secretPath); // non-asset name (absolute local path)
    addImage(QStringLiteral("assets/big.png"));
    addImage(QStringLiteral("assets/bad.png"));
    if (linked)
      addImage(QStringLiteral("assets/link.png")); // symlink out of assets/
    addImage(QStringLiteral("assets/ok.png"));

    std::unique_ptr<QTextDocument> cleaned(doc.clone());
    const int removed = stripImagesFailingExportValidation(cleaned.get());
    QCOMPARE(removed, linked ? 4 : 3);
    int images = 0;
    for (auto b = cleaned->begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const auto format = it.fragment().charFormat();
        if (!format.isImageFormat())
          continue;
        ++images;
        QCOMPARE(format.toImageFormat().name(),
                 QStringLiteral("assets/ok.png"));
      }
    QCOMPARE(images, 1);
    const QString markdown = Markdown::write(cleaned.get());
    QVERIFY(markdown.contains(QStringLiteral("assets/ok.png")));
    QVERIFY(!markdown.contains(secretPath));
    QVERIFY(!markdown.contains(QStringLiteral("assets/big.png")));
    QVERIFY(!markdown.contains(QStringLiteral("assets/bad.png")));
    QVERIFY(!markdown.contains(QStringLiteral("assets/link.png")));
    const QString html = cleaned->toHtml();
    QVERIFY(!html.contains(QStringLiteral("big.png")));
    QVERIFY(!html.contains(QStringLiteral("bad.png")));
    QVERIFY(!html.contains(QStringLiteral("link.png")));
    QVERIFY(!html.contains(secretPath));
    if (!linked)
      QSKIP("cannot create symlinks on this platform");
  }

  void exportPreResolvesAndEmbedsWithActualMime() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage green(8, 8, QImage::Format_ARGB32);
    green.fill(Qt::green);
    QVERIFY(green.save(QDir(dir.path()).filePath("assets/a&b.png"), "PNG"));
    QImage blue(8, 8, QImage::Format_ARGB32);
    blue.fill(Qt::blue);
    QVERIFY(blue.save(QDir(dir.path()).filePath("assets/photo.jpg"), "JPG"));
    QCOMPARE(mimeTypeForImageFile(QDir(dir.path()).filePath("assets/a&b.png")),
             QStringLiteral("image/png"));
    QCOMPARE(mimeTypeForImageFile(QDir(dir.path()).filePath("assets/photo.jpg")),
             QStringLiteral("image/jpeg"));

    QTextDocument doc;
    QTextCursor cursor(&doc);
    for (const QString &name :
         {QStringLiteral("assets/a&b.png"), QStringLiteral("assets/photo.jpg")}) {
      QTextImageFormat format;
      format.setName(name);
      cursor.insertImage(format);
      cursor.insertText(QStringLiteral(" "));
    }
    std::unique_ptr<QTextDocument> cleaned(doc.clone());
    QCOMPARE(stripImagesFailingExportValidation(cleaned.get()), 0);

    // The validated image is pre-resolved into the clone: even
    // overwriting the asset file afterwards cannot change what a
    // writer picks up from the document resources.
    const QVariant resolved = cleaned->resource(
        QTextDocument::ImageResource, QUrl(QStringLiteral("assets/a&b.png")));
    QVERIFY(resolved.isValid());
    QCOMPARE(resolved.value<QImage>().pixelColor(0, 0), QColor(Qt::green));
    QImage red(8, 8, QImage::Format_ARGB32);
    red.fill(Qt::red);
    QVERIFY(red.save(QDir(dir.path()).filePath("assets/a&b.png"), "PNG"));
    const QVariant resolvedAfter = cleaned->resource(
        QTextDocument::ImageResource, QUrl(QStringLiteral("assets/a&b.png")));
    QCOMPARE(resolvedAfter.value<QImage>().pixelColor(0, 0), QColor(Qt::green));

    // HTML embedding: the '&' name is matched in escaped form and
    // the JPEG asset gets its actual MIME type, not image/png.
    const QString embedded =
        embedAssetImagesInHtml(cleaned->toHtml(), cleaned.get());
    QVERIFY(embedded.contains(QStringLiteral("data:image/png;base64,")));
    QVERIFY(embedded.contains(QStringLiteral("data:image/jpeg;base64,")));
    QVERIFY(!embedded.contains(
        QStringLiteral("src=\"assets/a&amp;b.png\"")));
    QVERIFY(!embedded.contains(QStringLiteral("src=\"assets/photo.jpg\"")));
  }

  void malformedTableMetadataDoesNotCrash() {
    // Two tables but a short, partly malformed sizes comment: fewer
    // widths than columns, non-array entries and wild numbers. The
    // tables parse with bounded/default layout and intact cells.
    QTextDocument doc;
    Markdown::read(&doc,
                   "| A | B |\n|---|---|\n| 1 | 2 |\n\n"
                   "| C |\n|---|\n| 3 |\n\n"
                   "<!--guidance-tables:[[5],[999999,\"wide\",null,-3],7]"
                   "-->\n");
    const auto tables = Markdown::tables(&doc);
    QCOMPARE(tables.size(), 2);
    QCOMPARE(tables.at(0)->rows(), 2);
    QCOMPARE(tables.at(0)->columns(), 2);
    QCOMPARE(tables.at(0)->format().headerRowCount(), 1);
    QCOMPARE(tables.at(1)->rows(), 2);
    QCOMPARE(tables.at(1)->columns(), 1);
    for (int w : Markdown::widths(tables.at(0)))
      QVERIFY(w >= 0 && w <= 4000);
    QVERIFY(doc.toPlainText().contains(QStringLiteral("1")));
    QVERIFY(doc.toPlainText().contains(QStringLiteral("3")));

    // Header-only table with no sizes entry at all.
    QTextDocument headerOnly;
    Markdown::read(&headerOnly, "| A | B |\n|---|---|\n\n"
                                "<!--guidance-tables:[]-->\n");
    const auto headerTables = Markdown::tables(&headerOnly);
    QCOMPARE(headerTables.size(), 1);
    QCOMPARE(headerTables.at(0)->columns(), 2);
    QCOMPARE(headerTables.at(0)->format().headerRowCount(), 1);
  }

  void assetRefsWithUnicodeAndSpaceNamesAreProtected() {
    // The extracting regex captures non-ASCII names in full...
    QSet<QString> refs;
    collectAssetRefsFromText(
        QStringLiteral("![x](assets/图片.png) seen in prose"), refs);
    QVERIFY(refs.contains(QStringLiteral("assets/图片.png")));
    // ...and metadata image names are complete strings, kept
    // verbatim even with spaces and non-ASCII characters.
    QJsonArray imageRun;
    imageRun << 0 << QStringLiteral("assets/a b.png") << 0.0;
    QJsonArray secondRun;
    secondRun << 1 << QStringLiteral("assets/图 片.png") << 0.0;
    QJsonArray images;
    images << imageRun << secondRun;
    QJsonObject blockObject;
    blockObject["block"] = 0;
    blockObject["images"] = images;
    QJsonArray blocks;
    blocks << blockObject;
    const QString rich = QStringLiteral("<p>x</p>\n<!--Guidance:") +
                         QJsonDocument(blocks)
                             .toJson(QJsonDocument::Compact)
                             .toBase64() +
                         QStringLiteral("-->");
    QVERIFY(collectAssetRefsFromRich(rich, refs));
    QVERIFY(refs.contains(QStringLiteral("assets/a b.png")));
    QVERIFY(refs.contains(QStringLiteral("assets/图 片.png")));

    // Cleanup must keep files whose full name appears in an entry
    // body or metadata (space names included) and still delete
    // genuinely unreferenced ones.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeEntryFile(
        dir.path(), "u.json",
        QStringLiteral("![x](assets/图片.png)\n![y](assets/a b.png)")));
    QVERIFY(writeEntryFile(dir.path(), "m.json", QString(), rich));
    QVERIFY(writeAssetFile(dir.path(), QStringLiteral("图片.png")));
    QVERIFY(writeAssetFile(dir.path(), QStringLiteral("a b.png")));
    QVERIFY(writeAssetFile(dir.path(), QStringLiteral("图 片.png")));
    QVERIFY(writeAssetFile(dir.path(), QStringLiteral("stale.png")));
    QVERIFY(removeUnreferencedAssets(dir.path(), {}));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/图片.png")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/a b.png")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/图 片.png")));
    QVERIFY(!QFile::exists(QDir(dir.path()).filePath("assets/stale.png")));

    // Names carried only by in-memory source texts (no entry file
    // references them) are likewise protected by containment.
    QVERIFY(writeAssetFile(dir.path(), QStringLiteral("in mem.png")));
    QVERIFY(removeUnreferencedAssets(
        dir.path(), {}, true,
        QStringList{QStringLiteral("prose assets/in mem.png here")}));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/in mem.png")));
  }

  void undoTrimSavedMarkerInsideRemovedPrefix() {
    auto insertBlock = [](QTextDocument &document, const QString &text) {
      QTextCursor cursor(&document);
      cursor.setPosition(0);
      cursor.beginEditBlock();
      cursor.insertText(text);
      cursor.endEditBlock();
    };
    // Initial saved marker (position 0): trimming the first block
    // makes the original empty state unreachable, so undoing the
    // retained block must still report the document as modified.
    {
      QTextDocument doc;
      insertBlock(doc, QStringLiteral("1"));
      insertBlock(doc, QStringLiteral("2"));
      QVERIFY(doc.isModified());
      trimUndoHistory(&doc, 1);
      doc.undo();
      QCOMPARE(doc.toPlainText(), QStringLiteral("1"));
      QVERIFY(doc.isModified());
    }
    // Marker saved after the first block, then two more blocks:
    // trimming to one step removes the marked state itself.
    {
      QTextDocument doc;
      insertBlock(doc, QStringLiteral("1"));
      doc.setModified(false);
      QVERIFY(!doc.isModified());
      insertBlock(doc, QStringLiteral("2"));
      insertBlock(doc, QStringLiteral("3"));
      trimUndoHistory(&doc, 1);
      doc.undo();
      QCOMPARE(doc.toPlainText(), QStringLiteral("21"));
      QVERIFY(doc.isModified());
    }
    // Boundary: the marked state is exactly at the end of the
    // removed prefix, so it becomes the new stack bottom and
    // undoing everything retained reaches it again.
    {
      QTextDocument doc;
      insertBlock(doc, QStringLiteral("1"));
      doc.setModified(false);
      insertBlock(doc, QStringLiteral("2"));
      insertBlock(doc, QStringLiteral("3"));
      trimUndoHistory(&doc, 2);
      doc.undo();
      QVERIFY(doc.isModified());
      doc.undo();
      QCOMPARE(doc.toPlainText(), QStringLiteral("1"));
      QVERIFY(!doc.isModified());
    }
  }

  void applyWithoutUndoPreservesRedoTailAndModifiedSignal() {
    struct CustomItem : QAbstractUndoItem {
      static int &undoCount() { static int n = 0; return n; }
      static int &redoCount() { static int n = 0; return n; }
      static int &destroyCount() { static int n = 0; return n; }
      ~CustomItem() override { ++destroyCount(); }
      void undo() override { ++undoCount(); }
      void redo() override { ++redoCount(); }
    };
    // Direct helper use: a custom undo item sitting in the redo
    // tail must survive a derived format edit, and the final
    // modificationChanged must report the restored (unmodified)
    // state rather than the derived edit's intermediate dirty mark.
    {
      CustomItem::undoCount() = CustomItem::redoCount() =
          CustomItem::destroyCount() = 0;
      QTextDocument doc;
      QTextCursor cursor(&doc);
      cursor.insertText(QStringLiteral("A"));
      QTextDocumentPrivate::get(&doc)->appendUndoItem(new CustomItem);
      cursor.setPosition(1);
      cursor.insertText(QStringLiteral("B"));
      doc.setModified(false);
      doc.undo();
      doc.undo();
      QCOMPARE(doc.toPlainText(), QStringLiteral("A"));
      QVERIFY(doc.isRedoAvailable());
      QVERIFY(doc.isModified());
      const int steps = doc.availableUndoSteps();
      // Listener state starts at the current value; a signal is
      // only owed when the derived edit flipped it mid-apply.
      bool listenerModified = doc.isModified();
      connect(&doc, &QTextDocument::modificationChanged, &doc,
              [&](bool m) { listenerModified = m; });
      applyWithoutUndo(&doc, [&] {
        QTextCursor edit(&doc);
        edit.beginEditBlock();
        edit.setPosition(0);
        edit.setPosition(1, QTextCursor::KeepAnchor);
        QTextCharFormat format;
        format.setFontWeight(QFont::Bold);
        edit.setCharFormat(format);
        edit.endEditBlock();
      });
      QCOMPARE(CustomItem::destroyCount(), 0);
      QCOMPARE(doc.availableUndoSteps(), steps);
      QVERIFY(doc.isRedoAvailable());
      QVERIFY(doc.isModified());
      QCOMPARE(listenerModified, doc.isModified());
      doc.redo();
      QCOMPARE(CustomItem::redoCount(), 1);
      doc.redo();
      QCOMPARE(doc.toPlainText(), QStringLiteral("AB"));
      QVERIFY(!doc.isRedoAvailable());
      QCOMPARE(CustomItem::destroyCount(), 0);
    }
    // Unmodified document: the terminal signal is false again.
    {
      QTextDocument doc;
      doc.setPlainText(QStringLiteral("hi"));
      doc.clearUndoRedoStacks();
      doc.setModified(false);
      QList<bool> seen;
      connect(&doc, &QTextDocument::modificationChanged, &doc,
              [&seen](bool m) { seen << m; });
      applyWithoutUndo(&doc, [&] {
        QTextCursor edit(&doc);
        edit.setPosition(0);
        edit.setPosition(2, QTextCursor::KeepAnchor);
        QTextCharFormat format;
        format.setFontWeight(QFont::Bold);
        edit.setCharFormat(format);
      });
      QVERIFY(!doc.isModified());
      QCOMPARE(doc.availableUndoSteps(), 0);
      QVERIFY(!seen.isEmpty());
      QCOMPARE(seen.last(), false);
    }
    // The monospace derived-spacing pass goes through the same
    // helper: with a custom item in the redo tail, applying the
    // spacing must neither destroy it nor truncate the tail.
    {
      CustomItem::undoCount() = CustomItem::redoCount() =
          CustomItem::destroyCount() = 0;
      WritingPage page;
      auto *doc = page.document();
      QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
      if (fixed.families().isEmpty())
        QSKIP("no fixed-pitch system font on this machine");
      fixed.setFixedPitch(true);
      fixed.setPointSizeF(12.0);
      doc->setDefaultFont(fixed);
      if (!(MonoMetrics::asciiAdvancePx(fixed) > 0))
        QSKIP("fixed-pitch font cannot be measured on this machine");
      doc->setPlainText(QStringLiteral("中a"));
      {
        QTextCursor all(doc);
        all.select(QTextCursor::Document);
        QTextCharFormat codeFormat;
        codeFormat.setFontFamilies(fixed.families());
        codeFormat.setFontFixedPitch(true);
        all.setCharFormat(codeFormat);
        QTextCursor block(doc->begin());
        auto bf = block.blockFormat();
        bf.setProperty(QTextFormat::BlockCodeLanguage, QString());
        bf.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`"));
        block.setBlockFormat(bf);
      }
      doc->clearUndoRedoStacks();
      doc->setModified(false);
      {
        QTextCursor cursor(doc);
        cursor.setPosition(2);
        cursor.insertText(QStringLiteral("B"));
      }
      QTextDocumentPrivate::get(doc)->appendUndoItem(new CustomItem);
      {
        QTextCursor cursor(doc);
        cursor.setPosition(3);
        cursor.insertText(QStringLiteral("C"));
      }
      doc->undo();
      doc->undo();
      QVERIFY(doc->isRedoAvailable());
      bool listenerModified = doc->isModified();
      connect(doc, &QTextDocument::modificationChanged, doc,
              [&](bool m) { listenerModified = m; });
      page.applyMonoSpacing();
      QVERIFY(charFormatAt(doc, 0).hasProperty(MonoMeta::CjkSpacing));
      QCOMPARE(CustomItem::destroyCount(), 0);
      QVERIFY(doc->isRedoAvailable());
      QCOMPARE(listenerModified, doc->isModified());
      doc->redo();
      QCOMPARE(CustomItem::redoCount(), 1);
      doc->redo();
      QCOMPARE(doc->toPlainText(), QStringLiteral("中aBC"));
    }
  }

  void derivedSpacingAtUndoLimitKeepsUserSteps() {
    // Regression: at the undo limit, a derived spacing pass used
    // to fire undoCommandAdded, the trimmer then dropped the
    // oldest *user* step mid-apply, and the restored stack ended
    // up holding the derived format commands instead. The Editor
    // is required here (a bare WritingPage has no trimmer wired).
    QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (fixed.families().isEmpty())
      QSKIP("no fixed-pitch system font on this machine");
    fixed.setFixedPitch(true);
    fixed.setPointSizeF(12.0);
    if (!(MonoMetrics::asciiAdvancePx(fixed) > 0))
      QSKIP("fixed-pitch font cannot be measured on this machine");

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    struct UndoLimitGuard {
      ~UndoLimitGuard() { preferences().remove("undoLimit"); }
    };
    UndoLimitGuard undoLimitGuard;
    preferences().setValue("undoLimit", 2);

    Editor editor;
    editor.edited = [](const QString &, const QString &) {};
    editor.resize(900, 600);
    editor.show();
    QCoreApplication::processEvents();
    editor.load(QStringLiteral("```cpp\n") + QStringLiteral("中a") +
                    QStringLiteral("\n```\n"),
                QString());
    QCoreApplication::processEvents();
    auto *doc = richDocumentOf(editor);
    QVERIFY(doc);
    auto codeBlock = [doc] {
      for (auto b = doc->begin(); b.isValid(); b = b.next())
        if (Markdown::code(b))
          return b;
      return QTextBlock();
    };
    QVERIFY(codeBlock().isValid());
    QCOMPARE(doc->availableUndoSteps(), 0);
    auto appendInCode = [&codeBlock, doc](const QString &text) {
      const auto block = codeBlock();
      QTextCursor cursor(doc);
      cursor.setPosition(block.position() + block.length() - 1);
      cursor.beginEditBlock();
      cursor.insertText(text);
      cursor.endEditBlock();
    };
    appendInCode(QStringLiteral("1"));
    QCoreApplication::processEvents();
    appendInCode(QStringLiteral("2"));
    QCoreApplication::processEvents();
    QCOMPARE(doc->availableUndoSteps(), 2);

    // Typing a wide glyph queues a derived spacing pass; at the
    // undo limit that pass must not consume or replace user steps.
    appendInCode(QStringLiteral("中"));
    QCoreApplication::processEvents();
    QCOMPARE(codeBlock().text(),
             QStringLiteral("中a12") + QStringLiteral("中"));
    const int wideAt = codeBlock().text().lastIndexOf(QStringLiteral("中"));
    QVERIFY(wideAt > 0);
    QVERIFY(charFormatAt(doc, codeBlock().position() + wideAt)
                .hasProperty(MonoMeta::CjkSpacing));
    QCOMPARE(doc->availableUndoSteps(), 2);
    const auto *priv = QTextDocumentPrivate::get(doc);
    for (const auto &command : priv->undoStack) {
      QVERIFY(int(command.command) !=
              int(QTextUndoCommand::CharFormatChanged));
      QVERIFY(int(command.command) !=
              int(QTextUndoCommand::GroupFormatChange));
    }
    // The retained steps are the user's: undoing twice removes the
    // wide glyph and then "2", leaving the trimmed-away "1" edit
    // (the oldest) as the floor.
    doc->undo();
    QCOMPARE(codeBlock().text(), QStringLiteral("中a12"));
    doc->undo();
    QCOMPARE(codeBlock().text(), QStringLiteral("中a1"));
    QVERIFY(!doc->isUndoAvailable());
    doc->redo();
    doc->redo();
    QCOMPARE(codeBlock().text(),
             QStringLiteral("中a12") + QStringLiteral("中"));
  }

  void assetCleanupMatchesNamesCaseInsensitively() {
    // Entries may spell a reference with different casing than the
    // file on disk (assets/foo.png vs Foo.png); on case-insensitive
    // filesystems that is the same file and must not be deleted.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeEntryFile(
        dir.path(), "a.json",
        QStringLiteral("![x](assets/foo.png) ![y](assets/BAR.PNG) "
                       "![z](assets/A B.png) ![w](assets/keep.png)")));
    QJsonArray imageRun;
    imageRun << 0 << QStringLiteral("assets/Meta.PNG") << 0.0;
    QJsonArray images;
    images << imageRun;
    QJsonObject blockObject;
    blockObject["block"] = 0;
    blockObject["images"] = images;
    QJsonArray blocks;
    blocks << blockObject;
    const QString rich = QStringLiteral("<p>x</p>\n<!--Guidance:") +
                         QJsonDocument(blocks)
                             .toJson(QJsonDocument::Compact)
                             .toBase64() +
                         QStringLiteral("-->");
    QVERIFY(writeEntryFile(dir.path(), "m.json", QString(), rich));
    for (const QString &name :
         {QStringLiteral("Foo.png"), QStringLiteral("bar.png"),
          QStringLiteral("a b.png"), QStringLiteral("keep.png"),
          QStringLiteral("meta.png"), QStringLiteral("stale.png")})
      QVERIFY(writeAssetFile(dir.path(), name));
    QVERIFY(removeUnreferencedAssets(dir.path(), {}));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/Foo.png")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/bar.png")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/a b.png")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/keep.png")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/meta.png")));
    QVERIFY(!QFile::exists(QDir(dir.path()).filePath("assets/stale.png")));
  }

  void findReplaceActOnRichEditor() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));

    Editor editor;
    editor.resize(900, 600);
    QStringList edited;
    editor.edited = [&edited](const QString &body, const QString &) {
      edited << body;
    };
    editor.load(QStringLiteral("Alpha beta Alpha\nBeta alpha BETA\n"),
                QString());
    edited.clear();
    QVERIFY(!editor.isSourceMode());
    QCOMPARE(editor.activeDocument(), richDocumentOf(editor));
    auto *office = editor.officeWidget();
    QVERIFY(office);
    QVERIFY(sourceDocumentOf(editor));
    QVERIFY(sourceDocumentOf(editor)->toPlainText().isEmpty());

    office->setSearchText(QStringLiteral("Alpha"));
    office->setMatchCase(true);
    office->setReplacementText(QStringLiteral("One"));
    setActivePosition(editor, 0);
    office->runFind(false);
    QCOMPARE(editor.activeCursor().selectionStart(), 0);
    QCOMPARE(editor.activeCursor().selectedText(),
             QStringLiteral("Alpha"));
    office->runFind(false);
    QCOMPARE(editor.activeCursor().selectionStart(), 11);
    // Forward search wraps to the first match.
    office->runFind(false);
    QCOMPARE(editor.activeCursor().selectionStart(), 0);
    // Backward search from the end, then again, then wrapping.
    setActivePosition(editor, editor.activeDocument()->characterCount() - 1);
    office->runFind(true);
    QCOMPARE(editor.activeCursor().selectionStart(), 11);
    office->runFind(true);
    QCOMPARE(editor.activeCursor().selectionStart(), 0);
    office->runFind(true);
    QCOMPARE(editor.activeCursor().selectionStart(), 11);
    // Case-insensitive search also reaches the lowercase occurrence.
    office->setMatchCase(false);
    setActivePosition(editor, 0);
    office->runFind(false);
    QCOMPARE(editor.activeCursor().selectionStart(), 0);
    office->runFind(false);
    QCOMPARE(editor.activeCursor().selectionStart(), 11);
    office->runFind(false);
    QCOMPARE(editor.activeCursor().selectionStart(), 22);
    QCOMPARE(editor.activeCursor().selectedText(),
             QStringLiteral("alpha"));

    // No match restores the original cursor and reports it, both ways.
    office->setSearchText(QStringLiteral("gamma"));
    setActivePosition(editor, 3);
    office->runFind(false);
    QCOMPARE(office->statusText(), QStringLiteral("找不到：gamma"));
    QCOMPARE(editor.activeCursor().position(), 3);
    QVERIFY(!editor.activeCursor().hasSelection());
    office->runFind(true);
    QCOMPARE(editor.activeCursor().position(), 3);
    // Empty search text changes nothing.
    office->setSearchText(QString());
    office->runFind(false);
    office->runReplaceAll();
    QCOMPARE(editor.activeCursor().position(), 3);
    QVERIFY(editor.activeDocument()
                ->toPlainText()
                .contains(QStringLiteral("Alpha beta Alpha")));

    // Single replace only touches the rich document and calls edited().
    office->setSearchText(QStringLiteral("Alpha"));
    office->setMatchCase(true);
    office->setReplacementText(QStringLiteral("One"));
    setActivePosition(editor, 0);
    office->runFind(false);
    edited.clear();
    office->runReplace();
    QVERIFY(editor.activeDocument()
                ->toPlainText()
                .startsWith(QStringLiteral("One beta Alpha")));
    editor.flushPendingEdits();
    QVERIFY(!edited.isEmpty());
    QVERIFY(edited.last().contains(QStringLiteral("One beta Alpha")));
    QVERIFY(sourceDocumentOf(editor)->toPlainText().isEmpty());
    editor.activeDocument()->undo();
    QVERIFY(editor.activeDocument()
                ->toPlainText()
                .startsWith(QStringLiteral("Alpha beta Alpha")));
    editor.activeDocument()->redo();
    QVERIFY(editor.activeDocument()
                ->toPlainText()
                .startsWith(QStringLiteral("One beta Alpha")));

    // Replace all is one edit block and still leaves the source alone.
    office->setSearchText(QStringLiteral("alpha"));
    office->setMatchCase(false);
    office->setReplacementText(QStringLiteral("X"));
    edited.clear();
    office->runReplaceAll();
    QCOMPARE(office->statusText(), QStringLiteral("已替换 2 处"));
    QVERIFY(editor.activeDocument()
                ->toPlainText()
                .contains(QStringLiteral("One beta X")));
    editor.flushPendingEdits();
    QVERIFY(!edited.isEmpty());
    QVERIFY(!edited.last().contains(QStringLiteral("alpha"),
                                     Qt::CaseInsensitive));
    QVERIFY(sourceDocumentOf(editor)->toPlainText().isEmpty());
    editor.activeDocument()->undo();
    QVERIFY(editor.activeDocument()
                ->toPlainText()
                .contains(QStringLiteral("One beta Alpha")));
    editor.activeDocument()->redo();
    QVERIFY(editor.activeDocument()
                ->toPlainText()
                .contains(QStringLiteral("One beta X")));
  }

  void findReplaceActOnSourceEditor() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));

    Editor editor;
    editor.resize(900, 600);
    QStringList edited;
    editor.edited = [&edited](const QString &body, const QString &) {
      edited << body;
    };
    const QString body =
        QStringLiteral("Alpha beta Alpha\nBeta alpha BETA\n");
    editor.load(body, QString());
    edited.clear();
    const QString richBefore = richDocumentOf(editor)->toPlainText();

    editor.setSourceMode(true);
    QVERIFY(editor.isSourceMode());
    QCOMPARE(editor.activeDocument(), sourceDocumentOf(editor));
    QCOMPARE(editor.activeDocument()->toPlainText(), body);
    auto *office = editor.officeWidget();
    QVERIFY(office);

    office->setSearchText(QStringLiteral("Alpha"));
    office->setMatchCase(true);
    office->setReplacementText(QStringLiteral("One"));
    setActivePosition(editor, 0);
    office->runFind(false);
    QCOMPARE(editor.activeCursor().selectionStart(), 0);
    QCOMPARE(editor.activeCursor().selectedText(),
             QStringLiteral("Alpha"));
    office->runFind(false);
    QCOMPARE(editor.activeCursor().selectionStart(), 11);
    office->runFind(false);
    QCOMPARE(editor.activeCursor().selectionStart(), 0);
    setActivePosition(editor, editor.activeDocument()->characterCount() - 1);
    office->runFind(true);
    QCOMPARE(editor.activeCursor().selectionStart(), 11);
    office->runFind(true);
    QCOMPARE(editor.activeCursor().selectionStart(), 0);
    office->runFind(true);
    QCOMPARE(editor.activeCursor().selectionStart(), 11);
    office->setMatchCase(false);
    setActivePosition(editor, 0);
    office->runFind(false);
    office->runFind(false);
    office->runFind(false);
    QCOMPARE(editor.activeCursor().selectionStart(), 22);
    QCOMPARE(editor.activeCursor().selectedText(),
             QStringLiteral("alpha"));
    // Searching alone neither edits nor reaches the hidden document.
    QVERIFY(edited.isEmpty());
    QCOMPARE(richDocumentOf(editor)->toPlainText(), richBefore);

    office->setSearchText(QStringLiteral("gamma"));
    setActivePosition(editor, 3);
    office->runFind(false);
    QCOMPARE(office->statusText(), QStringLiteral("找不到：gamma"));
    QCOMPARE(editor.activeCursor().position(), 3);
    office->runFind(true);
    QCOMPARE(editor.activeCursor().position(), 3);
    office->setSearchText(QString());
    office->runFind(false);
    office->runReplaceAll();
    QCOMPARE(editor.activeCursor().position(), 3);
    QCOMPARE(editor.activeDocument()->toPlainText(), body);
    QVERIFY(edited.isEmpty());

    // Opening search seeds the find field from the source selection.
    {
      QTextCursor cursor(editor.activeDocument());
      cursor.setPosition(6);
      cursor.setPosition(10, QTextCursor::KeepAnchor);
      editor.setActiveCursor(cursor);
    }
    office->showSearch();
    QCOMPARE(office->searchText(), QStringLiteral("beta"));

    // Single replace goes through the source document, firing edited()
    // with the source text; the hidden rich document is untouched.
    office->setSearchText(QStringLiteral("Alpha"));
    office->setMatchCase(true);
    office->setReplacementText(QStringLiteral("One"));
    setActivePosition(editor, 0);
    office->runFind(false);
    edited.clear();
    office->runReplace();
    QVERIFY(editor.activeDocument()
                ->toPlainText()
                .startsWith(QStringLiteral("One beta Alpha")));
    editor.flushPendingEdits();
    QVERIFY(!edited.isEmpty());
    QCOMPARE(edited.last(), editor.activeDocument()->toPlainText());
    QCOMPARE(richDocumentOf(editor)->toPlainText(), richBefore);
    editor.activeDocument()->undo();
    QVERIFY(editor.activeDocument()
                ->toPlainText()
                .startsWith(QStringLiteral("Alpha beta Alpha")));
    editor.activeDocument()->redo();
    QVERIFY(editor.activeDocument()
                ->toPlainText()
                .startsWith(QStringLiteral("One beta Alpha")));

    office->setSearchText(QStringLiteral("alpha"));
    office->setMatchCase(false);
    office->setReplacementText(QStringLiteral("X"));
    edited.clear();
    office->runReplaceAll();
    QCOMPARE(office->statusText(), QStringLiteral("已替换 2 处"));
    QCOMPARE(editor.activeDocument()->toPlainText(),
             QStringLiteral("One beta X\nBeta X BETA\n"));
    editor.flushPendingEdits();
    QVERIFY(!edited.isEmpty());
    QCOMPARE(edited.last(), editor.activeDocument()->toPlainText());
    QCOMPARE(richDocumentOf(editor)->toPlainText(), richBefore);
    editor.activeDocument()->undo();
    QVERIFY(editor.activeDocument()
                ->toPlainText()
                .contains(QStringLiteral("One beta Alpha")));
    editor.activeDocument()->redo();
    QVERIFY(editor.activeDocument()
                ->toPlainText()
                .contains(QStringLiteral("One beta X")));

    // Returning to the rich view renders the edited source.
    editor.setSourceMode(false);
    QVERIFY(!editor.isSourceMode());
    QCOMPARE(editor.activeDocument(), richDocumentOf(editor));
    QVERIFY(editor.activeDocument()
                ->toPlainText()
                .contains(QStringLiteral("One beta X")));
  }

  void sourceModeSearchActionsAndStatusStayUsable() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));

    Editor editor;
    editor.resize(900, 600);
    editor.edited = [](const QString &, const QString &) {};
    editor.show();
    QCoreApplication::processEvents();
    const QString body =
        QStringLiteral("Alpha beta Alpha\nBeta alpha BETA\n");
    editor.load(body, QString());
    auto *office = editor.officeWidget();
    QVERIFY(office);
    QVERIFY(!editor.isSourceMode());
    QVERIFY(office->isStatusVisible());
    QVERIFY(!office->isSearchVisible());
    office->showSearch();
    QVERIFY(office->isSearchVisible());
    auto actionByText = [office](const QString &text) {
      for (auto *action : office->findChildren<QAction *>())
        if (action->text() == text)
          return action;
      return static_cast<QAction *>(nullptr);
    };
    QVERIFY(actionByText(QStringLiteral("保存")));
    QVERIFY(actionByText(QStringLiteral("保存"))->isEnabled());

    editor.setSourceMode(true);
    QVERIFY(editor.isSourceMode());
    // Status line and search bar stay visible in source mode.
    QVERIFY(office->isStatusVisible());
    QVERIFY(office->isSearchVisible());
    // Only Find, Replace and the undo-limit action stay enabled,
    // in both the edit menu and the standard toolbar.
    QVERIFY(actionByText(QStringLiteral("查找"))->isEnabled());
    QVERIFY(actionByText(QStringLiteral("替换"))->isEnabled());
    QVERIFY(actionByText(QStringLiteral("撤销历史次数…"))->isEnabled());
    QVERIFY(!actionByText(QStringLiteral("保存"))->isEnabled());
    QVERIFY(!actionByText(QStringLiteral("剪切"))->isEnabled());
    QVERIFY(!actionByText(QStringLiteral("定位到段落…"))->isEnabled());
    for (auto *action : editor.toolbars().at(0)->actions()) {
      if (action->isSeparator())
        continue;
      const bool kept = action->text() == QStringLiteral("查找") ||
                        action->text() == QStringLiteral("替换");
      QVERIFY2(action->isEnabled() == kept,
               qPrintable(action->text()));
    }
    auto menuByTitle = [office](const QString &title) {
      for (auto *menu : office->findChildren<QMenu *>())
        if (menu->title() == title)
          return menu;
      return static_cast<QMenu *>(nullptr);
    };
    QVERIFY(menuByTitle(QStringLiteral("文件(&F)")));
    QVERIFY(!menuByTitle(QStringLiteral("文件(&F)"))->isEnabled());
    QVERIFY(!menuByTitle(QStringLiteral("插入(&I)"))->isEnabled());
    QVERIFY(!menuByTitle(QStringLiteral("格式(&O)"))->isEnabled());
    QVERIFY(!menuByTitle(QStringLiteral("工具(&T)"))->isEnabled());
    QVERIFY(!menuByTitle(QStringLiteral("表格(&A)"))->isEnabled());
    QVERIFY(menuByTitle(QStringLiteral("编辑(&E)"))->isEnabled());
    for (auto *action : menuByTitle(QStringLiteral("编辑(&E)"))->actions()) {
      if (action->isSeparator())
        continue;
      const bool kept = action->text() == QStringLiteral("查找") ||
                        action->text() == QStringLiteral("替换") ||
                        action->text() == QStringLiteral("撤销历史次数…");
      QVERIFY2(action->isEnabled() == kept,
               qPrintable(action->text()));
    }
    // The status line follows the source cursor (paragraph,
    // column, character count, selection).
    // (The source text itself is whatever the rich round trip
    // serialized, so expectations are derived from the source
    // document rather than the originally loaded body.)
    auto expectedStatus = [&editor, office] {
      const auto cursor = editor.activeCursor();
      return QString("  第 %1 段    第 %2 列    %3 字符%4")
          .arg(cursor.blockNumber() + 1)
          .arg(cursor.positionInBlock() + 1)
          .arg(editor.activeDocument()->characterCount() - 1)
          .arg(cursor.hasSelection()
                   ? QString("    已选 %1 字符")
                         .arg(cursor.selectionEnd() - cursor.selectionStart())
                   : "");
    };
    // Already refreshed at the moment of the switch, before any
    // cursor movement in the source editor.
    QCOMPARE(office->statusText(), expectedStatus());
    setActivePosition(editor, 19);
    QCoreApplication::processEvents();
    QCOMPARE(office->statusText(), expectedStatus());
    {
      QTextCursor cursor(editor.activeDocument());
      cursor.setPosition(17);
      cursor.setPosition(22, QTextCursor::KeepAnchor);
      editor.setActiveCursor(cursor);
    }
    QCoreApplication::processEvents();
    QCOMPARE(office->statusText(), expectedStatus());
    QVERIFY(office->statusText().contains(QStringLiteral("已选 5 字符")));
    // Find works from the source mode action.
    setActivePosition(editor, 0);
    office->setMatchCase(true);
    office->setSearchText(QStringLiteral("Beta"));
    QVERIFY(actionByText(QStringLiteral("查找")));
    actionByText(QStringLiteral("查找"))->trigger();
    QVERIFY(office->isSearchVisible());
    office->runFind(false);
    QCOMPARE(editor.activeCursor().selectedText(),
             QStringLiteral("Beta"));

    // Back in rich mode the other actions are enabled again, but
    // undo/redo keep their real (unavailable) state: this document
    // has no undo steps, so both stay disabled.
    editor.setSourceMode(false);
    QVERIFY(!editor.isSourceMode());
    QVERIFY(office->isStatusVisible());
    QVERIFY(actionByText(QStringLiteral("保存"))->isEnabled());
    QVERIFY(actionByText(QStringLiteral("剪切"))->isEnabled());
    QVERIFY(actionByText(QStringLiteral("定位到段落…"))->isEnabled());
    QVERIFY(menuByTitle(QStringLiteral("文件(&F)"))->isEnabled());
    auto standardByText = [&editor](const QString &text) {
      for (auto *action : editor.toolbars().at(0)->actions())
        if (action->text() == text)
          return action;
      return static_cast<QAction *>(nullptr);
    };
    QVERIFY(standardByText(QStringLiteral("撤销")));
    QVERIFY(!standardByText(QStringLiteral("撤销"))->isEnabled());
    QVERIFY(standardByText(QStringLiteral("重做")));
    QVERIFY(!standardByText(QStringLiteral("重做"))->isEnabled());
  }

  void tableWidthsSurviveSavedRoundTrips() {
    auto widthsOf = [](QTextDocument *doc, int index) {
      return Markdown::widths(Markdown::tables(doc).at(index));
    };
    QTextDocument doc;
    Markdown::read(&doc,
                   "| A | B | C |\n|---|---|---|\n| 1 | 2 | 3 |\n\n"
                   "| D | E |\n|---|---|\n| 4 | 5 |\n\n"
                   "<!--guidance-tables:[[5,100,201,77],[3,50,60]]-->\n");
    QCOMPARE(widthsOf(&doc, 0), QList<int>({100, 201, 77}));
    QCOMPARE(widthsOf(&doc, 1), QList<int>({50, 60}));

    // Repeated Markdown save/reload cycles reproduce the widths
    // exactly instead of drifting a pixel or two each time.
    QString markdown = Markdown::write(&doc);
    for (int i = 0; i < 3; ++i) {
      QTextDocument next;
      Markdown::read(&next, markdown);
      QCOMPARE(widthsOf(&next, 0), QList<int>({100, 201, 77}));
      QCOMPARE(widthsOf(&next, 1), QList<int>({50, 60}));
      markdown = Markdown::write(&next);
    }
    // The rich representation, which the editor loads preferentially,
    // is just as stable.
    QString rich = RichDocument::write(&doc);
    for (int i = 0; i < 3; ++i) {
      QTextDocument next;
      QVERIFY(RichDocument::read(&next, rich));
      QCOMPARE(widthsOf(&next, 0), QList<int>({100, 201, 77}));
      QCOMPARE(widthsOf(&next, 1), QList<int>({50, 60}));
      rich = RichDocument::write(&next);
    }

    // A table with no stored widths stays automatic (zero widths).
    QTextDocument automatic;
    Markdown::read(&automatic,
                   "| A | B |\n|---|---|\n| 1 | 2 |\n");
    QCOMPARE(widthsOf(&automatic, 0), QList<int>({0, 0}));
    QTextDocument automaticReloaded;
    Markdown::read(&automaticReloaded, Markdown::write(&automatic));
    QCOMPARE(widthsOf(&automaticReloaded, 0), QList<int>({0, 0}));
    QCOMPARE(Markdown::tables(&automaticReloaded).at(0)->columns(), 2);

    // Erroneous stored widths keep the existing parser bounds:
    // oversized values clamp to 4000, non-numbers and negatives to 0.
    QTextDocument malformed;
    Markdown::read(&malformed,
                   "| A | B | C |\n|---|---|---|\n| 1 | 2 | 3 |\n\n"
                   "<!--guidance-tables:[[0,999999,\"wide\",-3]]-->\n");
    QCOMPARE(widthsOf(&malformed, 0), QList<int>({4000, 0, 0}));
  }

  void tableColumnInsertDeleteKeepsWidths() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));

    Editor editor;
    // The edited callback must be in place before the editor is
    // shown: showing may already emit textChanged.
    QStringList edited;
    editor.edited = [&edited](const QString &body, const QString &) {
      edited << body;
    };
    editor.resize(1600, 700);
    editor.show();
    QCoreApplication::processEvents();
    editor.load("| A | B | C |\n|---|---|---|\n| 1 | 2 | 3 |\n\n"
                "<!--guidance-tables:[[5,100,200,300]]-->\n",
                QString());
    auto *doc = richDocumentOf(editor);
    QVERIFY(doc);
    QVERIFY(doc->textWidth() > 1100);
    QCOMPARE(Markdown::widths(Markdown::tables(doc).at(0)),
             QList<int>({100, 200, 300}));

    auto *tableTools = editor.contextToolbars().at(0);
    auto widthsNow = [&doc] {
      return Markdown::widths(Markdown::tables(doc).at(0));
    };
    auto putCursorInCell = [&editor, doc](int row, int col) {
      auto *table = Markdown::tables(doc).at(0);
      editor.setActiveCursor(table->cellAt(row, col).firstCursorPosition());
    };
    auto trigger = [&tableTools](const QString &name) {
      for (auto *action : tableTools->actions())
        if (action->text() == name) {
          action->trigger();
          return true;
        }
      return false;
    };

    putCursorInCell(0, 1);
    QVERIFY(trigger(QStringLiteral("右侧插列")));
    QCOMPARE(widthsNow(), QList<int>({100, 200, 200, 300}));
    putCursorInCell(0, 0);
    QVERIFY(trigger(QStringLiteral("左侧插列")));
    QCOMPARE(widthsNow(), QList<int>({100, 100, 200, 200, 300}));
    putCursorInCell(1, 2);
    QVERIFY(trigger(QStringLiteral("下方插行")));
    QCOMPARE(widthsNow(), QList<int>({100, 100, 200, 200, 300}));
    QCOMPARE(Markdown::tables(doc).at(0)->rows(), 3);
    putCursorInCell(0, 1);
    QVERIFY(trigger(QStringLiteral("删列")));
    QCOMPARE(widthsNow(), QList<int>({100, 200, 200, 300}));
    putCursorInCell(0, 2);
    QVERIFY(trigger(QStringLiteral("删列")));
    QCOMPARE(widthsNow(), QList<int>({100, 200, 300}));

    // Repeated insert/delete cycles return to the exact original
    // widths; no rounding error accumulates.
    for (int i = 0; i < 3; ++i) {
      putCursorInCell(0, 0);
      QVERIFY(trigger(QStringLiteral("右侧插列")));
      QCOMPARE(widthsNow(), QList<int>({100, 100, 200, 300}));
      putCursorInCell(0, 1);
      QVERIFY(trigger(QStringLiteral("删列")));
      QCOMPARE(widthsNow(), QList<int>({100, 200, 300}));
      putCursorInCell(0, 0);
      QVERIFY(trigger(QStringLiteral("下方插行")));
      QCOMPARE(widthsNow(), QList<int>({100, 200, 300}));
      putCursorInCell(1, 0);
      QVERIFY(trigger(QStringLiteral("删行")));
      QCOMPARE(widthsNow(), QList<int>({100, 200, 300}));
    }
    QVERIFY(!edited.isEmpty());
    QVERIFY(Markdown::write(doc).contains(
        QStringLiteral("[5,100,200,300]")));
  }

  void tableFitWidthsOnlyShrinksOverWideTables() {
    // Within the available width nothing is touched, not even widths
    // below the readable minimum or automatic (zero) columns.
    QCOMPARE(Markdown::fitTableWidths({100, 200, 300}, 600),
             QList<int>({100, 200, 300}));
    QCOMPARE(Markdown::fitTableWidths({100, 200, 300}, 601),
             QList<int>({100, 200, 300}));
    QCOMPARE(Markdown::fitTableWidths({20, 20}, 100),
             QList<int>({20, 20}));
    QCOMPARE(Markdown::fitTableWidths({0, 0, 0}, 10),
             QList<int>({0, 0, 0}));
    QCOMPARE(Markdown::fitTableWidths({}, 100), QList<int>());
    QCOMPARE(Markdown::fitTableWidths({100, 200}, 0),
             QList<int>({100, 200}));

    // Over-wide tables shrink proportionally to exactly the
    // available width, respecting the minimum column width.
    const QList<int> fitted = Markdown::fitTableWidths({100, 200, 300}, 300);
    QCOMPARE(fitted.size(), 3);
    int sum = 0;
    for (int w : fitted) {
      QVERIFY(w >= 30);
      sum += w;
    }
    QCOMPARE(sum, 300);
    QVERIFY(fitted.at(0) < fitted.at(1));
    QVERIFY(fitted.at(1) < fitted.at(2));
    QVERIFY(qAbs(fitted.at(0) - 50) <= 12);
    QVERIFY(qAbs(fitted.at(1) - 100) <= 12);
    QVERIFY(qAbs(fitted.at(2) - 150) <= 12);

    QCOMPARE(Markdown::fitTableWidths({200}, 100), QList<int>({100}));
    QCOMPARE(Markdown::fitTableWidths({100, 200, 300}, 90),
             QList<int>({30, 30, 30}));
    // Below three minimum widths the minimum wins instead of
    // squeezing columns under the readable floor.
    QCOMPARE(Markdown::fitTableWidths({100, 200, 300}, 60),
             QList<int>({30, 30, 30}));
    // An automatic column in an over-wide mixed table materializes
    // at the average width before proportional shrinking.
    QCOMPARE(Markdown::fitTableWidths({0, 300}, 150),
             QList<int>({75, 75}));
  }

  void overWideTableFitsEditorWidthOnLoadResizeAndInsert() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));

    Editor editor;
    editor.edited = [](const QString &, const QString &) {};
    editor.resize(1200, 700);
    editor.show();
    QCoreApplication::processEvents();
    auto *doc = richDocumentOf(editor);
    QVERIFY(doc);

    // A table that fits keeps its stored widths untouched on load.
    editor.load("| A | B |\n|---|---|\n| 1 | 2 |\n\n"
                "<!--guidance-tables:[[5,50,60]]-->\n",
                QString());
    const int wideAvailable = qRound(doc->textWidth());
    QVERIFY(wideAvailable >= 200);
    QCOMPARE(Markdown::widths(Markdown::tables(doc).at(0)),
             QList<int>({50, 60}));

    // A table twice the available width is compressed on load to
    // fit, keeping every column at or above the minimum, while its
    // stored original widths stay untouched.
    const QString overWide =
        QStringLiteral("| A | B |\n|---|---|\n| 1 | 2 |\n\n"
                       "<!--guidance-tables:[[5,%1,%1]]-->\n")
            .arg(wideAvailable);
    editor.load(overWide, QString());
    QList<int> widths = Markdown::widths(Markdown::tables(doc).at(0));
    QCOMPARE(widths.size(), 2);
    for (int w : widths)
      QVERIFY(w >= 30);
    QVERIFY(widths.at(0) + widths.at(1) <= wideAvailable);
    QVERIFY(qAbs(widths.at(0) - widths.at(1)) <= 1);
    QTRY_COMPARE(Markdown::storedWidths(Markdown::tables(doc).at(0)),
                 QList<int>({wideAvailable, wideAvailable}));
    QVERIFY(doc->toPlainText().contains(QStringLiteral("1")));

    // Narrowing the window compresses the display further; the
    // stored originals are unchanged, and widening again restores
    // the display to exactly the original widths.
    editor.resize(500, 700);
    QCoreApplication::processEvents();
    const int narrowAvailable = qRound(doc->textWidth());
    widths = Markdown::widths(Markdown::tables(doc).at(0));
    for (int w : widths)
      QVERIFY(w >= 30);
    QVERIFY(widths.at(0) + widths.at(1) <= qMax(narrowAvailable, 60));
    QCOMPARE(Markdown::storedWidths(Markdown::tables(doc).at(0)),
             QList<int>({wideAvailable, wideAvailable}));

    // Back at the wide width the display is fitted to it again
    // (the originals total twice that width, so they still do not
    // fit), and widening far beyond it restores the exact originals.
    editor.resize(1200, 700);
    QCoreApplication::processEvents();
    QCOMPARE(Markdown::widths(Markdown::tables(doc).at(0)),
             Markdown::fitTableWidths(
                 QList<int>({wideAvailable, wideAvailable}), wideAvailable));
    QCOMPARE(Markdown::storedWidths(Markdown::tables(doc).at(0)),
             QList<int>({wideAvailable, wideAvailable}));

    editor.resize(2800, 700);
    QCoreApplication::processEvents();
    QVERIFY(qRound(doc->textWidth()) >= 2 * wideAvailable - 400);
    QCOMPARE(Markdown::widths(Markdown::tables(doc).at(0)),
             Markdown::storedWidths(Markdown::tables(doc).at(0)));
    QCOMPARE(Markdown::storedWidths(Markdown::tables(doc).at(0)),
             QList<int>({wideAvailable, wideAvailable}));

    // Inserting a column into a fitted table at narrow width keeps
    // the result inside the available width.
    editor.resize(500, 700);
    QCoreApplication::processEvents();
    const int insertAvailable = qRound(doc->textWidth());
    auto *tableTools = editor.contextToolbars().at(0);
    editor.setActiveCursor(
        Markdown::tables(doc).at(0)->cellAt(0, 0).firstCursorPosition());
    bool triggered = false;
    for (auto *action : tableTools->actions())
      if (action->text() == QStringLiteral("右侧插列")) {
        action->trigger();
        triggered = true;
        break;
      }
    QVERIFY(triggered);
    widths = Markdown::widths(Markdown::tables(doc).at(0));
    QCOMPARE(widths.size(), 3);
    int sum = 0;
    for (int w : widths) {
      QVERIFY(w >= 30);
      sum += w;
    }
    QVERIFY(sum <= qMax(insertAvailable, 90));
    // The insert recorded the edited (pre-fit) widths as the new
    // originals at the original scale: the inserted column copies
    // the stored width of its neighbour, not the fitted display one.
    QCOMPARE(Markdown::storedWidths(Markdown::tables(doc).at(0)),
             QList<int>({wideAvailable, wideAvailable, wideAvailable}));
  }

  void tableFittingDoesNotDirtyUndoOrEdited() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));

    Editor editor;
    QStringList edited;
    editor.edited = [&edited](const QString &body, const QString &) {
      edited << body;
    };
    editor.resize(1200, 700);
    editor.show();
    QCoreApplication::processEvents();
    auto *doc = richDocumentOf(editor);
    QVERIFY(doc);
    const int wideAvailable = qRound(doc->textWidth());
    QVERIFY(wideAvailable >= 200);
    editor.load(QStringLiteral("| A | B |\n|---|---|\n| 1 | 2 |\n\n"
                               "<!--guidance-tables:[[5,%1,%1]]-->\n")
                    .arg(wideAvailable),
                QString());
    QCoreApplication::processEvents();
    const int stepsAfterLoad = doc->availableUndoSteps();
    const bool modifiedAfterLoad = doc->isModified();
    edited.clear();

    editor.resize(500, 700);
    QCoreApplication::processEvents();
    QCOMPARE(doc->availableUndoSteps(), stepsAfterLoad);
    QCOMPARE(doc->isModified(), modifiedAfterLoad);
    QVERIFY(edited.isEmpty());
    QVERIFY(Markdown::widths(Markdown::tables(doc).at(0)).at(0) <
            wideAvailable);

    editor.resize(2800, 700);
    QCoreApplication::processEvents();
    QCOMPARE(doc->availableUndoSteps(), stepsAfterLoad);
    QCOMPARE(doc->isModified(), modifiedAfterLoad);
    QVERIFY(edited.isEmpty());
    QCOMPARE(Markdown::widths(Markdown::tables(doc).at(0)),
             QList<int>({wideAvailable, wideAvailable}));
  }

  void tableDragInFittedStateKeepsOriginalScale() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));

    Editor editor;
    editor.edited = [](const QString &, const QString &) {};
    editor.resize(1200, 700);
    editor.show();
    QCoreApplication::processEvents();
    auto *doc = richDocumentOf(editor);
    QVERIFY(doc);
    const int wideAvailable = qRound(doc->textWidth());
    QVERIFY(wideAvailable >= 200);
    editor.load(QStringLiteral("| A | B |\n|---|---|\n| 1 | 2 |\n\n"
                               "<!--guidance-tables:[[5,%1,%1]]-->\n")
                    .arg(wideAvailable),
                QString());
    editor.resize(500, 700);
    QCoreApplication::processEvents();
    auto *table = Markdown::tables(doc).at(0);
    QVERIFY(table);
    QCOMPARE(Markdown::storedWidths(table),
             QList<int>({wideAvailable, wideAvailable}));
    const int narrowAvailable = qRound(doc->textWidth());
    QVERIFY(narrowAvailable < 2 * wideAvailable);

    auto *page =
        static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    const int pad = qRound(table->format().cellPadding());
    const QPoint boundary(
        page->cursorRect(table->cellAt(0, 1).firstCursorPosition()).left() -
            pad,
        page->cursorRect(table->cellAt(0, 0).firstCursorPosition())
            .center()
            .y());
    QTest::mousePress(page->viewport(), Qt::LeftButton, Qt::NoModifier,
                      boundary);
    QTest::mouseMove(page->viewport(), QPoint(boundary.x() + 24, boundary.y()));
    QTest::mouseRelease(page->viewport(), Qt::LeftButton, Qt::NoModifier,
                        QPoint(boundary.x() + 24, boundary.y()));
    QCoreApplication::processEvents();

    // The drag moved the boundary at original scale: the pair
    // total is preserved and the left column grew well beyond the
    // 24 display pixels dragged (scaled by original/display).
    const QList<int> stored = Markdown::storedWidths(table);
    QCOMPARE(stored.size(), 2);
    QCOMPARE(stored.at(0) + stored.at(1), 2 * wideAvailable);
    QVERIFY(stored.at(0) > wideAvailable + 24);
    const QList<int> display = Markdown::widths(table);
    QVERIFY(display.at(0) + display.at(1) <= narrowAvailable + 2);
  }

  void tableOriginalWidthsSurviveSerializationPaths() {
    // Unit level: tokens round-trip, storedWidths prefers the
    // originals, and applyConstraints only touches width data.
    {
      QTextDocument doc;
      Markdown::read(&doc, "| A | B |\n|---|---|\n| 1 | 2 |\n\n"
                           "<!--guidance-tables:[[5,120,0]]-->\n");
      auto *table = Markdown::tables(&doc).at(0);
      Markdown::setOriginalConstraints(
          table, Markdown::constraintsFromWidths({120, 0}, 2));
      QCOMPARE(Markdown::storedWidths(table), QList<int>({120, 0}));
      QCOMPARE(Markdown::originalConstraints(table).size(), 2);
      QCOMPARE(Markdown::originalConstraints(table).at(0).type(),
               QTextLength::FixedLength);
      QCOMPARE(Markdown::originalConstraints(table).at(0).rawValue(), 120.0);
      QCOMPARE(Markdown::originalConstraints(table).at(1).type(),
               QTextLength::PercentageLength);
      Markdown::applyConstraints(
          table, Markdown::constraintsFromWidths({60, 60}, 2));
      QCOMPARE(Markdown::widths(table), QList<int>({60, 60}));
      QCOMPARE(Markdown::storedWidths(table), QList<int>({120, 0}));
      QVERIFY(Markdown::write(&doc).contains(
          QStringLiteral("[5,120,0]")));
      Markdown::restoreTableWidths(&doc);
      QCOMPARE(Markdown::widths(table), QList<int>({120, 0}));
    }

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    struct RestoreDir {
      explicit RestoreDir(QString value) : saved(std::move(value)) {}
      ~RestoreDir() { dataDirectory() = saved; }
      QString saved;
    };
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));

    Editor editor;
    editor.edited = [](const QString &, const QString &) {};
    editor.resize(1200, 700);
    editor.show();
    QCoreApplication::processEvents();
    auto *doc = richDocumentOf(editor);
    QVERIFY(doc);
    const int wideAvailable = qRound(doc->textWidth());
    QVERIFY(wideAvailable >= 200);
    editor.load(QStringLiteral("| A | B |\n|---|---|\n| 1 | 2 |\n\n"
                               "<!--guidance-tables:[[5,%1,%1]]-->\n")
                    .arg(wideAvailable),
                QString());
    editor.resize(500, 700);
    QCoreApplication::processEvents();
    auto *table = Markdown::tables(doc).at(0);
    QVERIFY(table);
    const QList<int> originals{wideAvailable, wideAvailable};
    QCOMPARE(Markdown::storedWidths(table), originals);
    // The live display is fitted, narrower than the originals.
    const QList<int> display = Markdown::widths(table);
    QVERIFY(display.at(0) + display.at(1) <
            originals.at(0) + originals.at(1));

    // Markdown path: the sizes comment carries the originals even
    // though the display is fitted, without mutating the live doc.
    QVERIFY(Markdown::write(doc)
                .contains(QStringLiteral("[5,%1,%1]").arg(wideAvailable)));
    QCOMPARE(Markdown::widths(table), display);

    // Rich path: writing the fitted live document restores the
    // originals into the stored HTML.
    {
      QTextDocument restored;
      QVERIFY(RichDocument::read(&restored, RichDocument::write(doc)));
      QCOMPARE(Markdown::widths(Markdown::tables(&restored).at(0)),
               originals);
      QCOMPARE(Markdown::storedWidths(Markdown::tables(&restored).at(0)),
               originals);
    }
    // Export path: the cleaned clone (office.h) restores widths
    // before every format is written from it.
    {
      std::unique_ptr<QTextDocument> cleaned(doc->clone());
      Markdown::stripInvalidImages(cleaned.get());
      Markdown::stripMonoSpacing(cleaned.get());
      Markdown::restoreTableWidths(cleaned.get());
      QCOMPARE(Markdown::widths(Markdown::tables(cleaned.get()).at(0)),
               originals);
      QVERIFY(Markdown::write(cleaned.get())
                  .contains(QStringLiteral("[5,%1,%1]").arg(wideAvailable)));
    }
    // Clipboard path: the Guidance payload goes through
    // RichDocument::write, so it carries the originals too.
    {
      auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
      QVERIFY(page);
      QTextCursor all(doc);
      all.select(QTextCursor::Document);
      editor.setActiveCursor(all);
      page->copyRich();
      QCoreApplication::processEvents();
      const auto *mime = QApplication::clipboard()->mimeData();
      if (!mime ||
          !mime->hasFormat(QStringLiteral("application/x-guidance-rich")))
        QSKIP("native clipboard unavailable in this environment");
      QTextDocument restored;
      QVERIFY(RichDocument::read(
          &restored,
          QString::fromUtf8(mime->data(
              QStringLiteral("application/x-guidance-rich")))));
      QCOMPARE(Markdown::widths(Markdown::tables(&restored).at(0)),
               originals);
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

  void diaryStoreRoundTripStaleAndUntracked() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // An entry file this session never loaded (e.g. created after a
    // restored backup): saves must leave it alone and count it.
    QVERIFY(writeEntryFile(dir.path(), "untracked.json",
                           QStringLiteral("keep me")));
    DiaryStore store(dir.path());
    QTreeWidget tree;
    auto *root = tree.invisibleRootItem();
    auto *alpha =
        DiaryStore::createEntry(root, QStringLiteral("关于 Alpha"),
                                QStringLiteral("body-a"));
    alpha->setData(0, Rich, QStringLiteral("<p>a</p>"));
    auto *child = DiaryStore::createEntry(alpha, QStringLiteral("Child"),
                                          QStringLiteral("body-child"));
    child->setData(0, Rich, QStringLiteral("<p>child</p>"));
    auto *beta = DiaryStore::createEntry(root, QStringLiteral("Beta"),
                                         QStringLiteral("body-b"));
    DiaryStore::SaveStats stats;
    QString error;
    QVERIFY2(store.save(root, &stats, &error), qPrintable(error));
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

    // Round trip through a fresh store and tree.
    DiaryStore store2(dir.path());
    QTreeWidget tree2;
    QVERIFY2(store2.loadIndexFile(tree2.invisibleRootItem(), &error),
             qPrintable(error));
    auto *root2 = tree2.invisibleRootItem();
    QCOMPARE(root2->childCount(), 2);
    QCOMPARE(root2->child(0)->text(0), QStringLiteral("关于 Alpha"));
    QCOMPARE(root2->child(0)->data(0, Body).toString(),
             QStringLiteral("body-a"));
    QCOMPARE(root2->child(0)->data(0, Rich).toString(),
             QStringLiteral("<p>a</p>"));
    QCOMPARE(root2->child(0)->childCount(), 1);
    QCOMPARE(root2->child(0)->child(0)->data(0, Body).toString(),
             QStringLiteral("body-child"));

    // Renaming writes the new file and deletes the stale tracked
    // one; deleting the child does the same; the untracked file and
    // the untouched entry survive.
    beta->setText(0, QStringLiteral("Gamma"));
    auto *taken = alpha->takeChild(0);
    delete taken;
    QVERIFY2(store.save(root, &stats, &error), qPrintable(error));
    QVERIFY(!QFile::exists(QDir(dir.path()).filePath("entries/Beta.json")));
    QVERIFY(!QFile::exists(QDir(dir.path()).filePath("entries/Child.json")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("entries/Gamma.json")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("entries/Alpha.json")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("entries/untracked.json")));
    QCOMPARE(store.countUntrackedEntryFiles(), 1);

    DiaryStore store3(dir.path());
    QTreeWidget tree3;
    QVERIFY2(store3.loadIndexFile(tree3.invisibleRootItem(), &error),
             qPrintable(error));
    QCOMPARE(tree3.invisibleRootItem()->childCount(), 2);
    QCOMPARE(tree3.invisibleRootItem()->child(0)->childCount(), 0);
  }

  void diaryStoreBackupRotationAndRecovery() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    DiaryStore store(dir.path());
    QTreeWidget tree;
    auto *root = tree.invisibleRootItem();
    DiaryStore::createEntry(root, QStringLiteral("Alpha"),
                            QStringLiteral("body-a"));
    DiaryStore::createEntry(root, QStringLiteral("Beta"),
                            QStringLiteral("body-b"));
    QString error;
    QVERIFY2(store.save(root, nullptr, &error), qPrintable(error));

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
    QTreeWidget tree2;
    QString failure;
    QVERIFY(!store2.loadIndexFile(tree2.invisibleRootItem(), &failure));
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
    QVERIFY(!store2.loadIndexFile(tree2.invisibleRootItem(), badBackup,
                                  &failure));
    QVERIFY(QFile::exists(store.indexPath()));

    // The newest good backup loads; only then may the corrupt index
    // be moved aside, contents intact.
    QTreeWidget tree3;
    QVERIFY2(store2.loadIndexFile(tree3.invisibleRootItem(), newest,
                                  &failure),
             qPrintable(failure));
    QCOMPARE(tree3.invisibleRootItem()->childCount(), 2);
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
    QTreeWidget tree4;
    QVERIFY(store3.rebuildFromEntries(tree4.invisibleRootItem()));
    QCOMPARE(tree4.invisibleRootItem()->childCount(), 2);
    QCOMPARE(store3.countUntrackedEntryFiles(), 0);
    QVERIFY(!store3.rebuildFromEntries(nullptr));
  }

  void diaryStoreWritesOnlyChangedEntries() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    DiaryStore store(dir.path());
    QTreeWidget tree;
    auto *root = tree.invisibleRootItem();
    auto *alpha = DiaryStore::createEntry(root, QStringLiteral("Alpha"),
                                          QStringLiteral("body-a"));
    auto *beta = DiaryStore::createEntry(root, QStringLiteral("Beta"),
                                         QStringLiteral("body-b"));
    DiaryStore::createEntry(root, QStringLiteral("Gamma"),
                            QStringLiteral("body-c"));
    DiaryStore::SaveStats stats;
    QString error;
    QVERIFY2(store.save(root, &stats, &error), qPrintable(error));
    QCOMPARE(stats.entriesWritten, 3);
    QCOMPARE(stats.entriesSkipped, 0);
    QVERIFY(stats.bytesWritten > 0);
    QCOMPARE(store.cachedEntryCount(), 3);

    // Unchanged: nothing rewritten, index still written.
    QVERIFY2(store.save(root, &stats, &error), qPrintable(error));
    QCOMPARE(stats.entriesWritten, 0);
    QCOMPARE(stats.entriesSkipped, 3);
    QCOMPARE(stats.bytesWritten, qint64(0));

    // One changed entry: only it is written.
    beta->setData(0, Body, QStringLiteral("body-b2"));
    QVERIFY2(store.save(root, &stats, &error), qPrintable(error));
    QCOMPARE(stats.entriesWritten, 1);
    QCOMPARE(stats.entriesSkipped, 2);

    // Rename: new file written, old tracked file and its cache entry gone.
    beta->setText(0, QStringLiteral("Beta2"));
    QVERIFY2(store.save(root, &stats, &error), qPrintable(error));
    QCOMPARE(stats.entriesWritten, 1);
    QVERIFY(!QFile::exists(QDir(dir.path()).filePath("entries/Beta.json")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("entries/Beta2.json")));
    QCOMPARE(store.cachedEntryCount(), 3);

    // Delete Gamma: no writes, stale file and cache entry removed.
    auto *gamma = root->child(2);
    root->takeChild(2);
    delete gamma;
    QVERIFY2(store.save(root, &stats, &error), qPrintable(error));
    QCOMPARE(stats.entriesWritten, 0);
    QCOMPARE(stats.entriesSkipped, 2);
    QVERIFY(!QFile::exists(QDir(dir.path()).filePath("entries/Gamma.json")));
    QCOMPARE(store.cachedEntryCount(), 2);

    // A fresh store prefills the cache from canonical on-disk
    // bytes, so its first save rewrites nothing; an externally
    // deleted entry file is rewritten despite the cache hit.
    DiaryStore store2(dir.path());
    QTreeWidget tree2;
    QVERIFY2(store2.loadIndexFile(tree2.invisibleRootItem(), &error),
             qPrintable(error));
    QCOMPARE(store2.cachedEntryCount(), 2);
    QVERIFY2(store2.save(tree2.invisibleRootItem(), &stats, &error),
             qPrintable(error));
    QCOMPARE(stats.entriesWritten, 0);
    QCOMPARE(stats.entriesSkipped, 2);
    QVERIFY(QFile::remove(QDir(dir.path()).filePath("entries/Alpha.json")));
    QVERIFY2(store2.save(tree2.invisibleRootItem(), &stats, &error),
             qPrintable(error));
    QCOMPARE(stats.entriesWritten, 1);
    QCOMPARE(stats.entriesSkipped, 1);
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("entries/Alpha.json")));

    // A failed entry write must not pollute the cache: after the
    // blocker (a directory squatting on the target path) is
    // removed, the entry is written, not skipped.
    auto *delta = DiaryStore::createEntry(tree2.invisibleRootItem(),
                                          QStringLiteral("Delta"),
                                          QStringLiteral("body-d"));
    Q_UNUSED(delta);
    QVERIFY(QDir(dir.path()).mkpath("entries/Delta.json"));
    QVERIFY(!store2.save(tree2.invisibleRootItem(), &stats, &error));
    QCOMPARE(store2.cachedEntryCount(), 2);
    QVERIFY(QDir(dir.path()).rmdir(QStringLiteral("entries/Delta.json")));
    QVERIFY2(store2.save(tree2.invisibleRootItem(), &stats, &error),
             qPrintable(error));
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
      QTreeWidget tree;
      DiaryStore::createEntry(tree.invisibleRootItem(),
                              QStringLiteral("Alpha"),
                              QStringLiteral("body"));
      QString error;
      QVERIFY2(store.save(tree.invisibleRootItem(), nullptr, &error),
               qPrintable(error));
      QCOMPARE(countBackups(dir.path()), 0);
      QVERIFY2(store.save(tree.invisibleRootItem(), nullptr, &error),
               qPrintable(error));
      QCOMPARE(countBackups(dir.path()), 1);
      QVERIFY2(store.save(tree.invisibleRootItem(), nullptr, &error),
               qPrintable(error));
      QCOMPARE(countBackups(dir.path()), 1);
    }
  }

  void editorSerializationIsDebouncedAndFlushed() {
    Editor editor;
    editor.resize(900, 600);
    QStringList bodies, riches;
    editor.edited = [&bodies, &riches](const QString &body,
                                       const QString &rich) {
      bodies << body;
      riches << rich;
    };
    editor.load(QStringLiteral("hello"), QString());
    QVERIFY(bodies.isEmpty());

    auto appendActive = [&editor](const QString &text) {
      QTextCursor cursor(editor.activeDocument());
      cursor.movePosition(QTextCursor::End);
      cursor.insertText(text);
      editor.setActiveCursor(cursor);
    };

    // Typing does not serialize immediately; an explicit flush
    // delivers exactly one edited() with the current content.
    appendActive(QStringLiteral(" world"));
    QVERIFY(bodies.isEmpty());
    QVERIFY(editor.flushPendingEdits());
    QCOMPARE(bodies.size(), 1);
    QVERIFY(bodies.last().contains(QStringLiteral("hello world")));
    QVERIFY(riches.last().contains(QStringLiteral("hello world")));
    QVERIFY(!editor.flushPendingEdits());
    QCOMPARE(bodies.size(), 1);

    // The debounce timer delivers on its own after the interval.
    appendActive(QStringLiteral("!"));
    QVERIFY(bodies.size() == 1);
    QTest::qWait(250);
    QCOMPARE(bodies.size(), 2);
    QVERIFY(bodies.last().contains(QStringLiteral("hello world!")));

    // Switching to source flushes the rich edit first, so the
    // source view already contains it.
    appendActive(QStringLiteral("?"));
    QCOMPARE(bodies.size(), 2);
    editor.setSourceMode(true);
    QCOMPARE(bodies.size(), 3);
    QVERIFY(bodies.last().contains(QStringLiteral("hello world!?")));
    QVERIFY(editor.activeDocument()->toPlainText().contains(
        QStringLiteral("hello world!?")));

    // A source edit is flushed by switching back, and renders.
    appendActive(QStringLiteral(" src"));
    QCOMPARE(bodies.size(), 3);
    editor.setSourceMode(false);
    QCOMPARE(bodies.size(), 4);
    QVERIFY(bodies.last().contains(QStringLiteral("src")));
    QVERIFY(editor.activeDocument()->toPlainText().contains(
        QStringLiteral("src")));

    // Loading another entry flushes the outgoing edit first, then
    // replaces the document.
    appendActive(QStringLiteral(" last"));
    QCOMPARE(bodies.size(), 4);
    editor.load(QStringLiteral("fresh"), QString());
    QCOMPARE(bodies.size(), 5);
    QVERIFY(bodies.last().contains(QStringLiteral("last")));
    QCOMPARE(editor.activeDocument()->toPlainText().trimmed(),
             QStringLiteral("fresh"));
  }

  void assetCleanupSkipsLoadedEntryFiles() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkpath("entries"));
    // A loaded entry whose on-disk copy is unreadable garbage: it
    // is in the skip set, so cleanup must not read/parse it (its
    // references come from memory instead).
    {
      QFile loaded(QDir(dir.path()).filePath("entries/loaded.json"));
      QVERIFY(loaded.open(QIODevice::WriteOnly));
      QVERIFY(loaded.write("not json{") > 0);
    }
    QVERIFY(writeEntryFile(dir.path(), "untracked.json",
                           QStringLiteral("![x](assets/keep.png)")));
    QVERIFY(writeAssetFile(dir.path(), "keep.png"));
    QVERIFY(writeAssetFile(dir.path(), "inmem.png"));
    QVERIFY(writeAssetFile(dir.path(), "unused.png"));
    // Without the skip the corrupt loaded file fails the scan; with
    // it (matched case-insensitively) the scan succeeds, the
    // untracked reference and the in-memory reference protect
    // their assets, and only the unreferenced one is deleted.
    QSet<QString> refs;
    QVERIFY(!collectAssetRefsFromEntryFiles(dir.path(), refs));
    const QSet<QString> skip{QStringLiteral("Entries/LOADED.JSON")};
    refs.clear();
    QVERIFY(collectAssetRefsFromEntryFiles(dir.path(), refs, nullptr,
                                           &skip));
    QVERIFY(refs.contains(QStringLiteral("assets/keep.png")));
    QVERIFY(removeUnreferencedAssets(
        dir.path(), QSet<QString>{QStringLiteral("assets/inmem.png")},
        true, {}, skip));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/keep.png")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/inmem.png")));
    QVERIFY(!QFile::exists(QDir(dir.path()).filePath("assets/unused.png")));
  }

  void assetCleanupStillFailsOnUntrackedBadFileWhenSkippingLoaded() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkpath("entries"));
    {
      QFile loaded(QDir(dir.path()).filePath("entries/loaded.json"));
      QVERIFY(loaded.open(QIODevice::WriteOnly));
      QVERIFY(loaded.write("not json{") > 0);
      QFile bad(QDir(dir.path()).filePath("entries/bad.json"));
      QVERIFY(bad.open(QIODevice::WriteOnly));
      QVERIFY(bad.write("broken[") > 0);
    }
    QVERIFY(writeAssetFile(dir.path(), "victim.png"));
    QVERIFY(writeAssetFile(dir.path(), "stale.png"));
    const QSet<QString> skip{QStringLiteral("entries/loaded.json")};
    // The untracked bad file is not skipped: cleanup is skipped
    // entirely and deletes nothing.
    QVERIFY(!removeUnreferencedAssets(dir.path(), {}, true, {}, skip));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/victim.png")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/stale.png")));
  }

  void assetCleanupStillFailsOnUntrackedSymlinkWhenSkippingLoaded() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkpath("entries"));
    const QString target = QDir(dir.path()).filePath("outside.json");
    {
      QFile outside(target);
      QVERIFY(outside.open(QIODevice::WriteOnly));
      QVERIFY(outside.write("{}") > 0);
    }
    if (!createSymlinkFile(target,
                             QDir(dir.path()).filePath("entries/link.json")))
      QSKIP("cannot create symlinks on this platform");
    QVERIFY(writeAssetFile(dir.path(), "victim.png"));
    const QSet<QString> skip{QStringLiteral("entries/loaded.json")};
    QVERIFY(!removeUnreferencedAssets(dir.path(), {}, true, {}, skip));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/victim.png")));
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

  void markdownImageDestinationsRoundTrip() {
    auto imageNames = [](QTextDocument *doc) {
      QStringList names;
      for (auto b = doc->begin(); b.isValid(); b = b.next())
        for (auto it = b.begin(); !it.atEnd(); ++it) {
          const auto format = it.fragment().charFormat();
          if (format.isImageFormat())
            names << format.toImageFormat().name();
        }
      return names;
    };
    auto docWithImage = [](const QString &name) {
      auto doc = std::unique_ptr<QTextDocument>(new QTextDocument);
      QTextCursor cursor(doc.get());
      QTextImageFormat format;
      format.setName(name);
      format.setProperty(QTextFormat::ImageAltText, QStringLiteral("x"));
      format.setWidth(42);
      cursor.insertImage(format);
      return doc;
    };

    const QStringList names = {
        QStringLiteral("assets/plain.png"),
        QStringLiteral("assets/a b.png"),
        QStringLiteral("assets/a(b).png"),
        QStringLiteral("assets/a&b.png"),
        QStringLiteral("assets/照片.png"),
        QStringLiteral("assets/a b(c)&照片.png"),
        QStringLiteral("assets/a<b>.png"),
        QStringLiteral("assets/a%20b.png"),
    };
    for (const QString &name : names) {
      const auto doc = docWithImage(name);
      const QString written = Markdown::write(doc.get());
      QTextDocument back;
      Markdown::read(&back, written);
      QCOMPARE(imageNames(&back), QStringList{name});
      // The |42 size comment in the alt text still parses.
      double width = 0;
      for (auto b = back.begin(); b.isValid(); b = b.next())
        for (auto it = b.begin(); !it.atEnd(); ++it)
          if (it.fragment().charFormat().isImageFormat())
            width = it.fragment().charFormat().toImageFormat().width();
      QCOMPARE(width, 42.0);
    }

    // Simple names keep the historical plain form; spaces and
    // parentheses use angle brackets; '&' and non-ASCII stay raw.
    QVERIFY(Markdown::write(docWithImage(QStringLiteral("assets/plain.png")).get())
                .contains(QStringLiteral("![x|42](assets/plain.png)")));
    QVERIFY(Markdown::write(docWithImage(QStringLiteral("assets/a b.png")).get())
                .contains(QStringLiteral("](<assets/a b.png>)")));
    QVERIFY(Markdown::write(docWithImage(QStringLiteral("assets/a(b).png")).get())
                .contains(QStringLiteral("](<assets/a(b).png>)")));
    QVERIFY(Markdown::write(docWithImage(QStringLiteral("assets/a&b.png")).get())
                .contains(QStringLiteral("](assets/a&b.png)")));
    QVERIFY(Markdown::write(docWithImage(QStringLiteral("assets/照片.png")).get())
                .contains(QStringLiteral("](assets/照片.png)")));
    QVERIFY(Markdown::write(docWithImage(QStringLiteral("assets/a<b>.png")).get())
                .contains(QStringLiteral("](assets/a%3Cb%3E.png)")));

    // Legacy forms still read: a literal %20 file name stays
    // literal, angle destinations and percent fallbacks decode,
    // and the size comment keeps working throughout.
    auto readOne = [&imageNames](const QString &source) {
      QTextDocument doc;
      Markdown::read(&doc, source + QStringLiteral("\n"));
      return imageNames(&doc);
    };
    QCOMPARE(readOne(QStringLiteral("![x|42](assets/a%20b.png)")),
             QStringList{QStringLiteral("assets/a%20b.png")});
    QCOMPARE(readOne(QStringLiteral("![x](<assets/a b.png>)")),
             QStringList{QStringLiteral("assets/a b.png")});
    QCOMPARE(readOne(QStringLiteral("![x](assets/a%3Cb%3E.png)")),
             QStringList{QStringLiteral("assets/a<b>.png")});
    QCOMPARE(readOne(QStringLiteral("![x|7](assets/plain.png)")),
             QStringList{QStringLiteral("assets/plain.png")});
  }

  void monoRangeInvalidationKeepsSpacingCorrect() {
    WritingPage page;
    page.resize(900, 400);
    page.show();
    QCoreApplication::processEvents();
    auto *doc = page.document();
    QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (fixed.families().isEmpty())
      QSKIP("no fixed-pitch system font on this machine");
    fixed.setFixedPitch(true);
    fixed.setStyleHint(QFont::Monospace);
    fixed.setPointSizeF(12.0);
    doc->setDefaultFont(fixed);
    if (!(MonoMetrics::asciiAdvancePx(fixed) > 0) ||
        !(MonoMetrics::pixelsPerPointForFont(fixed) > 0))
      QSKIP("fixed-pitch font cannot be measured on this machine");

    doc->setPlainText(QStringLiteral("MM中MM\nplain中\n中x"));
    auto makeCodeBlock = [&doc, &fixed](int number) {
      const auto block = doc->findBlockByNumber(number);
      QTextCursor all(block);
      all.setPosition(block.position());
      all.setPosition(block.position() + block.length() - 1,
                      QTextCursor::KeepAnchor);
      QTextCharFormat codeFormat;
      codeFormat.setFontFamilies(fixed.families());
      codeFormat.setFontFixedPitch(true);
      all.setCharFormat(codeFormat);
      auto bf = block.blockFormat();
      bf.setProperty(QTextFormat::BlockCodeLanguage, QStringLiteral("cpp"));
      bf.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`"));
      QTextCursor cursor(block);
      cursor.setBlockFormat(bf);
    };
    makeCodeBlock(0);
    makeCodeBlock(2);
    doc->clearUndoRedoStacks();
    doc->setModified(false);
    page.applyMonoSpacing();
    QCoreApplication::processEvents();
    const int b0 = doc->findBlockByNumber(0).position();
    QVERIFY(charFormatAt(doc, b0 + 2).hasProperty(MonoMeta::CjkSpacing));
    QVERIFY(!charFormatAt(doc, doc->findBlockByNumber(1).position() + 5)
                 .hasProperty(MonoMeta::CjkSpacing));

    // Editing inside a code block: the pass is range-scheduled,
    // and the newly typed wide glyph gets its spacing.
    {
      QTextCursor cursor(doc);
      cursor.setPosition(b0 + 5);
      cursor.insertText(QStringLiteral("中"));
      QCoreApplication::processEvents();
      QVERIFY(charFormatAt(doc, b0 + 5).hasProperty(MonoMeta::CjkSpacing));
    }
    // Editing plain text stays unspaced.
    {
      const int b1 = doc->findBlockByNumber(1).position();
      QTextCursor cursor(doc);
      cursor.setPosition(b1 + 6);
      cursor.insertText(QStringLiteral("中"));
      QCoreApplication::processEvents();
      QVERIFY(!charFormatAt(doc, b1 + 6).hasProperty(MonoMeta::CjkSpacing));
    }
    // Switching the plain block to a code block (block-format
    // change) brings its wide glyphs under spacing.
    makeCodeBlock(1);
    QCoreApplication::processEvents();
    const int b1 = doc->findBlockByNumber(1).position();
    QVERIFY(charFormatAt(doc, b1 + 5).hasProperty(MonoMeta::CjkSpacing));
    QVERIFY(charFormatAt(doc, b1 + 6).hasProperty(MonoMeta::CjkSpacing));

    // Splitting a code block: the new block is processed too, and
    // blocks after it keep their (shifted) cached state.
    {
      QTextCursor cursor(doc);
      cursor.setPosition(b0 + 3);
      cursor.insertText(QStringLiteral("\n中"));
      QCoreApplication::processEvents();
      QCOMPARE(doc->blockCount(), 4);
      const int nb = doc->findBlockByNumber(1).position();
      QVERIFY(charFormatAt(doc, nb).hasProperty(MonoMeta::CjkSpacing));
      const int last = doc->findBlockByNumber(3).position();
      QVERIFY(charFormatAt(doc, last).hasProperty(MonoMeta::CjkSpacing));
    }
    // Undoing the split restores the earlier layout and spacing.
    doc->undo();
    QCoreApplication::processEvents();
    QCOMPARE(doc->blockCount(), 3);
    QVERIFY(charFormatAt(doc, b0 + 2).hasProperty(MonoMeta::CjkSpacing));

    // Zoom (default font size + forced pass) restabilises values.
    QFont bigger = fixed;
    bigger.setPointSizeF(18.0);
    doc->setDefaultFont(bigger);
    page.applyMonoSpacing();
    const QFont expected =
        MonoMetrics::codeFontFor(charFormatAt(doc, b0), doc->defaultFont());
    const auto adj =
        MonoMetrics::adjustmentForFont(expected, QStringLiteral("中"));
    QVERIFY(adj.valid);
    QVERIFY(qAbs(charFormatAt(doc, b0 + 2).fontLetterSpacing() -
                 adj.letterSpacingPoints) < 1e-6);
  }
};

int main(int argc, char **argv) {
  // Keep preferences() inside a throwaway profile: widget
  // constructors read and write settings, and tests must never
  // depend on, or mutate, the real user's configuration.
  static QTemporaryDir settingsDir;
  if (!settingsDir.isValid())
    return 1;
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                     settingsDir.path());
  // Platform is chosen by the environment (offscreen on headless CI,
  // native elsewhere); forcing offscreen here breaks when the plugin
  // is not deployed next to the test binary.
  QApplication app(argc, argv);
  app.setOrganizationName(QStringLiteral("Guidance"));
  app.setApplicationName(QStringLiteral("Guidance"));
  SecurityTests tests;
  return QTest::qExec(&tests, argc, argv);
}
#include "security_tests.moc"
