#include "test_support.h"
#include <QPrinter>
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

};

QObject *createAssetsExportTests() { return new AssetsExportTests; }

#include "test_assets_export.moc"
