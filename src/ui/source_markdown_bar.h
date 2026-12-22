#pragma once
#include <QToolBar>
#include <functional>

class QPlainTextEdit;
class QComboBox;
class QAction;

// Toolbar for editable Markdown source mode. All actions operate on the
// visible source document through pure MarkdownEdit transformations; they
// never touch the hidden rich-text page.
class SourceMarkdownBar : public QToolBar {
public:
  explicit SourceMarkdownBar(QPlainTextEdit *sourceEditor,
                             QWidget *parent = nullptr);

  void setActive(bool active);
  void setImageInserter(std::function<QString()> inserter) {
    imageInserter = std::move(inserter);
  }
  void setTableEditor(std::function<bool()> handler) {
    tableEditor = std::move(handler);
  }
  void setTableInserted(std::function<void()> handler) {
    tableInserted = std::move(handler);
  }
  QAction *action(const QString &text) const;

private:
  QPlainTextEdit *editor = nullptr;
  QComboBox *headingCombo = nullptr;
  std::function<QString()> imageInserter;
  std::function<bool()> tableEditor;
  std::function<void()> tableInserted;
  void insertBlock(const QString &block, int cursorOffsetInBlock = 0);
  void insertLink();
  void insertTable();
  void syncHeadingFromCursor();
};
