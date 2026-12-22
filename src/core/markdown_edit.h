#pragma once
#include <QString>

// Pure text transformations for the editable Markdown source view. All
// operations take the current source text and UTF-16 selection range and
// return the replacement text plus a sensible resulting selection/cursor.
// They never touch a widget or a hidden rich-text document.
namespace MarkdownEdit {

struct EditResult {
  QString text;
  int selectionStart = 0;
  int selectionEnd = 0;
};

EditResult toggleInline(const QString &text, int selectionStart,
                        int selectionEnd, const QString &open,
                        const QString &close);

// Whether the current selection/caret would be toggled off by
// toggleInline(open, close). Used to sync source-mode style buttons.
bool inlineStyleActive(const QString &text, int selectionStart,
                       int selectionEnd, const QString &open,
                       const QString &close);

enum class LineStyle {
  Body,
  UnorderedList,
  OrderedList,
  TaskList,
  Quote,
  Heading1,
  Heading2,
  Heading3,
  Heading4,
  Heading5,
  Heading6,
};

EditResult toggleLineStyle(const QString &text, int selectionStart,
                           int selectionEnd, LineStyle style);

// Wrap the lines containing the selection (or the current line) in a fenced
// code block; the fence is longer than any backtick run in the content.
EditResult wrapCodeFence(const QString &text, int selectionStart,
                         int selectionEnd, const QString &language = {});

QString fenceForContent(const QString &content, int minimum = 3);
QString markdownTable(int rows, int columns);

} // namespace MarkdownEdit
