#include "test_support.h"
#include "markdown_edit.h"
#include "markdown_math.h"
#include "markdown_table.h"
#include <QtTest>

class CoreTests : public QObject {
  Q_OBJECT

private slots:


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
    // Compressed SVG is rejected even where plain SVG is allowed:
    // the size checks cannot vet a payload that must be
    // decompressed first. This holds without any SVG plugin,
    // because the gzip magic is refused before decoding.
    QImage image;
    QVERIFY(!decodeBoundedImageData(svgz, false, image));
    QVERIFY(!decodeBoundedImageData(svgz, true, image));
    // The file path applies the same rejection, both ways.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString disguised = QDir(dir.path()).filePath("disguised.png");
    QFile file(disguised);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(svgz), qint64(svgz.size()));
    file.close();
    QVERIFY(!decodeBoundedImageFile(disguised, false, image));
    QVERIFY(!decodeBoundedImageFile(disguised, true, image));
    // Plain (uncompressed) SVG is rejected when not allowed, and
    // accepted when allowed (plugin permitting).
    const QByteArray svg =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"4\" "
        "height=\"4\"><rect width=\"4\" height=\"4\"/></svg>";
    QVERIFY(!decodeBoundedImageData(svg, false, image));
    QImage probe;
    if (!decodeBoundedImageData(svg, true, probe))
      QSKIP("SVG plugin unavailable in this environment");
    QVERIFY(!probe.isNull());
  }


  void boundedDecodeRejectsOversizedImageFile() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QImage source(16, 16, QImage::Format_ARGB32);
    source.fill(Qt::red);
    const QString okPath = QDir(dir.path()).filePath("ok.png");
    QVERIFY(source.save(okPath, "PNG"));
    QImage decoded;
    QVERIFY(decodeBoundedImageFile(okPath, false, decoded));
    QVERIFY(decodeBoundedImageFile(okPath, true, decoded));
    // One byte over the byte cap: refused before any decoding,
    // whether or not SVG is allowed (the chooser's file path over
    // the cap is exactly the replace/insert route).
    const QString bigPath = QDir(dir.path()).filePath("big.png");
    {
      QFile big(bigPath);
      QVERIFY(big.open(QIODevice::WriteOnly));
      QVERIFY(big.write("x") > 0);
      QVERIFY(big.resize(kMaxImageBytes + 1));
      big.close();
    }
    QVERIFY(!decodeBoundedImageFile(bigPath, false, decoded));
    QVERIFY(!decodeBoundedImageFile(bigPath, true, decoded));
    // The pixel-limit helper behind the chooser's replacement
    // check, including its no-overflow division form.
    QVERIFY(!exceedsImagePixelLimit(8000, 6000));
    QVERIFY(!exceedsImagePixelLimit(50'000'000, 1));
    QVERIFY(exceedsImagePixelLimit(8000, 7000));
    QVERIFY(exceedsImagePixelLimit(100000, 100000));
    QVERIFY(!exceedsImagePixelLimit(0, 100));
    QVERIFY(!exceedsImagePixelLimit(-5, 100));
    QVERIFY(!exceedsImagePixelLimit(source));
  }


  void rotatedImageSizeUsesBoundingRect() {
    QCOMPARE(rotatedImageSize(QSize(100, 50), 0.0), QSize(100, 50));
    QCOMPARE(rotatedImageSize(QSize(100, 50), 90.0), QSize(50, 100));
    QCOMPARE(rotatedImageSize(QSize(100, 50), 180.0), QSize(100, 50));
    QCOMPARE(rotatedImageSize(QSize(100, 50), 270.0), QSize(50, 100));
    // 45 degrees: both sides become (100 + 50) / sqrt(2) ~= 106.
    QCOMPARE(rotatedImageSize(QSize(100, 50), 45.0), QSize(106, 106));
    QCOMPARE(rotatedImageSize(QSize(0, 0), 45.0), QSize(0, 0));
    QVERIFY(qFuzzyCompare(rotatedImageAspect(QSize(100, 50), 90.0), 0.5));
    QVERIFY(qFuzzyCompare(rotatedImageAspect(QSize(100, 50), 0.0), 2.0));
  }



  void resolveAssetFileMissingPathsReturnEmpty() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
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
    if (!createSymlinkFile(QDir(dir.path()).filePath("assets/absent.png"),
                           brokenLink)) {
      SYMLINK_STRICT_FAIL();
    } else {
      QVERIFY(resolveAssetFile(QStringLiteral("assets/broken.png"))
                  .isEmpty());
      QVERIFY(saveEmbeddedImageSource(QStringLiteral("assets/broken.png"))
                  .isEmpty());
    }
    QFile::remove(brokenLink);
    // assets is a regular file, not a directory.
    QVERIFY(QDir(dir.path()).rmdir("assets"));
    QFile notDir(QDir(dir.path()).filePath("assets"));
    QVERIFY(notDir.open(QIODevice::WriteOnly));
    QVERIFY(notDir.write("x") > 0);
    notDir.close();
    QVERIFY(resolveAssetFile(QStringLiteral("assets/ok.png")).isEmpty());
  }



  void assetSymlinkOutsideAssetsIsRejected() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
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
    CREATE_SYMLINK_OR_SKIP(QDir(dir.path()).filePath("secret.png"),
                           outsideLink, false);
    CREATE_SYMLINK_OR_SKIP(QDir(dir.path()).filePath("assets/ok.png"),
                           insideLink, false);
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
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("realassets"));
    QImage image(12, 12, QImage::Format_ARGB32);
    image.fill(Qt::green);
    QVERIFY(image.save(QDir(dir.path()).filePath("realassets/ok.png"),
                       "PNG"));
    const QString assetsLink = QDir(dir.path()).filePath("assets");
    CREATE_SYMLINK_OR_SKIP(QDir(dir.path()).filePath("realassets"),
                           assetsLink, true);
    SymlinkCleanup assetsCleanup(assetsLink, true);
    QVERIFY(QFileInfo(assetsLink).isSymLink());
    QVERIFY(resolveAssetFile(QStringLiteral("assets/ok.png")).isEmpty());
    GuidanceDocument doc;
    doc.setBaseUrl(QUrl::fromLocalFile(dir.path() + "/"));
    QVERIFY(!doc.loadResource(QTextDocument::ImageResource,
                              QUrl(QStringLiteral("assets/ok.png")))
                 .isValid());
    QVERIFY(assetsCleanup.removeNow());
  }



  void storeImageAssetRejectsSymlinkedAssetsDirectory() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("outside"));
    const QString assetsLink = QDir(dir.path()).filePath("assets");
    CREATE_SYMLINK_OR_SKIP(QDir(dir.path()).filePath("outside"),
                           assetsLink, true);
    SymlinkCleanup assetsCleanup(assetsLink, true);
    QVERIFY(QFileInfo(assetsLink).isSymLink());
    QImage image(8, 8, QImage::Format_ARGB32);
    image.fill(Qt::green);
    QCOMPARE(storeImageAsset(image), QString());
    // Nothing was written through the link.
    QVERIFY(QDir(QDir(dir.path()).filePath("outside"))
                .entryList(QStringList() << "*.png", QDir::Files)
                .isEmpty());
    QVERIFY(assetsCleanup.removeNow());
  }



  void storeImageAssetRejectsSymlinkTarget() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QImage image(8, 8, QImage::Format_ARGB32);
    image.fill(Qt::green);
    const QString stored = storeImageAsset(image);
    QVERIFY(!stored.isEmpty());
    const QString target = QDir(dir.path()).filePath(stored);
    QVERIFY(QFileInfo(target).isFile());
    // Replace the stored file with a symlink to an outside file:
    // the name must no longer be trusted or returned.
    QVERIFY(QFile::remove(target));
    const QString outside = QDir(dir.path()).filePath("outside.png");
    {
      QFile file(outside);
      QVERIFY(file.open(QIODevice::WriteOnly));
      QVERIFY(file.write("outside-bytes") > 0);
    }
    CREATE_SYMLINK_OR_SKIP(outside, target, false);
    QVERIFY(QFileInfo(target).isSymLink());
    QCOMPARE(storeImageAsset(image), QString());
    QFile after(outside);
    QVERIFY(after.open(QIODevice::ReadOnly));
    QCOMPARE(after.readAll(), QByteArrayLiteral("outside-bytes"));
  }

  void markdownSourceInlineAndLineEdits() {
    using namespace MarkdownEdit;
    auto wrapped = toggleInline(QStringLiteral("  hello "), 2, 7,
                                QStringLiteral("**"), QStringLiteral("**"));
    QCOMPARE(wrapped.text, QStringLiteral("  **hello** "));
    QCOMPARE(wrapped.selectionStart, 4);
    QCOMPARE(wrapped.selectionEnd, 9);
    auto unwrapped = toggleInline(wrapped.text, wrapped.selectionStart,
                                  wrapped.selectionEnd, QStringLiteral("**"),
                                  QStringLiteral("**"));
    QCOMPARE(unwrapped.text, QStringLiteral("  hello "));
    QCOMPARE(unwrapped.selectionStart, 2);
    QCOMPARE(unwrapped.selectionEnd, 7);

    auto italicInBold = toggleInline(QStringLiteral("**abc**"), 2, 5,
                                    QStringLiteral("*"), QStringLiteral("*"));
    QCOMPARE(italicInBold.text, QStringLiteral("***abc***"));
    auto boldInItalic = toggleInline(QStringLiteral("*abc*"), 1, 4,
                                     QStringLiteral("**"),
                                     QStringLiteral("**"));
    QCOMPARE(boldInItalic.text, QStringLiteral("***abc***"));
    auto removeItalic = toggleInline(italicInBold.text, 3, 6,
                                     QStringLiteral("*"), QStringLiteral("*"));
    QCOMPARE(removeItalic.text, QStringLiteral("**abc**"));
    auto cursorPair = toggleInline(QStringLiteral("ab"), 1, 1,
                                   QStringLiteral("`"), QStringLiteral("`"));
    QCOMPARE(cursorPair.text, QStringLiteral("a``b"));
    QCOMPARE(cursorPair.selectionStart, 2);

    auto list = toggleLineStyle(QStringLiteral("one\ntwo\n\nfour"), 0, 10,
                                LineStyle::UnorderedList);
    QCOMPARE(list.text, QStringLiteral("- one\n- two\n\n- four"));
    auto ordered = toggleLineStyle(QStringLiteral("one\ntwo"), 0, 7,
                                   LineStyle::OrderedList);
    QCOMPARE(ordered.text, QStringLiteral("1. one\n2. two"));
    auto toggledOff = toggleLineStyle(ordered.text, 0, 11,
                                      LineStyle::OrderedList);
    QCOMPARE(toggledOff.text, QStringLiteral("one\ntwo"));
    auto quote = toggleLineStyle(QStringLiteral("one\ntwo"), 0, 7,
                                 LineStyle::Quote);
    QCOMPARE(quote.text, QStringLiteral("> one\n> two"));
    auto heading = toggleLineStyle(QStringLiteral("# one\ntwo"), 0, 9,
                                   LineStyle::Heading2);
    QCOMPARE(heading.text, QStringLiteral("## one\n## two"));
    auto body = toggleLineStyle(heading.text, 0, 12, LineStyle::Body);
    QCOMPARE(body.text, QStringLiteral("one\ntwo"));
    auto cursorAfterPrefix = toggleLineStyle(QStringLiteral("abc"), 2, 2,
                                             LineStyle::UnorderedList);
    QCOMPARE(cursorAfterPrefix.text, QStringLiteral("- abc"));
    QCOMPARE(cursorAfterPrefix.selectionStart, 4);
    auto emptyLine = toggleLineStyle(QString(), 0, 0,
                                     LineStyle::UnorderedList);
    QCOMPARE(emptyLine.text, QStringLiteral("- "));
    QCOMPARE(emptyLine.selectionStart, 2);
    auto startBeforeNewline = toggleLineStyle(QStringLiteral("\nabc"), 0, 0,
                                              LineStyle::UnorderedList);
    QCOMPARE(startBeforeNewline.text, QStringLiteral("- \nabc"));
    QCOMPARE(startBeforeNewline.selectionStart, 2);

    auto fenced = wrapCodeFence(QStringLiteral("before\n```\ncode\nafter"),
                                7, 15, QStringLiteral("cpp"));
    QCOMPARE(fenced.text,
             QStringLiteral("before\n````cpp\n```\ncode\n````\nafter"));
    QCOMPARE(fenced.selectionStart, 15);
    QCOMPARE(fenced.selectionEnd, 23);
    auto fencedAtStart = wrapCodeFence(QStringLiteral("\nabc"), 0, 0);
    QCOMPARE(fencedAtStart.text, QStringLiteral("```\n\n```\nabc"));
    QCOMPARE(fencedAtStart.selectionStart, 4);
    QVERIFY(inlineStyleActive(QStringLiteral("**bold**"), 2, 6,
                              QStringLiteral("**"), QStringLiteral("**")));
    QVERIFY(!inlineStyleActive(QStringLiteral("bold"), 0, 4,
                               QStringLiteral("**"), QStringLiteral("**")));
    QVERIFY(inlineStyleActive(QStringLiteral("***both***"), 3, 7,
                              QStringLiteral("**"), QStringLiteral("**")));
    QVERIFY(inlineStyleActive(QStringLiteral("***both***"), 3, 7,
                              QStringLiteral("*"), QStringLiteral("*")));
    QVERIFY(inlineStyleActive(QStringLiteral("*it*"), 1, 3,
                              QStringLiteral("*"), QStringLiteral("*")));
    QVERIFY(inlineStyleActive(QStringLiteral("~~gone~~"), 2, 6,
                              QStringLiteral("~~"), QStringLiteral("~~")));
    QVERIFY(inlineStyleActive(QStringLiteral("****"), 2, 2,
                              QStringLiteral("**"), QStringLiteral("**")));
    QVERIFY(!inlineStyleActive(QStringLiteral("**bold**"), 0, 0,
                               QStringLiteral("**"), QStringLiteral("**")));

    const QString table = markdownTable(3, 2);
    QCOMPARE(table, QStringLiteral("|  |  |\n| --- | --- |\n|  |  |\n|  |  |"));
  }

  void markdownMathScannerRangesAndExclusions() {
    const QString text = QStringLiteral(
        "a $x+1$ b\n\n$$\n  y = 2  \n$$\n\n`$inline_code$`\n\n```\n$fenced$\n```\n\n"
        "![alt]($link$)\n\n\\$escaped\\$\n\n"
        "![alt $alt$](pic.png)\n\n[x $visible$](u)\n");
    MathSpan span;
    const int inlinePos = int(text.indexOf(QStringLiteral("x+1")));
    QVERIFY(MarkdownMath::spanAt(text, inlinePos, inlinePos, &span));
    QVERIFY(!span.display);
    QCOMPARE(span.source, QStringLiteral("x+1"));
    QCOMPARE(text.mid(span.start, span.end - span.start), QStringLiteral("$x+1$"));
    QCOMPARE(span.sourceStart, inlinePos);
    QCOMPARE(span.sourceEnd, inlinePos + 3);
    const int inlineEnd = span.end;
    QVERIFY(!MarkdownMath::spanAt(text, inlineEnd, inlineEnd, &span));

    const int displayPos = int(text.indexOf(QStringLiteral("y = 2")));
    QVERIFY(MarkdownMath::spanAt(text, displayPos, displayPos, &span));
    QVERIFY(span.display);
    QCOMPARE(span.source, QStringLiteral("y = 2"));
    QCOMPARE(span.sourceStart, displayPos);
    QCOMPARE(span.sourceEnd, displayPos + 5);
    QCOMPARE(text.mid(span.start, 2), QStringLiteral("$$"));
    QCOMPARE(text.mid(span.end - 2, 2), QStringLiteral("$$"));

    for (const QString &needle :
         {QStringLiteral("inline_code"), QStringLiteral("fenced"),
          QStringLiteral("link"), QStringLiteral("escaped")}) {
      const int pos = int(text.indexOf(needle));
      QVERIFY(pos >= 0);
      QVERIFY2(!MarkdownMath::spanAt(text, pos, pos, &span),
               qPrintable(needle));
    }
    const int altPos = int(text.indexOf(QStringLiteral("$alt$")));
    QVERIFY(altPos >= 0);
    QVERIFY(!MarkdownMath::spanAt(text, altPos, altPos, &span));
    const int visiblePos = int(text.indexOf(QStringLiteral("$visible$")));
    QVERIFY(visiblePos >= 0);
    QVERIFY(MarkdownMath::spanAt(text, visiblePos, visiblePos, &span));
    QCOMPARE(span.source, QStringLiteral("visible"));

    // Common real-world variants: spaces inside dollar delimiters and LaTeX
    // single-backslash delimiters. Source ranges still point at the trimmed
    // TeX body; escaped/display escapes inside math must not close it early.
    const QString variants = QStringLiteral(
        "A $ a + b $ B\n\n\\( c \\)\n\n\\[\n  d = e\n  \\\\[2pt] f\n\\]\n\n"
        "`$ no $`\n\n```\n\\[ no \\]\n```\n");
    const int spaced = int(variants.indexOf(QStringLiteral("a + b")));
    QVERIFY(MarkdownMath::spanAt(variants, spaced, spaced, &span));
    QVERIFY(!span.display);
    QCOMPARE(span.source, QStringLiteral("a + b"));
    QCOMPARE(span.sourceStart, spaced);
    QCOMPARE(span.sourceEnd, spaced + 5);
    QVERIFY(span.start < span.sourceStart && span.end > span.sourceEnd);

    const int paren = int(variants.indexOf(QStringLiteral("c")));
    QVERIFY(MarkdownMath::spanAt(variants, paren, paren, &span));
    QVERIFY(!span.display);
    QCOMPARE(span.source, QStringLiteral("c"));
    QCOMPARE(variants.mid(span.start, 2), QStringLiteral("\\("));
    QCOMPARE(variants.mid(span.end - 2, 2), QStringLiteral("\\)"));

    const int bracket = int(variants.indexOf(QStringLiteral("d = e")));
    QVERIFY(MarkdownMath::spanAt(variants, bracket, bracket, &span));
    QVERIFY(span.display);
    QVERIFY(span.source.contains(QStringLiteral("\\\\[2pt]")));
    QCOMPARE(variants.mid(span.start, 2), QStringLiteral("\\["));
    QCOMPARE(variants.mid(span.end - 2, 2), QStringLiteral("\\]"));

    for (const QString &needle :
         {QStringLiteral("no $"), QStringLiteral("no \\]")}) {
      const int pos = int(variants.indexOf(needle));
      QVERIFY(pos >= 0);
      QVERIFY(!MarkdownMath::spanAt(variants, pos, pos, &span));
    }

    // A closing dollar followed by a digit is accepted unless the opening
    // dollar also starts with a digit (preserving the simple $5 ... $10
    // currency guard). Unmatched backticks inside math are ordinary text.
    const QString edges = QStringLiteral(
        "$ x $2\n\n$ x $\uFF12\n\n$2x+1$\n\n$5 and $10\n\n$ a ` b $\n");
    const int digitClose = int(edges.indexOf(QStringLiteral("x $2")));
    QVERIFY(MarkdownMath::spanAt(edges, digitClose, digitClose, &span));
    QCOMPARE(span.source, QStringLiteral("x"));
    const int fullWidthDigitClose =
        int(edges.indexOf(QStringLiteral("x $\uFF12")));
    QVERIFY(MarkdownMath::spanAt(edges, fullWidthDigitClose,
                                 fullWidthDigitClose, &span));
    QCOMPARE(span.source, QStringLiteral("x"));
    const int leadingDigit = int(edges.indexOf(QStringLiteral("2x+1")));
    QVERIFY(MarkdownMath::spanAt(edges, leadingDigit, leadingDigit, &span));
    QCOMPARE(span.source, QStringLiteral("2x+1"));
    const int currency = int(edges.indexOf(QStringLiteral("5 and")));
    QVERIFY(currency >= 0);
    QVERIFY(!MarkdownMath::spanAt(edges, currency, currency, &span));
    const int backtick = int(edges.indexOf(QStringLiteral("a ` b")));
    QVERIFY(MarkdownMath::spanAt(edges, backtick, backtick, &span));
    QCOMPARE(span.source, QStringLiteral("a ` b"));
  }

  void markdownTableParseWriteAndMetadata() {
    const QString markdown = QStringLiteral(
        "before\n\n"
        "| H1 | H2 |\n"
        "|:---|---:|\n"
        "| a \\| b | $x$ |\n"
        "| c | d |\n\n"
        "```\n"
        "| no | table |\n"
        "|---|---|\n"
        "```\n\n"
        "> | quoted | table |\n"
        "> |---|---|\n"
        "> | x | y |\n");
    const auto tables = MarkdownTableEdit::parseTables(markdown);
    QCOMPARE(tables.size(), 2); // top-level table + counted blockquote table
    const MarkdownTable &table = tables.first();
    QCOMPARE(table.ordinal, 0);
    QVERIFY(table.topLevel);
    QVERIFY(!tables.at(1).topLevel);
    QCOMPARE(tables.at(1).ordinal, 1);
    QCOMPARE(table.rows.size(), 3);
    QCOMPARE(table.rows.at(0), QStringList({QStringLiteral("H1"), QStringLiteral("H2")}));
    QCOMPARE(table.rows.at(1).at(0), QStringLiteral("a \\| b"));
    QCOMPARE(table.rows.at(1).at(1), QStringLiteral("$x$"));
    QCOMPARE(table.alignments, QList<int>({1, 3}));
    QCOMPARE(markdown.mid(table.start, 6), QStringLiteral("| H1 |"));

    MarkdownTable found;
    const int cellPos = int(markdown.indexOf(QStringLiteral("$x$")));
    QVERIFY(MarkdownTableEdit::findTableAt(markdown, cellPos, cellPos, &found));
    QCOMPARE(found.start, table.start);
    const int codePos = int(markdown.indexOf(QStringLiteral("| no |")));
    QVERIFY(!MarkdownTableEdit::findTableAt(markdown, codePos, codePos, &found));
    const int quotePos = int(markdown.indexOf(QStringLiteral("| quoted |")));
    QVERIFY(!MarkdownTableEdit::findTableAt(markdown, quotePos, quotePos, &found));

    MarkdownTable edited = table;
    edited.rows[0][0] = QStringLiteral("Name");
    edited.rows[1][1] = QStringLiteral("x | y");
    edited.alignments = QList<int>({2, 0});
    const QString written = MarkdownTableEdit::writeTable(edited);
    QCOMPARE(written,
             QStringLiteral("| Name | H2 |\n"
                            "| :---: | --- |\n"
                            "| a \\| b | x \\| y |\n"
                            "| c | d |"));

    MarkdownTable mapped;
    mapped.rows = {{QStringLiteral(" A "), QStringLiteral("x | y")},
                   {QStringLiteral("$z$"), QStringLiteral("b\nc")}};
    mapped.alignments = {2, 0};
    const QString mappedText = MarkdownTableEdit::writeTable(mapped);
    QCOMPARE(mappedText,
             QStringLiteral("| A | x \\| y |\n"
                            "| :---: | --- |\n"
                            "| $z$ | b c |"));
    const auto ranges = MarkdownTableEdit::writeTableCellRanges(mapped);
    QCOMPARE(ranges.size(), 2);
    QCOMPARE(ranges.at(0).size(), 2);
    QCOMPARE(ranges.at(1).size(), 2);
    QCOMPARE(mappedText.mid(ranges.at(0).at(0).start,
                           ranges.at(0).at(0).end - ranges.at(0).at(0).start),
             QStringLiteral("A"));
    QCOMPARE(mappedText.mid(ranges.at(0).at(1).start,
                           ranges.at(0).at(1).end - ranges.at(0).at(1).start),
             QStringLiteral("x \\| y"));
    QCOMPARE(mappedText.mid(ranges.at(1).at(0).start,
                           ranges.at(1).at(0).end - ranges.at(1).at(0).start),
             QStringLiteral("$z$"));
    QCOMPARE(mappedText.mid(ranges.at(1).at(1).start,
                           ranges.at(1).at(1).end - ranges.at(1).at(1).start),
             QStringLiteral("b c"));

    const QString rawCell = QStringLiteral("  a | b $x$  ");
    const QString writtenCell = QStringLiteral("a \\| b $x$");
    QCOMPARE(MarkdownTableEdit::writtenCellOffsetToOriginal(rawCell, 0), 2);
    QCOMPARE(MarkdownTableEdit::writtenCellOffsetToOriginal(rawCell, 7),
             int(rawCell.indexOf(QStringLiteral("$x$"))));
    QCOMPARE(MarkdownTableEdit::writtenCellOffsetToOriginal(
                 rawCell, int(writtenCell.size())),
             int(rawCell.indexOf(QStringLiteral("$x$"))) + 3);
    QCOMPARE(MarkdownTableEdit::writtenCellOffsetToOriginal(rawCell,
                                                             writtenCell.size() + 1),
             -1);
    QCOMPARE(MarkdownTableEdit::writtenCellOffsetToOriginal(rawCell, -1), -1);

    const QString doc = QStringLiteral(
        "| A | B |\n|---|---|\n| 1 | 2 |\n\n"
        "<!--guidance-tables:[[5,100,200],[4,50]]-->");
    const QString updated = MarkdownTableEdit::updateMetadata(doc, 0, 3);
    QVERIFY(updated.contains(
        QStringLiteral("<!--guidance-tables:[[5,100,200,200],[4,50]]-->")));
    QCOMPARE(MarkdownTableEdit::updateMetadata(updated, 0, 1),
             QStringLiteral("| A | B |\n|---|---|\n| 1 | 2 |\n\n"
                            "<!--guidance-tables:[[5,100],[4,50]]-->"));

    // Qt ends a table at a list item; rows with fewer/more cells are padded
    // or truncated instead of ending the table. Over-wide rows are flagged so
    // the grid editor can refuse them without losing the extra cell text.
    const auto listAfter = MarkdownTableEdit::parseTables(QStringLiteral(
        "| A | B |\n|---|---|\n| 1 | 2 |\n- item | value"));
    QCOMPARE(listAfter.size(), 1);
    QCOMPARE(listAfter.first().rows.size(), 2);
    const auto ragged = MarkdownTableEdit::parseTables(QStringLiteral(
        "| A | B |\n|---|---|\n| 1 |\n| 2 | 3 | extra |"));
    QCOMPARE(ragged.size(), 1);
    QVERIFY(ragged.first().hasExtraCells);
    QCOMPARE(ragged.first().rows.size(), 3);
    QCOMPARE(ragged.first().rows.at(1), QStringList({QStringLiteral("1"), QString()}));
    QCOMPARE(ragged.first().rows.at(2), QStringList({QStringLiteral("2"), QStringLiteral("3")}));
    QVERIFY(MarkdownTableEdit::parseTables(QStringLiteral(
                "- item\n  | A | B |\n  |---|---|\n  | 1 | 2 |"))
                .isEmpty());

    const auto quotedThenTop = MarkdownTableEdit::parseTables(QStringLiteral(
        "> | A | B |\n> |---|---|\n> | 1 | 2 |\n\n| C | D |\n|---|---|\n| 3 | 4 |"));
    QCOMPARE(quotedThenTop.size(), 2);
    QVERIFY(!quotedThenTop.at(0).topLevel);
    QVERIFY(quotedThenTop.at(1).topLevel);
    QCOMPARE(quotedThenTop.at(1).ordinal, 1);

    const QString widthsDoc = QStringLiteral(
        "| A | B | C |\n|---|---|---|\n| 1 | 2 | 3 |\n\n"
        "<!--guidance-tables:[[5,100,200,300]]-->");
    const QString widthsUpdated = MarkdownTableEdit::updateMetadata(
        widthsDoc, 0, 2, QList<int>({0, 2}));
    QVERIFY(widthsUpdated.contains(
        QStringLiteral("<!--guidance-tables:[[5,100,300]]-->")));
    const QString insertedMetadata = MarkdownTableEdit::insertMetadataEntry(
        QStringLiteral("| A | B |\n|---|---|\n| 1 | 2 |\n\n"
                       "<!--guidance-tables:[[4,50,60]]-->"),
        0);
    QVERIFY(insertedMetadata.contains(
        QStringLiteral("<!--guidance-tables:[[5],[4,50,60]]-->")));
  }

  void markdownTableParserMatchesImporterAndKeepsMetadataLast() {
    auto importedCount = [](const QString &markdown) {
      QTextDocument doc;
      doc.setMarkdown(markdown);
      return int(Markdown::tables(&doc).size());
    };
    struct Case {
      QString markdown;
      int count;
      bool firstTopLevel;
    };
    const QList<Case> cases = {
        {QStringLiteral("    ```\n| A | B |\n|---|---|\n| 1 | 2 |\n"),
         1, true},
        {QStringLiteral("```\n    ```\n| a | b |\n|---|---|\n"), 0, false},
        {QStringLiteral("> ```\n> | x |\n> |---|\n> ```\n\n"
                        "| A | B |\n|---|---|\n| 1 | 2 |\n"),
         1, true},
        {QStringLiteral("<!--\n| old | table |\n|---|---|\n-->\n\n"
                        "| A | B |\n|---|---|\n| 1 | 2 |\n\n"
                        "| C | D |\n|---|---|\n| 3 | 4 |\n"),
         2, true},
        {QStringLiteral("> | A | B |\n> |---|---|\n> | 1 | 2 |\n"), 1,
         false},
        {QStringLiteral("> a | b\n--- | ---\n"), 0, false},
        {QStringLiteral("   | A | B |\n   |---|---|\n   | 1 | 2 |\n"), 1,
         true},
        {QStringLiteral("  | A | B |\n  |---|---|\n  | 1 | 2 |\n"), 1, true},
        {QStringLiteral("<div>\n| A | B |\n|---|---|\n</div>\n\n"
                        "| C | D |\n|---|---|\n| 3 | 4 |\n"),
         1, true},
        {QStringLiteral("- item\n\n  | A | B |\n  |---|---|\n  | 1 | 2 |\n"),
         1, false},
        {QStringLiteral("- item\n\n    | A | B |\n    |---|---|\n"
                        "    | 1 | 2 |\n"),
         1, false},
        {QStringLiteral("1. item\n\n   | A | B |\n   |---|---|\n"
                        "   | 1 | 2 |\n"),
         1, false},
        {QStringLiteral("- item\n  | A | B |\n  |---|---|\n  | 1 | 2 |\n"),
         0, false},
        {QStringLiteral("para\n| A | B |\n|---|---|\n| 1 | 2 |\n"), 0, false},
        {QStringLiteral("<span>x</span>\n| A | B |\n|---|---|\n"
                        "| 1 | 2 |\n"),
         0, false},
        {QStringLiteral("text <span>x</span>\n\n| A | B |\n|---|---|\n"
                        "| 1 | 2 |\n"),
         1, true},
    };
    for (const Case &item : cases) {
      const auto parsed = MarkdownTableEdit::parseTables(item.markdown);
      QVERIFY2(parsed.size() == importedCount(item.markdown),
               qPrintable(item.markdown));
      QCOMPARE(parsed.size(), item.count);
      if (!parsed.isEmpty()) {
        QCOMPARE(parsed.first().topLevel, item.firstTopLevel);
        for (int i = 0; i < parsed.size(); ++i)
          QCOMPARE(parsed.at(i).ordinal, i);
      }
    }

    // The HTML comment shifts no metadata ordinals: editing A/B updates the
    // first stored row, not C/D's row.
    const QString scoped = QStringLiteral(
        "<!--\n"
        "| old | table |\n"
        "|---|---|\n"
        "-->\n\n"
        "| A | B |\n"
        "|---|---|\n"
        "| 1 | 2 |\n\n"
        "| C | D |\n"
        "|---|---|\n"
        "| 3 | 4 |\n\n"
        "<!--guidance-tables:[[5,100,200],[5,300,400]]-->");
    const auto parsed = MarkdownTableEdit::parseTables(scoped);
    QCOMPARE(parsed.size(), 2);
    const int abOrdinal = parsed.at(0).ordinal;
    const QString edited =
        MarkdownTableEdit::updateMetadata(scoped, abOrdinal, 3);
    QVERIFY(edited.contains(
        QStringLiteral("[[5,100,200,200],[5,300,400]]")));

    const QString withMeta = QStringLiteral(
        "| A | B |\n|---|---|\n\n<!--guidance-tables:[[5,100,200]]-->\n");
    const int metaStart = MarkdownTableEdit::trailingMetadataStart(withMeta);
    QVERIFY(metaStart > 0);
    QVERIFY(withMeta.mid(metaStart).contains(
        QStringLiteral("<!--guidance-tables:")));
    QVERIFY(!withMeta.left(metaStart).contains(
        QStringLiteral("<!--guidance-tables:")));
    QCOMPARE(MarkdownTableEdit::trailingMetadataStart(
                 QStringLiteral("| A | B |\n|---|---|\n")),
             -1);
  }

  void storeImageAssetRejectsEncodedImageOverLimit() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    // Incompressible RGB noise of this size encodes to PNG larger than
    // the asset byte cap, so the writer must reject it before saving:
    // an asset written here could never be loaded back under the same cap.
    QImage image(4096, 4096, QImage::Format_RGB32);
    QVERIFY(!image.isNull());
    quint32 state = 0x9e3779b9u;
    for (int y = 0; y < image.height(); ++y) {
      auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
      for (int x = 0; x < image.width(); ++x) {
        state = state * 1664525u + 1013904223u;
        line[x] =
            qRgb(state >> 24, (state >> 16) & 0xff, (state >> 8) & 0xff);
      }
    }
    QCOMPARE(storeImageAsset(image), QString());
    QVERIFY(QDir(QDir(dir.path()).filePath("assets"))
                .entryList(QStringList() << "*.png", QDir::Files)
                .isEmpty());
  }

};

QObject *createCoreTests() { return new CoreTests; }

#include "test_core.moc"
