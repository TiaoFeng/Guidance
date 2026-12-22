#include "markdown_edit.h"
#include <QRegularExpression>
#include <QStringList>
#include <QtGlobal>

namespace MarkdownEdit {
namespace {

int clampedStart(const QString &text, int value) {
  return qBound(0, value, int(text.size()));
}

QString leadingWhitespace(const QString &line) {
  int i = 0;
  while (i < line.size() && (line.at(i) == QLatin1Char(' ') ||
                             line.at(i) == QLatin1Char('\t')))
    ++i;
  return line.left(i);
}

QString stripHeadingPrefix(const QString &rest, int *level = nullptr) {
  static const QRegularExpression heading(QStringLiteral("^(#{1,6})[ \\t]+"));
  const auto match = heading.match(rest);
  if (!match.hasMatch())
    return rest;
  if (level)
    *level = int(match.capturedLength(1));
  return rest.mid(match.capturedLength(0));
}

QString stripQuotePrefix(const QString &rest) {
  if (!rest.startsWith(QLatin1Char('>')))
    return rest;
  int remove = 1;
  if (rest.size() > 1 && rest.at(1) == QLatin1Char(' '))
    remove = 2;
  return rest.mid(remove);
}

QString stripListPrefix(const QString &rest) {
  static const QRegularExpression task(
      QStringLiteral("^[-*+][ \\t]+\\[[ xX]\\][ \\t]+"));
  static const QRegularExpression ordered(
      QStringLiteral("^\\d+[.)][ \\t]+"));
  static const QRegularExpression unordered(QStringLiteral("^[-*+][ \\t]+"));
  auto match = task.match(rest);
  if (match.hasMatch())
    return rest.mid(match.capturedLength(0));
  match = ordered.match(rest);
  if (match.hasMatch())
    return rest.mid(match.capturedLength(0));
  match = unordered.match(rest);
  if (match.hasMatch())
    return rest.mid(match.capturedLength(0));
  return rest;
}

bool hasStyle(const QString &line, LineStyle style) {
  const QString rest = line.mid(leadingWhitespace(line).size());
  switch (style) {
  case LineStyle::Body: {
    int level = 0;
    stripHeadingPrefix(rest, &level);
    return level == 0;
  }
  case LineStyle::Quote:
    return rest.startsWith(QLatin1Char('>'));
  case LineStyle::Heading1:
  case LineStyle::Heading2:
  case LineStyle::Heading3:
  case LineStyle::Heading4:
  case LineStyle::Heading5:
  case LineStyle::Heading6: {
    int level = 0;
    stripHeadingPrefix(rest, &level);
    return level == int(style) - int(LineStyle::Heading1) + 1;
  }
  case LineStyle::TaskList:
    return QRegularExpression(QStringLiteral("^[-*+][ \\t]+\\[[ xX]\\][ \\t]+"))
        .match(rest)
        .hasMatch();
  case LineStyle::UnorderedList: {
    const bool task =
        QRegularExpression(QStringLiteral("^[-*+][ \\t]+\\[[ xX]\\][ \\t]+"))
            .match(rest)
            .hasMatch();
    return !task &&
           QRegularExpression(QStringLiteral("^[-*+][ \\t]+")).match(rest).hasMatch();
  }
  case LineStyle::OrderedList:
    return QRegularExpression(QStringLiteral("^\\d+[.)][ \\t]+"))
        .match(rest)
        .hasMatch();
  }
  return false;
}

QString stripStyle(const QString &line, LineStyle style) {
  const QString indent = leadingWhitespace(line);
  QString rest = line.mid(indent.size());
  switch (style) {
  case LineStyle::Body: {
    int level = 0;
    rest = stripHeadingPrefix(rest, &level);
    break;
  }
  case LineStyle::Quote:
    rest = stripQuotePrefix(rest);
    break;
  case LineStyle::Heading1:
  case LineStyle::Heading2:
  case LineStyle::Heading3:
  case LineStyle::Heading4:
  case LineStyle::Heading5:
  case LineStyle::Heading6: {
    int level = 0;
    rest = stripHeadingPrefix(rest, &level);
    break;
  }
  case LineStyle::UnorderedList:
  case LineStyle::OrderedList:
  case LineStyle::TaskList:
    if (hasStyle(line, LineStyle::UnorderedList) ||
        hasStyle(line, LineStyle::OrderedList) ||
        hasStyle(line, LineStyle::TaskList))
      rest = stripListPrefix(rest);
    break;
  }
  return indent + rest;
}

QString addStyle(const QString &line, LineStyle style, int orderedIndex) {
  QString stripped = stripStyle(line, style);
  const QString indent = leadingWhitespace(stripped);
  const QString rest = stripped.mid(indent.size());
  QString prefix;
  switch (style) {
  case LineStyle::Body:
    prefix.clear();
    break;
  case LineStyle::UnorderedList:
    prefix = QStringLiteral("- ");
    break;
  case LineStyle::OrderedList:
    prefix = QString::number(orderedIndex) + QStringLiteral(". ");
    break;
  case LineStyle::TaskList:
    prefix = QStringLiteral("- [ ] ");
    break;
  case LineStyle::Quote:
    prefix = QStringLiteral("> ");
    break;
  case LineStyle::Heading1:
    prefix = QStringLiteral("# ");
    break;
  case LineStyle::Heading2:
    prefix = QStringLiteral("## ");
    break;
  case LineStyle::Heading3:
    prefix = QStringLiteral("### ");
    break;
  case LineStyle::Heading4:
    prefix = QStringLiteral("#### ");
    break;
  case LineStyle::Heading5:
    prefix = QStringLiteral("##### ");
    break;
  case LineStyle::Heading6:
    prefix = QStringLiteral("###### ");
    break;
  }
  return indent + prefix + rest;
}

} // namespace

EditResult toggleInline(const QString &text, int selectionStart,
                        int selectionEnd, const QString &open,
                        const QString &close) {
  EditResult result;
  result.text = text;
  int start = clampedStart(text, qMin(selectionStart, selectionEnd));
  int end = clampedStart(text, qMax(selectionStart, selectionEnd));
  if (open.isEmpty() && close.isEmpty()) {
    result.selectionStart = start;
    result.selectionEnd = end;
    return result;
  }
  if (start == end) {
    const int openLen = int(open.size());
    const int closeLen = int(close.size());
    if (start >= openLen && text.mid(start - openLen, openLen) == open &&
        text.mid(start, closeLen) == close) {
      result.text = text.left(start - openLen) + text.mid(start + closeLen);
      result.selectionStart = result.selectionEnd = start - openLen;
    } else {
      result.text = text.left(start) + open + close + text.mid(start);
      result.selectionStart = result.selectionEnd = start + openLen;
    }
    return result;
  }

  // Keep surrounding whitespace outside the markers.
  int coreStart = start;
  int coreEnd = end;
  while (coreStart < coreEnd && text.at(coreStart).isSpace())
    ++coreStart;
  while (coreEnd > coreStart && text.at(coreEnd - 1).isSpace())
    --coreEnd;
  if (coreStart == coreEnd) {
    result.selectionStart = start;
    result.selectionEnd = end;
    return result;
  }
  const int openLen = int(open.size());
  const int closeLen = int(close.size());
  const QString core = text.mid(coreStart, coreEnd - coreStart);

  // Nested bold/italic: CommonMark uses runs of '*' for both layers. Let an
  // odd run contain italic and a run of at least two contain bold so toggling
  // italic inside bold (or vice versa) adds/removes only the requested layer.
  if (open == close && (open == QStringLiteral("*") ||
                        open == QStringLiteral("**") ||
                        open == QStringLiteral("~~"))) {
    const QChar mark = open.at(0);
    const int unit = openLen;
    auto countLeading = [mark](const QString &value) {
      int n = 0;
      while (n < value.size() && value.at(n) == mark)
        ++n;
      return n;
    };
    auto countTrailing = [mark](const QString &value) {
      int n = 0;
      while (n < value.size() && value.at(int(value.size()) - 1 - n) == mark)
        ++n;
      return n;
    };
    auto hasLayer = [mark, unit](int run) {
      if (mark == QLatin1Char('*'))
        return unit == 1 ? (run % 2 == 1) : run >= 2;
      return run >= unit;
    };
    const int leadCore = countLeading(core);
    const int trailCore = countTrailing(core);
    if (leadCore == trailCore && hasLayer(leadCore) &&
        int(core.size()) >= 2 * unit) {
      const int innerLen = int(core.size()) - 2 * unit;
      result.text = text.left(coreStart) + core.mid(unit, innerLen) +
                    text.mid(coreEnd);
      result.selectionStart = coreStart;
      result.selectionEnd = coreStart + innerLen;
      return result;
    }
    int beforeRun = 0;
    for (int i = coreStart - 1; i >= 0 && text.at(i) == mark; --i)
      ++beforeRun;
    int afterRun = 0;
    for (int i = coreEnd; i < text.size() && text.at(i) == mark; ++i)
      ++afterRun;
    if (beforeRun == afterRun && hasLayer(beforeRun)) {
      result.text = text.left(coreStart - unit) + core +
                    text.mid(coreEnd + unit);
      result.selectionStart = coreStart - unit;
      result.selectionEnd = result.selectionStart + int(core.size());
      return result;
    }
    result.text = text.left(coreStart) + open + core + close + text.mid(coreEnd);
    result.selectionStart = coreStart + unit;
    result.selectionEnd = result.selectionStart + int(core.size());
    return result;
  }

  if (core.size() >= openLen + closeLen && core.startsWith(open) &&
      core.endsWith(close)) {
    const int innerLen = int(core.size()) - openLen - closeLen;
    result.text = text.left(coreStart) + core.mid(openLen, innerLen) +
                  text.mid(coreEnd);
    result.selectionStart = coreStart;
    result.selectionEnd = coreStart + innerLen;
    return result;
  }
  if (coreStart >= openLen && coreEnd + closeLen <= text.size() &&
      text.mid(coreStart - openLen, openLen) == open &&
      text.mid(coreEnd, closeLen) == close) {
    result.text = text.left(coreStart - openLen) + core +
                  text.mid(coreEnd + closeLen);
    result.selectionStart = coreStart - openLen;
    result.selectionEnd = coreStart - openLen + int(core.size());
    return result;
  }
  result.text = text.left(coreStart) + open + core + close + text.mid(coreEnd);
  result.selectionStart = coreStart + openLen;
  result.selectionEnd = result.selectionStart + int(core.size());
  return result;
}

bool inlineStyleActive(const QString &text, int selectionStart,
                       int selectionEnd, const QString &open,
                       const QString &close) {
  if (open.isEmpty() && close.isEmpty())
    return false;
  const int start = clampedStart(text, qMin(selectionStart, selectionEnd));
  const int end = clampedStart(text, qMax(selectionStart, selectionEnd));
  const int openLen = int(open.size());
  const int closeLen = int(close.size());
  if (start == end)
    return start >= openLen && start + closeLen <= text.size() &&
           text.mid(start - openLen, openLen) == open &&
           text.mid(start, closeLen) == close;
  int coreStart = start;
  int coreEnd = end;
  while (coreStart < coreEnd && text.at(coreStart).isSpace())
    ++coreStart;
  while (coreEnd > coreStart && text.at(coreEnd - 1).isSpace())
    --coreEnd;
  if (coreStart == coreEnd)
    return false;
  const QString core = text.mid(coreStart, coreEnd - coreStart);
  if (open == close && (open == QStringLiteral("*") ||
                        open == QStringLiteral("**") ||
                        open == QStringLiteral("~~"))) {
    const QChar mark = open.at(0);
    const int unit = openLen;
    auto countLeading = [mark](const QString &value) {
      int n = 0;
      while (n < value.size() && value.at(n) == mark)
        ++n;
      return n;
    };
    auto countTrailing = [mark](const QString &value) {
      int n = 0;
      while (n < value.size() &&
             value.at(int(value.size()) - 1 - n) == mark)
        ++n;
      return n;
    };
    auto hasLayer = [mark, unit](int run) {
      if (mark == QLatin1Char('*'))
        return unit == 1 ? (run % 2 == 1) : run >= 2;
      return run >= unit;
    };
    const int leadCore = countLeading(core);
    const int trailCore = countTrailing(core);
    if (leadCore == trailCore && hasLayer(leadCore) &&
        int(core.size()) >= 2 * unit)
      return true;
    int beforeRun = 0;
    for (int i = coreStart - 1; i >= 0 && text.at(i) == mark; --i)
      ++beforeRun;
    int afterRun = 0;
    for (int i = coreEnd; i < text.size() && text.at(i) == mark; ++i)
      ++afterRun;
    return beforeRun == afterRun && hasLayer(beforeRun);
  }
  if (int(core.size()) >= openLen + closeLen && core.startsWith(open) &&
      core.endsWith(close))
    return true;
  return coreStart >= openLen && coreEnd + closeLen <= text.size() &&
         text.mid(coreStart - openLen, openLen) == open &&
         text.mid(coreEnd, closeLen) == close;
}

EditResult toggleLineStyle(const QString &text, int selectionStart,
                           int selectionEnd, LineStyle style) {
  EditResult result;
  result.text = text;
  int start = clampedStart(text, qMin(selectionStart, selectionEnd));
  int end = clampedStart(text, qMax(selectionStart, selectionEnd));
  const bool hadSelection = start != end;
  int rangeStart = 0;
  if (start > 0) {
    const int previous = text.lastIndexOf(QLatin1Char('\n'), start - 1);
    rangeStart = previous < 0 ? 0 : previous + 1;
  }
  const int endProbe = hadSelection ? qMax(start, end - 1) : start;
  int rangeEnd = text.indexOf(QLatin1Char('\n'), endProbe);
  if (rangeEnd < 0)
    rangeEnd = int(text.size());
  const QStringList lines = text.mid(rangeStart, rangeEnd - rangeStart)
                                .split(QLatin1Char('\n'));
  bool allStyled = true;
  bool sawNonBlank = false;
  for (const QString &line : lines) {
    if (line.trimmed().isEmpty())
      continue;
    sawNonBlank = true;
    if (!hasStyle(line, style))
      allStyled = false;
  }
  const bool remove = allStyled && sawNonBlank;

  QStringList outLines;
  outLines.reserve(lines.size());
  int orderedIndex = 1;
  for (const QString &line : lines) {
    const bool blank = line.trimmed().isEmpty();
    const bool skipBlank = blank && lines.size() > 1;
    if (skipBlank)
      outLines << line;
    else if (remove)
      outLines << stripStyle(line, style);
    else
      outLines << addStyle(line, style, orderedIndex++);
  }
  const QString joined = outLines.join(QLatin1Char('\n'));
  result.text = text.left(rangeStart) + joined + text.mid(rangeEnd);
  if (hadSelection) {
    result.selectionStart = rangeStart;
    result.selectionEnd = rangeStart + int(joined.size());
    return result;
  }

  int lineStartInRange = 0;
  int cursorLine = 0;
  for (int i = 0; i < lines.size(); ++i) {
    const int lineEnd = lineStartInRange + int(lines.at(i).size());
    if (start - rangeStart <= lineEnd || i == lines.size() - 1) {
      cursorLine = i;
      break;
    }
    lineStartInRange = lineEnd + 1;
  }
  const QString oldLine = lines.value(cursorLine);
  const QString newLine = outLines.value(cursorLine);
  const int localColumn = start - rangeStart - lineStartInRange;
  const int oldPrefix = int(oldLine.size()) - int(stripStyle(oldLine, style).size());
  const int newPrefix = int(newLine.size()) - int(stripStyle(newLine, style).size());
  int newLocalColumn = localColumn;
  if (oldPrefix > 0 && localColumn < oldPrefix)
    newLocalColumn = qMin(localColumn, newPrefix);
  else
    newLocalColumn = localColumn - oldPrefix + newPrefix;
  newLocalColumn = qBound(0, newLocalColumn, int(newLine.size()));
  result.selectionStart = result.selectionEnd =
      rangeStart + lineStartInRange + newLocalColumn;
  return result;
}

QString fenceForContent(const QString &content, int minimum) {
  int longest = 0;
  int run = 0;
  for (const QChar ch : content) {
    if (ch == QLatin1Char('`')) {
      ++run;
      longest = qMax(longest, run);
    } else {
      run = 0;
    }
  }
  return QString(qMax(qMax(3, minimum), longest + 1), QLatin1Char('`'));
}

EditResult wrapCodeFence(const QString &text, int selectionStart,
                         int selectionEnd, const QString &language) {
  EditResult result;
  result.text = text;
  const int start = clampedStart(text, qMin(selectionStart, selectionEnd));
  const int end = clampedStart(text, qMax(selectionStart, selectionEnd));
  const bool hadSelection = start != end;
  int rangeStart = 0;
  if (start > 0) {
    const int previous = text.lastIndexOf(QLatin1Char('\n'), start - 1);
    rangeStart = previous < 0 ? 0 : previous + 1;
  }
  const int endProbe = hadSelection ? qMax(start, end - 1) : start;
  int rangeEnd = text.indexOf(QLatin1Char('\n'), endProbe);
  if (rangeEnd < 0)
    rangeEnd = int(text.size());
  const QString content = text.mid(rangeStart, rangeEnd - rangeStart);
  const QString fence = fenceForContent(content);
  QString languageTag = language.trimmed();
  languageTag.remove(QRegularExpression(QStringLiteral("[\\r\\n`]")));
  const QString opening = fence + languageTag;
  const QString replacement = opening + QLatin1Char('\n') + content +
                              QLatin1Char('\n') + fence;
  result.text = text.left(rangeStart) + replacement + text.mid(rangeEnd);
  if (hadSelection) {
    result.selectionStart = rangeStart + int(opening.size()) + 1;
    result.selectionEnd = result.selectionStart + int(content.size());
  } else {
    result.selectionStart = result.selectionEnd =
        rangeStart + int(opening.size()) + 1 + (start - rangeStart);
  }
  return result;
}

QString markdownTable(int rows, int columns) {
  rows = qBound(1, rows, 500);
  columns = qBound(1, columns, 50);
  auto rowText = [columns](const QString &cell) {
    QString row;
    for (int c = 0; c < columns; ++c)
      row += QStringLiteral("| %1 ").arg(c == 0 ? cell : QString());
    return row + QLatin1Char('|');
  };
  QStringList lines;
  lines << rowText(QString());
  QString separator = QStringLiteral("|");
  for (int c = 0; c < columns; ++c)
    separator += QStringLiteral(" --- |");
  lines << separator;
  for (int r = 1; r < rows; ++r)
    lines << rowText(QString());
  return lines.join(QLatin1Char('\n'));
}

} // namespace MarkdownEdit
