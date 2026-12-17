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

};

QObject *createEditorTests() { return new EditorTests; }

#include "test_editor.moc"
