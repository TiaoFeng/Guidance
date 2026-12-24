#include "test_support.h"
#include <QFontMetricsF>
#include <QtTest>

class SearchTablesTests : public QObject {
  Q_OBJECT

private slots:


  void findReplaceActOnRichEditor() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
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
                        action->text() == QStringLiteral("替换") ||
                        action->text() == QStringLiteral("链接");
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
                        action->text() == QStringLiteral("撤销历史次数…") ||
                        action->text() == QStringLiteral("链接");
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
    // The insert/delete cycles are real user edits: their
    // debounced edited() must be pending (deliver it through the
    // synchronous flush instead of depending on the 120 ms timer
    // firing inside this synchronous loop).
    QVERIFY(editor.flushPendingEdits());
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
    // Paged export can relax the readable floor to one pixel per
    // column; the relaxed minimum still hits the exact target.
    QCOMPARE(Markdown::fitTableWidths({30, 30, 30}, 31, 1),
             QList<int>({11, 10, 10}));
  }



  void previewFormulaTableLayoutIsContentAwareAndIdempotent() {
    QTextDocument doc;
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11);
    doc.setDefaultFont(font);
    QTextCursor cursor(&doc);
    QTextTable *table = cursor.insertTable(3, 2);
    QVERIFY(table);
    Markdown::layoutTable(table, QList<int>(), 5, QBrush(Qt::gray));
    const auto setText = [](const QTextTableCell &cell, const QString &text) {
      cell.firstCursorPosition().insertText(text);
    };
    setText(table->cellAt(0, 0), QStringLiteral("项目"));
    setText(table->cellAt(1, 0), QStringLiteral("说明文字"));
    setText(table->cellAt(2, 0), QStringLiteral("反相比例器"));
    struct FormulaSpec {
      int row;
      double width;
      double height;
      QString name;
    };
    const QList<FormulaSpec> formulas = {
        {0, 200.0, 40.0, QStringLiteral("guidance-formula-0")},
        {1, 100.0, 20.0, QStringLiteral("guidance-formula-1")},
        {2, 160.0, 32.0, QStringLiteral("guidance-formula-2")}};
    for (const FormulaSpec &spec : formulas) {
      QTextImageFormat image;
      image.setName(spec.name);
      image.setWidth(spec.width);
      image.setHeight(spec.height);
      image.setProperty(PreviewMeta::FormulaBaseWidth, spec.width);
      image.setProperty(PreviewMeta::FormulaBaseHeight, spec.height);
      table->cellAt(spec.row, 1).firstCursorPosition().insertImage(image);
    }
    const auto snapshot = [&](int available) {
      struct Result {
        QList<int> widths;
        QList<QPair<double, double>> sizes;
        bool ok = true;
      };
      Result result;
      int total = 0;
      for (int width : Markdown::widths(table)) {
        result.widths << width;
        total += width;
      }
      if (total > available)
        result.ok = false;
      const double padding = table->format().cellPadding();
      for (int row = 0; row < table->rows(); ++row) {
        const QTextTableCell cell = table->cellAt(row, 1);
        QTextBlock block = cell.firstCursorPosition().block();
        const QTextBlock last = cell.lastCursorPosition().block();
        for (; block.isValid(); block = block.next()) {
          for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextCharFormat cf = it.fragment().charFormat();
            if (!cf.isImageFormat() || !PreviewMeta::hasFormulaBase(cf))
              continue;
            const QTextImageFormat image = cf.toImageFormat();
            result.sizes << qMakePair(image.width(), image.height());
            const double contentWidth =
                result.widths.at(1) - 2.0 * padding - 2.0;
            if (image.width() > contentWidth + 0.01)
              result.ok = false;
          }
          if (block == last)
            break;
        }
      }
      return result;
    };

    Markdown::fitPreviewFormulaTable(table, 180, 1.0);
    const auto narrow = snapshot(180);
    QVERIFY(narrow.ok);
    QCOMPARE(narrow.widths.size(), 2);
    QCOMPARE(narrow.sizes.size(), 3);
    QVERIFY(narrow.widths.at(1) > narrow.widths.at(0));
    double ratio = 0.0;
    for (int i = 0; i < narrow.sizes.size(); ++i) {
      const double currentRatio =
          narrow.sizes.at(i).first / formulas.at(i).width;
      QVERIFY(currentRatio > 0.0 && currentRatio < 1.0);
      if (ratio <= 0.0)
        ratio = currentRatio;
      else
        QVERIFY(qAbs(currentRatio - ratio) < 0.001);
      const double expectedHeight =
          narrow.sizes.at(i).first * formulas.at(i).height /
          formulas.at(i).width;
      QVERIFY(qAbs(narrow.sizes.at(i).second - expectedHeight) <
              qMax(0.05, expectedHeight * 0.01));
    }
    // The display fit snapshots the source constraints once, so fitted
    // display widths never become the stored/original widths.
    QCOMPARE(Markdown::originalConstraints(table).size(), 2);
    QCOMPARE(Markdown::storedWidths(table), QList<int>({0, 0}));

    // Repeating the fit changes nothing and emits no document edit.
    int changes = 0;
    const auto connection = QObject::connect(
        &doc, &QTextDocument::contentsChanged, [&changes] { ++changes; });
    Markdown::fitPreviewFormulaTable(table, 180, 1.0);
    QCOMPARE(changes, 0);
    QObject::disconnect(connection);
    const auto repeated = snapshot(180);
    QCOMPARE(repeated.widths, narrow.widths);
    QCOMPARE(repeated.sizes, narrow.sizes);

    // Enough width restores natural sizes and fills the available width;
    // returning to the narrow width produces the exact previous result.
    Markdown::fitPreviewFormulaTable(table, 600, 1.0);
    const auto wide = snapshot(600);
    QVERIFY(wide.ok);
    QCOMPARE(wide.widths.at(0) + wide.widths.at(1), 600);
    for (int i = 0; i < wide.sizes.size(); ++i) {
      QCOMPARE(wide.sizes.at(i).first, formulas.at(i).width);
      QCOMPARE(wide.sizes.at(i).second, formulas.at(i).height);
    }
    Markdown::fitPreviewFormulaTable(table, 180, 1.0);
    const auto narrowAgain = snapshot(180);
    QCOMPARE(narrowAgain.widths, narrow.widths);
    QCOMPARE(narrowAgain.sizes, narrow.sizes);

    // Zoom scales from the immutable base sizes, not from the last fitted
    // display size, and is fully reversible.
    Markdown::fitPreviewFormulaTable(table, 700, 2.0);
    const auto zoomed = snapshot(700);
    QVERIFY(zoomed.ok);
    for (int i = 0; i < zoomed.sizes.size(); ++i) {
      QCOMPARE(zoomed.sizes.at(i).first, formulas.at(i).width * 2.0);
      QCOMPARE(zoomed.sizes.at(i).second, formulas.at(i).height * 2.0);
    }
    Markdown::fitPreviewFormulaTable(table, 180, 1.0);
    const auto unzoomed = snapshot(180);
    QCOMPARE(unzoomed.widths, narrow.widths);
    QCOMPARE(unzoomed.sizes, narrow.sizes);
    QCOMPARE(Markdown::storedWidths(table), QList<int>({0, 0}));

    // Restoring stored widths on a serialization/copy clone uses the source
    // constraints, never the fitted display widths.
    std::unique_ptr<QTextDocument> copy(doc.clone());
    Markdown::restoreTableWidths(copy.get());
    QCOMPARE(Markdown::tables(copy.get()).size(), 1);
    QTextTable *copyTable = Markdown::tables(copy.get()).at(0);
    QCOMPARE(Markdown::widths(copyTable), QList<int>({0, 0}));
    QCOMPARE(Markdown::storedWidths(copyTable), QList<int>({0, 0}));
  }

  void previewFormulaTableKeepsUnbreakableTextWidth() {
    QTextDocument doc;
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11);
    doc.setDefaultFont(font);
    QTextCursor cursor(&doc);
    QTextTable *table = cursor.insertTable(1, 2);
    QVERIFY(table);
    Markdown::layoutTable(table, QList<int>(), 5, QBrush(Qt::gray));
    const QString longToken =
        QStringLiteral("supercalifragilisticexpialidocious");
    table->cellAt(0, 0).firstCursorPosition().insertText(longToken);
    QTextImageFormat image;
    image.setName(QStringLiteral("guidance-formula-long"));
    image.setWidth(120.0);
    image.setHeight(24.0);
    image.setProperty(PreviewMeta::FormulaBaseWidth, 120.0);
    image.setProperty(PreviewMeta::FormulaBaseHeight, 24.0);
    table->cellAt(0, 1).firstCursorPosition().insertImage(image);

    const double tokenWidth = QFontMetricsF(font).horizontalAdvance(longToken);
    Markdown::fitPreviewFormulaTable(table, 420, 1.0);
    QList<int> widths = Markdown::widths(table);
    QCOMPARE(widths.size(), 2);
    QVERIFY(widths.at(0) + widths.at(1) <= 420);
    QVERIFY(widths.at(0) >= tokenWidth);
    QVERIFY(widths.at(1) >= 120.0);

    // In a very narrow page the formula gives way, never the unbreakable
    // word; the formula stays inside its cell.
    const int narrow = int(std::ceil(tokenWidth)) + 30;
    Markdown::fitPreviewFormulaTable(table, narrow, 1.0);
    widths = Markdown::widths(table);
    QVERIFY(widths.at(0) + widths.at(1) <= narrow);
    QVERIFY(widths.at(0) >= tokenWidth);
    double formulaWidth = 0.0;
    for (int row = 0; row < table->rows(); ++row) {
      const QTextTableCell cell = table->cellAt(row, 1);
      QTextBlock block = cell.firstCursorPosition().block();
      const QTextBlock last = cell.lastCursorPosition().block();
      for (; block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
          const QTextCharFormat cf = it.fragment().charFormat();
          if (cf.isImageFormat() && PreviewMeta::hasFormulaBase(cf))
            formulaWidth = cf.toImageFormat().width();
        }
        if (block == last)
          break;
      }
    }
    QVERIFY(formulaWidth > 0.0 && formulaWidth < 120.0);
    QVERIFY(formulaWidth <= widths.at(1) - 2.0 * 5.0 - 2.0 + 0.01);

    // Non-breaking spaces keep adjacent formulas in one unbreakable segment.
    QTextDocument nbspDoc;
    nbspDoc.setDefaultFont(font);
    QTextCursor nbspCursor(&nbspDoc);
    QTextTable *nbspTable = nbspCursor.insertTable(1, 2);
    Markdown::layoutTable(nbspTable, QList<int>(), 5, QBrush(Qt::gray));
    const auto insertFormula = [](QTextCursor &at, const QString &name,
                                  double width) {
      QTextImageFormat image;
      image.setName(name);
      image.setWidth(width);
      image.setHeight(width / 4.0);
      image.setProperty(PreviewMeta::FormulaBaseWidth, width);
      image.setProperty(PreviewMeta::FormulaBaseHeight, width / 4.0);
      at.insertImage(image);
    };
    QTextCursor nbspCell = nbspTable->cellAt(0, 0).firstCursorPosition();
    insertFormula(nbspCell, QStringLiteral("guidance-formula-nbsp-a"), 80.0);
    nbspCell.insertText(QString(QChar(0x00A0)));
    insertFormula(nbspCell, QStringLiteral("guidance-formula-nbsp-b"), 80.0);
    nbspTable->cellAt(0, 1).firstCursorPosition().insertText(
        QStringLiteral("x"));
    Markdown::fitPreviewFormulaTable(nbspTable, 180, 1.0);
    const QList<int> nbspWidths = Markdown::widths(nbspTable);
    QVERIFY(nbspWidths.at(0) + nbspWidths.at(1) <= 180);
    QList<double> nbspFormulas;
    for (int row = 0; row < nbspTable->rows(); ++row) {
      const QTextTableCell cell = nbspTable->cellAt(row, 0);
      QTextBlock block = cell.firstCursorPosition().block();
      const QTextBlock last = cell.lastCursorPosition().block();
      for (; block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
          const QTextCharFormat cf = it.fragment().charFormat();
          if (cf.isImageFormat() && PreviewMeta::hasFormulaBase(cf))
            nbspFormulas << cf.toImageFormat().width();
        }
        if (block == last)
          break;
      }
    }
    QCOMPARE(nbspFormulas.size(), 2);
    QVERIFY(qAbs(nbspFormulas.at(0) - nbspFormulas.at(1)) < 0.01);
    QVERIFY(2.0 * nbspFormulas.at(0) <=
            nbspWidths.at(0) - 2.0 * 5.0 - 2.0 + 0.01);

    // A formula inside a list item reserves the list indentation as well.
    QTextDocument listDoc;
    listDoc.setDefaultFont(font);
    QTextCursor listCursor(&listDoc);
    QTextTable *listTable = listCursor.insertTable(1, 2);
    Markdown::layoutTable(listTable, QList<int>(), 5, QBrush(Qt::gray));
    QTextCursor listCell = listTable->cellAt(0, 0).firstCursorPosition();
    listCell.createList(QTextListFormat::ListDisc);
    insertFormula(listCell, QStringLiteral("guidance-formula-list"), 100.0);
    listTable->cellAt(0, 1).firstCursorPosition().insertText(
        QStringLiteral("x"));
    Markdown::fitPreviewFormulaTable(listTable, 200, 1.0);
    const QList<int> listWidths = Markdown::widths(listTable);
    QVERIFY(listWidths.at(0) + listWidths.at(1) <= 200);
    const double indent = listDoc.indentWidth();
    QVERIFY(indent > 0.0);
    QVERIFY(listWidths.at(0) >= indent + 100.0 + 2.0 * 5.0 + 2.0 - 0.01);
    const QTextImageFormat listImage =
        listTable->cellAt(0, 0)
            .firstCursorPosition()
            .block()
            .begin()
            .fragment()
            .charFormat()
            .toImageFormat();
    QVERIFY(qAbs(listImage.width() - 100.0) < 0.01);
  }

  void previewFormulaTableWrapsAtCjkPunctuation() {
    QTextDocument doc;
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11);
    doc.setDefaultFont(font);
    doc.setTextWidth(600);
    QTextCursor cursor(&doc);
    QTextTable *table = cursor.insertTable(2, 4);
    QVERIFY(table);
    Markdown::layoutTable(table, QList<int>(), 5, QBrush(Qt::gray));
    const auto insertFormula = [](QTextCursor &at, int serial,
                                  double width) {
      QTextImageFormat image;
      image.setName(QStringLiteral("guidance-formula-punct-%1").arg(serial));
      image.setWidth(width);
      image.setHeight(width / 4.0);
      image.setProperty(PreviewMeta::FormulaBaseWidth, width);
      image.setProperty(PreviewMeta::FormulaBaseHeight, width / 4.0);
      at.insertImage(image);
    };
    const QStringList headers = {QStringLiteral("名称"), QStringLiteral("参数"),
                                 QStringLiteral("公式"), QStringLiteral("结果")};
    for (int col = 0; col < 4; ++col)
      table->cellAt(0, col).firstCursorPosition().insertText(headers.at(col));
    table->cellAt(1, 0).firstCursorPosition().insertText(
        QStringLiteral("三阶巴特沃斯 LPF"));
    QTextCursor chain = table->cellAt(1, 1).firstCursorPosition();
    for (int i = 0; i < 3; ++i) {
      if (i > 0)
        chain.insertText(QStringLiteral("，"));
      insertFormula(chain, i, 80.0);
    }
    QTextCursor formulas = table->cellAt(1, 2).firstCursorPosition();
    for (int i = 0; i < 3; ++i) {
      if (i > 0)
        formulas.insertText(QStringLiteral("；"));
      insertFormula(formulas, 3 + i, 60.0);
    }
    QTextCursor results = table->cellAt(1, 3).firstCursorPosition();
    results.insertText(QStringLiteral("增益 "));
    insertFormula(results, 6, 30.0);
    results.insertText(QStringLiteral("（"));
    insertFormula(results, 7, 70.0);
    results.insertText(QStringLiteral("），"));
    insertFormula(results, 8, 40.0);

    const QList<double> baseWidths = {80.0, 80.0, 80.0, 60.0, 60.0, 60.0,
                                      30.0, 70.0, 40.0};
    const auto collectFormulaWidths = [&]() {
      QList<double> result;
      for (int row = 1; row < table->rows(); ++row)
        for (int col = 1; col < table->columns(); ++col) {
          QTextBlock block = table->cellAt(row, col).firstCursorPosition().block();
          const QTextBlock last =
              table->cellAt(row, col).lastCursorPosition().block();
          for (; block.isValid(); block = block.next()) {
            for (auto it = block.begin(); !it.atEnd(); ++it) {
              const QTextCharFormat cf = it.fragment().charFormat();
              if (cf.isImageFormat() && PreviewMeta::hasFormulaBase(cf))
                result << cf.toImageFormat().width();
            }
            if (block == last)
              break;
          }
        }
      return result;
    };
    const auto widthsSum = [](const QList<int> &widths) {
      qint64 total = 0;
      for (int width : widths)
        total += width;
      return total;
    };

    // With fullwidth commas/semicolons as break opportunities the formula
    // chains stay at their natural size and the text column keeps enough room.
    Markdown::fitPreviewFormulaTable(table, 600, 1.0);
    QList<int> widths = Markdown::widths(table);
    QCOMPARE(widths.size(), 4);
    QVERIFY(widthsSum(widths) <= 600);
    const QList<double> natural = collectFormulaWidths();
    QCOMPARE(natural.size(), baseWidths.size());
    for (int i = 0; i < baseWidths.size(); ++i)
      QVERIFY(qAbs(natural.at(i) - baseWidths.at(i)) < 0.01);
    const double fourChars =
        QFontMetricsF(font).horizontalAdvance(QStringLiteral("三阶巴特"));
    QVERIFY(widths.at(0) >= fourChars);
    doc.documentLayout()->documentSize();
    const QTextBlock labelBlock =
        table->cellAt(1, 0).firstCursorPosition().block();
    QVERIFY(labelBlock.layout()->lineCount() >= 1);
    QVERIFY(labelBlock.layout()->lineCount() <= 2);
    const QTextBlock chainBlock =
        table->cellAt(1, 1).firstCursorPosition().block();
    QVERIFY(chainBlock.layout()->lineCount() >= 2);

    // Fitting is idempotent.
    Markdown::fitPreviewFormulaTable(table, 600, 1.0);
    QCOMPARE(Markdown::widths(table), widths);
    const QList<double> repeated = collectFormulaWidths();
    for (int i = 0; i < repeated.size(); ++i)
      QVERIFY(qAbs(repeated.at(i) - natural.at(i)) < 0.01);

    // A genuinely narrow width still shrinks all formulas uniformly while
    // keeping the label column wider than a single glyph.
    Markdown::fitPreviewFormulaTable(table, 360, 1.0);
    widths = Markdown::widths(table);
    QVERIFY(widthsSum(widths) <= 360);
    const QList<double> narrow = collectFormulaWidths();
    QCOMPARE(narrow.size(), baseWidths.size());
    double ratio = 0.0;
    for (int i = 0; i < baseWidths.size(); ++i) {
      const double current = narrow.at(i) / baseWidths.at(i);
      QVERIFY(current > 0.0 && current < 1.0);
      if (ratio <= 0.0)
        ratio = current;
      else
        QVERIFY(qAbs(current - ratio) < 0.001);
      const int column = i < 3 ? 1 : (i < 6 ? 2 : 3);
      QVERIFY(narrow.at(i) <=
              widths.at(column) - 2.0 * 5.0 - 2.0 + 0.01);
    }
    QVERIFY(widths.at(0) >= fourChars * 0.75);

    // ASCII punctuation inside Latin words/numbers is not a break opportunity.
    QTextDocument latinDoc;
    latinDoc.setDefaultFont(font);
    latinDoc.setTextWidth(300);
    QTextCursor latinCursor(&latinDoc);
    QTextTable *latinTable = latinCursor.insertTable(2, 2);
    Markdown::layoutTable(latinTable, QList<int>(), 5, QBrush(Qt::gray));
    const QStringList tokens = {QStringLiteral("file.txt"),
                                QStringLiteral("12:30")};
    for (int row = 0; row < tokens.size(); ++row) {
      latinTable->cellAt(row, 0).firstCursorPosition().insertText(
          tokens.at(row));
      QTextCursor formula = latinTable->cellAt(row, 1).firstCursorPosition();
      insertFormula(formula, 20 + row, 120.0);
    }
    const double tokenWidth =
        qMax(QFontMetricsF(font).horizontalAdvance(tokens.at(0)),
             QFontMetricsF(font).horizontalAdvance(tokens.at(1)));
    const int latinAvailable = int(std::ceil(tokenWidth)) + 30;
    Markdown::fitPreviewFormulaTable(latinTable, latinAvailable, 1.0);
    const QList<int> latinWidths = Markdown::widths(latinTable);
    QVERIFY(widthsSum(latinWidths) <= latinAvailable);
    QVERIFY(latinWidths.at(0) >= tokenWidth);
  }

  void overWideTableFitsEditorWidthOnLoadResizeAndInsert() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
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

    // Height changes move the derived scroll-past-end margin, and
    // combined width+height changes refit the tables: none of it
    // may add an undo step, dirty the document, or fire edited().
    editor.resize(500, 400);
    QCoreApplication::processEvents();
    QCOMPARE(doc->availableUndoSteps(), stepsAfterLoad);
    QCOMPARE(doc->isModified(), modifiedAfterLoad);
    QVERIFY(edited.isEmpty());

    editor.resize(1200, 900);
    QCoreApplication::processEvents();
    QCOMPARE(doc->availableUndoSteps(), stepsAfterLoad);
    QCOMPARE(doc->isModified(), modifiedAfterLoad);
    QVERIFY(edited.isEmpty());
  }



  void imageFittingDoesNotDirtyUndoOrEditedAndSavesOriginalSize() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage wide(1600, 800, QImage::Format_ARGB32);
    wide.fill(Qt::green);
    QVERIFY(wide.save(QDir(dir.path()).filePath("assets/wide.png"), "PNG"));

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
    editor.load(QStringLiteral("![x|1600x800](assets/wide.png)\n"),
                QString());
    QCoreApplication::processEvents();
    const auto imageFormat = [doc] {
      for (auto b = doc->begin(); b.isValid(); b = b.next())
        for (auto it = b.begin(); !it.atEnd(); ++it) {
          const auto format = it.fragment().charFormat();
          if (format.isImageFormat())
            return format.toImageFormat();
        }
      return QTextImageFormat();
    };
    // The 1600px image is fitted to the narrower window on load,
    // with its original size remembered in the wanted properties.
    QVERIFY(qRound(doc->textWidth()) < 1600);
    QCOMPARE(qRound(imageFormat().width()),
             qRound(doc->textWidth()));
    QCOMPARE(imageFormat().property(ImageMeta::WantedWidth).toDouble(),
             1600.0);
    QCOMPARE(imageFormat().property(ImageMeta::WantedHeight).toDouble(),
             800.0);
    const int stepsAfterLoad = doc->availableUndoSteps();
    const bool modifiedAfterLoad = doc->isModified();
    const double displayAtWide = imageFormat().width();
    edited.clear();

    // Narrowing (both dimensions) refits the display only: no
    // undo step, no dirty mark, no edited() callback.
    editor.resize(500, 400);
    QCoreApplication::processEvents();
    QCOMPARE(doc->availableUndoSteps(), stepsAfterLoad);
    QCOMPARE(doc->isModified(), modifiedAfterLoad);
    QVERIFY(edited.isEmpty());
    QVERIFY(imageFormat().width() < displayAtWide);
    const double displayAtNarrow = imageFormat().width();

    // Widening past the original size restores it exactly.
    editor.resize(2800, 900);
    QCoreApplication::processEvents();
    QCOMPARE(qRound(imageFormat().width()), 1600);
    QCOMPARE(doc->availableUndoSteps(), stepsAfterLoad);
    QCOMPARE(doc->isModified(), modifiedAfterLoad);
    QVERIFY(edited.isEmpty());

    // Back at a narrow width the live document stays fitted, but
    // both serializers write the original size, and writing does
    // not disturb the live display state.
    editor.resize(500, 400);
    QCoreApplication::processEvents();
    QCOMPARE(imageFormat().width(), displayAtNarrow);
    const QString markdown = Markdown::write(doc);
    QVERIFY(markdown.contains(QStringLiteral("|1600x800]")));
    const QString rich = RichDocument::write(doc);
    QVERIFY(rich.contains(QStringLiteral("width=\"1600\"")));
    QVERIFY(rich.contains(QStringLiteral("height=\"800\"")));
    QCOMPARE(imageFormat().width(), displayAtNarrow);
    QCOMPARE(doc->availableUndoSteps(), stepsAfterLoad);
    QCOMPARE(doc->isModified(), modifiedAfterLoad);
    QVERIFY(edited.isEmpty());
  }



  void tableDialogChoicePreservesStoredWidthsWhenUnchanged() {
    // A fitted (display-compressed) table whose dialog is
    // confirmed without changes must keep its stored original
    // widths byte-for-byte and gain no undo step; real changes
    // build on the stored widths, never the fitted ones.
    QTextDocument doc;
    Markdown::read(&doc,
                   "| A | B |\n|---|---|\n| 1 | 2 |\n\n"
                   "<!--guidance-tables:[[5,800,600]]-->\n");
    QCOMPARE(Markdown::tables(&doc).size(), 1);
    auto *table = Markdown::tables(&doc).at(0);
    QCOMPARE(Markdown::storedWidths(table), QList<int>({800, 600}));
    // Markdown::read lays out from the sizes comment but leaves
    // original-constraint adoption to the page's fitting pass;
    // record the originals the way that pass does, then simulate
    // the fitted display state.
    Markdown::setOriginalConstraints(
        table, Markdown::constraintsFromWidths({800, 600}, 2));
    Markdown::applyConstraints(
        table, Markdown::constraintsFromWidths({100, 90}, 2));
    QCOMPARE(Markdown::widths(table), QList<int>({100, 90}));
    QCOMPARE(Markdown::storedWidths(table), QList<int>({800, 600}));
    const int stepsBefore = doc.availableUndoSteps();

    QTextCursor cursor(&doc);
    // Unchanged choice (the dialog opens on stored widths):
    QVERIFY(!Formatting::applyTableChoice(cursor, table, 2, 2, 800, 5,
                                          0, 800, 30));
    QCOMPARE(Markdown::storedWidths(table), QList<int>({800, 600}));
    QCOMPARE(Markdown::widths(table), QList<int>({100, 90}));
    QCOMPARE(doc.availableUndoSteps(), stepsBefore);

    // Uniform width change: every column takes the new width as
    // its stored original.
    QVERIFY(Formatting::applyTableChoice(cursor, table, 2, 2, 400, 5,
                                         0, 800, 30));
    QCOMPARE(Markdown::storedWidths(table), QList<int>({400, 400}));

    // Current-column-only change touches only that column.
    QVERIFY(Formatting::applyTableChoice(cursor, table, 2, 2, 400, 5,
                                         1, 250, 30));
    QCOMPARE(Markdown::storedWidths(table), QList<int>({400, 250}));

    // Padding-only change is a real change but keeps the widths.
    QVERIFY(Formatting::applyTableChoice(cursor, table, 2, 2, 400, 9,
                                         1, 250, 30));
    QCOMPARE(table->format().cellPadding(), 9.0);
    QCOMPARE(Markdown::storedWidths(table), QList<int>({400, 250}));

    // Adding a column pads with the uniform width on the stored
    // scale; dropping it again truncates to the surviving columns.
    QVERIFY(Formatting::applyTableChoice(cursor, table, 2, 3, 400, 9,
                                         1, 250, 30));
    QCOMPARE(Markdown::storedWidths(table), QList<int>({400, 250, 400}));
    QVERIFY(Formatting::applyTableChoice(cursor, table, 2, 2, 400, 9,
                                         1, 250, 30));
    QCOMPARE(Markdown::storedWidths(table), QList<int>({400, 250}));

    // Mixed fixed/auto tables: an unchanged confirm must not
    // rewrite the auto column to the uniform width (or fill it
    // when a concrete current-column width is merely being
    // shown). The override applies only when the current-column
    // value actually differs from its stored width.
    {
      QTextDocument mixed;
      Markdown::read(&mixed,
                     "| A | B |\n|---|---|\n| 1 | 2 |\n\n"
                     "<!--guidance-tables:[[5,800,0]]-->\n");
      auto *mtable = Markdown::tables(&mixed).at(0);
      Markdown::setOriginalConstraints(
          mtable, Markdown::constraintsFromWidths({800, 0}, 2));
      QTextCursor mcursor(&mixed);
      // Cursor column is the auto column, shown as 0.
      QVERIFY(!Formatting::applyTableChoice(mcursor, mtable, 2, 2, 800,
                                            5, 1, 0, 100));
      QCOMPARE(Markdown::storedWidths(mtable), QList<int>({800, 0}));
      // Actually changing the current column does apply.
      QVERIFY(Formatting::applyTableChoice(mcursor, mtable, 2, 2, 800,
                                           5, 1, 300, 100));
      QCOMPARE(Markdown::storedWidths(mtable), QList<int>({800, 300}));
    }
    {
      QTextDocument mixed;
      Markdown::read(&mixed,
                     "| A | B |\n|---|---|\n| 1 | 2 |\n\n"
                     "<!--guidance-tables:[[5,0,600]]-->\n");
      auto *mtable = Markdown::tables(&mixed).at(0);
      Markdown::setOriginalConstraints(
          mtable, Markdown::constraintsFromWidths({0, 600}, 2));
      QTextCursor mcursor(&mixed);
      // Uniform spin shows auto (0), current column shows its
      // stored 600: confirming unchanged must not concretize the
      // auto column to the fallback width.
      QVERIFY(!Formatting::applyTableChoice(mcursor, mtable, 2, 2, 0, 5,
                                            1, 600, 100));
      QCOMPARE(Markdown::storedWidths(mtable), QList<int>({0, 600}));
      // Changing only the uniform width now wins over the
      // untouched current column.
      QVERIFY(Formatting::applyTableChoice(mcursor, mtable, 2, 2, 250,
                                           5, 1, 600, 100));
      QCOMPARE(Markdown::storedWidths(mtable), QList<int>({250, 250}));
    }

    // The same guarantee inside a live fitted Editor document:
    // an unchanged choice changes nothing at all.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    Editor editor;
    editor.edited = [](const QString &, const QString &) {};
    editor.resize(1200, 700);
    editor.show();
    QCoreApplication::processEvents();
    auto *edoc = richDocumentOf(editor);
    QVERIFY(edoc);
    const int wideAvailable = qRound(edoc->textWidth());
    QVERIFY(wideAvailable >= 200);
    editor.load(QStringLiteral("| A | B |\n|---|---|\n| 1 | 2 |\n\n"
                               "<!--guidance-tables:[[5,%1,%1]]-->\n")
                    .arg(wideAvailable),
                QString());
    editor.resize(500, 700);
    QCoreApplication::processEvents();
    auto *etable = Markdown::tables(edoc).at(0);
    QVERIFY(etable);
    QCOMPARE(Markdown::storedWidths(etable),
             QList<int>({wideAvailable, wideAvailable}));
    QVERIFY(Markdown::widths(etable).at(0) < wideAvailable);
    const int editorSteps = edoc->availableUndoSteps();
    QTextCursor ecursor(etable->cellAt(0, 0).firstCursorPosition());
    QVERIFY(!Formatting::applyTableChoice(
        ecursor, etable, 2, 2, wideAvailable, 5, 0, wideAvailable, 30));
    QCOMPARE(Markdown::storedWidths(etable),
             QList<int>({wideAvailable, wideAvailable}));
    QCOMPARE(edoc->availableUndoSteps(), editorSteps);
  }



  void tableDragInFittedStateKeepsOriginalScale() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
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
        writingPageOf(editor);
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
      auto *page = writingPageOf(editor);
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


  void extremeTableWidthsFitWithoutOverflow() {
    // Every column at the accepted maximum in a narrow editor:
    // fitting sums in 64-bit and lands inside the available
    // width, while the stored originals keep their exact values.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));

    Editor editor;
    editor.edited = [](const QString &, const QString &) {};
    editor.resize(500, 700);
    editor.show();
    QCoreApplication::processEvents();
    auto *doc = richDocumentOf(editor);
    QVERIFY(doc);
    editor.load("| A | B | C |\n|---|---|---|\n| 1 | 2 | 3 |\n\n"
                "<!--guidance-tables:[[5,4000,4000,4000]]-->\n",
                QString());
    auto *table = Markdown::tables(doc).at(0);
    QVERIFY(table);
    // Loaded through the editor, the table carries the page
    // palette's midtone border brush (not the headless default).
    auto *page =
        writingPageOf(editor);
    QVERIFY(page);
    QCOMPARE(table->format().borderBrush().color(),
             page->palette().mid().color());
    QCOMPARE(Markdown::storedWidths(table),
             QList<int>({4000, 4000, 4000}));
    const QList<int> display = Markdown::widths(table);
    QCOMPARE(display.size(), 3);
    qint64 displaySum = 0;
    for (int w : display) {
      QVERIFY(w >= 30 && w <= 4000);
      displaySum += w;
    }
    QVERIFY(displaySum <= qint64(qRound(doc->textWidth())) + 3);
    QVERIFY(doc->toPlainText().contains(QStringLiteral("1")));
    QVERIFY(Markdown::write(doc).contains(
        QStringLiteral("[5,4000,4000,4000]")));
  }

  void tableCellEditsUndoKeepStructureAndList() {
    // Localized from upstream tests/probes/history-probe.cpp: cell
    // formatting and typing undo without losing table shape or lists.
    Editor editor;
    editor.edited = [](const QString &, const QString &) {};
    editor.resize(900, 600);
    editor.show();
    QCoreApplication::processEvents();
    editor.load(QStringLiteral("- item1\n- item2\n\n"
                               "| a | b |\n|---|---|\n| c | d |\n"),
                QString());
    QCoreApplication::processEvents();
    auto *page = writingPageOf(editor);
    QVERIFY(page);
    QTextDocument *doc = page->document();
    const QString initialText = doc->toPlainText();
    QVERIFY(doc->begin().textList());

    QTextTable *table = Markdown::tables(doc).value(0);
    QVERIFY(table);
    QCOMPARE(table->rows(), 2);
    {
      QTextTableCell cell = table->cellAt(1, 0);
      auto format = cell.format().toTableCellFormat();
      format.setBackground(Qt::yellow);
      cell.setFormat(format);
    }
    QCoreApplication::processEvents();
    page->undo();
    QCoreApplication::processEvents();
    table = Markdown::tables(doc).value(0);
    QVERIFY(table);
    QCOMPARE(table->rows(), 2);
    QCOMPARE(table->columns(), 2);
    QVERIFY(doc->begin().textList());
    QVERIFY(table->cellAt(1, 0).format().background().color() != Qt::yellow);
    QCOMPARE(doc->toPlainText(), initialText);
    page->redo();
    QCoreApplication::processEvents();
    table = Markdown::tables(doc).value(0);
    QVERIFY(table);
    QCOMPARE(table->cellAt(1, 0).format().background().color(), QColor(Qt::yellow));

    {
      QTextCursor cursor = table->cellAt(1, 0).firstCursorPosition();
      cursor.movePosition(QTextCursor::EndOfBlock);
      cursor.insertText(QStringLiteral("2"));
      page->setTextCursor(cursor);
    }
    QCoreApplication::processEvents();
    QVERIFY(doc->toPlainText().contains(QStringLiteral("c2")));
    page->undo();
    QCoreApplication::processEvents();
    table = Markdown::tables(doc).value(0);
    QVERIFY(table);
    QCOMPARE(table->rows(), 2);
    QVERIFY(doc->toPlainText().contains(QStringLiteral("c")));
    QVERIFY(!doc->toPlainText().contains(QStringLiteral("c2")));
    QVERIFY(doc->begin().textList());
  }

};

QObject *createSearchTablesTests() { return new SearchTablesTests; }

#include "test_search_tables.moc"
