#include "test_support.h"
#include "pdf_export_dialog.h"
#include <QAbstractTextDocumentLayout>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QLineEdit>
#include <QMessageBox>
#include <QPageSize>
#include <QPushButton>
#include <QTimer>
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonObject>
#include <QPrinter>
#include <QRawFont>
#include <QtTest>

class AssetsExportTests : public QObject {
  Q_OBJECT

private slots:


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
    CREATE_SYMLINK_OR_SKIP(target,
                           QDir(dir.path()).filePath("entries/link.json"),
                           false);
    QVERIFY(QFileInfo(QDir(dir.path()).filePath("entries/link.json"))
                .isSymLink());
    QVERIFY(writeAssetFile(dir.path(), "victim.png"));
    QVERIFY(writeAssetFile(dir.path(), "stale.png"));
    QVERIFY(!removeUnreferencedAssets(dir.path(), {}));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/victim.png")));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/stale.png")));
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
    CREATE_SYMLINK_OR_SKIP(precious, linkPath, false);
    QVERIFY(QFileInfo(linkPath).isSymLink());
    QVERIFY(writeEntryFile(dir.path(), "a.json", QString()));
    QVERIFY(writeAssetFile(dir.path(), "stale.png"));
    QVERIFY(removeUnreferencedAssets(dir.path(), {}));
    QVERIFY(QFileInfo(linkPath).isSymLink());
    QVERIFY(QFile::exists(precious));
    QVERIFY(!QFile::exists(QDir(dir.path()).filePath("assets/stale.png")));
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



  void exportEmbedGateUsesValidatedAssetsOnly() {
    // The HTML export embeds an image only when resolveAssetFile()
    // accepts the fragment name on the stripped clone (office.h).
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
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
    if (!linked)
      SYMLINK_STRICT_FAIL();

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



  void prepareOutputDocumentStripsRestoresAndPrints() {
    // The shared output preparation (export/print/preview):
    // invalid, oversized, undecodable and non-asset images are
    // removed and counted, valid assets are pre-resolved into
    // the clone, runtime mono spacing is stripped, and table /
    // image sizes come back at their stored originals. Printing
    // the clone to PDF produces a file from exactly that set.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage image(8, 8, QImage::Format_ARGB32);
    image.fill(Qt::green);
    QVERIFY(image.save(QDir(dir.path()).filePath("assets/ok.png"), "PNG"));
    const QString secretPath = QDir(dir.path()).filePath("secret.png");
    QVERIFY(image.save(secretPath, "PNG"));
    {
      QFile big(QDir(dir.path()).filePath("assets/big.png"));
      QVERIFY(big.open(QIODevice::WriteOnly));
      QVERIFY(big.write("x") > 0);
      QVERIFY(big.resize(kMaxImageBytes + 1));
      big.close();
    }
    {
      QFile bad(QDir(dir.path()).filePath("assets/bad.png"));
      QVERIFY(bad.open(QIODevice::WriteOnly));
      QVERIFY(bad.write("not really a png") > 0);
      bad.close();
    }

    QTextDocument doc;
    QTextCursor cursor(&doc);
    cursor.insertText(QStringLiteral("text "));
    {
      QTextCharFormat mono;
      mono.setProperty(MonoMeta::CjkSpacing, true);
      mono.setFontLetterSpacingType(QFont::AbsoluteSpacing);
      mono.setFontLetterSpacing(2.0);
      cursor.insertText(QStringLiteral("mono"), mono);
    }
    auto addImage = [&cursor](const QString &name, double w = 0,
                              double h = 0, bool wanted = false) {
      QTextImageFormat format;
      format.setName(name);
      if (w > 0)
        format.setWidth(w);
      if (h > 0)
        format.setHeight(h);
      if (wanted) {
        format.setProperty(ImageMeta::WantedWidth, 300.0);
        format.setProperty(ImageMeta::WantedHeight, 200.0);
      }
      cursor.insertImage(format);
      cursor.insertText(QStringLiteral(" "));
    };
    addImage(QStringLiteral("assets/ok.png"), 50, 40, true);
    addImage(secretPath);
    addImage(QStringLiteral("assets/big.png"));
    addImage(QStringLiteral("assets/bad.png"));
    cursor.insertTable(2, 2);
    auto *table = Markdown::tables(&doc).at(0);
    Markdown::setOriginalConstraints(
        table, Markdown::constraintsFromWidths({800, 600}, 2));
    Markdown::applyConstraints(
        table, Markdown::constraintsFromWidths({100, 90}, 2));
    QVERIFY(Markdown::hasMonoSpacing(&doc));

    int removed = -1;
    auto cleaned = prepareOutputDocument(&doc, &removed);
    QVERIFY(cleaned);
    QCOMPARE(removed, 3);
    QVERIFY(!Markdown::hasMonoSpacing(cleaned.get()));
    int images = 0;
    for (auto b = cleaned->begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const auto format = it.fragment().charFormat();
        if (!format.isImageFormat())
          continue;
        ++images;
        const auto img = format.toImageFormat();
        QCOMPARE(img.name(), QStringLiteral("assets/ok.png"));
        // Display-fitted size restored to the stored original.
        QCOMPARE(img.width(), 300.0);
        QCOMPARE(img.height(), 200.0);
        QVERIFY(!img.hasProperty(ImageMeta::WantedWidth));
      }
    QCOMPARE(images, 1);
    QCOMPARE(Markdown::widths(Markdown::tables(cleaned.get()).at(0)),
             QList<int>({800, 600}));
    // The valid asset was pre-resolved into the clone.
    QVERIFY(cleaned->resource(QTextDocument::ImageResource,
                              QUrl(QStringLiteral("assets/ok.png")))
                .isValid());
    // The source document is untouched by preparation.
    QVERIFY(Markdown::hasMonoSpacing(&doc));

    // Printing the prepared clone (the print/preview path)
    // generates a PDF from the validated set only.
    const QString pdfPath =
        QDir(dir.path()).filePath(QStringLiteral("out.pdf"));
    QPrinter printer;
    printer.setOutputFormat(QPrinter::PdfFormat);
    printer.setOutputFileName(pdfPath);
    cleaned->print(&printer);
    QVERIFY(printer.printerState() != QPrinter::Error);
    QVERIFY(QFileInfo::exists(pdfPath));
    QVERIFY(QFileInfo(pdfPath).size() > 0);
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



  void fitOutputDocumentToPageFitsTablesAndClearsScrollMargins() {
    QTextDocument doc;
    {
      auto format = doc.rootFrame()->frameFormat();
      format.setLeftMargin(7);
      format.setRightMargin(9);
      format.setTopMargin(3);
      format.setBottomMargin(800);
      doc.rootFrame()->setFrameFormat(format);
    }
    QTextCursor cursor(&doc);
    cursor.insertText(QStringLiteral("intro\n"));
    auto *fixedTable = cursor.insertTable(2, 2);
    Markdown::layoutTable(fixedTable, {100, 80}, 5);
    Markdown::setOriginalConstraints(
        fixedTable, Markdown::constraintsFromWidths({1200, 600}, 2));

    cursor = QTextCursor(&doc);
    cursor.movePosition(QTextCursor::End);
    cursor.insertBlock();
    auto *mixed = cursor.insertTable(2, 2);
    Markdown::layoutTable(mixed, {150, 80}, 5);
    Markdown::setOriginalConstraints(mixed,
                                     Markdown::constraintsFromWidths({900, 0}, 2));

    cursor = QTextCursor(&doc);
    cursor.movePosition(QTextCursor::End);
    cursor.insertBlock();
    auto *percentage = cursor.insertTable(2, 2);
    Markdown::layoutTable(percentage, {100, 100}, 5);
    const QList<QTextLength> percentOriginal{
        QTextLength(QTextLength::PercentageLength, 80),
        QTextLength(QTextLength::PercentageLength, 80)};
    Markdown::setOriginalConstraints(percentage, percentOriginal);
    Markdown::applyConstraints(percentage,
                               Markdown::constraintsFromWidths({100, 100}, 2));

    cursor = QTextCursor(&doc);
    cursor.movePosition(QTextCursor::End);
    cursor.insertBlock();
    auto *smallTable = cursor.insertTable(1, 2);
    Markdown::layoutTable(smallTable, {100, 80}, 5);
    Markdown::setOriginalConstraints(
        smallTable, Markdown::constraintsFromWidths({100, 80}, 2));

    auto outputClone = prepareOutputDocument(&doc);
    QVERIFY(outputClone);
    // Serialization preparation alone keeps the stored originals and
    // the scroll margin: the page-fitting pass is separate.
    QCOMPARE(outputClone->rootFrame()->frameFormat().topMargin(), 3.0);
    QCOMPARE(outputClone->rootFrame()->frameFormat().bottomMargin(), 800.0);
    QCOMPARE(outputClone->rootFrame()->frameFormat().leftMargin(), 7.0);
    QCOMPARE(outputClone->rootFrame()->frameFormat().rightMargin(), 9.0);
    auto outputTables = Markdown::tables(outputClone.get());
    QCOMPARE(outputTables.size(), 4);
    QCOMPARE(Markdown::widths(outputTables.at(0)), QList<int>({1200, 600}));
    QCOMPARE(Markdown::widths(outputTables.at(1)), QList<int>({900, 0}));
    QCOMPARE(Markdown::widths(outputTables.at(2)), QList<int>({0, 0}));
    QCOMPARE(Markdown::widths(outputTables.at(3)), QList<int>({100, 80}));

    const double pageWidth = 500.0;
    fitOutputDocumentToPage(outputClone.get(), pageWidth);
    QCOMPARE(outputClone->rootFrame()->frameFormat().topMargin(), 0.0);
    QCOMPARE(outputClone->rootFrame()->frameFormat().bottomMargin(), 0.0);
    QCOMPARE(outputClone->rootFrame()->frameFormat().leftMargin(), 7.0);
    QCOMPARE(outputClone->rootFrame()->frameFormat().rightMargin(), 9.0);

    // The live document was never mutated by preparation or fitting.
    QCOMPARE(Markdown::widths(fixedTable), QList<int>({100, 80}));
    QCOMPARE(Markdown::widths(mixed), QList<int>({150, 80}));
    QCOMPARE(Markdown::widths(percentage), QList<int>({100, 100}));
    QCOMPARE(Markdown::widths(smallTable), QList<int>({100, 80}));

    auto checkFitted = [pageWidth](QTextTable *table, const QList<QTextLength> &original,
                           int columns) {
      const auto constraints = table->format().columnWidthConstraints();
      QCOMPARE(constraints.size(), columns);
      for (const auto &length : constraints)
        QCOMPARE(length.type(), QTextLength::FixedLength);
      const QList<int> widths = Markdown::widths(table);
      QCOMPARE(widths.size(), columns);
      qint64 sum = 0;
      for (int width : widths) {
        QVERIFY(width >= 1);
        sum += width;
      }
      // layoutTable(): collapsed border 1, cell spacing 0, zero frame
      // margins/padding -> Qt adds 4*border around the column widths.
      const double overhead = 4.0 * table->format().border();
      QVERIFY2(double(sum) + overhead <= pageWidth + 0.5,
               qPrintable(QStringLiteral("sum %1 overhead %2 page %3")
                              .arg(sum)
                              .arg(overhead)
                              .arg(pageWidth)));
      QCOMPARE(Markdown::originalConstraints(table).size(), original.size());
      for (int i = 0; i < original.size(); ++i) {
        QCOMPARE(Markdown::originalConstraints(table).at(i).type(),
                 original.at(i).type());
        QCOMPARE(Markdown::originalConstraints(table).at(i).rawValue(),
                 original.at(i).rawValue());
      }
    };
    checkFitted(outputTables.at(0),
                Markdown::constraintsFromWidths({1200, 600}, 2), 2);
    checkFitted(outputTables.at(1),
                Markdown::constraintsFromWidths({900, 0}, 2), 2);
    checkFitted(outputTables.at(2), percentOriginal, 2);
    // A small fitting table stays at its stored constraints.
    QCOMPARE(Markdown::widths(outputTables.at(3)), QList<int>({100, 80}));

    const QList<int> fixedWidths = Markdown::widths(outputTables.at(0));
    QVERIFY(fixedWidths.at(0) > fixedWidths.at(1));
    QVERIFY(qAbs(double(fixedWidths.at(0)) /
                     double(fixedWidths.at(1)) -
                 2.0) < 0.15);
    const QList<int> pctWidths = Markdown::widths(outputTables.at(2));
    QVERIFY(qAbs(pctWidths.at(0) - pctWidths.at(1)) <= 1);

    // Layout proxy: the fitted clones' tables stay within the page
    // content width and a single page holds the whole content.
    outputClone->setDocumentMargin(0.0);
    outputClone->setPageSize(QSizeF(pageWidth, 4000));
    QCOMPARE(outputClone->pageCount(), 1);
    auto *layout = outputClone->documentLayout();
    for (auto *table : Markdown::tables(outputClone.get())) {
      const QRectF bounds = layout->frameBoundingRect(table);
      QVERIFY2(bounds.width() <= pageWidth + 1.0,
               qPrintable(QStringLiteral("table width %1 page %2")
                              .arg(bounds.width())
                              .arg(pageWidth)));
    }
  }

  void fitOutputDocumentToPageCompressesExtremeColumnCounts() {
    QTextDocument doc;
    QTextCursor cursor(&doc);
    const int columns = 40;
    auto *table = cursor.insertTable(1, columns);
    QList<int> wide;
    for (int i = 0; i < columns; ++i)
      wide << 4000;
    Markdown::layoutTable(table, wide, 0);
    Markdown::setOriginalConstraints(
        table, Markdown::constraintsFromWidths(wide, columns));

    auto outputClone = prepareOutputDocument(&doc);
    QVERIFY(outputClone);
    fitOutputDocumentToPage(outputClone.get(), 500.0);
    auto *fitted = Markdown::tables(outputClone.get()).at(0);
    const QList<int> widths = Markdown::widths(fitted);
    QCOMPARE(widths.size(), columns);
    qint64 sum = 0;
    for (int width : widths) {
      QVERIFY(width >= 1);
      sum += width;
    }
    const double overhead = 4.0 * fitted->format().border();
    QVERIFY2(double(sum) + overhead <= 500.5,
             qPrintable(QStringLiteral("sum %1 overhead %2")
                            .arg(sum)
                            .arg(overhead)));
    const QList<int> stored = Markdown::storedWidths(fitted);
    QCOMPARE(stored.size(), columns);
    QCOMPARE(stored.first(), 4000);
    QCOMPARE(stored.last(), 4000);

    outputClone->setDocumentMargin(0.0);
    outputClone->setPageSize(QSizeF(500, 2000));
    const QRectF bounds =
        outputClone->documentLayout()->frameBoundingRect(fitted);
    QVERIFY2(bounds.width() <= 501.0,
             qPrintable(QString::number(bounds.width())));
  }

  void fitOutputDocumentToPageFitsImagesAndPreservesMetadata() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    auto saveImage = [&dir](const QString &name, int width, int height) {
      QImage image(width, height, QImage::Format_ARGB32);
      image.fill(Qt::green);
      return image.save(QDir(dir.path()).filePath(name), "PNG");
    };
    QVERIFY(saveImage(QStringLiteral("assets/wide.png"), 8, 8));
    QVERIFY(saveImage(QStringLiteral("assets/small.png"), 100, 50));
    QVERIFY(saveImage(QStringLiteral("assets/large.png"), 1600, 800));

    auto addImage = [](QTextCursor &cursor, const QString &name,
                       double width, double height, const QString &alt,
                       const QString &original = {}, double rotation = 0.0,
                       bool wanted = false) {
      QTextImageFormat format;
      format.setName(name);
      if (width > 0) {
        format.setWidth(wanted ? 100.0 : width);
        if (wanted)
          format.setProperty(ZoomMeta::ImageWidth, width);
      }
      if (height > 0) {
        format.setHeight(wanted ? 50.0 : height);
        if (wanted)
          format.setProperty(ZoomMeta::ImageHeight, height);
      }
      format.setProperty(QTextFormat::ImageAltText, alt);
      if (!original.isEmpty())
        format.setProperty(ImageMeta::Original, original);
      if (rotation != 0.0)
        format.setProperty(ImageMeta::Rotation, rotation);
      if (wanted) {
        format.setProperty(ImageMeta::WantedWidth, width);
        format.setProperty(ImageMeta::WantedHeight, height);
      }
      cursor.insertImage(format);
      cursor.insertText(QStringLiteral(" "));
    };
    auto formatsByAlt = [](QTextDocument *document) {
      QHash<QString, QTextImageFormat> result;
      for (auto block = document->begin(); block.isValid(); block = block.next())
        for (auto it = block.begin(); !it.atEnd(); ++it) {
          const auto format = it.fragment().charFormat();
          if (!format.isImageFormat())
            continue;
          const auto image = format.toImageFormat();
          const QString alt =
              image.stringProperty(QTextFormat::ImageAltText);
          if (!alt.isEmpty())
            result.insert(alt, image);
        }
      return result;
    };

    QTextDocument doc;
    QTextCursor cursor(&doc);
    cursor.insertText(QStringLiteral("images:\n"));
    addImage(cursor, QStringLiteral("assets/wide.png"), 1200, 600,
             QStringLiteral("wide"), QStringLiteral("assets/orig.png"), 90.0,
             true);
    cursor.insertBlock();
    addImage(cursor, QStringLiteral("assets/small.png"), 0, 0,
             QStringLiteral("small"));
    cursor.insertBlock();
    addImage(cursor, QStringLiteral("assets/large.png"), 0, 0,
             QStringLiteral("large"));
    cursor.insertBlock();
    addImage(cursor, QStringLiteral("assets/wide.png"), 50, 40,
             QStringLiteral("explicit-small"));

    cursor = QTextCursor(&doc);
    cursor.movePosition(QTextCursor::End);
    cursor.insertBlock();
    auto *cellTable = cursor.insertTable(1, 1);
    Markdown::layoutTable(cellTable, {300}, 5);
    Markdown::setOriginalConstraints(
        cellTable, Markdown::constraintsFromWidths({300}, 1));
    {
      QTextCursor cellCursor =
          cellTable->cellAt(0, 0).firstCursorPosition();
      addImage(cellCursor, QStringLiteral("assets/large.png"), 0, 0,
               QStringLiteral("cell-normal"));
    }

    cursor = QTextCursor(&doc);
    cursor.movePosition(QTextCursor::End);
    cursor.insertBlock();
    auto *wideCellTable = cursor.insertTable(1, 1);
    Markdown::layoutTable(wideCellTable, {800}, 5);
    Markdown::setOriginalConstraints(
        wideCellTable, Markdown::constraintsFromWidths({800}, 1));
    {
      QTextCursor cellCursor =
          wideCellTable->cellAt(0, 0).firstCursorPosition();
      addImage(cellCursor, QStringLiteral("assets/large.png"), 0, 0,
               QStringLiteral("cell-wide"));
    }

    const auto liveBefore = formatsByAlt(&doc);
    auto outputClone = prepareOutputDocument(&doc);
    QVERIFY(outputClone);
    fitOutputDocumentToPage(outputClone.get(), 500.0);
    const auto fitted = formatsByAlt(outputClone.get());
    const auto liveAfter = formatsByAlt(&doc);

    QCOMPARE(liveAfter.value(QStringLiteral("wide")).width(),
             liveBefore.value(QStringLiteral("wide")).width());
    QCOMPARE(liveAfter.value(QStringLiteral("large")).width(), 0.0);
    QCOMPARE(liveAfter.value(QStringLiteral("cell-wide")).width(), 0.0);

    const auto wide = fitted.value(QStringLiteral("wide"));
    QVERIFY(wide.width() <= 500.0 + 0.01);
    QVERIFY(qAbs(wide.width() - 500.0) < 0.01);
    QVERIFY(qAbs(wide.height() - 250.0) < 0.01);
    QCOMPARE(wide.stringProperty(QTextFormat::ImageAltText),
             QStringLiteral("wide"));
    QCOMPARE(wide.property(ImageMeta::Original).toString(),
             QStringLiteral("assets/orig.png"));
    QCOMPARE(wide.property(ImageMeta::Rotation).toDouble(), 90.0);
    QVERIFY(!wide.hasProperty(ImageMeta::WantedWidth));
    QVERIFY(!wide.hasProperty(ImageMeta::WantedHeight));
    QVERIFY(!wide.hasProperty(ZoomMeta::ImageWidth));
    QVERIFY(!wide.hasProperty(ZoomMeta::ImageHeight));
    QVERIFY(!wide.hasProperty(ZoomMeta::NaturalImage));

    const auto smallImage = fitted.value(QStringLiteral("small"));
    QCOMPARE(smallImage.width(), 0.0);
    QCOMPARE(smallImage.height(), 0.0);
    const auto large = fitted.value(QStringLiteral("large"));
    QVERIFY(qAbs(large.width() - 500.0) < 0.01);
    QVERIFY(qAbs(large.height() - 250.0) < 0.01);
    const auto explicitSmall =
        fitted.value(QStringLiteral("explicit-small"));
    QCOMPARE(explicitSmall.width(), 50.0);
    QCOMPARE(explicitSmall.height(), 40.0);

    // Natural image in a 300px cell: column 300 minus cell padding
    // 2*5 and collapsed cell borders 2*1 -> 288.
    const auto cellNormal = fitted.value(QStringLiteral("cell-normal"));
    QVERIFY(qAbs(cellNormal.width() - 288.0) < 0.01);
    QVERIFY(qAbs(cellNormal.height() - 144.0) < 0.01);
    // Table column 800 on a 500px page fits to 500-4=496; the image
    // inside gets 496 - 2*5 - 2 = 484.
    const auto cellWide = fitted.value(QStringLiteral("cell-wide"));
    QVERIFY(qAbs(cellWide.width() - 484.0) < 0.01);
    QVERIFY(qAbs(cellWide.height() - 242.0) < 0.01);
    const auto outputTables = Markdown::tables(outputClone.get());
    QCOMPARE(Markdown::widths(outputTables.at(1)), QList<int>({496}));

    QVERIFY(outputClone->resource(QTextDocument::ImageResource,
                              QUrl(QStringLiteral("assets/large.png")))
                .isValid());

    // A width-0 image with no resolvable intrinsic size stays
    // untouched.
    QTextDocument missing;
    QTextCursor missingCursor(&missing);
    QTextImageFormat missingFormat;
    missingFormat.setName(QStringLiteral("assets/missing.png"));
    missingCursor.insertImage(missingFormat);
    fitOutputDocumentToPage(&missing, 200.0);
    for (auto it = missing.begin().begin(); !it.atEnd(); ++it) {
      const auto format = it.fragment().charFormat();
      if (!format.isImageFormat())
        continue;
      QCOMPARE(format.toImageFormat().width(), 0.0);
      QCOMPARE(format.toImageFormat().height(), 0.0);
    }
  }

  void variableFontWeightsPinnedForPdfOutput() {
    // Qt 6.10's PDF engine keys font subsets by FaceId, which all weights of
    // a variable font share because QTextCharFormat has no variable-axis
    // property. Output clones therefore use one real weight for the variable
    // family and emulate heavier weights with a vector outline; static
    // families keep their real bold weight.
    QString variableFamily;
    const QStringList families = QFontDatabase::families();
    for (const QString &family : families) {
      QFont probe;
      probe.setFamilies({family});
      if (!QRawFont::fromFont(probe).fontTable("fvar").isEmpty()) {
        variableFamily = family;
        break;
      }
    }
    if (variableFamily.isEmpty())
      QSKIP("no variable font installed");
    QString staticFamily;
    for (const QString &family : families) {
      QFont probe;
      probe.setFamilies({family});
      if (QRawFont::fromFont(probe).fontTable("fvar").isEmpty()) {
        staticFamily = family;
        break;
      }
    }

    QTextDocument doc;
    QFont base(variableFamily);
    base.setPointSizeF(11);
    doc.setDefaultFont(base);
    QTextCursor cursor(&doc);
    QTextCharFormat regular;
    regular.setFontFamilies({variableFamily});
    regular.setFontWeight(QFont::Normal);
    regular.setFontPointSize(11);
    cursor.insertText(QStringLiteral("regular "), regular);
    QTextCharFormat bold = regular;
    bold.setFontWeight(QFont::Bold);
    bold.setFontUnderline(true);
    cursor.insertText(QStringLiteral("bold"), bold);
    QTextCharFormat black = regular;
    black.setFontWeight(QFont::Black);
    cursor.insertText(QStringLiteral(" black"), black);
    if (!staticFamily.isEmpty()) {
      QTextCharFormat fixedBold;
      fixedBold.setFontFamilies({staticFamily});
      fixedBold.setFontWeight(QFont::Bold);
      fixedBold.setFontPointSize(11);
      cursor.insertText(QStringLiteral(" static"), fixedBold);
    }

    stabilizeVariableFontWeights(&doc);
    // Export, print and print preview can each reach the final output
    // boundary; repeated calls must not strip the synthesized bold outline.
    stabilizeVariableFontWeights(&doc);

    bool sawRegular = false, sawBold = false, sawBlack = false;
    bool sawStatic = false;
    const auto fragments = doc.begin().begin();
    for (auto it = fragments; !it.atEnd(); ++it) {
      const QTextFragment fragment = it.fragment();
      const QTextCharFormat format = fragment.charFormat();
      if (fragment.text().startsWith(QStringLiteral("regular"))) {
        QCOMPARE(format.fontWeight(), int(QFont::Normal));
        QVERIFY(!format.hasProperty(QTextFormat::TextOutline));
        sawRegular = true;
      } else if (fragment.text() == QStringLiteral("bold")) {
        QCOMPARE(format.fontWeight(), int(QFont::Normal));
        QVERIFY(format.hasProperty(QTextFormat::TextOutline));
        QVERIFY(format.textOutline().widthF() > 0.0);
        QVERIFY(format.fontUnderline());
        sawBold = true;
      } else if (fragment.text().contains(QStringLiteral("black"))) {
        QCOMPARE(format.fontWeight(), int(QFont::Normal));
        QVERIFY(format.hasProperty(QTextFormat::TextOutline));
        sawBlack = true;
      } else if (fragment.text().contains(QStringLiteral("static"))) {
        if (!staticFamily.isEmpty()) {
          QCOMPARE(format.fontWeight(), int(QFont::Bold));
          QVERIFY(!format.hasProperty(QTextFormat::TextOutline));
        }
        sawStatic = true;
      }
    }
    QVERIFY(sawRegular && sawBold && sawBlack);
    if (!staticFamily.isEmpty())
      QVERIFY(sawStatic);
  }

  void pdfExportSettingsBuildPageLayoutsAndRoundTrip() {
    const QPageLayout fallback(
        QPageSize(QPageSize::A4), QPageLayout::Portrait,
        QMarginsF(18.0, 16.0, 18.0, 16.0), QPageLayout::Millimeter);
    const PdfExportSettings defaults = defaultPdfExportSettings(fallback);
    QCOMPARE(defaults.pageSizePreset, 1);
    QVERIFY(!defaults.landscape);
    QVERIFY(!defaults.overrideFonts);
    QVERIFY(!defaults.overrideBaseSize);
    QVERIFY(!defaults.overrideLineHeight);

    PdfExportSettings settings = defaults;
    settings.pageSizePreset = 0;
    QCOMPARE(settings.buildPageLayout(fallback).pageSize().id(), QPageSize::A3);
    settings.pageSizePreset = 2;
    QCOMPARE(settings.buildPageLayout(fallback).pageSize().id(), QPageSize::A5);

    settings.pageSizePreset = 3;
    settings.customWidthMm = 120.0;
    settings.customHeightMm = 200.0;
    settings.landscape = true;
    settings.overrideFonts = true;
    settings.bodyFamilies = QStringList{QStringLiteral("Body Font")};
    settings.englishFamily = QStringLiteral("Latin Font");
    settings.codeFamilies = QStringList{QStringLiteral("Code Font")};
    settings.overrideBaseSize = true;
    settings.baseSizePx = 14.0;
    settings.overrideLineHeight = true;
    settings.lineHeight = 1.5;
    const QPageLayout custom = settings.buildPageLayout(fallback);
    QVERIFY(custom.isValid());
    QCOMPARE(custom.orientation(), QPageLayout::Landscape);
    const QSizeF sizeMm = custom.pageSize().size(QPageSize::Millimeter);
    QCOMPARE(sizeMm, QSizeF(120.0, 200.0));
    const QMarginsF marginsMm = custom.margins(QPageLayout::Millimeter);
    QCOMPARE(marginsMm, fallback.margins(QPageLayout::Millimeter));

    const ExternalMarkdownExportStyle style = settings.toExternalStyle();
    QVERIFY(style.overrideFonts);
    QCOMPARE(style.bodyFamilies, QStringList{QStringLiteral("Body Font")});
    QCOMPARE(style.englishFamily, QStringLiteral("Latin Font"));
    QCOMPARE(style.codeFamilies, QStringList{QStringLiteral("Code Font")});
    QVERIFY(style.overrideBaseSize);
    QCOMPARE(style.baseSizePx, 14.0);
    QVERIFY(style.overrideLineHeight);
    QCOMPARE(style.lineHeight, 1.5);

    // Rich-text PDF exports only choose page fields; they must not disable
    // the Markdown font overrides remembered in the previous settings.
    PdfExportSettings pageOnly = settings;
    pageOnly.pageSizePreset = 2;
    pageOnly.customWidthMm = 148.0;
    pageOnly.customHeightMm = 210.0;
    pageOnly.landscape = false;
    pageOnly.overrideFonts = false;
    pageOnly.bodyFamilies.clear();
    pageOnly.englishFamily.clear();
    pageOnly.codeFamilies.clear();
    pageOnly.overrideBaseSize = false;
    pageOnly.baseSizePx = 12.0;
    pageOnly.overrideLineHeight = false;
    pageOnly.lineHeight = 1.2;
    const PdfExportSettings merged = pageOnly.withFontOverridesFrom(settings);
    QCOMPARE(merged.pageSizePreset, 2);
    QCOMPARE(merged.customWidthMm, 148.0);
    QVERIFY(!merged.landscape);
    QVERIFY(merged.overrideFonts);
    QCOMPARE(merged.bodyFamilies, settings.bodyFamilies);
    QCOMPARE(merged.englishFamily, settings.englishFamily);
    QCOMPARE(merged.codeFamilies, settings.codeFamilies);
    QVERIFY(merged.overrideBaseSize);
    QCOMPARE(merged.baseSizePx, 14.0);
    QVERIFY(merged.overrideLineHeight);
    QCOMPARE(merged.lineHeight, 1.5);

    // Margin inheritance that would leave no printable area is replaced by
    // safe default margins instead of silently producing an empty page.
    const QPageLayout wideMargins(
        QPageSize(QPageSize::A4), QPageLayout::Portrait,
        QMarginsF(90.0, 90.0, 90.0, 90.0), QPageLayout::Millimeter);
    PdfExportSettings a5 = defaults;
    a5.pageSizePreset = 2;
    const QPageLayout a5Layout = a5.buildPageLayout(wideMargins);
    QVERIFY(a5Layout.margins(QPageLayout::Millimeter) ==
            QMarginsF(20.0, 20.0, 20.0, 20.0));
    QVERIFY(!a5Layout.paintRectPixels(1200).isEmpty());

    // The smallest allowed custom page must still leave a positive printable
    // content width after Qt's 2 cm per-side print document margin.
    PdfExportSettings smallPage = defaults;
    smallPage.pageSizePreset = 3;
    smallPage.customWidthMm = 50.0;
    smallPage.customHeightMm = 50.0;
    const QPageLayout smallLayout = smallPage.buildPageLayout(fallback);
    QCOMPARE(smallLayout.margins(QPageLayout::Millimeter),
             QMarginsF(0.0, 0.0, 0.0, 0.0));
    const double smallContentWidth =
        printableContentWidthDocUnits(smallLayout, 1200);
    QVERIFY(smallContentWidth >= 10.0 * 96.0 / 25.4 - 0.5);

    // Malformed/empty font arrays fall back to the current defaults.
    QJsonObject emptyFonts = settings.toJson();
    emptyFonts.insert(QStringLiteral("bodyFamilies"), QJsonArray());
    emptyFonts.insert(QStringLiteral("codeFamilies"), QJsonArray());
    const PdfExportSettings fallbackFonts =
        PdfExportSettings::fromJson(emptyFonts, defaults);
    QVERIFY(fallbackFonts.overrideFonts);
    QCOMPARE(fallbackFonts.bodyFamilies, defaults.bodyFamilies);
    QCOMPARE(fallbackFonts.codeFamilies, defaults.codeFamilies);

    const PdfExportSettings restored =
        PdfExportSettings::fromJson(settings.toJson(), defaults);
    QCOMPARE(restored.pageSizePreset, 3);
    QCOMPARE(restored.customWidthMm, 120.0);
    QCOMPARE(restored.customHeightMm, 200.0);
    QVERIFY(restored.landscape);
    QVERIFY(restored.overrideFonts);
    QCOMPARE(restored.bodyFamilies, settings.bodyFamilies);
    QCOMPARE(restored.englishFamily, settings.englishFamily);
    QCOMPARE(restored.codeFamilies, settings.codeFamilies);
    QVERIFY(restored.overrideBaseSize);
    QCOMPARE(restored.baseSizePx, 14.0);
    QVERIFY(restored.overrideLineHeight);
    QCOMPARE(restored.lineHeight, 1.5);
  }

  void richPdfDialogResetLeavesRememberedMarkdownOverrides() {
    const QPageLayout layout(
        QPageSize(QPageSize::A4), QPageLayout::Portrait,
        QMarginsF(18.0, 16.0, 18.0, 16.0), QPageLayout::Millimeter);
    PdfExportSettings initial = defaultPdfExportSettings(layout);
    initial.overrideFonts = true;
    initial.bodyFamilies = QStringList{QStringLiteral("Remembered Body")};
    initial.englishFamily = QStringLiteral("Remembered English");
    initial.codeFamilies = QStringList{QStringLiteral("Remembered Code")};
    initial.overrideBaseSize = true;
    initial.baseSizePx = 16.0;
    initial.overrideLineHeight = true;
    initial.lineHeight = 1.8;
    initial.pageSizePreset = 3;
    initial.customWidthMm = 120.0;
    initial.customHeightMm = 180.0;

    PdfExportDialog dialog(nullptr, false, layout, initial);
    auto *overrideBox = dialog.findChild<QCheckBox *>();
    QVERIFY(overrideBox);
    for (QCheckBox *box : dialog.findChildren<QCheckBox *>())
      if (box->text() == QStringLiteral("覆盖预览字体"))
        overrideBox = box;
    QVERIFY(overrideBox->isChecked());
    QVERIFY(!overrideBox->isEnabled());
    QPushButton *reset = nullptr;
    for (QPushButton *button : dialog.findChildren<QPushButton *>())
      if (button->text() == QStringLiteral("恢复默认"))
        reset = button;
    QVERIFY(reset);
    reset->click();
    QVERIFY(overrideBox->isChecked());
    const auto combos = dialog.findChildren<QComboBox *>();
    QVERIFY(!combos.isEmpty());
    QCOMPARE(combos.first()->currentIndex(), 1); // restored to A4
  }

  void standardDialogButtonsUseChineseText() {
    QDialogButtonBox box(QDialogButtonBox::Ok | QDialogButtonBox::Cancel |
                         QDialogButtonBox::Yes | QDialogButtonBox::No |
                         QDialogButtonBox::Close | QDialogButtonBox::Apply |
                         QDialogButtonBox::Reset |
                         QDialogButtonBox::RestoreDefaults |
                         QDialogButtonBox::Save | QDialogButtonBox::Discard);
    auto text = [&box](QDialogButtonBox::StandardButton button) {
      const QPushButton *push = box.button(button);
      return push ? push->text() : QString();
    };
    QCOMPARE(text(QDialogButtonBox::Ok), QStringLiteral("确定"));
    QCOMPARE(text(QDialogButtonBox::Cancel), QStringLiteral("取消"));
    QCOMPARE(text(QDialogButtonBox::Yes), QStringLiteral("是"));
    QCOMPARE(text(QDialogButtonBox::No), QStringLiteral("否"));
    QCOMPARE(text(QDialogButtonBox::Close), QStringLiteral("关闭"));
    QCOMPARE(text(QDialogButtonBox::Apply), QStringLiteral("应用"));
    QCOMPARE(text(QDialogButtonBox::Reset), QStringLiteral("重置"));
    QCOMPARE(text(QDialogButtonBox::RestoreDefaults),
             QStringLiteral("恢复默认"));
    QCOMPARE(text(QDialogButtonBox::Save), QStringLiteral("保存"));
    QCOMPARE(text(QDialogButtonBox::Discard), QStringLiteral("放弃"));

    QMessageBox warning(QMessageBox::Warning, QStringLiteral("提示"),
                        QStringLiteral("内容"), QMessageBox::Ok);
    QCOMPARE(warning.button(QMessageBox::Ok)->text(),
             QStringLiteral("确定"));
    QMessageBox question(QMessageBox::Question, QStringLiteral("确认"),
                         QStringLiteral("继续？"),
                         QMessageBox::Yes | QMessageBox::No);
    QCOMPARE(question.button(QMessageBox::Yes)->text(), QStringLiteral("是"));
    QCOMPARE(question.button(QMessageBox::No)->text(), QStringLiteral("否"));
  }

  void pdfExportShowsOptionsBeforeSaveLocation() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    Editor editor;
    editor.load(QStringLiteral("正文\n"), QStringLiteral("<p>正文</p>"));
    editor.show();
    QApplication::processEvents();
    Office *office = editor.officeWidget();
    QVERIFY(office);
    QAction *pdfAction = nullptr;
    for (QAction *action : office->findChildren<QAction *>())
      if (action->text() == QStringLiteral("PDF…"))
        pdfAction = action;
    QVERIFY(pdfAction && pdfAction->isEnabled());

    const QString pdfPath = QDir(dir.path()).filePath("ordered.pdf");
    QString order;
    bool optionsButtonChecked = false;
    bool fileDialogSeen = false;
    qint64 directorySetMs = -1;
    qint64 lastAcceptMs = -1;
    const QString pdfName = QStringLiteral("ordered.pdf");
    QTimer timer;
    timer.setInterval(10);
    QElapsedTimer elapsed;
    elapsed.start();
    connect(&timer, &QTimer::timeout, &timer, [&] {
      if (elapsed.elapsed() > 10000) {
        order = QStringLiteral("timeout");
        for (QWidget *widget : QApplication::topLevelWidgets()) {
          if (auto *dialog = qobject_cast<QDialog *>(widget))
            if (dialog->isVisible() && dialog->isModal())
              dialog->reject();
        }
        timer.stop();
        return;
      }
      for (QWidget *widget : QApplication::topLevelWidgets()) {
        auto *options = dynamic_cast<PdfExportDialog *>(widget);
        if (options && options->isVisible()) {
          if (!order.isEmpty()) {
            order = QStringLiteral("file-before-options");
            timer.stop();
            return;
          }
          auto *buttons = options->findChild<QDialogButtonBox *>();
          QPushButton *next =
              buttons ? buttons->button(QDialogButtonBox::Ok) : nullptr;
          QPushButton *cancel =
              buttons ? buttons->button(QDialogButtonBox::Cancel) : nullptr;
          if (!next || next->text() != QStringLiteral("下一步") || !cancel ||
              cancel->text() != QStringLiteral("取消")) {
            order = QStringLiteral("bad-options-buttons");
            timer.stop();
            return;
          }
          order = QStringLiteral("options");
          optionsButtonChecked = true;
          next->click();
          return;
        }
        auto *file = qobject_cast<QFileDialog *>(widget);
        if (file && file->isVisible()) {
          if (order != QStringLiteral("options") &&
              order != QStringLiteral("options-then-file")) {
            order = QStringLiteral("file-before-options");
            timer.stop();
            return;
          }
          order = QStringLiteral("options-then-file");
          if (!fileDialogSeen) {
            fileDialogSeen = true;
            directorySetMs = elapsed.elapsed();
            file->setDirectory(QFileInfo(pdfPath).absolutePath());
            return;
          }
          if (elapsed.elapsed() - directorySetMs < 50)
            return;
          auto *lineEdit =
              file->findChild<QLineEdit *>(QStringLiteral("fileNameEdit"));
          if (!lineEdit || lineEdit->text() != pdfName) {
            file->selectFile(pdfName);
            if (lineEdit && lineEdit->text() != pdfName)
              lineEdit->setText(pdfName);
            return;
          }
          if (lastAcceptMs >= 0 && elapsed.elapsed() - lastAcceptMs < 100)
            return;
          lastAcceptMs = elapsed.elapsed();
          bool scheduled = false;
          if (auto *box = file->findChild<QDialogButtonBox *>()) {
            QPushButton *accept = box->button(QDialogButtonBox::Save);
            if (!accept)
              accept = box->button(QDialogButtonBox::Open);
            if (accept && accept->isEnabled()) {
              QTimer::singleShot(0, accept, [accept] { accept->click(); });
              scheduled = true;
            }
          }
          if (!scheduled)
            QTimer::singleShot(0, file, [file] {
              static_cast<QDialog *>(file)->accept();
            });
          return;
        }
      }
    });
    timer.start();
    pdfAction->trigger();
    timer.stop();
    QVERIFY(optionsButtonChecked);
    QCOMPARE(order, QStringLiteral("options-then-file"));
    QFile pdfFile(pdfPath);
    QVERIFY(pdfFile.open(QIODevice::ReadOnly));
    QVERIFY(pdfFile.readAll().startsWith("%PDF-"));
  }

  void pagedOutputHelperFitsPdfAndGeometry() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage photo(8, 8, QImage::Format_ARGB32);
    photo.fill(Qt::blue);
    QVERIFY(photo.save(QDir(dir.path()).filePath("assets/photo.png"), "PNG"));

    QPrinter pdf(QPrinter::HighResolution);
    pdf.setOutputFormat(QPrinter::PdfFormat);
    const QRect paint =
        pdf.pageLayout().paintRectPixels(pdf.resolution());
    QVERIFY(paint.width() > 0);
    const double expected =
        double(paint.width()) * 96.0 / double(pdf.resolution()) -
        2.0 * double(int((2.0 / 2.54) * 96.0));
    const double contentWidth = printableContentWidthDocUnits(pdf);
    QVERIFY(contentWidth > 0.0);
    QVERIFY(qAbs(contentWidth - expected) < 1e-6);
    QVERIFY(qAbs(printableContentWidthDocUnits(pdf.pageLayout(),
                                               pdf.resolution()) -
                 contentWidth) < 1e-6);
    const double contentPoints = contentWidth * 72.0 / 96.0;
    QVERIFY2(contentPoints > 350.0 && contentPoints < 550.0,
             qPrintable(QString::number(contentPoints)));

    QTextDocument doc;
    {
      auto format = doc.rootFrame()->frameFormat();
      format.setTopMargin(50);
      format.setBottomMargin(900);
      doc.rootFrame()->setFrameFormat(format);
    }
    QTextCursor cursor(&doc);
    cursor.insertText(QStringLiteral("Paged export text\n"));
    auto *table = cursor.insertTable(2, 2);
    Markdown::layoutTable(table, {1200, 800}, 5);
    Markdown::setOriginalConstraints(
        table, Markdown::constraintsFromWidths({1200, 800}, 2));
    QTextCursor end(&doc);
    end.movePosition(QTextCursor::End);
    end.insertBlock();
    QTextImageFormat image;
    image.setName(QStringLiteral("assets/photo.png"));
    image.setWidth(1200);
    image.setHeight(600);
    image.setProperty(QTextFormat::ImageAltText, QStringLiteral("photo"));
    end.insertImage(image);

    auto outputClone = prepareOutputDocument(&doc);
    QVERIFY(outputClone);
    fitOutputDocumentToPage(outputClone.get(), contentWidth);
    QCOMPARE(outputClone->rootFrame()->frameFormat().topMargin(), 0.0);
    QCOMPARE(outputClone->rootFrame()->frameFormat().bottomMargin(), 0.0);
    auto *fittedTable = Markdown::tables(outputClone.get()).at(0);
    const QList<int> widths = Markdown::widths(fittedTable);
    qint64 widthSum = 0;
    for (int width : widths)
      widthSum += width;
    // Collapsed grid border 1 adds 4 units around the column widths.
    QVERIFY2(double(widthSum) + 4.0 <= contentWidth + 0.5,
             qPrintable(QStringLiteral("sum %1 width %2")
                            .arg(widthSum)
                            .arg(contentWidth)));
    for (auto block = outputClone->begin(); block.isValid(); block = block.next())
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const auto format = it.fragment().charFormat();
        if (!format.isImageFormat())
          continue;
        const auto fittedImage = format.toImageFormat();
        QVERIFY(fittedImage.width() <= contentWidth + 0.01);
        QVERIFY(qAbs(fittedImage.width() - contentWidth) < 0.01);
        QVERIFY(qAbs(fittedImage.height() - contentWidth / 2.0) < 0.01);
      }

    const QString pdfPath = QDir(dir.path()).filePath("paged.pdf");
    pdf.setOutputFileName(pdfPath);
    outputClone->print(&pdf);
    QVERIFY(pdf.printerState() != QPrinter::Error);
    QFile pdfFile(pdfPath);
    QVERIFY(pdfFile.open(QIODevice::ReadOnly));
    const QByteArray pdfBytes = pdfFile.readAll();
    QVERIFY(pdfBytes.startsWith("%PDF-"));
    QVERIFY(pdfBytes.size() > 1000);
    QVERIFY(pdfBytes.contains("/MediaBox"));
    QVERIFY2(pdfBytes.contains("/Count 1"),
             "expected a single page without a blank trailing page");

    std::unique_ptr<QTextDocument> proxy(outputClone->clone());
    proxy->setDocumentMargin(0.0);
    proxy->setPageSize(QSizeF(contentWidth, contentWidth * 1.5));
    QCOMPARE(proxy->pageCount(), 1);
    auto *layout = proxy->documentLayout();
    auto *proxyTable = Markdown::tables(proxy.get()).at(0);
    QVERIFY2(layout->frameBoundingRect(proxyTable).width() <=
                 contentWidth + 1.0,
             qPrintable(QStringLiteral("table %1 page %2")
                            .arg(layout->frameBoundingRect(proxyTable).width())
                            .arg(contentWidth)));
    QTextBlock imageBlock;
    for (auto block = proxy->begin(); block.isValid(); block = block.next()) {
      if (block.text().contains(QChar::ObjectReplacementCharacter)) {
        imageBlock = block;
        break;
      }
    }
    QVERIFY(imageBlock.isValid());
    QVERIFY(imageBlock.layout());
    QVERIFY(imageBlock.layout()->lineCount() > 0);
    const QTextLine imageLine = imageBlock.layout()->lineForTextPosition(0);
    QVERIFY(imageLine.isValid());
    QVERIFY2(imageLine.naturalTextWidth() <= contentWidth + 1.0,
             qPrintable(QStringLiteral("image line %1 page %2")
                            .arg(imageLine.naturalTextWidth())
                            .arg(contentWidth)));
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
    CREATE_SYMLINK_OR_SKIP(target,
                           QDir(dir.path()).filePath("entries/link.json"),
                           false);
    QVERIFY(writeAssetFile(dir.path(), "victim.png"));
    const QSet<QString> skip{QStringLiteral("entries/loaded.json")};
    QVERIFY(!removeUnreferencedAssets(dir.path(), {}, true, {}, skip));
    QVERIFY(QFile::exists(QDir(dir.path()).filePath("assets/victim.png")));
  }

};

QObject *createAssetsExportTests() { return new AssetsExportTests; }

#include "test_assets_export.moc"
