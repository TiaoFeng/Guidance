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

QString fenceMarker(const QString &trimmed, QChar *marker = nullptr,
                    int *length = nullptr) {
  int spaces = 0;
  while (spaces < 3 && spaces < trimmed.size() &&
         trimmed.at(spaces) == QLatin1Char(' '))
    ++spaces;
  if (spaces >= trimmed.size())
    return {};
  const QChar ch = trimmed.at(spaces);
  if (ch != QLatin1Char('`') && ch != QLatin1Char('~'))
    return {};
  int run = 0;
  while (spaces + run < trimmed.size() && trimmed.at(spaces + run) == ch)
    ++run;
  if (run < 3)
    return {};
  const QString rest = trimmed.mid(spaces + run).trimmed();
  if (ch == QLatin1Char('`') && rest.contains(QLatin1Char('`')))
    return {};
  if (marker)
    *marker = ch;
  if (length)
    *length = run;
  return QString(run, ch);
}

} // namespace

QList<MarkdownTable> parseTables(const QString &markdown) {
  QList<MarkdownTable> tables;
  auto isListMarker = [](const QString &trimmed) {
    static const QRegularExpression list(
        QStringLiteral("^(?:[-+*]|\\d+[.)])[ \\t]+"));
    return list.match(trimmed).hasMatch();
  };
  auto stripQuote = [](QString line) {
    int pos = 0;
    while (pos < line.size()) {
      int spaces = 0;
      while (pos + spaces < line.size() && spaces < 3 &&
             line.at(pos + spaces) == QLatin1Char(' '))
        ++spaces;
      if (pos + spaces >= line.size() ||
          line.at(pos + spaces) != QLatin1Char('>'))
        break;
      pos += spaces + 1;
      if (pos < line.size() && line.at(pos) == QLatin1Char(' '))
        ++pos;
    }
    return line.mid(pos);
  };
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
  auto padRow = [](QStringList cells, int columns) {
    while (cells.size() < columns)
      cells << QString();
    if (cells.size() > columns)
      cells = cells.mid(0, columns);
    return cells;
  };

  int pos = 0;
  bool inFence = false;
  QChar fenceChar;
  int fenceLength = 0;
  while (pos <= markdown.size()) {
    int lineEnd = markdown.indexOf(QLatin1Char('\n'), pos);
    if (lineEnd < 0)
      lineEnd = int(markdown.size());
    const QString line = markdown.mid(pos, lineEnd - pos);
    const QString trimmed = line.trimmed();
    const int next = lineEnd < markdown.size() ? lineEnd + 1 : markdown.size() + 1;
    if (inFence) {
      int run = 0;
      while (run < trimmed.size() && trimmed.at(run) == fenceChar)
        ++run;
      if (run >= fenceLength && trimmed.mid(run).trimmed().isEmpty())
        inFence = false;
      pos = next;
      continue;
    }
    QChar marker;
    int run = 0;
    if (!fenceMarker(trimmed, &marker, &run).isEmpty()) {
      inFence = true;
      fenceChar = marker;
      fenceLength = run;
      pos = next;
      continue;
    }
    if (pos + (lineEnd - pos) < markdown.size()) {
      int delimEnd = markdown.indexOf(QLatin1Char('\n'), next);
      if (delimEnd < 0)
        delimEnd = int(markdown.size());
      const QString nextLine = markdown.mid(next, delimEnd - next);
      const QString nextTrimmed = nextLine.trimmed();

      // Blockquote tables are not editable through the grid, but Qt imports
      // them as tables, so they still consume a guidance-tables ordinal.
      if (trimmed.startsWith(QLatin1Char('>')) &&
          nextTrimmed.startsWith(QLatin1Char('>'))) {
        bool headerOk = false, delimOk = false;
        const QStringList header = splitRow(stripQuote(line), &headerOk);
        const QStringList delimiter =
            splitRow(stripQuote(nextLine), &delimOk);
        QList<int> alignments;
        if (headerOk && delimOk && header.size() == delimiter.size() &&
            delimiterAlignments(delimiter, &alignments)) {
          MarkdownTable table;
          table.start = pos;
          table.end = delimEnd;
          table.ordinal = int(tables.size());
          table.topLevel = false;
          table.rows << header;
          table.alignments = alignments;
          int rowPos = delimEnd < markdown.size() ? delimEnd + 1
                                                  : markdown.size() + 1;
          while (rowPos < markdown.size()) {
            int rowEnd = markdown.indexOf(QLatin1Char('\n'), rowPos);
            if (rowEnd < 0)
              rowEnd = int(markdown.size());
            const QString rowLine = markdown.mid(rowPos, rowEnd - rowPos);
            const QString rowTrimmed = rowLine.trimmed();
            if (!rowTrimmed.startsWith(QLatin1Char('>')))
              break;
            const QString normalized = stripQuote(rowLine).trimmed();
            bool rowOk = false;
            const QStringList cells =
                normalized.isEmpty() ? QStringList()
                                     : splitRow(normalized, &rowOk);
            if (normalized.isEmpty() || !rowOk)
              break;
            table.rows << padRow(cells, header.size());
            table.end = rowEnd;
            rowPos = rowEnd < markdown.size() ? rowEnd + 1 : markdown.size() + 1;
          }
          tables << table;
          pos = table.end < markdown.size() ? table.end + 1
                                            : markdown.size() + 1;
          continue;
        }
        pos = next;
        continue;
      }

      // Indented code, blockquotes and list items are not top-level tables.
      // Only column-zero headers are editable; two-space list continuations
      // must not be mistaken for a top-level table.
      const bool indented = line.startsWith(QLatin1Char(' ')) ||
                            line.startsWith(QLatin1Char('\t'));
      if (!indented && !trimmed.isEmpty() && !isListMarker(trimmed) &&
          hasUnescapedPipe(trimmed)) {
        bool headerOk = false, delimOk = false;
        const QStringList header = splitRow(line, &headerOk);
        const QStringList delimiter = splitRow(nextLine, &delimOk);
        QList<int> alignments;
        if (headerOk && delimOk && header.size() == delimiter.size() &&
            delimiterAlignments(delimiter, &alignments)) {
          MarkdownTable table;
          table.start = pos;
          table.end = delimEnd;
          table.ordinal = int(tables.size());
          table.rows << header;
          table.alignments = alignments;
          int rowPos = delimEnd < markdown.size() ? delimEnd + 1
                                                  : markdown.size() + 1;
          while (rowPos < markdown.size()) {
            int rowEnd = markdown.indexOf(QLatin1Char('\n'), rowPos);
            if (rowEnd < 0)
              rowEnd = int(markdown.size());
            const QString rowLine = markdown.mid(rowPos, rowEnd - rowPos);
            const QString rowTrimmed = rowLine.trimmed();
            // Qt's Markdown importer ends the table at blank lines, quote
            // prefixes and list markers; headings/fences with a pipe stay
            // rows. Rows with fewer/more cells are padded/truncated.
            if (rowTrimmed.isEmpty() ||
                rowTrimmed.startsWith(QLatin1Char('>')) ||
                isListMarker(rowTrimmed) ||
                !hasUnescapedPipe(rowTrimmed))
              break;
            bool rowOk = false;
            const QStringList cells = splitRow(rowLine, &rowOk);
            if (!rowOk)
              break;
            table.rows << padRow(cells, header.size());
            table.end = rowEnd;
            rowPos = rowEnd < markdown.size() ? rowEnd + 1 : markdown.size() + 1;
          }
          tables << table;
          pos = table.end < markdown.size() ? table.end + 1
                                            : markdown.size() + 1;
          continue;
        }
      }
    }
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
  static const QRegularExpression metadata(
      QStringLiteral("(\\n*<!--guidance-tables:)(\\[[^\\n]*\\])(-->\\s*)$"));
  const auto match = metadata.match(markdown);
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
  static const QRegularExpression metadata(
      QStringLiteral("(\\n*<!--guidance-tables:)(\\[[^\\n]*\\])(-->\\s*)$"));
  const auto match = metadata.match(markdown);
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

} // namespace MarkdownTableEdit
