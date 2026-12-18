#include "test_support.h"
#include <QtTest>

namespace {
struct ColorPrefsGuard {
  bool hadHighlight = preferences().contains("highlightColor");
  QVariant highlight = preferences().value("highlightColor");
  bool hadFont = preferences().contains("fontColor");
  QVariant font = preferences().value("fontColor");
  ~ColorPrefsGuard() {
    if (hadHighlight)
      preferences().setValue("highlightColor", highlight);
    else
      preferences().remove("highlightColor");
    if (hadFont)
      preferences().setValue("fontColor", font);
    else
      preferences().remove("fontColor");
    preferences().sync();
  }
};

QToolBar *formatToolbarOf(Editor &editor) {
  for (auto *bar : editor.toolbars())
    if (bar && bar->objectName() == QStringLiteral("formatToolbar"))
      return bar;
  return nullptr;
}

QAction *toolbarAction(QToolBar *bar, const QString &text) {
  if (!bar)
    return nullptr;
  for (auto *action : bar->actions())
    if (action && action->text() == text)
      return action;
  return nullptr;
}
} // namespace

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


  void highlightActionIsVisibleTogglesAndUndoesInOneStep() {
    ColorPrefsGuard guard;
    preferences().setValue("highlightColor", "#00ff00");
    preferences().sync();
    Editor editor;
    editor.resize(900, 600);
    editor.edited = [](const QString &, const QString &) {};
    editor.load(QStringLiteral("alpha beta\n"), QString());
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    auto *doc = editor.activeDocument();
    QVERIFY(doc);
    auto *bar = formatToolbarOf(editor);
    QVERIFY(bar);
    auto *highlight = toolbarAction(bar, QStringLiteral("高亮"));
    QVERIFY(highlight);
    auto select = [&](int from, int to) {
      QTextCursor cursor(doc);
      cursor.setPosition(from);
      cursor.setPosition(to, QTextCursor::KeepAnchor);
      page->setTextCursor(cursor);
    };
    auto alphaFormat = [&] { return charFormatAt(doc, 0); };

    select(0, 5);
    QVERIFY(page->textCursor().hasSelection());
    highlight->trigger();
    // Collapsing makes the applied background immediately visible
    // instead of leaving it hidden under Qt's selection overlay.
    QVERIFY(!page->textCursor().hasSelection());
    QCOMPARE(page->textCursor().position(), 5);
    QCOMPARE(alphaFormat().background().color(), QColor("#00ff00"));
    QCOMPARE(alphaFormat().background().style(), Qt::SolidPattern);
    QCOMPARE(alphaFormat().foreground().style(), Qt::NoBrush);
    QCOMPARE(page->currentCharFormat().background().color(),
             QColor("#00ff00"));
    QVERIFY(highlight->isChecked());
    // A single undo/redo step reverts/reapplies the whole selection edit.
    page->undo();
    QCOMPARE(alphaFormat().background().style(), Qt::NoBrush);
    QCOMPARE(alphaFormat().foreground().style(), Qt::NoBrush);
    page->redo();
    QCOMPARE(alphaFormat().background().color(), QColor("#00ff00"));

    // Re-selecting and triggering the same color toggles it off.
    select(0, 5);
    highlight->trigger();
    QVERIFY(!page->textCursor().hasSelection());
    QCOMPARE(page->textCursor().position(), 5);
    QCOMPARE(alphaFormat().background().style(), Qt::NoBrush);
    QCOMPARE(alphaFormat().foreground().style(), Qt::NoBrush);
    QVERIFY(!highlight->isChecked());
    // One undo restores the highlight; a second undoes the first apply.
    page->undo();
    QCOMPARE(alphaFormat().background().color(), QColor("#00ff00"));
    page->undo();
    QCOMPARE(alphaFormat().background().style(), Qt::NoBrush);
  }

  void colorControlsUseIndependentPreferencesAndPalette() {
    ColorPrefsGuard guard;
    preferences().remove("highlightColor");
    preferences().remove("fontColor");
    preferences().sync();
    QCOMPARE(Formatting::textColor(true), QColor("#ffff00"));
    QCOMPARE(Formatting::textColor(false), QColor("#ff0000"));
    preferences().setValue("highlightColor", "#00ff00");
    preferences().setValue("fontColor", "#0070c0");
    preferences().sync();

    Editor editor;
    editor.resize(900, 600);
    editor.edited = [](const QString &, const QString &) {};
    editor.load(QStringLiteral("alpha beta\n"), QString());
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    auto *doc = editor.activeDocument();
    auto *bar = formatToolbarOf(editor);
    QVERIFY(bar);
    auto *highlightButton =
        bar->findChild<QToolButton *>("highlightColorButton");
    auto *fontButton = bar->findChild<QToolButton *>("fontColorButton");
    QVERIFY(highlightButton);
    QVERIFY(fontButton);
    QCOMPARE(highlightButton->popupMode(), QToolButton::MenuButtonPopup);
    QCOMPARE(fontButton->popupMode(), QToolButton::MenuButtonPopup);
    QVERIFY(highlightButton->toolTip().contains("#00ff00"));
    QVERIFY(fontButton->toolTip().contains("#0070c0"));
    auto *highlightAction = toolbarAction(bar, QStringLiteral("高亮"));
    auto *fontAction = toolbarAction(bar, QStringLiteral("文字颜色"));
    QVERIFY(highlightAction && highlightAction->isCheckable());
    QVERIFY(fontAction && fontAction->isCheckable());

    auto select = [&](int from, int to) {
      QTextCursor cursor(doc);
      cursor.setPosition(from);
      cursor.setPosition(to, QTextCursor::KeepAnchor);
      page->setTextCursor(cursor);
    };
    // Main buttons reuse the stored preferences and toggle independently.
    select(0, 5);
    highlightAction->trigger();
    QCOMPARE(charFormatAt(doc, 0).background().color(), QColor("#00ff00"));
    QCOMPARE(charFormatAt(doc, 0).foreground().style(), Qt::NoBrush);
    select(6, 10);
    fontAction->trigger();
    QCOMPARE(charFormatAt(doc, 6).foreground().color(), QColor("#0070c0"));
    QCOMPARE(charFormatAt(doc, 6).background().style(), Qt::NoBrush);

    auto paletteTile = [](QMenu *menu, const QString &hex) {
      QWidget *palette = nullptr;
      for (auto *action : menu->actions())
        if (auto *widgetAction = qobject_cast<QWidgetAction *>(action))
          palette = widgetAction->defaultWidget();
      if (!palette)
        return static_cast<QToolButton *>(nullptr);
      for (auto *tile : palette->findChildren<QToolButton *>())
        if (tile->toolTip() == hex)
          return tile;
      return static_cast<QToolButton *>(nullptr);
    };
    auto *highlightMenu = highlightButton->menu();
    QVERIFY(highlightMenu);
    bool hasClear = false, hasOther = false;
    for (auto *action : highlightMenu->actions()) {
      hasClear |= action->text() == QStringLiteral("无颜色");
      hasOther |= action->text() == QStringLiteral("其他颜色…");
    }
    QVERIFY(hasClear);
    QVERIFY(hasOther);
    auto *tile = paletteTile(highlightMenu, QStringLiteral("#0070c0"));
    QVERIFY(tile);
    select(0, 5);
    tile->click();
    QCoreApplication::processEvents();
    QCOMPARE(preferences().value("highlightColor").toString(),
             QStringLiteral("#0070c0"));
    QCOMPARE(charFormatAt(doc, 0).background().color(), QColor("#0070c0"));
    QVERIFY(highlightAction->toolTip().contains("#0070c0"));
    QVERIFY(highlightAction->isChecked());

    // The format menu retains the named custom-color entry and has
    // explicit clear actions for each property.
    auto *office = editor.officeWidget();
    QVERIFY(office);
    QAction *customHighlight = nullptr, *customFont = nullptr;
    QAction *clearHighlight = nullptr, *clearFont = nullptr;
    for (auto *action : office->findChildren<QAction *>()) {
      if (action->text() == QStringLiteral("高亮颜色…"))
        customHighlight = action;
      else if (action->text() == QStringLiteral("字体颜色…"))
        customFont = action;
      else if (action->text() == QStringLiteral("清除高亮"))
        clearHighlight = action;
      else if (action->text() == QStringLiteral("清除文字颜色"))
        clearFont = action;
    }
    QVERIFY(customHighlight);
    QVERIFY(customFont);
    QVERIFY(clearHighlight);
    QVERIFY(clearFont);
    QVERIFY(customHighlight->toolTip().contains("#0070c0"));

    QAction *clearMenuAction = nullptr;
    for (auto *action : highlightMenu->actions())
      if (action->text() == QStringLiteral("无颜色"))
        clearMenuAction = action;
    QVERIFY(clearMenuAction);
    select(0, 5);
    clearMenuAction->trigger();
    QCOMPARE(charFormatAt(doc, 0).background().style(), Qt::NoBrush);
    QVERIFY(!highlightAction->isChecked());
    // Clearing one property never touches the other.
    select(0, 5);
    highlightAction->trigger();
    select(0, 5);
    fontAction->trigger();
    QCOMPARE(charFormatAt(doc, 0).background().color(), QColor("#0070c0"));
    QCOMPARE(charFormatAt(doc, 0).foreground().color(), QColor("#0070c0"));
    select(0, 5);
    clearHighlight->trigger();
    QCOMPARE(charFormatAt(doc, 0).background().style(), Qt::NoBrush);
    QCOMPARE(charFormatAt(doc, 0).foreground().color(), QColor("#0070c0"));
    select(0, 5);
    highlightAction->trigger();
    select(0, 5);
    clearFont->trigger();
    QCOMPARE(charFormatAt(doc, 0).background().color(), QColor("#0070c0"));
    QCOMPARE(charFormatAt(doc, 0).foreground().style(), Qt::NoBrush);
    QCOMPARE(preferences().value("highlightColor").toString(),
             QStringLiteral("#0070c0"));
    QCOMPARE(preferences().value("fontColor").toString(),
             QStringLiteral("#0070c0"));
  }

  void colorIndependenceMixedToggleNoSelectionAndCodeGuards() {
    ColorPrefsGuard guard;
    WritingPage page;
    page.resize(700, 500);
    Formatting formatting(&page);
    page.setPlainText(QStringLiteral("one two three\n\n"));
    auto *doc = page.document();
    auto select = [&](int from, int to) {
      QTextCursor cursor(doc);
      cursor.setPosition(from);
      cursor.setPosition(to, QTextCursor::KeepAnchor);
      page.setTextCursor(cursor);
    };
    auto formatAt = [&](int pos) { return charFormatAt(doc, pos); };

    select(0, 3);
    formatting.applyColor(false, QColor("#112233"));
    QCOMPARE(formatAt(0).foreground().color(), QColor("#112233"));
    QCOMPARE(formatAt(0).background().style(), Qt::NoBrush);
    QVERIFY(!page.textCursor().hasSelection());
    QCOMPARE(page.textCursor().position(), 3);

    select(0, 3);
    formatting.applyColor(true, QColor("#ffff00"));
    QCOMPARE(formatAt(0).foreground().color(), QColor("#112233"));
    QCOMPARE(formatAt(0).background().color(), QColor("#ffff00"));

    select(0, 3);
    formatting.applyColor(false, QColor());
    QCOMPARE(formatAt(0).foreground().style(), Qt::NoBrush);
    QCOMPARE(formatAt(0).background().color(), QColor("#ffff00"));

    select(0, 3);
    formatting.applyColor(false, QColor("#445566"));
    formatting.applyColor(true, QColor());
    QCOMPARE(formatAt(0).background().style(), Qt::NoBrush);
    QCOMPARE(formatAt(0).foreground().color(), QColor("#445566"));

    // Explicit clear removes the property regardless of mixed values.
    select(0, 3);
    formatting.applyColor(true, QColor("#ffff00"));
    select(4, 7);
    formatting.applyColor(true, QColor("#00ff00"));
    select(0, 7);
    formatting.applyColor(true, QColor());
    QCOMPARE(formatAt(0).background().style(), Qt::NoBrush);
    QCOMPARE(formatAt(4).background().style(), Qt::NoBrush);
    QCOMPARE(formatAt(0).foreground().color(), QColor("#445566"));

    // Toggle on a mixed selection applies to all, then removes on the
    // next toggle once every target fragment matches.
    select(0, 3);
    formatting.applyColor(true, QColor("#ffff00"));
    select(4, 7);
    formatting.applyColor(true, QColor("#00ff00"));
    select(0, 7);
    formatting.applyColor(true, QColor("#ffff00"), true);
    QCOMPARE(formatAt(0).background().color(), QColor("#ffff00"));
    QCOMPARE(formatAt(4).background().color(), QColor("#ffff00"));
    // One undo restores the mixed pre-toggle state as a whole.
    doc->undo();
    QCOMPARE(formatAt(0).background().color(), QColor("#ffff00"));
    QCOMPARE(formatAt(4).background().color(), QColor("#00ff00"));
    doc->redo();
    QCOMPARE(formatAt(4).background().color(), QColor("#ffff00"));
    select(0, 7);
    formatting.applyColor(true, QColor("#ffff00"), true);
    QCOMPARE(formatAt(0).background().style(), Qt::NoBrush);
    QCOMPARE(formatAt(4).background().style(), Qt::NoBrush);

    // Uniform different color: toggle applies the requested color.
    select(0, 3);
    formatting.applyColor(true, QColor("#00ff00"));
    formatting.applyColor(true, QColor("#ffff00"), true);
    QCOMPARE(formatAt(0).background().color(), QColor("#ffff00"));
    // No selection: a plain word under the cursor is formatted and
    // the selection is collapsed to its end.
    {
      QTextCursor cursor(doc);
      cursor.setPosition(5);
      page.setTextCursor(cursor);
    }
    formatting.applyColor(true, QColor("#ffff00"), true);
    QCOMPARE(formatAt(4).background().color(), QColor("#ffff00"));
    QVERIFY(!page.textCursor().hasSelection());
    QCOMPARE(page.textCursor().position(), 7);
    {
      QTextCursor cursor(doc);
      cursor.setPosition(5);
      page.setTextCursor(cursor);
    }
    formatting.applyColor(true, QColor("#ffff00"), true);
    QCOMPARE(formatAt(4).background().style(), Qt::NoBrush);
    QVERIFY(!page.textCursor().hasSelection());
    QCOMPARE(page.textCursor().position(), 7);

    // Empty paragraph: no word, so the insertion format is changed
    // and toggling it again clears it.
    page.setPlainText(QStringLiteral("word\n"));
    QTextCursor empty(doc);
    empty.movePosition(QTextCursor::End);
    page.setTextCursor(empty);
    formatting.applyColor(true, QColor("#ffff00"), false);
    QTextCursor typed = page.textCursor();
    typed.insertText(QStringLiteral("typed"));
    page.setTextCursor(typed);
    QVERIFY(charFormatAt(doc, 5).background().color() == QColor("#ffff00"));
    {
      WritingPage emptyPage;
      emptyPage.resize(400, 300);
      Formatting emptyFormatting(&emptyPage);
      emptyPage.setPlainText(QString());
      QTextCursor cursor(emptyPage.document());
      cursor.movePosition(QTextCursor::End);
      emptyPage.setTextCursor(cursor);
      emptyFormatting.applyColor(true, QColor("#ffff00"), false);
      QCOMPARE(emptyPage.currentCharFormat().background().color(),
               QColor("#ffff00"));
      emptyFormatting.applyColor(true, QColor("#ffff00"), true);
      QCOMPARE(emptyPage.currentCharFormat().background().style(),
               Qt::NoBrush);
    }

    // Code blocks are skipped; inline code keeps its fixed-pitch
    // family while still allowing foreground/background colors.
    page.setPlainText(QString());
    WritingPage codePage;
    codePage.resize(700, 500);
    codePage.setPlainText(QStringLiteral("code\nplain inline\n"));
    Formatting codeFormatting(&codePage);
    auto *codeDoc = codePage.document();
    auto codeSelect = [&](int from, int to) {
      QTextCursor cursor(codeDoc);
      cursor.setPosition(from);
      cursor.setPosition(to, QTextCursor::KeepAnchor);
      codePage.setTextCursor(cursor);
    };
    QTextCursor codeBlock(codeDoc);
    codeBlock.setPosition(0);
    QTextBlockFormat codeBlockFormat;
    codeBlockFormat.setProperty(QTextFormat::BlockCodeLanguage,
                                QStringLiteral("cpp"));
    codeBlock.setBlockFormat(codeBlockFormat);
    const int inlineStart =
        codeDoc->toPlainText().indexOf(QStringLiteral("inline"));
    QVERIFY(inlineStart >= 0);
    {
      QTextCursor inlineCursor(codeDoc);
      inlineCursor.setPosition(inlineStart);
      inlineCursor.setPosition(inlineStart + 6, QTextCursor::KeepAnchor);
      QTextCharFormat inlineCode;
      inlineCode.setFontFixedPitch(true);
      inlineCode.setFontFamilies({QStringLiteral("Courier New")});
      inlineCursor.setCharFormat(inlineCode);
    }
    codeSelect(0, 4);
    codeFormatting.applyColor(true, QColor("#ffff00"));
    QCOMPARE(charFormatAt(codeDoc, 0).background().style(), Qt::NoBrush);
    QVERIFY(codePage.textCursor().hasSelection());
    codeSelect(0, 0);
    codeFormatting.applyColor(true, QColor("#ffff00"));
    QCOMPARE(charFormatAt(codeDoc, 0).background().style(), Qt::NoBrush);
    QVERIFY(!codePage.textCursor().hasSelection());
    codeSelect(inlineStart, inlineStart + 6);
    codeFormatting.applyColor(true, QColor("#ffff00"));
    codeSelect(inlineStart, inlineStart + 6);
    codeFormatting.applyColor(false, QColor("#112233"));
    const auto inlineFormat = charFormatAt(codeDoc, inlineStart);
    QCOMPARE(inlineFormat.background().color(), QColor("#ffff00"));
    QCOMPARE(inlineFormat.foreground().color(), QColor("#112233"));
    QVERIFY(inlineFormat.fontFixedPitch());
    QCOMPARE(inlineFormat.fontFamilies().toStringList(),
             QStringList{QStringLiteral("Courier New")});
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
