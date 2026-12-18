#include "test_support.h"
#include <QtTest>

class EditorTests : public QObject {
  Q_OBJECT

private slots:


  void writingPageInsertFromMimeDataStripsDisallowedImages() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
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

  void extremeHeadingMetadataThroughEditorAndClipboard() {
    // heading = 2e9 in stored metadata must be rejected at the
    // document boundary: load/render and the outline rebuild stay
    // safe, and even a programmatically forced out-of-range level
    // is clamped before the outline allocates its indent string.
    QJsonArray blocks;
    blocks.append(QJsonObject{{"block", 0}, {"heading", 2000000000}});
    blocks.append(QJsonObject{{"block", 1}, {"heading", 2}});
    const QString rich =
        QStringLiteral("<p>evil</p><p>good</p>\n<!--Guidance:") +
        QJsonDocument(blocks).toJson(QJsonDocument::Compact).toBase64() +
        QStringLiteral("-->");
    Editor editor;
    editor.resize(900, 600);
    editor.edited = [](const QString &, const QString &) {};
    editor.load(QStringLiteral("evil\ngood\n"), rich);
    auto *doc = editor.activeDocument();
    QVERIFY(doc);
    QCOMPARE(doc->findBlockByNumber(0).blockFormat().headingLevel(), 0);
    QCOMPARE(doc->findBlockByNumber(1).blockFormat().headingLevel(), 2);

    // Force an out-of-range level onto a block and let the
    // debounced outline rebuild run: the indent must come out at
    // the level-6 width, not an allocation sized by the raw value.
    {
      auto *page = static_cast<WritingPage *>(
          editor.findChild<QTextEdit *>());
      QVERIFY(page);
      QTextCursor cursor(page->document());
      cursor.setPosition(doc->findBlockByNumber(0).position());
      QTextBlockFormat format;
      format.setHeadingLevel(2000000000);
      cursor.setBlockFormat(format);
    }
    QTest::qWait(300);
    bool sawEvil = false;
    for (auto *outline : editor.findChildren<QListWidget *>()) {
      for (int i = 0; i < outline->count(); ++i) {
        const QString text = outline->item(i)->text();
        if (!text.contains(QStringLiteral("evil")))
          continue;
        sawEvil = true;
        QCOMPARE(text.count(QChar(0x3000)),
                 2 * (RichDocument::kMaxHeadingLevel - 1));
        QVERIFY(text.size() < 64);
      }
    }
    QVERIFY(sawEvil);

    // The clipboard rich path goes through the same read() gate.
    WritingPage page;
    page.resize(900, 600);
    QMimeData mime;
    mime.setData(QStringLiteral("application/x-guidance-rich"),
                 rich.toUtf8());
    QVERIFY(page.insertGuidanceRich(&mime));
    QVERIFY(page.toPlainText().contains(QStringLiteral("evil")));
    for (auto b = page.document()->begin(); b.isValid(); b = b.next())
      QVERIFY(b.blockFormat().headingLevel() >= 0 &&
              b.blockFormat().headingLevel() <=
                  RichDocument::kMaxHeadingLevel);
  }



  void imageFittingIgnoresExtremeWantedSize() {
    // A wanted display size of 1e308 (crafted metadata) must not
    // be trusted by fitLargeImages(): the image keeps its real
    // size and the bogus properties are dropped.
    WritingPage page;
    page.resize(320, 400);
    QTextImageFormat format;
    format.setName(QStringLiteral("assets/ok.png"));
    format.setWidth(100);
    format.setHeight(100);
    format.setProperty(ImageMeta::WantedWidth, 1e308);
    format.setProperty(ImageMeta::WantedHeight, 1e308);
    QTextCursor cursor(page.document());
    cursor.insertImage(format);
    page.fitLargeImages();
    const auto fitted =
        charFormatAt(page.document(), 0).toImageFormat();
    QCOMPARE(fitted.name(), QStringLiteral("assets/ok.png"));
    QCOMPARE(fitted.width(), 100.0);
    QCOMPARE(fitted.height(), 100.0);
    QVERIFY(!fitted.hasProperty(ImageMeta::WantedWidth));
    QVERIFY(!fitted.hasProperty(ImageMeta::WantedHeight));
  }


  void derivedAutoFamilyDoesNotLeakThroughEditorOutputs() {
    // With a configured font queue / English override, loading
    // marks the applied families AutoFamily-derived. That derived
    // state must never reach the debounced Markdown/rich payload,
    // the source view, the HTML export clone, or either clipboard
    // flavor -- while an explicit user family survives all of it.
    struct FontPrefsGuard {
      ~FontPrefsGuard() {
        preferences().remove("fontQueue");
        preferences().remove("englishFontOverride");
        preferences().remove("font");
        preferences().remove("fontSize");
        preferences().sync();
      }
    } prefsGuard;
    preferences().setValue(
        "fontQueue", QStringList{QStringLiteral("DerivedQueueFont")});
    preferences().setValue("englishFontOverride",
                           QStringLiteral("DerivedEnglishFont"));
    preferences().sync();

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));

    Editor editor;
    editor.resize(900, 600);
    QStringList bodies, riches;
    editor.edited = [&bodies, &riches](const QString &body,
                                       const QString &rich) {
      bodies << body;
      riches << rich;
    };
    editor.load(QStringLiteral("Alpha beta\n\n中文 explicit\n"), QString());
    auto *doc = richDocumentOf(editor);
    QVERIFY(doc);
    QVERIFY(Markdown::hasDerivedFontFamilies(doc));

    // An explicit user family on the CJK word (no AutoFamily mark).
    int chinesePos = -1;
    for (auto b = doc->begin(); b.isValid() && chinesePos < 0; b = b.next()) {
      const int at = b.text().indexOf(QStringLiteral("中文"));
      if (at >= 0)
        chinesePos = b.position() + at;
    }
    QVERIFY(chinesePos >= 0);
    {
      QTextCursor cursor(doc);
      cursor.setPosition(chinesePos);
      cursor.setPosition(chinesePos + 2, QTextCursor::KeepAnchor);
      QTextCharFormat explicitFormat;
      explicitFormat.setFontFamilies({QStringLiteral("ExplicitSerif")});
      cursor.setCharFormat(explicitFormat);
    }
    {
      QTextCursor cursor(doc);
      cursor.movePosition(QTextCursor::End);
      cursor.insertText(QStringLiteral(" tail"));
      editor.setActiveCursor(cursor);
    }
    QVERIFY(editor.flushPendingEdits());
    QVERIFY(!bodies.isEmpty());
    const QString markdown = bodies.last();
    const QString rich = riches.last();
    for (const QString &derived :
         {QStringLiteral("DerivedQueueFont"),
          QStringLiteral("DerivedEnglishFont")}) {
      QVERIFY2(!markdown.contains(derived), qPrintable(derived));
      QVERIFY2(!rich.contains(derived), qPrintable(derived));
    }
    QVERIFY(markdown.contains(QStringLiteral("ExplicitSerif")));
    QVERIFY(rich.contains(QStringLiteral("ExplicitSerif")));

    // Source view shows the same cleaned Markdown.
    editor.setSourceMode(true);
    const QString source = editor.activeDocument()->toPlainText();
    QVERIFY(!source.contains(QStringLiteral("DerivedQueueFont")));
    QVERIFY(!source.contains(QStringLiteral("DerivedEnglishFont")));
    QVERIFY(source.contains(QStringLiteral("ExplicitSerif")));
    editor.setSourceMode(false);

    // The shared export preparation strips derived families from
    // every fragment of the clone (the document default font in
    // the HTML head/body is the configured default, not a derived
    // fragment span, so assert at fragment level here).
    doc = richDocumentOf(editor);
    QVERIFY(doc);
    const auto cleaned = prepareOutputDocument(doc);
    QVERIFY(cleaned);
    QVERIFY(!Markdown::hasDerivedFontFamilies(cleaned.get()));
    bool sawExplicit = false;
    for (auto b = cleaned->begin(); b.isValid(); b = b.next()) {
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const QStringList families =
            it.fragment().charFormat().fontFamilies().toStringList();
        QVERIFY(!families.contains(QStringLiteral("DerivedQueueFont")));
        QVERIFY(!families.contains(QStringLiteral("DerivedEnglishFont")));
        sawExplicit =
            sawExplicit || families.contains(QStringLiteral("ExplicitSerif"));
      }
    }
    QVERIFY(sawExplicit);
    QVERIFY(cleaned->toHtml().contains(QStringLiteral("ExplicitSerif")));

    // Clipboard: neither the HTML flavor nor the Guidance payload
    // may carry a derived family.
    auto *page =
        static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    {
      QTextCursor all(doc);
      all.select(QTextCursor::Document);
      editor.setActiveCursor(all);
    }
    page->copyRich();
    QCoreApplication::processEvents();
    const auto *mime = QApplication::clipboard()->mimeData();
    if (mime && mime->hasFormat(QStringLiteral("application/x-guidance-rich"))) {
      const QString htmlFlavor = mime->html();
      const QString guidance =
          QString::fromUtf8(mime->data(
              QStringLiteral("application/x-guidance-rich")));
      for (const QString &derived :
           {QStringLiteral("DerivedQueueFont"),
            QStringLiteral("DerivedEnglishFont")}) {
        QVERIFY2(!htmlFlavor.contains(derived), qPrintable(derived));
        QVERIFY2(!guidance.contains(derived), qPrintable(derived));
      }
      QVERIFY(htmlFlavor.contains(QStringLiteral("ExplicitSerif")));
      QVERIFY(guidance.contains(QStringLiteral("ExplicitSerif")));
    }
  }

};

QObject *createEditorTests() { return new EditorTests; }

#include "test_editor.moc"
