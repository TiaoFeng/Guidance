#include "test_support.h"
#include "external_preview.h"
#include "linked_document.h"
#include <QtTest>

class ExternalDocumentTests : public QObject {
  Q_OBJECT

private slots:
  void externalPathValidationRejectsUnsafeTargets() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(dataDir));
    QVERIFY(QDir().mkpath(QDir(docsDir).filePath("实验1")));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;

    const QString report =
        QDir(docsDir).filePath(QStringLiteral("实验1/report.md"));
    {
      QFile file(report);
      QVERIFY(file.open(QIODevice::WriteOnly));
      QVERIFY(file.write("# 实验1\n") == QByteArray("# 实验1\n").size());
    }
    QString error;
    const QString normalized = normalizedExternalMarkdownPath(report, &error);
    QVERIFY2(!normalized.isEmpty(), qPrintable(error));
    QCOMPARE(normalized, QDir::cleanPath(QFileInfo(report).canonicalFilePath()));
    QVERIFY(validateExternalMarkdownPath(normalized, &error));

    // Relative, missing, wrong suffix, directory and data-directory targets.
    QVERIFY(normalizedExternalMarkdownPath(QStringLiteral("report.md"),
                                           &error).isEmpty());
    QVERIFY(normalizedExternalMarkdownPath(
                QDir(docsDir).filePath("missing.md"), &error).isEmpty());
    const QString textFile = QDir(docsDir).filePath("note.txt");
    {
      QFile file(textFile);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("x");
    }
    QVERIFY(normalizedExternalMarkdownPath(textFile, &error).isEmpty());
    QVERIFY(normalizedExternalMarkdownPath(docsDir, &error).isEmpty());

    const QString insideData =
        QDir(dataDir).filePath("entries/leak.md");
    QVERIFY(QDir(dataDir).mkpath("entries"));
    {
      QFile file(insideData);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("# leak\n");
    }
    QVERIFY(normalizedExternalMarkdownPath(insideData, &error).isEmpty());
    QVERIFY(!error.isEmpty());

    // A symlink to a valid outside file resolves to the canonical target.
    const QString linkPath = QDir(docsDir).filePath("link.md");
    if (createSymlinkFile(report, linkPath)) {
      SymlinkCleanup cleanup(linkPath, false);
      const QString linked = normalizedExternalMarkdownPath(linkPath, &error);
      QVERIFY2(!linked.isEmpty(), qPrintable(error));
      QCOMPARE(linked, normalized);
    }

    // A stored symlink is refused on read/write validation.
    if (createSymlinkFile(report, linkPath)) {
      SymlinkCleanup cleanup(linkPath, false);
      QVERIFY(!validateExternalMarkdownPath(linkPath, &error));
      QVERIFY(!error.isEmpty());
    }
  }

  void externalPathRejectsDataDirectoryEvenWhenDataDirIsSymlink() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString realData = QDir(dir.path()).filePath("real-data");
    QVERIFY(QDir().mkpath(QDir(realData).filePath("docs")));
    const QString dataLink = QDir(dir.path()).filePath("data-link");
    if (!createSymlinkFile(realData, dataLink, true)) {
      SYMLINK_STRICT_FAIL();
      QSKIP("cannot create directory symlinks on this platform");
    }
    SymlinkCleanup cleanup(dataLink, true);
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataLink;
    const QString target = QDir(realData).filePath("docs/in-data.md");
    QFile file(target);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("# inside\n");
    QString error;
    QVERIFY(normalizedExternalMarkdownPath(target, &error).isEmpty());
    QVERIFY(!error.isEmpty());
  }

  void linkedDocumentRoundTripPreservesEncodingAndLineEndings() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(dataDir));
    QVERIFY(QDir().mkpath(docsDir));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;

    auto writeRaw = [&](const QString &path, const QByteArray &bytes) {
      QFile file(path);
      return file.open(QIODevice::WriteOnly) &&
             file.write(bytes) == bytes.size();
    };
    auto readRaw = [&](const QString &path) {
      QFile file(path);
      return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };

    // UTF-8 without BOM, CRLF, trailing newline.
    const QString crlfPath = QDir(docsDir).filePath("crlf.md");
    const QByteArray crlfBytes("# 标题\r\n\r\n正文\r\n");
    QVERIFY(writeRaw(crlfPath, crlfBytes));
    LinkedDocument doc;
    QString error;
    QVERIFY2(readLinkedDocument(crlfPath, &doc, &error), qPrintable(error));
    QCOMPARE(doc.encoding, QStringLiteral("UTF-8"));
    QVERIFY(!doc.bom);
    QCOMPARE(doc.lineEnding, QStringLiteral("\r\n"));
    QCOMPARE(doc.text, QStringLiteral("# 标题\n\n正文\n"));
    bool missing = false;
    QVERIFY2(linkedDocumentMatchesDisk(doc, &missing, &error),
             qPrintable(error));

    QVERIFY2(writeLinkedDocument(&doc, QStringLiteral("# 标题\n\n正文\n修改\n"),
                                 &error),
             qPrintable(error));
    QCOMPARE(readRaw(crlfPath), QByteArray("# 标题\r\n\r\n正文\r\n修改\r\n"));

    // UTF-8 BOM is preserved.
    const QString bomPath = QDir(docsDir).filePath("bom.md");
    const QByteArray bomBytes = QByteArray::fromHex("efbbbf") + "line\n";
    QVERIFY(writeRaw(bomPath, bomBytes));
    QVERIFY2(readLinkedDocument(bomPath, &doc, &error), qPrintable(error));
    QVERIFY(doc.bom);
    QCOMPARE(doc.encoding, QStringLiteral("UTF-8"));
    QVERIFY2(writeLinkedDocument(&doc, QStringLiteral("line\nnext\n"), &error),
             qPrintable(error));
    QCOMPARE(readRaw(bomPath), QByteArray::fromHex("efbbbf") + "line\nnext\n");

    // UTF-16LE with BOM and CRLF.
    const QString utf16Path = QDir(docsDir).filePath("utf16.md");
    QStringEncoder encoder(QStringConverter::Utf16LE);
    QByteArray utf16Payload = encoder.encode(QStringLiteral("甲\r\n乙\r\n"));
    QVERIFY(!encoder.hasError());
    const QByteArray utf16Bytes = QByteArray::fromHex("fffe") + utf16Payload;
    QVERIFY(writeRaw(utf16Path, utf16Bytes));
    QVERIFY2(readLinkedDocument(utf16Path, &doc, &error), qPrintable(error));
    QCOMPARE(doc.encoding, QStringLiteral("UTF-16LE"));
    QVERIFY(doc.bom);
    QCOMPARE(doc.lineEnding, QStringLiteral("\r\n"));
    QCOMPARE(doc.text, QStringLiteral("甲\n乙\n"));
    QVERIFY2(writeLinkedDocument(&doc, QStringLiteral("甲\n丙\n"), &error),
             qPrintable(error));
    QStringDecoder decoder(QStringConverter::Utf16LE);
    const QByteArray rewritten = readRaw(utf16Path);
    QVERIFY(rewritten.startsWith(QByteArray::fromHex("fffe")));
    const QString decoded =
        decoder.decode(QByteArrayView(rewritten.constData() + 2,
                                      rewritten.size() - 2));
    QVERIFY(!decoder.hasError());
    QCOMPARE(decoded, QStringLiteral("甲\r\n丙\r\n"));

    // Invalid UTF-8 is refused instead of being silently replaced.
    const QString badPath = QDir(docsDir).filePath("bad.md");
    QVERIFY(writeRaw(badPath, QByteArray("ok\xff\xfe", 4)));
    QVERIFY(!readLinkedDocument(badPath, &doc, &error));
    QVERIFY(!error.isEmpty());
  }

  void linkedDocumentDetectsExternalChangeAndMissingFile() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(dataDir));
    QVERIFY(QDir().mkpath(docsDir));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;
    const QString path = QDir(docsDir).filePath("report.md");
    {
      QFile file(path);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("v1\n");
    }
    LinkedDocument doc;
    QString error;
    QVERIFY2(readLinkedDocument(path, &doc, &error), qPrintable(error));
    bool missing = false;
    QVERIFY(linkedDocumentMatchesDisk(doc, &missing, &error));
    // External edit changes the hash.
    {
      QFile file(path);
      QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
      file.write("v2\n");
    }
    QVERIFY(!linkedDocumentMatchesDisk(doc, &missing, &error));
    QVERIFY(!missing);
    // Removing the file reports missing separately from a conflict.
    QVERIFY(QFile::remove(path));
    QVERIFY(!linkedDocumentMatchesDisk(doc, &missing, &error));
    QVERIFY(missing);
  }

  void diaryStoreLinkRoundTripFormatUpgradeAndRebuild() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(dataDir));
    QVERIFY(QDir().mkpath(QDir(docsDir).filePath("实验1")));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;
    const QString external =
        QDir(docsDir).filePath(QStringLiteral("实验1/report.md"));
    {
      QFile file(external);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("# report\n");
    }
    QString error;
    const QString link = normalizedExternalMarkdownPath(external, &error);
    QVERIFY2(!link.isEmpty(), qPrintable(error));

    DiaryStore store(dataDir);
    EntryRecord root;
    EntryRecord notebook;
    notebook.title = QStringLiteral("实验报告");
    notebook.body = QStringLiteral("cover");
    EntryRecord internal;
    internal.title = QStringLiteral("普通文档");
    internal.body = QStringLiteral("body");
    EntryRecord linked;
    linked.title = QStringLiteral("实验1-report.md");
    linked.link = link;
    // Even if an in-memory body were present, linked content must not be
    // written into the internal entry file.
    linked.body = QStringLiteral("external content must not persist");
    notebook.children = {internal, linked};
    root.children = {notebook};

    DiaryStore::SaveStats stats;
    QVERIFY2(store.save(&root, &stats, &error), qPrintable(error));
    QVERIFY(QFile::exists(external));
    {
      QFile index(store.indexPath());
      QVERIFY(index.open(QIODevice::ReadOnly));
      QCOMPARE(
          QJsonDocument::fromJson(index.readAll()).object()["format"].toInt(),
          3);
    }
    {
      QFile linkedFile(QDir(dataDir).filePath("entries/实验1-report.md.json"));
      QVERIFY(linkedFile.exists());
      QVERIFY(linkedFile.open(QIODevice::ReadOnly));
      const auto linkedJson =
          QJsonDocument::fromJson(linkedFile.readAll()).object();
      QCOMPARE(linkedJson["link"].toString(), link);
      QVERIFY(linkedJson["body"].toString().isEmpty());
      QVERIFY(linkedJson["rich"].toString().isEmpty());
    }

    // The external file was never written by DiaryStore::save().
    {
      QFile externalCheck(external);
      QVERIFY(externalCheck.open(QIODevice::ReadOnly));
      QCOMPARE(externalCheck.readAll(), QByteArray("# report\n"));
    }

    // Reload and save again: both entry files hit the hash cache.
    DiaryStore store2(dataDir);
    EntryRecord loaded;
    QVERIFY2(store2.loadIndexFile(&loaded, &error), qPrintable(error));
    QCOMPARE(loaded.children.size(), 1);
    QCOMPARE(loaded.children.at(0).children.size(), 2);
    const EntryRecord &loadedLinked = loaded.children.at(0).children.at(1);
    QCOMPARE(loadedLinked.link, link);
    QVERIFY(loadedLinked.body.isEmpty());
    DiaryStore::SaveStats secondStats;
    QVERIFY2(store2.save(&loaded, &secondStats, &error), qPrintable(error));
    QCOMPARE(secondStats.entriesWritten, 0);
    QCOMPARE(secondStats.entriesSkipped, 3);

    // Removing the linked entry deletes only its metadata file.
    loaded.children[0].children.removeAt(1);
    QVERIFY2(store2.save(&loaded, &secondStats, &error), qPrintable(error));
    QVERIFY(!QFile::exists(QDir(dataDir).filePath("entries/实验1-report.md.json")));
    QVERIFY(QFile::exists(external));

    // A format-2 index is still readable and upgrades to format 3.
    const QString legacyDir = QDir(dir.path()).filePath("legacy");
    QVERIFY(QDir().mkpath(QDir(legacyDir).filePath("entries")));
    DiaryStore legacyStore(legacyDir);
    const QJsonObject entryPayload{{"title", QStringLiteral("旧条目")},
                                   {"body", QStringLiteral("旧正文")},
                                   {"rich", QString()}};
    QVERIFY(writeJson(QDir(legacyDir).filePath("entries/旧条目.json"),
                      entryPayload, &error));
    const QJsonObject legacyIndex{
        {"format", 2},
        {"about", QJsonArray{QJsonObject{{"title", QStringLiteral("旧条目")},
                                         {"file", QStringLiteral("entries/旧条目.json")},
                                         {"children", QJsonArray()}}}}};
    QVERIFY(writeJson(legacyStore.indexPath(), legacyIndex, &error));
    EntryRecord legacyRoot;
    QVERIFY2(legacyStore.loadIndexFile(&legacyRoot, &error), qPrintable(error));
    QCOMPARE(legacyRoot.children.size(), 1);
    QCOMPARE(legacyRoot.children.at(0).body, QStringLiteral("旧正文"));
    QVERIFY2(legacyStore.save(&legacyRoot, nullptr, &error), qPrintable(error));
    QFile upgraded(legacyStore.indexPath());
    QVERIFY(upgraded.open(QIODevice::ReadOnly));
    QCOMPARE(QJsonDocument::fromJson(upgraded.readAll()).object()["format"].toInt(),
             3);
  }

  void rebuildRecoversLinkedEntryFlatWithoutTouchingTarget() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(QDir(dataDir).filePath("entries")));
    QVERIFY(QDir().mkpath(docsDir));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;
    const QString external = QDir(docsDir).filePath("report.md");
    {
      QFile file(external);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("report\n");
    }
    QString error;
    const QString link = normalizedExternalMarkdownPath(external, &error);
    QVERIFY2(!link.isEmpty(), qPrintable(error));
    const QJsonObject payload{{"title", QStringLiteral("实验1-report.md")},
                              {"body", QString()},
                              {"rich", QString()},
                              {"link", link}};
    QVERIFY(writeJson(QDir(dataDir).filePath("entries/实验1-report.md.json"),
                      payload, &error));
    DiaryStore store(dataDir);
    EntryRecord root;
    int skipped = 0;
    QVERIFY2(store.rebuildFromEntries(&root, &skipped), qPrintable(error));
    QCOMPARE(skipped, 0);
    QCOMPARE(root.children.size(), 1);
    QCOMPARE(root.children.at(0).link, link);
    QVERIFY(QFile::exists(external));
  }

  void externalImageResolverEnforcesDirectoryContainment() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).filePath("notes");
    const QString outside = QDir(dir.path()).filePath("outside");
    QVERIFY(QDir().mkpath(QDir(root).filePath("images")));
    QVERIFY(QDir().mkpath(outside));
    QImage image(8, 8, QImage::Format_ARGB32);
    image.fill(Qt::red);
    const QString rootImage = QDir(root).filePath("images/pic.png");
    const QString outsideImage = QDir(outside).filePath("secret.png");
    QVERIFY(image.save(rootImage, "PNG"));
    QVERIFY(image.save(outsideImage, "PNG"));

    const QString canonicalRootImage =
        QDir::cleanPath(QFileInfo(rootImage).canonicalFilePath());
    QCOMPARE(resolveExternalDocumentImage(root, QStringLiteral("images/pic.png")),
             canonicalRootImage);
    QCOMPARE(
        resolveExternalDocumentImage(root, QStringLiteral("./images/pic.png")),
        canonicalRootImage);
    QCOMPARE(resolveExternalDocumentImage(
                 root, QStringLiteral("images/../images/pic.png")),
             canonicalRootImage);

    QVERIFY(resolveExternalDocumentImage(root, QStringLiteral("../outside/secret.png"))
                .isEmpty());
    QVERIFY(resolveExternalDocumentImage(root, rootImage).isEmpty());
    QVERIFY(resolveExternalDocumentImage(root, QStringLiteral("/etc/passwd"))
                .isEmpty());
    QVERIFY(resolveExternalDocumentImage(root, QStringLiteral("https://x/a.png"))
                .isEmpty());
    QVERIFY(resolveExternalDocumentImage(root, QStringLiteral("file:///a.png"))
                .isEmpty());
    QVERIFY(resolveExternalDocumentImage(root, QStringLiteral("data:image/png;base64,AA"))
                .isEmpty());
    QVERIFY(resolveExternalDocumentImage(root, QStringLiteral("images\\pic.png"))
                .isEmpty());
    QVERIFY(resolveExternalDocumentImage(root, QStringLiteral("images/pic.png:ads"))
                .isEmpty());
    QVERIFY(resolveExternalDocumentImage(root, QStringLiteral("images/missing.png"))
                .isEmpty());
    QVERIFY(resolveExternalDocumentImage(QString(), QStringLiteral("images/pic.png"))
                .isEmpty());

    const QString escapeLink = QDir(root).filePath("escape.png");
    if (createSymlinkFile(outsideImage, escapeLink)) {
      SymlinkCleanup cleanup(escapeLink, false);
      QVERIFY(resolveExternalDocumentImage(root, QStringLiteral("escape.png"))
                  .isEmpty());
    }

    GuidanceDocument externalDoc;
    externalDoc.setExternalImageRoot(root);
    const QVariant loaded = externalDoc.loadResource(
        QTextDocument::ImageResource, QUrl(QStringLiteral("images/pic.png")));
    QVERIFY(loaded.isValid());
    QVERIFY(!loaded.value<QImage>().isNull());
    const QVariant escaped = externalDoc.loadResource(
        QTextDocument::ImageResource,
        QUrl(QStringLiteral("../outside/secret.png")));
    QVERIFY(!escaped.isValid());

    // Default (diary) documents must not load external relative images.
    GuidanceDocument diaryDoc;
    const QVariant diaryImage = diaryDoc.loadResource(
        QTextDocument::ImageResource, QUrl(QStringLiteral("images/pic.png")));
    QVERIFY(!diaryImage.isValid());
  }

  void externalPreviewRendersRelativeImagesAndFormulasWithoutRewriting() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).filePath("notes");
    const QString outside = QDir(dir.path()).filePath("outside");
    QVERIFY(QDir().mkpath(QDir(root).filePath("images")));
    QVERIFY(QDir().mkpath(outside));
    QImage image(8, 8, QImage::Format_ARGB32);
    image.fill(Qt::blue);
    QVERIFY(image.save(QDir(root).filePath("images/pic.png"), "PNG"));
    QVERIFY(image.save(QDir(outside).filePath("secret.png"), "PNG"));

    const QString markdown = QStringLiteral(
        "# 标题\n\n"
        "相对图片 ![图](images/pic.png) 与非法图片 ![](../outside/secret.png)\n\n"
        "行内公式 $E=mc^2$ 与代码 `$notmath$`。\n\n"
        "$$\n\\frac{a}{b}\n$$\n\n"
        "```\n$x$\n```\n");
    const QString original = markdown;
    QTextDocument doc;
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11);
    buildExternalMarkdownPreview(&doc, markdown, root, font, QColor(Qt::black));
    QCOMPARE(markdown, original);

    int relativeImages = 0, formulaImages = 0, invalidImages = 0;
    QStringList formulaNames;
    for (QTextBlock b = doc.begin(); b.isValid(); b = b.next()) {
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat cf = it.fragment().charFormat();
        if (!cf.isImageFormat())
          continue;
        const QString name = cf.toImageFormat().name();
        if (name == QLatin1String("images/pic.png")) {
          ++relativeImages;
          const QVariant res =
              doc.resource(QTextDocument::ImageResource, QUrl(name));
          QVERIFY(res.isValid());
          QVERIFY(!res.value<QImage>().isNull());
        } else if (name.startsWith(QLatin1String("guidance-formula-"))) {
          ++formulaImages;
          formulaNames << name;
          const QVariant res =
              doc.resource(QTextDocument::ImageResource, QUrl(name));
          QVERIFY(res.isValid());
          QVERIFY(!res.value<QImage>().isNull());
        } else if (name.contains(QLatin1String("secret.png"))) {
          ++invalidImages;
        }
      }
    }
    QCOMPARE(relativeImages, 1);
    QVERIFY(formulaImages >= 2);
    QCOMPARE(formulaNames.removeDuplicates(), 0);
    QVERIFY(invalidImages == 0);
    // Inline code and fenced code must keep their literal dollar source.
    QVERIFY(doc.toPlainText().contains(QStringLiteral("`$notmath$`")) ||
            doc.toPlainText().contains(QStringLiteral("$notmath$")));
    QVERIFY(doc.toPlainText().contains(QStringLiteral("$x$")));
    QVERIFY(!doc.toPlainText().contains(QStringLiteral("$E=mc^2$")));
  }

  void treeAdapterPreservesLinkRole() {
    Tree tree;
    auto *notebook = new Entry(tree.invisibleRootItem(),
                               QStringLiteral("实验报告"));
    auto *linked = new Entry(notebook, QStringLiteral("实验1-report.md"));
    linked->setData(0, EntryLink, QStringLiteral("/tmp/report.md"));
    const EntryRecord root = collectEntryRecords(tree.invisibleRootItem());
    QCOMPARE(root.children.size(), 1);
    QCOMPARE(root.children.at(0).children.size(), 1);
    QCOMPARE(root.children.at(0).children.at(0).link,
             QStringLiteral("/tmp/report.md"));
    QTreeWidget copyTree;
    copyTree.setColumnCount(1);
    populateTreeFromRecords(root, copyTree.invisibleRootItem());
    QCOMPARE(copyTree.topLevelItemCount(), 1);
    QCOMPARE(copyTree.topLevelItem(0)->childCount(), 1);
    QCOMPARE(copyTree.topLevelItem(0)->child(0)->data(0, EntryLink).toString(),
             QStringLiteral("/tmp/report.md"));
  }
};

QObject *createExternalDocumentTests() { return new ExternalDocumentTests; }

#include "test_external_docs.moc"
