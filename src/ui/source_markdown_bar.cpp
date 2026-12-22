#include "source_markdown_bar.h"
#include "markdown_edit.h"
#include <QAction>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QInputDialog>
#include <QPlainTextEdit>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTextCursor>
#include <QTextDocument>
#include <algorithm>

namespace {

void applyText(QPlainTextEdit *editor, const QString &oldText,
               const QString &newText, int selectionStart, int selectionEnd) {
  if (!editor || oldText == newText)
    return;
  int prefix = 0;
  const int common = qMin(int(oldText.size()), int(newText.size()));
  while (prefix < common && oldText.at(prefix) == newText.at(prefix))
    ++prefix;
  int suffix = 0;
  while (suffix < common - prefix &&
         oldText.at(int(oldText.size()) - 1 - suffix) ==
             newText.at(int(newText.size()) - 1 - suffix))
    ++suffix;
  const QString replacement =
      newText.mid(prefix, int(newText.size()) - prefix - suffix);
  QTextCursor edit(editor->document());
  edit.beginEditBlock();
  edit.setPosition(prefix);
  edit.setPosition(int(oldText.size()) - suffix, QTextCursor::KeepAnchor);
  edit.insertText(replacement);
  edit.endEditBlock();
  QTextCursor result(editor->document());
  result.setPosition(qBound(0, selectionStart, int(newText.size())));
  result.setPosition(qBound(0, selectionEnd, int(newText.size())),
                     QTextCursor::KeepAnchor);
  editor->setTextCursor(result);
  editor->ensureCursorVisible();
  editor->setFocus();
}

} // namespace

SourceMarkdownBar::SourceMarkdownBar(QPlainTextEdit *sourceEditor,
                                     QWidget *parent)
    : QToolBar(QStringLiteral("Markdown 源码"), parent), editor(sourceEditor) {
  setObjectName(QStringLiteral("sourceMarkdownToolbar"));
  setIconSize({16, 16});
  setToolButtonStyle(Qt::ToolButtonTextOnly);

  auto addActionText = [this](const QString &text, const QString &tip,
                              const QKeySequence &shortcut,
                              std::function<void()> fn) {
    auto *act = addAction(text);
    act->setToolTip(tip.isEmpty() ? text : tip);
    if (!shortcut.isEmpty())
      act->setShortcut(shortcut);
    connect(act, &QAction::triggered, this, std::move(fn));
    return act;
  };
  auto applyInline = [this](const QString &open, const QString &close) {
    if (!editor || editor->isReadOnly())
      return;
    const QString oldText = editor->toPlainText();
    const QTextCursor cursor = editor->textCursor();
    const auto result = MarkdownEdit::toggleInline(
        oldText, cursor.selectionStart(), cursor.selectionEnd(), open, close);
    applyText(editor, oldText, result.text, result.selectionStart,
              result.selectionEnd);
  };
  auto applyLine = [this](MarkdownEdit::LineStyle style) {
    if (!editor || editor->isReadOnly())
      return;
    const QString oldText = editor->toPlainText();
    const QTextCursor cursor = editor->textCursor();
    const auto result = MarkdownEdit::toggleLineStyle(
        oldText, cursor.selectionStart(), cursor.selectionEnd(), style);
    applyText(editor, oldText, result.text, result.selectionStart,
              result.selectionEnd);
  };

  addActionText(QStringLiteral("粗体"), QStringLiteral("加粗 (Ctrl+B)"),
                QKeySequence::Bold,
                [applyInline] { applyInline("**", "**"); });
  addActionText(QStringLiteral("斜体字"), QStringLiteral("斜体 (Ctrl+I)"),
                QKeySequence::Italic, [applyInline] { applyInline("*", "*"); });
  addActionText(QStringLiteral("中划线"), QStringLiteral("删除线 (Ctrl+Shift+X)"),
                QKeySequence("Ctrl+Shift+X"),
                [applyInline] { applyInline("~~", "~~"); });
  addActionText(QStringLiteral("内联代码"), QStringLiteral("行内代码 (Ctrl+`)"),
                QKeySequence("Ctrl+`"), [this, applyInline] {
    const QTextCursor cursor = editor->textCursor();
    const QString selected =
        editor->toPlainText().mid(cursor.selectionStart(),
                                  cursor.selectionEnd() - cursor.selectionStart());
    int longest = 0, run = 0;
    for (const QChar ch : selected) {
      if (ch == QLatin1Char('`')) {
        ++run;
        longest = std::max(longest, run);
      } else
        run = 0;
    }
    const QString marker(qMax(1, longest + 1), QLatin1Char('`'));
    applyInline(marker, marker);
  });
  addActionText(QStringLiteral("插入链接"), QStringLiteral("插入链接 (Ctrl+K)"),
                QKeySequence("Ctrl+K"), [this] { insertLink(); });

  headingCombo = new QComboBox(this);
  headingCombo->setObjectName(QStringLiteral("sourceHeadingCombo"));
  headingCombo->addItems({QStringLiteral("正文"), QStringLiteral("标题 1"),
                          QStringLiteral("标题 2"), QStringLiteral("标题 3"),
                          QStringLiteral("标题 4"), QStringLiteral("标题 5"),
                          QStringLiteral("标题 6")});
  headingCombo->setToolTip(QStringLiteral("段落样式"));
  headingCombo->setFocusPolicy(Qt::NoFocus);
  addWidget(headingCombo);
  connect(headingCombo, &QComboBox::activated, this, [applyLine](int index) {
    switch (index) {
    case 1:
      applyLine(MarkdownEdit::LineStyle::Heading1);
      break;
    case 2:
      applyLine(MarkdownEdit::LineStyle::Heading2);
      break;
    case 3:
      applyLine(MarkdownEdit::LineStyle::Heading3);
      break;
    case 4:
      applyLine(MarkdownEdit::LineStyle::Heading4);
      break;
    case 5:
      applyLine(MarkdownEdit::LineStyle::Heading5);
      break;
    case 6:
      applyLine(MarkdownEdit::LineStyle::Heading6);
      break;
    default:
      applyLine(MarkdownEdit::LineStyle::Body);
      break;
    }
  });
  connect(editor, &QPlainTextEdit::cursorPositionChanged, this,
          [this] { syncHeadingFromCursor(); });
  syncHeadingFromCursor();

  addSeparator();
  addActionText(QStringLiteral("项目列表"), QStringLiteral("无序列表"),
                QKeySequence("Ctrl+Shift+8"),
                [applyLine] { applyLine(MarkdownEdit::LineStyle::UnorderedList); });
  addActionText(QStringLiteral("编号列表"), QStringLiteral("有序列表"),
                QKeySequence("Ctrl+Shift+7"),
                [applyLine] { applyLine(MarkdownEdit::LineStyle::OrderedList); });
  addActionText(QStringLiteral("任务列表"), QStringLiteral("任务列表"),
                QKeySequence(), [applyLine] {
                  applyLine(MarkdownEdit::LineStyle::TaskList);
                });
  addActionText(QStringLiteral("引用块"), QStringLiteral("引用"),
                QKeySequence("Ctrl+Shift+Q"),
                [applyLine] { applyLine(MarkdownEdit::LineStyle::Quote); });
  addActionText(QStringLiteral("代码围栏"), QStringLiteral("代码块"),
                QKeySequence("Ctrl+Alt+C"), [this] {
    if (!editor || editor->isReadOnly())
      return;
    const QString oldText = editor->toPlainText();
    const QTextCursor cursor = editor->textCursor();
    const auto result = MarkdownEdit::wrapCodeFence(
        oldText, cursor.selectionStart(), cursor.selectionEnd());
    applyText(editor, oldText, result.text, result.selectionStart,
              result.selectionEnd);
  });

  addSeparator();
  addActionText(QStringLiteral("插入表格"), QStringLiteral("插入表格"), QKeySequence(),
                [this] { insertTable(); });
  addActionText(QStringLiteral("插入图片"), QStringLiteral("插入图片（仅使用本地图片）"),
                QKeySequence(), [this] {
    if (!imageInserter || !editor || editor->isReadOnly())
      return;
    const QString markdown = imageInserter();
    if (!markdown.isEmpty())
      insertBlock(markdown, int(markdown.size()));
  });
  addActionText(QStringLiteral("水平线"), QStringLiteral("插入分隔线"), QKeySequence(),
                [this] { insertBlock(QStringLiteral("---"), 3); });
  setActive(false);
}

QAction *SourceMarkdownBar::action(const QString &text) const {
  for (QAction *act : actions())
    if (act && act->text() == text)
      return act;
  return nullptr;
}

void SourceMarkdownBar::setActive(bool active) {
  for (QAction *act : actions())
    if (act && !act->isSeparator())
      act->setEnabled(active);
  if (headingCombo)
    headingCombo->setEnabled(active);
  setEnabled(active);
  setVisible(active);
}

void SourceMarkdownBar::syncHeadingFromCursor() {
  if (!editor || !headingCombo)
    return;
  QString line = editor->textCursor().block().text();
  int pos = 0;
  while (pos < line.size() &&
         (line.at(pos) == QLatin1Char(' ') || line.at(pos) == QLatin1Char('\t')))
    ++pos;
  int level = 0;
  while (pos + level < line.size() &&
         line.at(pos + level) == QLatin1Char('#'))
    ++level;
  if (level > 6 ||
      (pos + level < line.size() && !line.at(pos + level).isSpace()))
    level = 0;
  QSignalBlocker block(headingCombo);
  headingCombo->setCurrentIndex(qBound(0, level, 6));
}

void SourceMarkdownBar::insertBlock(const QString &block, int cursorOffsetInBlock) {
  if (!editor || editor->isReadOnly())
    return;
  const QString oldText = editor->toPlainText();
  QTextCursor cursor = editor->textCursor();
  const int position = cursor.selectionStart();
  const QString before = oldText.left(position);
  const QString after = oldText.mid(position);
  const QString prefix = before.isEmpty() ? QString()
                         : before.endsWith(QStringLiteral("\n\n"))
                             ? QString()
                             : before.endsWith(QLatin1Char('\n'))
                                   ? QStringLiteral("\n")
                                   : QStringLiteral("\n\n");
  const QString suffix = after.isEmpty() ? QString()
                         : after.startsWith(QStringLiteral("\n\n"))
                             ? QString()
                             : after.startsWith(QLatin1Char('\n'))
                                   ? QStringLiteral("\n")
                                   : QStringLiteral("\n\n");
  const QString newText = before + prefix + block + suffix + after;
  const int cursorPosition =
      int(before.size() + prefix.size()) +
      qBound(0, cursorOffsetInBlock, int(block.size()));
  applyText(editor, oldText, newText, cursorPosition, cursorPosition);
}

void SourceMarkdownBar::insertLink() {
  if (!editor || editor->isReadOnly())
    return;
  const QTextCursor cursor = editor->textCursor();
  const bool hadSelection = cursor.hasSelection();
  QString url = QInputDialog::getText(editor, QStringLiteral("插入链接"),
                                      QStringLiteral("网址"))
                    .trimmed();
  if (url.isEmpty())
    return;
  url.replace(QLatin1Char('\r'), QLatin1Char(' '));
  url.replace(QLatin1Char('\n'), QLatin1Char(' '));
  url.replace(QLatin1Char(' '), QStringLiteral("%20"));
  url.replace(QLatin1Char('('), QStringLiteral("%28"));
  url.replace(QLatin1Char(')'), QStringLiteral("%29"));
  url.replace(QLatin1Char('<'), QStringLiteral("%3C"));
  url.replace(QLatin1Char('>'), QStringLiteral("%3E"));
  url.replace(QLatin1Char('\\'), QStringLiteral("%5C"));
  const QString oldText = editor->toPlainText();
  const int start = cursor.selectionStart();
  const int end = cursor.selectionEnd();
  if (hadSelection) {
    const QString selected = oldText.mid(start, end - start);
    const QString newText = oldText.left(start) + QLatin1Char('[') + selected +
                            QStringLiteral("](") + url + QLatin1Char(')') +
                            oldText.mid(end);
    const int linkStart = start + 1;
    applyText(editor, oldText, newText, linkStart,
              linkStart + int(selected.size()));
    return;
  }
  const QString placeholder = QStringLiteral("链接文本");
  const QString insertion =
      QLatin1Char('[') + placeholder + QStringLiteral("](") + url + QLatin1Char(')');
  const QString newText = oldText.left(start) + insertion + oldText.mid(start);
  applyText(editor, oldText, newText, start + 1,
            start + 1 + int(placeholder.size()));
}

void SourceMarkdownBar::insertTable() {
  if (!editor || editor->isReadOnly())
    return;
  if (tableEditor && tableEditor())
    return;
  QDialog dialog(editor);
  dialog.setWindowTitle(QStringLiteral("插入表格"));
  auto *form = new QFormLayout(&dialog);
  auto *rows = new QSpinBox(&dialog);
  rows->setRange(1, 500);
  rows->setValue(3);
  auto *columns = new QSpinBox(&dialog);
  columns->setRange(1, 50);
  columns->setValue(3);
  form->addRow(QStringLiteral("行数（含表头）"), rows);
  form->addRow(QStringLiteral("列数"), columns);
  auto *buttons = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog,
                   &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog,
                   &QDialog::reject);
  form->addRow(buttons);
  if (dialog.exec() != QDialog::Accepted)
    return;
  const QString table =
      MarkdownEdit::markdownTable(rows->value(), columns->value());
  const int firstCellOffset = 2; // after "| "
  insertBlock(table, firstCellOffset);
  if (tableInserted)
    tableInserted();
}
