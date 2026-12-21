#include "test_support.h"
#include "diary_window.h"
#include "external_preview.h"
#include "linked_document.h"
#include <QtTest>
#include <functional>

namespace {
void answerMessageBoxLater(QMessageBox::StandardButton button) {
  static std::function<void()> poll;
  poll = [button] {
    for (QWidget *widget : QApplication::topLevelWidgets()) {
      auto *box = qobject_cast<QMessageBox *>(widget);
      if (!box || !box->isVisible())
        continue;
      if (QAbstractButton *candidate = box->button(button)) {
        candidate->click();
        return;
      }
    }
    QTimer::singleShot(20, poll);
  };
  QTimer::singleShot(20, poll);
}
} // namespace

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
    externalDoc.setBaseUrl(QUrl::fromLocalFile(root + "/"));
    const QVariant loaded = externalDoc.loadResource(
        QTextDocument::ImageResource, QUrl(QStringLiteral("images/pic.png")));
    QVERIFY(loaded.isValid());
    QVERIFY(!loaded.value<QImage>().isNull());
    const QVariant loadedResolved = externalDoc.loadResource(
        QTextDocument::ImageResource, QUrl::fromLocalFile(rootImage));
    QVERIFY(loadedResolved.isValid());
    QVERIFY(!loadedResolved.value<QImage>().isNull());
    const QVariant escaped = externalDoc.loadResource(
        QTextDocument::ImageResource,
        QUrl(QStringLiteral("../outside/secret.png")));
    QVERIFY(!escaped.isValid());
    const QVariant escapedResolved = externalDoc.loadResource(
        QTextDocument::ImageResource, QUrl::fromLocalFile(outsideImage));
    QVERIFY(!escapedResolved.isValid());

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
    doc.setBaseUrl(QUrl::fromLocalFile(root + "/"));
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
          const QVariant resolved = doc.resource(
              QTextDocument::ImageResource,
              doc.baseUrl().resolved(QUrl(name)));
          QVERIFY(resolved.isValid());
          QVERIFY(!resolved.value<QImage>().isNull());
        } else if (name.startsWith(QLatin1String("guidance-formula-"))) {
          ++formulaImages;
          formulaNames << name;
          const QVariant res =
              doc.resource(QTextDocument::ImageResource, QUrl(name));
          QVERIFY(res.isValid());
          QVERIFY(!res.value<QImage>().isNull());
          const QVariant resolved = doc.resource(
              QTextDocument::ImageResource,
              doc.baseUrl().resolved(QUrl(name)));
          QVERIFY(resolved.isValid());
          QVERIFY(!resolved.value<QImage>().isNull());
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

  void editorExternalModeKeepsSourceAuthoritative() {
    Editor editor;
    QStringList externalEmits;
    int internalEmits = 0;
    editor.externalEdited = [&](const QString &text) {
      externalEmits << text;
    };
    editor.edited = [&](const QString &, const QString &) { ++internalEmits; };
    editor.setSourceMode(true);

    const QString original = QStringLiteral("# 标题\n\n正文 $x^2$ 结束");
    editor.loadExternal(original, QString());
    QVERIFY(editor.isExternalMode());
    QVERIFY(editor.isSourceMode());
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), original);
    QVERIFY(writingPageOf(editor)->isReadOnly());

    // Edit the source document, then switch to the read-only rich preview.
    QTextCursor cursor(sourceDocumentOf(editor));
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(QStringLiteral("\n\n新增 $y$"));
    const QString edited = original + QStringLiteral("\n\n新增 $y$");
    QVERIFY(editor.flushPendingEdits());
    QCOMPARE(externalEmits.last(), edited);
    QCOMPARE(internalEmits, 0);

    editor.setSourceMode(false);
    QVERIFY(!editor.isSourceMode());
    QVERIFY(editor.isExternalMode());
    QVERIFY(writingPageOf(editor)->isReadOnly());
    // The rich preview resolves formula images against the real page baseUrl.
    int previewFormulas = 0;
    {
      QTextDocument *previewDoc = richDocumentOf(editor);
      for (QTextBlock block = previewDoc->begin(); block.isValid();
           block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
          const QTextCharFormat cf = it.fragment().charFormat();
          if (!cf.isImageFormat() ||
              !cf.toImageFormat().name().startsWith(
                  QLatin1String("guidance-formula-")))
            continue;
          ++previewFormulas;
          const QUrl url(cf.toImageFormat().name());
          const QVariant relative =
              previewDoc->resource(QTextDocument::ImageResource, url);
          const QVariant resolved = previewDoc->resource(
              QTextDocument::ImageResource, previewDoc->baseUrl().resolved(url));
          QVERIFY(relative.isValid());
          QVERIFY(resolved.isValid());
          QVERIFY(!relative.value<QImage>().isNull());
          QVERIFY(!resolved.value<QImage>().isNull());
        }
      }
    }
    QVERIFY(previewFormulas >= 2);
    // The rich preview renders content but is never serialized back, and
    // read-only editing paths (typing/paste/drag) must not mutate it.
    QVERIFY(!richDocumentOf(editor)->isEmpty());
    const QString previewText = richDocumentOf(editor)->toPlainText();
    QTest::keyClicks(writingPageOf(editor), QStringLiteral("NO_EDIT"));
    QApplication::clipboard()->setText(QStringLiteral("clipboard text"));
    QTest::keyClick(writingPageOf(editor), Qt::Key_V, Qt::ControlModifier);
    QCOMPARE(richDocumentOf(editor)->toPlainText(), previewText);
    QVERIFY(editor.flushPendingEdits() == false);
    QCOMPARE(internalEmits, 0);

    editor.setSourceMode(true);
    QVERIFY(editor.isSourceMode());
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), edited);

    // Loading an ordinary entry leaves external mode and makes the rich
    // page editable again.
    editor.load(QStringLiteral("internal"), QStringLiteral("<p>internal</p>"));
    QVERIFY(!editor.isExternalMode());
    editor.setSourceMode(false);
    QVERIFY(!writingPageOf(editor)->isReadOnly());
    QCOMPARE(richDocumentOf(editor)->toPlainText(), QStringLiteral("internal"));
  }

  void diaryLoadsAndSavesLinkedDocumentInPlace() {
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
      file.write("# 原始\n\n正文\n");
    }
    QString error;
    const QString link = normalizedExternalMarkdownPath(external, &error);
    QVERIFY2(!link.isEmpty(), qPrintable(error));
    QVERIFY(writeJson(
        QDir(dataDir).filePath("entries/实验报告.json"),
        QJsonObject{{"title", QStringLiteral("实验报告")},
                    {"body", QStringLiteral("封面")},
                    {"rich", QString()}},
        &error));
    QVERIFY(writeJson(
        QDir(dataDir).filePath("entries/实验1-report.md.json"),
        QJsonObject{{"title", QStringLiteral("实验1-report.md")},
                    {"body", QString()},
                    {"rich", QString()},
                    {"link", link}},
        &error));
    QJsonArray children;
    children.append(QJsonObject{
        {"title", QStringLiteral("实验1-report.md")},
        {"file", QStringLiteral("entries/实验1-report.md.json")},
        {"children", QJsonArray()}});
    QJsonArray about;
    about.append(QJsonObject{
        {"title", QStringLiteral("实验报告")},
        {"file", QStringLiteral("entries/实验报告.json")},
        {"children", children}});
    DiaryStore store(dataDir);
    QVERIFY(writeJson(store.indexPath(), QJsonObject{{"format", 3},
                                                    {"about", about}},
                      &error));

    Diary diary(dataDir);
    QVERIFY(diary.start());
    diary.show();
    QApplication::processEvents();
    Tree *tree = nullptr;
    Branch *branch = nullptr;
    Editor *editor = nullptr;
    for (QTreeView *view : diary.findChildren<QTreeView *>()) {
      if (auto *asTree = dynamic_cast<Tree *>(view))
        tree = asTree;
      else if (auto *asBranch = dynamic_cast<Branch *>(view))
        branch = asBranch;
    }
    for (QWidget *widget : diary.findChildren<QWidget *>())
      if (auto *asEditor = dynamic_cast<Editor *>(widget))
        editor = asEditor;
    QVERIFY(tree && branch && editor);
    QCOMPARE(tree->topLevelItemCount(), 1);
    Item *notebook = tree->topLevelItem(0);
    QCOMPARE(notebook->text(0), QStringLiteral("实验报告"));
    QCOMPARE(notebook->childCount(), 1);
    QVERIFY(!tree->isExpanded(tree->indexFromItem(notebook)));
    Item *linked = notebook->child(0);
    QVERIFY(!linked->data(0, EntryLink).toString().isEmpty());
    branch->showBranch(notebook);
    branch->selectItem(linked);
    QApplication::processEvents();
    QVERIFY(editor->isExternalMode());
    QCOMPARE(sourceDocumentOf(*editor)->toPlainText(),
             QStringLiteral("# 原始\n\n正文\n"));
    QVERIFY(writingPageOf(*editor)->isReadOnly());

    QTextCursor cursor(sourceDocumentOf(*editor));
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(QStringLiteral("修改\n"));
    QApplication::processEvents();
    // The debounced auto-save only saves the internal diary; it must never
    // write the mounted external file without an explicit save.
    QTest::qWait(500);
    QApplication::processEvents();
    {
      QFile file(external);
      QVERIFY(file.open(QIODevice::ReadOnly));
      QCOMPARE(file.readAll(), QByteArray("# 原始\n\n正文\n"));
    }
    QAction *saveAction = nullptr;
    for (QAction *action : diary.actions())
      if (action->text() == QStringLiteral("保存"))
        saveAction = action;
    // QWidget::actions() may not include shortcut actions added only to the
    // window; fall back to the unique Save-shortcut action.
    if (!saveAction) {
      for (QAction *action : diary.findChildren<QAction *>())
        if (action->shortcut() == QKeySequence::Save)
          saveAction = action;
    }
    QVERIFY(saveAction);
    saveAction->trigger();
    QApplication::processEvents();
    {
      QFile file(external);
      QVERIFY(file.open(QIODevice::ReadOnly));
      QCOMPARE(file.readAll(), QByteArray("# 原始\n\n正文\n修改\n"));
    }
    diary.close();
    QApplication::processEvents();
    QVERIFY(QFile::exists(external));
  }

  void moveEntriesToNotebookPreservesOrderAndLinks() {
    Tree tree;
    auto *a = new Entry(tree.invisibleRootItem(), QStringLiteral("活页本 A"));
    auto *b = new Entry(tree.invisibleRootItem(), QStringLiteral("活页本 B"));
    auto *first = new Entry(a, QStringLiteral("实验1-report.md"));
    first->setData(0, EntryLink, QStringLiteral("/tmp/one/report.md"));
    auto *internal = new Entry(a, QStringLiteral("内部文档"));
    internal->setData(0, Body, QStringLiteral("body"));
    auto *second = new Entry(a, QStringLiteral("实验2-report.md"));
    second->setData(0, EntryLink, QStringLiteral("/tmp/two/report.md"));
    moveEntriesToOwner({first, internal}, b);
    QCOMPARE(a->childCount(), 1);
    QCOMPARE(a->child(0), second);
    QCOMPARE(b->childCount(), 2);
    QCOMPARE(b->child(0), first);
    QCOMPARE(b->child(1), internal);
    const EntryRecord root = collectEntryRecords(tree.invisibleRootItem());
    QCOMPARE(root.children.size(), 2);
    const EntryRecord &recordA = root.children.at(0);
    const EntryRecord &recordB = root.children.at(1);
    QCOMPARE(recordA.children.size(), 1);
    QVERIFY(recordA.children.at(0).link.endsWith(QStringLiteral("two/report.md")));
    QCOMPARE(recordB.children.size(), 2);
    QVERIFY(recordB.children.at(0).link.endsWith(QStringLiteral("one/report.md")));
    QCOMPARE(recordB.children.at(1).title, QStringLiteral("内部文档"));
  }

  void diaryUnmountAndDeleteNotebookNeverTouchExternalFiles() {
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
      file.write("# report\n");
    }
    QString error;
    const QString link = normalizedExternalMarkdownPath(external, &error);
    QVERIFY2(!link.isEmpty(), qPrintable(error));
    QVERIFY(writeJson(
        QDir(dataDir).filePath("entries/实验报告.json"),
        QJsonObject{{"title", QStringLiteral("实验报告")},
                    {"body", QString()},
                    {"rich", QString()}},
        &error));
    QVERIFY(writeJson(
        QDir(dataDir).filePath("entries/内部.md.json"),
        QJsonObject{{"title", QStringLiteral("内部.md")},
                    {"body", QStringLiteral("internal")},
                    {"rich", QString()}},
        &error));
    QVERIFY(writeJson(
        QDir(dataDir).filePath("entries/实验1-report.md.json"),
        QJsonObject{{"title", QStringLiteral("实验1-report.md")},
                    {"body", QString()},
                    {"rich", QString()},
                    {"link", link}},
        &error));
    QJsonArray children;
    children.append(QJsonObject{
        {"title", QStringLiteral("内部.md")},
        {"file", QStringLiteral("entries/内部.md.json")},
        {"children", QJsonArray()}});
    children.append(QJsonObject{
        {"title", QStringLiteral("实验1-report.md")},
        {"file", QStringLiteral("entries/实验1-report.md.json")},
        {"children", QJsonArray()}});
    QJsonArray about;
    about.append(QJsonObject{
        {"title", QStringLiteral("实验报告")},
        {"file", QStringLiteral("entries/实验报告.json")},
        {"children", children}});
    DiaryStore store(dataDir);
    QVERIFY(writeJson(store.indexPath(),
                      QJsonObject{{"format", 3}, {"about", about}}, &error));

    // 1) Unmount the linked document: only its link/metadata is removed.
    {
      Diary diary(dataDir);
      QVERIFY(diary.start());
      diary.show();
      QApplication::processEvents();
      Tree *tree = nullptr;
      Branch *branch = nullptr;
      for (QTreeView *view : diary.findChildren<QTreeView *>()) {
        if (auto *asTree = dynamic_cast<Tree *>(view))
          tree = asTree;
        else if (auto *asBranch = dynamic_cast<Branch *>(view))
          branch = asBranch;
      }
      QVERIFY(tree && branch);
      Item *notebook = tree->topLevelItem(0);
      branch->showBranch(notebook);
      branch->selectItem(notebook->child(1));
      QApplication::processEvents();
      QAction *del = nullptr;
      for (QAction *action : branch->actions())
        if (action->shortcut() == QKeySequence::Delete)
          del = action;
      QVERIFY(del);
      QVERIFY(del->text() == QStringLiteral("解除挂载"));
      answerMessageBoxLater(QMessageBox::Yes);
      del->trigger();
      QApplication::processEvents();
      QCOMPARE(notebook->childCount(), 1);
      QCOMPARE(notebook->child(0)->text(0), QStringLiteral("内部.md"));
      QVERIFY(QFile::exists(external));
      diary.close();
      QApplication::processEvents();
      QVERIFY(QFile::exists(external));
      QVERIFY(!QFile::exists(
          QDir(dataDir).filePath("entries/实验1-report.md.json")));
      QVERIFY(QFile::exists(QDir(dataDir).filePath("entries/内部.md.json")));
    }

    // 2) Delete the notebook: internal entries are deleted, the external
    // file survives.
    {
      Diary diary(dataDir);
      QVERIFY(diary.start());
      diary.show();
      QApplication::processEvents();
      Tree *tree = nullptr;
      for (QTreeView *view : diary.findChildren<QTreeView *>())
        if (auto *asTree = dynamic_cast<Tree *>(view))
          tree = asTree;
      QVERIFY(tree);
      QVERIFY(tree->topLevelItemCount() == 1);
      QAction *del = nullptr;
      for (QAction *action : tree->actions())
        if (action->shortcut() == QKeySequence::Delete)
          del = action;
      QVERIFY(del);
      answerMessageBoxLater(QMessageBox::Yes);
      del->trigger();
      QApplication::processEvents();
      QCOMPARE(tree->topLevelItemCount(), 0);
      QVERIFY(QFile::exists(external));
      diary.close();
      QApplication::processEvents();
      QVERIFY(QFile::exists(external));
      QVERIFY(!QFile::exists(QDir(dataDir).filePath("entries/内部.md.json")));
      QVERIFY(!QFile::exists(QDir(dataDir).filePath("entries/实验报告.json")));
    }
  }

  void editorExternalPreviewResolvesImagesAndNormalizesStyles() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString root = QDir(dir.path()).filePath("notes");
    QVERIFY(QDir().mkpath(dataDir));
    QVERIFY(QDir().mkpath(QDir(root).filePath("images")));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;
    QImage image(12, 8, QImage::Format_ARGB32);
    image.fill(Qt::green);
    QVERIFY(image.save(QDir(root).filePath("images/pic.png"), "PNG"));
    const QString markdown = QStringLiteral(
        "# 标题 $x$\n\n"
        "正文 $x$ 结束\n\n"
        "图片 ![图](images/pic.png)\n\n"
        "```text\n"
        "code line\n"
        "```\n");
    Editor editor;
    editor.setSourceMode(true);
    editor.loadExternal(markdown, root);
    editor.setSourceMode(false);
    QTextDocument *doc = richDocumentOf(editor);
    QVERIFY(doc);
    // The preview base URL points at the external document directory, and
    // internal asset callers get the data directory again after leaving.
    QCOMPARE(QDir::cleanPath(doc->baseUrl().toLocalFile()),
             QDir::cleanPath(QFileInfo(root).canonicalFilePath()));
    int formulaImages = 0, relativeImages = 0;
    double headingFormulaWidth = 0, bodyFormulaWidth = 0;
    bool codeStyled = false;
    bool inlineParagraphLineHeightOk = false;
    for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
      if (Markdown::code(block)) {
        if (block.blockFormat().hasProperty(QTextFormat::BackgroundBrush) &&
            block.blockFormat().lineHeight() == 100)
          codeStyled = true;
        continue;
      }
      if (block.blockFormat().headingLevel() > 0) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
          const QTextCharFormat cf = it.fragment().charFormat();
          if (cf.isImageFormat() &&
              cf.toImageFormat().name().startsWith(
                  QLatin1String("guidance-formula-"))) {
            ++formulaImages;
            headingFormulaWidth = cf.toImageFormat().width();
          }
        }
        continue;
      }
      bool hasInlineFormula = false;
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat cf = it.fragment().charFormat();
        if (!cf.isImageFormat())
          continue;
        const QString name = cf.toImageFormat().name();
        if (name == QLatin1String("images/pic.png")) {
          ++relativeImages;
          const QVariant relative =
              doc->resource(QTextDocument::ImageResource, QUrl(name));
          const QVariant resolved = doc->resource(
              QTextDocument::ImageResource, doc->baseUrl().resolved(QUrl(name)));
          QVERIFY(relative.isValid());
          QVERIFY(resolved.isValid());
          QVERIFY(!relative.value<QImage>().isNull());
          QVERIFY(!resolved.value<QImage>().isNull());
        } else if (name.startsWith(QLatin1String("guidance-formula-"))) {
          ++formulaImages;
          hasInlineFormula = true;
          bodyFormulaWidth = cf.toImageFormat().width();
          const QVariant relative =
              doc->resource(QTextDocument::ImageResource, QUrl(name));
          const QVariant resolved = doc->resource(
              QTextDocument::ImageResource, doc->baseUrl().resolved(QUrl(name)));
          QVERIFY(relative.isValid());
          QVERIFY(resolved.isValid());
          QVERIFY(!relative.value<QImage>().isNull());
          QVERIFY(!resolved.value<QImage>().isNull());
        }
      }
      if (hasInlineFormula && block.blockFormat().lineHeight() == 155)
        inlineParagraphLineHeightOk = true;
    }
    QCOMPARE(formulaImages, 2);
    QCOMPARE(relativeImages, 1);
    QVERIFY(headingFormulaWidth > bodyFormulaWidth * 1.5);
    QVERIFY(codeStyled);
    QVERIFY(inlineParagraphLineHeightOk);

    // Switching back to an internal entry restores the data-directory base.
    editor.load(QStringLiteral("internal"), QStringLiteral("<p>internal</p>"));
    QCOMPARE(QDir::cleanPath(writingPageOf(editor)->document()->baseUrl().toLocalFile()),
             QDir::cleanPath(QFileInfo(dataDir).canonicalFilePath()));
  }

  void externalPreviewRendersManyFormulasWithoutTruncation() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString root = QDir(dir.path()).filePath("notes");
    QVERIFY(QDir().mkpath(dataDir));
    QVERIFY(QDir().mkpath(root));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;

    QString markdown;
    constexpr int kParagraphs = 420;
    constexpr int kDisplayFormulas = 23;
    for (int i = 0; i < kParagraphs; ++i) {
      markdown += QStringLiteral(
                      "第 %1 段：$v_i + R_%2 = %3$，重复 $v_i$。\n\n")
                      .arg(i)
                      .arg(i % 9 + 1)
                      .arg(i + 1);
    }
    for (int i = 0; i < kDisplayFormulas; ++i) {
      markdown += QStringLiteral("$$\n\\frac{a_%1}{b_%1} = c_%1\n$$\n\n")
                      .arg(i + 1);
    }
    const int expected = kParagraphs * 2 + kDisplayFormulas;
    QTextDocument doc;
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11);
    QElapsedTimer timer;
    timer.start();
    ExternalPreviewStats stats;
    buildExternalMarkdownPreview(&doc, markdown, root, font, QColor(Qt::black),
                                 QBrush(Qt::gray), &stats);
    const qint64 elapsedMs = timer.elapsed();
    QVERIFY(!stats.formulaLimitReached);
    QCOMPARE(stats.formulaCount, expected);
    QCOMPARE(stats.renderedFormulaCount, expected);
    int formulaImages = 0;
    for (QTextBlock block = doc.begin(); block.isValid(); block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat cf = it.fragment().charFormat();
        if (!cf.isImageFormat())
          continue;
        const QString name = cf.toImageFormat().name();
        if (name.startsWith(QLatin1String("guidance-formula-")))
          ++formulaImages;
      }
    }
    QCOMPARE(formulaImages, expected);
    QVERIFY(!doc.toPlainText().contains(QLatin1Char('$')));
    QVERIFY2(elapsedMs < 30000,
             qPrintable(QStringLiteral("preview took %1 ms").arg(elapsedMs)));
  }

  void notebookTreeOnlyShowsTopLevelNotebooks() {
    Tree tree;
    QVERIFY(!tree.rootIsDecorated());
    QVERIFY(!tree.itemsExpandable());
    auto *notebook = new Entry(tree.invisibleRootItem(),
                               QStringLiteral("活页本"));
    auto *document = new Entry(notebook, QStringLiteral("文档"));
    QCOMPARE(notebook->childCount(), 1);
    // The model still holds documents for Branch, but the notebook column
    // must not show them even when expansion is requested programmatically.
    tree.expandItem(notebook);
    QApplication::processEvents();
    QVERIFY(!tree.isExpanded(tree.indexFromItem(notebook)));
    tree.expandAll();
    QApplication::processEvents();
    QVERIFY(!tree.isExpanded(tree.indexFromItem(notebook)));
    Branch branch(&tree);
    branch.showBranch(notebook);
    QVERIFY(branch.rootIndex().isValid());
    QCOMPARE(tree.model()->rowCount(branch.rootIndex()), 1);
    tree.setCurrentItem(notebook);
    branch.selectItem(document);
    selectRestoredEntry(&tree, &branch, document);
    QVERIFY(!tree.isExpanded(tree.indexFromItem(notebook)));
    QCOMPARE(tree.currentItem(), notebook);
    QCOMPARE(branch.current(), document);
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
