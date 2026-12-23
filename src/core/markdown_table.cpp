#include "markdown_table.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QVector>
#include <QtGlobal>

namespace MarkdownTableEdit {
namespace {

bool escapedAt(const QString &text, int index) {
  int slashes = 0;
  for (int i = index - 1; i >= 0 && text.at(i) == QLatin1Char('\\'); --i)
    ++slashes;
  return (slashes % 2) == 1;
}

struct EscapedCell {
  QString text;
  // originalOffsets[i] is the original cell offset for written boundary i.
  QVector<int> originalOffsets;
};

EscapedCell escapeCellWithOffsets(const QString &cell) {
  QString normalized = cell;
  normalized.replace(QLatin1Char('\n'), QLatin1Char(' '));
  normalized.replace(QLatin1Char('\r'), QLatin1Char(' '));
  int start = 0;
  while (start < normalized.size() && normalized.at(start).isSpace())
    ++start;
  int end = normalized.size();
  while (end > start && normalized.at(end - 1).isSpace())
    --end;
  EscapedCell result;
  for (int i = start; i < end; ++i) {
    const QChar ch = normalized.at(i);
    if (ch == QLatin1Char('|') && !escapedAt(normalized, i)) {
      result.originalOffsets.append(i);
      result.text += QLatin1Char('\\');
    }
    result.originalOffsets.append(i);
    result.text += ch;
  }
  result.originalOffsets.append(end);
  return result;
}

bool hasUnescapedPipe(const QString &line) {
  for (int i = 0; i < line.size(); ++i)
    if (line.at(i) == QLatin1Char('|') && !escapedAt(line, i))
      return true;
  return false;
}

QStringList splitRow(const QString &rawLine, bool *ok) {
  *ok = false;
  QString line = rawLine;
  if (line.endsWith(QLatin1Char('\r')))
    line.chop(1);
  const QString trimmed = line.trimmed();
  if (trimmed.isEmpty() || !hasUnescapedPipe(trimmed))
    return {};
  int from = 0;
  int to = int(trimmed.size());
  if (trimmed.startsWith(QLatin1Char('|')))
    ++from;
  if (to > from && trimmed.at(to - 1) == QLatin1Char('|') &&
      !escapedAt(trimmed, to - 1))
    --to;
  QStringList cells;
  QString cell;
  for (int i = from; i < to; ++i) {
    const QChar ch = trimmed.at(i);
    if (ch == QLatin1Char('\\') && i + 1 < to) {
      cell += ch;
      cell += trimmed.at(++i);
      continue;
    }
    if (ch == QLatin1Char('|')) {
      cells << cell.trimmed();
      cell.clear();
      continue;
    }
    cell += ch;
  }
  cells << cell.trimmed();
  *ok = true;
  return cells;
}

int alignmentFor(const QString &cell) {
  const QString value = cell.trimmed();
  if (!QRegularExpression(QStringLiteral("^:?-+:?$")).match(value).hasMatch())
    return -1;
  const bool left = value.startsWith(QLatin1Char(':'));
  const bool right = value.endsWith(QLatin1Char(':'));
  if (left && right)
    return 2;
  if (left)
    return 1;
  if (right)
    return 3;
  return 0;
}

struct LinePrefix {
  int afterQuote = 0;
  int quoteDepth = 0;
};

LinePrefix linePrefix(const QString &line) {
  LinePrefix prefix;
  int pos = 0;
  while (true) {
    int spaces = 0;
    while (pos + spaces < line.size() && spaces < 3 &&
           line.at(pos + spaces) == QLatin1Char(' '))
      ++spaces;
    if (pos + spaces < line.size() &&
        line.at(pos + spaces) == QLatin1Char('>')) {
      pos += spaces + 1;
      ++prefix.quoteDepth;
      if (pos < line.size() && line.at(pos) == QLatin1Char(' '))
        ++pos;
      continue;
    }
    break;
  }
  prefix.afterQuote = pos;
  return prefix;
}

int leadingColumns(const QString &line, int from, int *firstNonSpace = nullptr) {
  int columns = 0;
  int i = from;
  for (; i < line.size(); ++i) {
    if (line.at(i) == QLatin1Char(' ')) {
      ++columns;
    } else if (line.at(i) == QLatin1Char('\t')) {
      columns += 4 - (columns % 4);
    } else {
      break;
    }
  }
  if (firstNonSpace)
    *firstNonSpace = i;
  return columns;
}

struct ListMarker {
  bool found = false;
  int markerIndent = 0;
  int contentIndent = 0;
  QString rest;
};

ListMarker parseListMarker(const QString &line, int afterQuote,
                           int leadingCols, int firstNonSpace) {
  ListMarker marker;
  static const QRegularExpression list(
      QStringLiteral("^([-+*]|\\d{1,9}[.)])(?:[ \\t]+(.*))?$"));
  const auto match = list.match(line.mid(firstNonSpace));
  if (!match.hasMatch() || match.capturedStart(1) != 0)
    return marker;
  marker.found = true;
  marker.markerIndent = leadingCols;
  const int markerLength = int(match.captured(1).size());
  const int whitespace = match.capturedStart(2) >= 0
                              ? match.capturedStart(2) -
                                    match.capturedEnd(1)
                              : 0;
  const int padding = whitespace >= 5 ? 1 : whitespace;
  marker.contentIndent = leadingCols + markerLength + padding;
  marker.rest = match.captured(2).trimmed();
  Q_UNUSED(afterQuote);
  return marker;
}

bool isThematicBreak(const QString &content) {
  static const QRegularExpression rule(
      QStringLiteral("^([*\\-_])(?:[ \\t]*\\1){2,}[ \\t]*$"));
  return rule.match(content.trimmed()).hasMatch();
}

struct HtmlBlockState {
  // 0 = not in a block, 1 = until endNeedle, 2 = until a blank line.
  int kind = 0;
  QString endNeedle;
  bool ignoreCase = false;
};

bool startsHtmlBlock(const QString &line, const QString &content,
                     HtmlBlockState *state) {
  if (!content.startsWith(QLatin1Char('<')))
    return false;
  auto containsEnd = [](const QString &haystack, int from,
                        const QString &needle, bool ignoreCase) {
    const Qt::CaseSensitivity cs =
        ignoreCase ? Qt::CaseInsensitive : Qt::CaseSensitive;
    return haystack.indexOf(needle, from, cs) >= 0;
  };
  if (content.startsWith(QLatin1String("<!--"))) {
    const bool closed = containsEnd(content, 4, QStringLiteral("-->"), false);
    state->kind = closed ? 0 : 1;
    state->endNeedle = QStringLiteral("-->");
    state->ignoreCase = false;
    return true;
  }
  if (content.startsWith(QLatin1String("<?"))) {
    const bool closed = containsEnd(content, 2, QStringLiteral("?>"), false);
    state->kind = closed ? 0 : 1;
    state->endNeedle = QStringLiteral("?>");
    state->ignoreCase = false;
    return true;
  }
  if (content.startsWith(QLatin1String("<![CDATA["))) {
    const bool closed =
        containsEnd(content, 9, QStringLiteral("]]>"), false);
    state->kind = closed ? 0 : 1;
    state->endNeedle = QStringLiteral("]]>");
    state->ignoreCase = false;
    return true;
  }
  if (content.size() >= 3 && content.at(0) == QLatin1Char('<') &&
      content.at(1) == QLatin1Char('!') && content.at(2).isUpper()) {
    const bool closed = containsEnd(content, 3, QStringLiteral(">"), false);
    state->kind = closed ? 0 : 1;
    state->endNeedle = QStringLiteral(">");
    state->ignoreCase = false;
    return true;
  }
  static const char *const rawTags[] = {"script", "pre", "style", "textarea"};
  for (const char *rawTag : rawTags) {
    const QString tag = QLatin1String(rawTag);
    if (content.size() >= tag.size() + 1 &&
        content.mid(1, tag.size()).compare(tag, Qt::CaseInsensitive) == 0) {
      const QChar after = content.at(1 + tag.size());
      if (after.isSpace() || after == QLatin1Char('>')) {
        const QString closing = QStringLiteral("</") + tag + QLatin1Char('>');
        const bool closed = containsEnd(line, 0, closing, true);
        state->kind = closed ? 0 : 1;
        state->endNeedle = closing;
        state->ignoreCase = true;
        return true;
      }
    }
  }
  if (content.size() >= 3 &&
      (content.at(1).isLetter() ||
       (content.at(1) == QLatin1Char('/') && content.at(2).isLetter()))) {
    int p = content.at(1) == QLatin1Char('/') ? 2 : 1;
    while (p < content.size() &&
           (content.at(p).isLetterOrNumber() ||
            content.at(p) == QLatin1Char('-') || content.at(p) == QLatin1Char('_')))
      ++p;
    if (p == 1 || p == content.size() ||
        content.at(p).isSpace() || content.at(p) == QLatin1Char('>') ||
        content.at(p) == QLatin1Char('/')) {
      state->kind = 2;
      state->endNeedle.clear();
      state->ignoreCase = false;
      return true;
    }
  }
  return false;
}

bool lineClosesHtmlBlock(const QString &line, HtmlBlockState *state) {
  if (state->kind != 1)
    return false;
  const Qt::CaseSensitivity cs =
      state->ignoreCase ? Qt::CaseInsensitive : Qt::CaseSensitive;
  if (line.indexOf(state->endNeedle, 0, cs) < 0)
    return false;
  state->kind = 0;
  return true;
}

const QRegularExpression &trailingMetadataRegex() {
  static const QRegularExpression metadata(
      QStringLiteral("(\\n*<!--guidance-tables:)(\\[[^\\n]*\\])(-->\\s*)$"));
  return metadata;
}

} // namespace

QList<MarkdownTable> parseTables(const QString &markdown) {
  QList<MarkdownTable> tables;
  auto delimiterAlignments = [](const QStringList &delimiter,
                                QList<int> *alignments) {
    alignments->clear();
    if (delimiter.isEmpty())
      return false;
    for (const QString &cell : delimiter) {
      const int alignment = alignmentFor(cell);
      if (alignment < 0)
        return false;
      *alignments << alignment;
    }
    return true;
  };
  auto padRow = [](QStringList cells, int columns, bool *overflow) {
    if (cells.size() > columns && overflow)
      *overflow = true;
    while (cells.size() < columns)
      cells << QString();
    if (cells.size() > columns)
      cells = cells.mid(0, columns);
    return cells;
  };

  struct FenceState {
    bool active = false;
    QChar marker;
    int length = 0;
    int quoteDepth = 0;
  } fence;
  HtmlBlockState html;
  struct ListLevel {
    int markerIndent = 0;
    int contentIndent = 0;
  };
  QVector<ListLevel> listStack;
  bool paragraphOpen = false;

  int pos = 0;
  while (pos < markdown.size()) {
    int lineEnd = markdown.indexOf(QLatin1Char('\n'), pos);
    if (lineEnd < 0)
      lineEnd = int(markdown.size());
    QString line = markdown.mid(pos, lineEnd - pos);
    if (line.endsWith(QLatin1Char('\r')))
      line.chop(1);
    const int next = lineEnd < markdown.size() ? lineEnd + 1
                                               : int(markdown.size());
    const LinePrefix prefix = linePrefix(line);

    if (fence.active) {
      if (prefix.quoteDepth < fence.quoteDepth) {
        fence.active = false;
      } else {
        int spaces = 0;
        while (prefix.afterQuote + spaces < line.size() && spaces < 3 &&
               line.at(prefix.afterQuote + spaces) == QLatin1Char(' '))
          ++spaces;
        const int markerPos = prefix.afterQuote + spaces;
        if (markerPos < line.size() && line.at(markerPos) == fence.marker) {
          int run = 0;
          while (markerPos + run < line.size() &&
                 line.at(markerPos + run) == fence.marker)
            ++run;
          if (run >= fence.length &&
              line.mid(markerPos + run).trimmed().isEmpty())
            fence.active = false;
        }
        pos = next;
        continue;
      }
    }
    if (html.kind != 0) {
      if (html.kind == 2) {
        if (line.mid(prefix.afterQuote).trimmed().isEmpty()) {
          html.kind = 0;
          paragraphOpen = false;
          pos = next;
          continue;
        }
        pos = next;
        continue;
      }
      lineClosesHtmlBlock(line, &html);
      paragraphOpen = false;
      pos = next;
      continue;
    }

    int firstNonSpace = prefix.afterQuote;
    const int leadingCols =
        leadingColumns(line, prefix.afterQuote, &firstNonSpace);
    if (firstNonSpace >= line.size()) {
      paragraphOpen = false;
      pos = next;
      continue;
    }
    const QString content = line.mid(firstNonSpace);
    if (isThematicBreak(content)) {
      paragraphOpen = false;
      pos = next;
      continue;
    }
    const ListMarker list =
        parseListMarker(line, prefix.afterQuote, leadingCols, firstNonSpace);
    if (list.found) {
      while (!listStack.isEmpty() &&
             list.markerIndent < listStack.last().markerIndent)
        listStack.removeLast();
      if (!listStack.isEmpty() &&
          list.markerIndent == listStack.last().markerIndent)
        listStack.removeLast();
      listStack.append({list.markerIndent, list.contentIndent});
      paragraphOpen = !list.rest.isEmpty();
      pos = next;
      continue;
    }
    while (!listStack.isEmpty() &&
           leadingCols < listStack.last().contentIndent)
      listStack.removeLast();
    const bool inList = !listStack.isEmpty();
    const int listIndent = inList ? listStack.last().contentIndent : 0;
    const int relativeIndent =
        inList ? leadingCols - listIndent : leadingCols;
    if (relativeIndent >= 4) {
      // Indented code (or a paragraph continuation). It cannot interrupt a
      // paragraph and cannot open/close one.
      pos = next;
      continue;
    }

    HtmlBlockState startedHtml;
    if (startsHtmlBlock(line, content, &startedHtml)) {
      html = startedHtml;
      paragraphOpen = false;
      pos = next;
      continue;
    }
    static const QRegularExpression heading(
        QStringLiteral("^#{1,6}(?:[ \\t]|$)"));
    if (heading.match(content).hasMatch()) {
      paragraphOpen = false;
      pos = next;
      continue;
    }
    if (content.size() >= 3 &&
        (content.at(0) == QLatin1Char('`') ||
         content.at(0) == QLatin1Char('~'))) {
      const QChar marker = content.at(0);
      int run = 0;
      while (run < content.size() && content.at(run) == marker)
        ++run;
      if (run >= 3) {
        const QString rest = content.mid(run).trimmed();
        if (!(marker == QLatin1Char('`') &&
              rest.contains(QLatin1Char('`')))) {
          fence.active = true;
          fence.marker = marker;
          fence.length = run;
          fence.quoteDepth = prefix.quoteDepth;
          paragraphOpen = false;
          pos = next;
          continue;
        }
      }
    }

    if (next < markdown.size() && !paragraphOpen &&
        hasUnescapedPipe(content)) {
      int delimEnd = markdown.indexOf(QLatin1Char('\n'), next);
      if (delimEnd < 0)
        delimEnd = int(markdown.size());
      QString nextLine = markdown.mid(next, delimEnd - next);
      if (nextLine.endsWith(QLatin1Char('\r')))
        nextLine.chop(1);
      const LinePrefix nextPrefix = linePrefix(nextLine);
      int nextFirst = nextPrefix.afterQuote;
      const int nextLeading =
          leadingColumns(nextLine, nextPrefix.afterQuote, &nextFirst);
      const bool nextBlank = nextFirst >= nextLine.size();
      bool contextOk =
          !nextBlank && nextPrefix.quoteDepth == prefix.quoteDepth;
      if (contextOk && prefix.quoteDepth == 0) {
        const int nextRelative =
            inList && nextLeading >= listIndent
                ? nextLeading - listIndent
                : nextLeading;
        if (nextRelative > 3)
          contextOk = false;
        if (parseListMarker(nextLine, nextPrefix.afterQuote, nextLeading,
                            nextFirst)
                .found)
          contextOk = false;
      }
      if (contextOk) {
        const QString nextContent = nextLine.mid(nextFirst);
        bool headerOk = false, delimOk = false;
        const QStringList header = splitRow(content, &headerOk);
        const QStringList delimiter = splitRow(nextContent, &delimOk);
        QList<int> alignments;
        if (headerOk && delimOk && header.size() == delimiter.size() &&
            delimiterAlignments(delimiter, &alignments)) {
          MarkdownTable table;
          table.start = pos;
          table.end = delimEnd;
          table.ordinal = int(tables.size());
          table.topLevel = prefix.quoteDepth == 0 && !inList;
          table.rows << header;
          table.alignments = alignments;
          int rowPos = delimEnd < markdown.size() ? delimEnd + 1
                                                  : int(markdown.size());
          while (rowPos < markdown.size()) {
            int rowEnd = markdown.indexOf(QLatin1Char('\n'), rowPos);
            if (rowEnd < 0)
              rowEnd = int(markdown.size());
            QString rowLine = markdown.mid(rowPos, rowEnd - rowPos);
            if (rowLine.endsWith(QLatin1Char('\r')))
              rowLine.chop(1);
            const LinePrefix rowPrefix = linePrefix(rowLine);
            if (rowPrefix.quoteDepth != prefix.quoteDepth)
              break;
            int rowFirst = rowPrefix.afterQuote;
            const int rowLeading =
                leadingColumns(rowLine, rowPrefix.afterQuote, &rowFirst);
            if (rowFirst >= rowLine.size())
              break;
            if (prefix.quoteDepth == 0) {
              if (inList && rowLeading < listIndent)
                break;
              const int rowRelative =
                  inList && rowLeading >= listIndent
                      ? rowLeading - listIndent
                      : rowLeading;
              if (rowRelative > 3)
                break;
              if (parseListMarker(rowLine, rowPrefix.afterQuote, rowLeading,
                                  rowFirst)
                      .found)
                break;
            }
            const QString rowContent = rowLine.mid(rowFirst);
            if (!hasUnescapedPipe(rowContent))
              break;
            bool rowOk = false;
            const QStringList cells = splitRow(rowContent, &rowOk);
            if (!rowOk)
              break;
            bool overflow = false;
            table.rows << padRow(cells, int(header.size()), &overflow);
            if (overflow)
              table.hasExtraCells = true;
            table.end = rowEnd;
            rowPos = rowEnd < markdown.size() ? rowEnd + 1
                                              : int(markdown.size());
          }
          tables << table;
          pos = table.end < markdown.size() ? table.end + 1
                                            : int(markdown.size());
          paragraphOpen = false;
          continue;
        }
      }
    }
    paragraphOpen = true;
    pos = next;
  }
  return tables;
}

bool findTableAt(const QString &markdown, int selectionStart,
                 int selectionEnd, MarkdownTable *table) {
  const int start = qMin(selectionStart, selectionEnd);
  const int end = qMax(selectionStart, selectionEnd);
  const auto tables = parseTables(markdown);
  for (const MarkdownTable &candidate : tables) {
    if (!candidate.topLevel)
      continue;
    const bool overlaps = end > start
                              ? start < candidate.end && end > candidate.start
                              : start >= candidate.start && start <= candidate.end;
    if (!overlaps)
      continue;
    if (table)
      *table = candidate;
    return true;
  }
  return false;
}

QString writeTable(const MarkdownTable &table) {
  if (table.rows.isEmpty())
    return {};
  const int columns = qMax(1, int(table.rows.first().size()));
  auto escapeCell = [](const QString &cell) {
    return escapeCellWithOffsets(cell).text;
  };
  auto rowLine = [&](const QStringList &row) {
    QStringList cells;
    for (int c = 0; c < columns; ++c)
      cells << escapeCell(row.value(c));
    return QStringLiteral("| ") + cells.join(QStringLiteral(" | ")) +
           QStringLiteral(" |");
  };
  QStringList lines;
  lines << rowLine(table.rows.first());
  QStringList delimiter;
  for (int c = 0; c < columns; ++c) {
    const int alignment = table.alignments.value(c, 0);
    if (alignment == 1)
      delimiter << QStringLiteral(":---");
    else if (alignment == 2)
      delimiter << QStringLiteral(":---:");
    else if (alignment == 3)
      delimiter << QStringLiteral("---:");
    else
      delimiter << QStringLiteral("---");
  }
  lines << QStringLiteral("| ") + delimiter.join(QStringLiteral(" | ")) +
               QStringLiteral(" |");
  for (int r = 1; r < table.rows.size(); ++r)
    lines << rowLine(table.rows.at(r));
  return lines.join(QLatin1Char('\n'));
}

QList<QList<TableCellRange>> writeTableCellRanges(const MarkdownTable &table) {
  QList<QList<TableCellRange>> ranges;
  if (table.rows.isEmpty())
    return ranges;
  const int columns = qMax(1, int(table.rows.first().size()));
  int lineStart = 0;
  auto addRow = [&](const QStringList &row) {
    QList<TableCellRange> cellRanges;
    QStringList cells;
    int cursor = lineStart + 2;
    for (int c = 0; c < columns; ++c) {
      const QString cell = escapeCellWithOffsets(row.value(c)).text;
      cells << cell;
      cellRanges.append({cursor, cursor + int(cell.size())});
      cursor += int(cell.size()) + 3;
    }
    ranges.append(cellRanges);
    const QString line = QStringLiteral("| ") +
                         cells.join(QStringLiteral(" | ")) +
                         QStringLiteral(" |");
    lineStart += int(line.size()) + 1;
  };
  addRow(table.rows.first());
  QStringList delimiter;
  for (int c = 0; c < columns; ++c) {
    const int alignment = table.alignments.value(c, 0);
    if (alignment == 1)
      delimiter << QStringLiteral(":---");
    else if (alignment == 2)
      delimiter << QStringLiteral(":---:");
    else if (alignment == 3)
      delimiter << QStringLiteral("---:");
    else
      delimiter << QStringLiteral("---");
  }
  const QString delimiterLine = QStringLiteral("| ") +
                                delimiter.join(QStringLiteral(" | ")) +
                                QStringLiteral(" |");
  lineStart += int(delimiterLine.size()) + 1;
  for (int r = 1; r < table.rows.size(); ++r)
    addRow(table.rows.at(r));
  return ranges;
}

int writtenCellOffsetToOriginal(const QString &cell, int writtenOffset) {
  const EscapedCell escaped = escapeCellWithOffsets(cell);
  if (writtenOffset < 0 || writtenOffset >= escaped.originalOffsets.size())
    return -1;
  return escaped.originalOffsets.at(writtenOffset);
}

QString updateMetadata(const QString &markdown, int ordinal, int columns,
                       const QList<int> &columnOrigins) {
  const auto match = trailingMetadataRegex().match(markdown);
  if (!match.hasMatch() || ordinal < 0 || columns < 1)
    return markdown;
  QJsonParseError error;
  const QJsonDocument document =
      QJsonDocument::fromJson(match.captured(2).toUtf8(), &error);
  if (error.error != QJsonParseError::NoError || !document.isArray())
    return markdown;
  QJsonArray tables = document.array();
  if (ordinal >= tables.size() || !tables.at(ordinal).isArray())
    return markdown;
  const QJsonArray oldRow = tables.at(ordinal).toArray();
  const int padding = oldRow.isEmpty() ? 5 : oldRow.at(0).toInt(5);
  QList<int> oldWidths;
  for (int i = 1; i < oldRow.size(); ++i)
    oldWidths << oldRow.at(i).toInt(0);
  QJsonArray newRow;
  newRow.append(padding);
  QList<int> resolvedWidths;
  const bool hasOrigins = columnOrigins.size() == columns;
  for (int c = 0; c < columns; ++c) {
    const int origin = hasOrigins ? columnOrigins.at(c) : c;
    if (origin >= 0 && origin < oldWidths.size()) {
      resolvedWidths << oldWidths.at(origin);
    } else if (!resolvedWidths.isEmpty()) {
      // A newly inserted column copies the surviving column on its left.
      resolvedWidths << resolvedWidths.last();
    } else if (!oldWidths.isEmpty()) {
      resolvedWidths << oldWidths.first();
    } else {
      resolvedWidths << 0;
    }
  }
  for (const int width : resolvedWidths)
    newRow.append(width);
  tables.replace(ordinal, newRow);
  const QByteArray compact =
      QJsonDocument(tables).toJson(QJsonDocument::Compact);
  return markdown.left(match.capturedStart(2)) + QString::fromUtf8(compact) +
         markdown.mid(match.capturedEnd(2));
}

QString insertMetadataEntry(const QString &markdown, int ordinal) {
  const auto match = trailingMetadataRegex().match(markdown);
  if (!match.hasMatch() || ordinal < 0)
    return markdown;
  QJsonParseError error;
  const QJsonDocument document =
      QJsonDocument::fromJson(match.captured(2).toUtf8(), &error);
  if (error.error != QJsonParseError::NoError || !document.isArray())
    return markdown;
  QJsonArray tables = document.array();
  if (ordinal > tables.size())
    return markdown;
  QJsonArray newRow;
  newRow.append(5);
  tables.insert(ordinal, newRow);
  const QByteArray compact =
      QJsonDocument(tables).toJson(QJsonDocument::Compact);
  return markdown.left(match.capturedStart(2)) + QString::fromUtf8(compact) +
         markdown.mid(match.capturedEnd(2));
}

int trailingMetadataStart(const QString &markdown) {
  const auto match = trailingMetadataRegex().match(markdown);
  return match.hasMatch() ? int(match.capturedStart(0)) : -1;
}

} // namespace MarkdownTableEdit
