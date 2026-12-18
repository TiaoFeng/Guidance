#pragma once
#include "monometrics.h"
#include <QtWidgets>

namespace InlineMeta {
constexpr int FamilySet = QTextFormat::UserProperty + 50;
constexpr int Family = QTextFormat::UserProperty + 51;
constexpr int PointSize = QTextFormat::UserProperty + 52;
}

namespace ImageMeta {
constexpr int Original = QTextFormat::UserProperty + 60;
constexpr int Rotation = QTextFormat::UserProperty + 61;
constexpr int WantedWidth = QTextFormat::UserProperty + 62;
constexpr int WantedHeight = QTextFormat::UserProperty + 63;
}

namespace FontMeta {
constexpr int AutoFamily = QTextFormat::UserProperty + 70;
constexpr int Queue = QTextFormat::UserProperty + 71;
constexpr int English = QTextFormat::UserProperty + 72;
}

// Original (stored) column constraints of a table, kept on the
// table format so display-only fitting can compress the visible
// widths for a narrow window without losing the user's widths:
// widening restores them, and serialization writes them back. Each
// column is one token, "F:<raw>" for a fixed length or "P:<raw>"
// for a percentage length.
namespace TableMeta {
constexpr int OriginalConstraints = QTextFormat::UserProperty + 90;
}

// Only plain files directly under assets/ are trusted image references.
// Anything absolute, parent-traversing or nested is rejected at the
// document boundary so a crafted file cannot point the editor at
// arbitrary local paths.
inline QString safeAssetRelativePath(const QString &name) {
  if (name.isEmpty() || name.contains(QChar('\\')))
    return {};
  const QString clean = QDir::cleanPath(name);
  if (!clean.startsWith(QStringLiteral("assets/")))
    return {};
  const QString rest = clean.mid(7);
  if (rest.isEmpty() || rest.contains(QChar('/')))
    return {};
  return clean;
}

namespace Markdown {
inline bool code(const QTextBlock &b) {
  return b.isValid() &&
         (b.blockFormat().hasProperty(QTextFormat::BlockCodeLanguage) ||
          b.blockFormat().hasProperty(QTextFormat::BlockCodeFence));
}
inline bool special(const QTextCharFormat &f) {
  return f.isImageFormat() || f.fontFixedPitch() || f.isAnchor() ||
         f.objectType() != QTextFormat::NoObject;
}
inline QList<QTextTable *> tables(QTextDocument *doc) {
  QList<QTextTable *> result;
  for (auto *frame : doc->rootFrame()->childFrames())
    if (auto *table = qobject_cast<QTextTable *>(frame))
      result << table;
  return result;
}
// Column constraints for a pixel-width list, the rule layoutTable
// has always used: a positive width is a fixed column, a missing
// or zero width shares the table equally as a percentage.
inline QList<QTextLength> constraintsFromWidths(const QList<int> &widths,
                                                int columns) {
  QList<QTextLength> sizes;
  for (int i = 0; i < columns; ++i) {
    const int w = widths.value(i);
    sizes << (w > 0 ? QTextLength(QTextLength::FixedLength, w)
                    : QTextLength(QTextLength::PercentageLength,
                                  columns > 0 ? 100.0 / columns : 100.0));
  }
  return sizes;
}
// Table width matching a constraint list under the same rule: the
// fixed total when any column is fixed, otherwise 100%.
inline QTextLength tableWidthForConstraints(
    const QList<QTextLength> &constraints) {
  qreal total = 0;
  for (const auto &length : constraints)
    if (length.type() == QTextLength::FixedLength)
      total += length.rawValue();
  return total > 0 ? QTextLength(QTextLength::FixedLength, total)
                   : QTextLength(QTextLength::PercentageLength, 100);
}
inline QStringList encodeConstraints(const QList<QTextLength> &constraints) {
  QStringList tokens;
  for (const auto &length : constraints) {
    const bool fixed = length.type() == QTextLength::FixedLength;
    tokens << (fixed ? QStringLiteral("F:%1") : QStringLiteral("P:%1"))
                  .arg(length.rawValue(), 0, 'g', 17);
  }
  return tokens;
}
// Empty result for a malformed token list, which callers treat as
// "no original constraints recorded".
inline QList<QTextLength> decodeConstraints(const QStringList &tokens) {
  QList<QTextLength> constraints;
  for (const QString &token : tokens) {
    bool ok = false;
    const double raw = token.mid(2).toDouble(&ok);
    if (token.size() < 3 || token.at(1) != QChar(':') || !ok ||
        !std::isfinite(raw) || raw < 0)
      return {};
    constraints << QTextLength(
        token.at(0) == QChar('F') ? QTextLength::FixedLength
                                  : QTextLength::PercentageLength,
        raw);
  }
  return constraints;
}
// The decoded original constraints, or empty when none (or only
// malformed ones) are recorded on the table.
inline QList<QTextLength> originalConstraints(QTextTable *table) {
  if (!table || !table->format().hasProperty(
                     TableMeta::OriginalConstraints))
    return {};
  return decodeConstraints(
      table->format().property(TableMeta::OriginalConstraints).toStringList());
}
inline void setOriginalConstraints(QTextTable *table,
                                   const QList<QTextLength> &constraints) {
  if (!table)
    return;
  auto format = table->format();
  if (constraints.isEmpty())
    format.clearProperty(TableMeta::OriginalConstraints);
  else
    format.setProperty(TableMeta::OriginalConstraints,
                       encodeConstraints(constraints));
  table->setFormat(format);
}
// Apply column constraints (and the matching table width) only:
// cell formats, borders and padding are left alone, unlike
// layoutTable. This is the display-only fitting primitive.
inline void applyConstraints(QTextTable *table,
                               const QList<QTextLength> &constraints) {
  if (!table)
    return;
  auto format = table->format();
  format.setColumnWidthConstraints(constraints);
  format.setWidth(tableWidthForConstraints(constraints));
  table->setFormat(format);
}
// Restore every table's original widths on the given document
// (a clone, before serializing or exporting it).
inline void restoreTableWidths(QTextDocument *doc) {
  for (auto *table : tables(doc)) {
    const QList<QTextLength> original = originalConstraints(table);
    if (original.size() == table->columns())
      applyConstraints(table, original);
  }
}
inline void layoutTable(QTextTable *table, const QList<int> &widths,
                        int padding) {
  auto f = table->format();
  f.setHeaderRowCount(1);
  f.setBorderCollapse(false);
  f.setBorder(1);
  f.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
  f.setBorderBrush(QApplication::palette().mid());
  f.setCellPadding(padding);
  f.setCellSpacing(0);
  const QList<QTextLength> sizes =
      constraintsFromWidths(widths, table->columns());
  f.setWidth(tableWidthForConstraints(sizes));
  f.setColumnWidthConstraints(sizes);
  table->setFormat(f);
  for (int r = 0; r < table->rows(); ++r)
    for (int col = 0; col < table->columns(); ++col) {
      auto cell = table->cellAt(r, col);
      auto fmt = cell.format().toTableCellFormat();
      fmt.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
      fmt.setBorderBrush(QApplication::palette().mid());
      fmt.setBorder(0);
      fmt.setRightBorder(1);
      fmt.setBottomBorder(1);
      cell.setFormat(fmt);
    }
}
inline QList<int> widths(QTextTable *table) {
  QList<int> result;
  for (auto w : table->format().columnWidthConstraints())
    result << (w.type() == QTextLength::FixedLength ? qRound(w.rawValue()) : 0);
  return result;
}
// Widths as they must be written back to storage: the original
// widths when recorded for this column count (fixed columns at
// their pixel value, percentage columns as 0/auto, exactly as
// widths() has always reported them), otherwise the current ones.
inline QList<int> storedWidths(QTextTable *table) {
  const QList<QTextLength> original = originalConstraints(table);
  if (table && original.size() == table->columns()) {
    QList<int> result;
    for (const auto &length : original)
      result << (length.type() == QTextLength::FixedLength
                     ? qRound(length.rawValue())
                     : 0);
    return result;
  }
  return widths(table);
}
// Smallest width a column is shrunk to when a table must fit a
// narrower area; the drag-to-resize boundary uses the same floor.
inline constexpr int kMinimumTableColumnWidth = 30;
// Compress widths proportionally only when their total exceeds the
// available width. Widths that already fit -- including automatic
// (zero) columns and positive totals at or below the available
// width -- are returned untouched, so stored user widths are never
// rewritten unconditionally. Shrinking keeps every column at or
// above the minimum readable width (which wins when the available
// width cannot hold even the minimums) and lands exactly on the
// available width otherwise.
inline QList<int> fitTableWidths(QList<int> widths, int availableWidth) {
  if (availableWidth <= 0 || widths.isEmpty())
    return widths;
  qint64 positiveSum = 0;
  int positiveCount = 0;
  for (int w : widths)
    if (w > 0) {
      positiveSum += w;
      ++positiveCount;
    }
  if (positiveCount == 0 || positiveSum <= availableWidth)
    return widths;
  if (positiveCount < widths.size()) {
    const int average =
        qMax(1, qRound(double(positiveSum) / positiveCount));
    for (int &w : widths)
      if (w <= 0)
        w = average;
  }
  const int count = widths.size();
  const int minimum = kMinimumTableColumnWidth;
  const qint64 minimumTotal = qint64(minimum) * count;
  if (availableWidth < minimumTotal)
    return QList<int>(count, minimum);
  qint64 excessTotal = 0;
  QList<int> excesses;
  for (int w : widths) {
    const int excess = qMax(0, w - minimum);
    excesses << excess;
    excessTotal += excess;
  }
  const qint64 remaining = availableWidth - minimumTotal;
  QList<int> result;
  qint64 allocated = 0;
  for (int i = 0; i < count; ++i) {
    const qint64 extra = excessTotal > 0
                             ? remaining * excesses.at(i) / excessTotal
                             : remaining / count;
    result << minimum + int(extra);
    allocated += minimum + extra;
  }
  for (int i = 0, leftover = int(availableWidth - allocated); leftover > 0;
       ++i) {
    result[i % count] += 1;
    --leftover;
  }
  return result;
}
// Remove image fragments whose name is not a plain assets/ file.
// Returns the ascending positions that were removed.
inline QList<int> stripInvalidImages(QTextDocument *doc) {
  QList<int> invalid;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      const auto frag = it.fragment();
      const auto format = frag.charFormat();
      if (!format.isImageFormat())
        continue;
      if (safeAssetRelativePath(format.toImageFormat().name()).isEmpty())
        invalid << frag.position();
    }
  }
  for (int i = invalid.size() - 1; i >= 0; --i) {
    QTextCursor cursor(doc);
    cursor.setPosition(invalid.at(i));
    cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
    cursor.removeSelectedText();
  }
  return invalid;
}
// The runtime CJK letter spacing (MonoMeta::CjkSpacing plus the
// standard letter-spacing properties it sets) is derived state:
// recomputed after every load and never serialized. Exporters call
// this on their working clone so saved/exported HTML and Markdown
// stay clean; the live document keeps its spacing. Letter spacing
// without our marker is not ours and is left alone.
inline bool hasMonoSpacing(const QTextDocument *doc) {
  if (!doc)
    return false;
  for (auto b = doc->begin(); b.isValid(); b = b.next())
    for (auto it = b.begin(); !it.atEnd(); ++it)
      if (it.fragment().charFormat().hasProperty(MonoMeta::CjkSpacing))
        return true;
  return false;
}
inline void stripMonoSpacing(QTextDocument *doc) {
  if (!doc)
    return;
  struct Range {
    int from, to;
    QTextCharFormat format;
  };
  QList<Range> ranges;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      const auto frag = it.fragment();
      auto cf = frag.charFormat();
      if (!cf.hasProperty(MonoMeta::CjkSpacing))
        continue;
      cf.clearProperty(QTextFormat::FontLetterSpacing);
      cf.clearProperty(QTextFormat::FontLetterSpacingType);
      cf.clearProperty(MonoMeta::CjkSpacing);
      ranges.append({frag.position(), frag.position() + frag.length(), cf});
    }
  }
  if (ranges.isEmpty())
    return;
  QTextCursor cursor(doc);
  cursor.beginEditBlock();
  for (const auto &range : ranges) {
    cursor.setPosition(range.from);
    cursor.setPosition(range.to, QTextCursor::KeepAnchor);
    cursor.setCharFormat(range.format);
  }
  cursor.endEditBlock();
}
// Markdown image destination for an asset name. Plain names keep
// the historical form. Names with spaces or parentheses go into
// an angle-bracket destination (<assets/a b.png>), which Qt's
// Markdown parser reads back verbatim (spaces, parentheses,
// '&' and non-ASCII included); a plain destination would end the
// image at the space. Names containing '<', '>' or control
// characters cannot use angle brackets either, so those (plus
// '%', spaces and parentheses) are percent-encoded instead and
// decodeMarkdownImageName() restores them on read.
inline QString encodeMarkdownImageDestination(const QString &name) {
  const auto needsPercent = [&name] {
    for (const QChar ch : name)
      if (ch == QChar('<') || ch == QChar('>') || ch.unicode() < 0x20 ||
          ch.unicode() == 0x7f)
        return true;
    return false;
  };
  if (needsPercent()) {
    QString encoded;
    for (const QChar ch : name) {
      if (ch == QChar('%') || ch == QChar('<') || ch == QChar('>') ||
          ch == QChar(' ') || ch == QChar('(') || ch == QChar(')') ||
          ch.unicode() < 0x20 || ch.unicode() == 0x7f) {
        encoded += QChar('%');
        encoded += QString::number(int(ch.unicode()), 16)
                       .rightJustified(2, QChar('0'))
                       .toUpper();
      } else
        encoded += ch;
    }
    return encoded;
  }
  if (name.contains(QChar(' ')) || name.contains(QChar('(')) ||
      name.contains(QChar(')')))
    return QChar('<') + name + QChar('>');
  return name;
}
// Restore a percent-encoded image name (see above). Qt leaves
// %XX sequences untouched when parsing, and legacy files may
// contain literal '%' names (a%20b.png is a real file name), so
// decoding applies only to names carrying the fallback markers
// for '<', '>' or control characters.
inline QString decodeMarkdownImageName(const QString &name) {
  static const QRegularExpression marker(
      QStringLiteral("%(?:3c|3e|0[0-9a-f]|1[0-9a-f]|7f)"),
      QRegularExpression::CaseInsensitiveOption);
  if (!marker.match(name).hasMatch())
    return name;
  return QUrl::fromPercentEncoding(name.toUtf8());
}

inline void read(QTextDocument *doc, QString source) {
  // Table layout is an optional comment; the table itself stays ordinary GFM.
  static const QRegularExpression layout(
      R"(\n*<!--guidance-tables:(\[[^\n]*\])-->\s*$)");
  auto match = layout.match(source);
  QJsonArray sizes;
  if (match.hasMatch()) {
    sizes = QJsonDocument::fromJson(match.captured(1).toUtf8()).array();
    source.truncate(match.capturedStart());
  }
  // Qt skips empty fences entirely. Preserve their insertion point.
  static const QRegularExpression emptyFence(
      "(?m)^(```[^\\n`]*)\\n(?:\\n)?```[ \\t]*$");
  source.replace(emptyFence, "\\1\n\u200b\n```");
  doc->setMarkdown(source);
  int n = 0;
  for (auto *table : tables(doc)) {
    QList<int> w;
    int padding = 5;
    if (n < sizes.size()) {
      const auto values = sizes.at(n).toArray();
      if (!values.isEmpty()) {
        padding = qBound(0, values.at(0).toInt(5), 60);
        for (int i = 1; i < values.size(); ++i)
          w << qBound(0, values.at(i).toInt(), 4000);
      }
    }
    ++n;
    layoutTable(table, w, padding);
  }
  static const QRegularExpression dimensions(R"(\|(\d{1,5})(?:x(\d{1,5}))?$)");
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    if (code(b) && b.text() == "\u200b") {
      QTextCursor empty(b);
      empty.deleteChar();
    }
    auto text = b.text();
    for (int i = 0; i < text.size(); ++i) {
      if (text.at(i) != QChar::ObjectReplacementCharacter)
        continue;
      QTextCursor c(b);
      c.setPosition(b.position() + i);
      c.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
      auto f = c.charFormat().toImageFormat();
      if (!f.isValid())
        continue;
      QString alt = f.stringProperty(QTextFormat::ImageAltText);
      auto m = dimensions.match(alt);
      if (!m.hasMatch())
        continue;
      f.setWidth(qBound(1, m.captured(1).toInt(), 8192));
      if (!m.captured(2).isEmpty())
        f.setHeight(qBound(1, m.captured(2).toInt(), 8192));
      f.setProperty(QTextFormat::ImageAltText, alt.left(m.capturedStart()));
      c.setCharFormat(f);
    }
  }
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      const auto frag = it.fragment();
      auto f = frag.charFormat();
      if (!f.isImageFormat())
        continue;
      auto image = f.toImageFormat();
      const QString decoded = decodeMarkdownImageName(image.name());
      if (decoded == image.name())
        continue;
      QTextCursor c(b);
      c.setPosition(frag.position());
      c.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
      image.setName(decoded);
      c.setCharFormat(image);
    }
  }
  stripInvalidImages(doc);
}

inline QString span(const QTextFragment &frag) {
  auto f = frag.charFormat();
  if (special(f))
    return {};
  QStringList css;
  if (f.hasProperty(QTextFormat::FontFamilies)) {
    auto family = f.fontFamilies().toStringList().value(0);
    if (!family.isEmpty())
      css << "font-family:" + family.toHtmlEscaped();
  }
  if (f.fontPointSize() > 0)
    css << "font-size:" + QString::number(f.fontPointSize()) + "pt";
  if (f.fontUnderline())
    css << "text-decoration:underline";
  if (f.hasProperty(QTextFormat::BackgroundBrush))
    css << "background-color:" + f.background().color().name();
  if (f.hasProperty(QTextFormat::ForegroundBrush))
    css << "color:" + f.foreground().color().name();
  if (f.verticalAlignment() == QTextCharFormat::AlignSuperScript)
    css << "vertical-align:super";
  if (f.verticalAlignment() == QTextCharFormat::AlignSubScript)
    css << "vertical-align:sub";
  if (css.isEmpty())
    return {};
  if (f.fontWeight() >= QFont::Bold)
    css << "font-weight:700";
  if (f.fontItalic())
    css << "font-style:italic";
  if (f.fontStrikeOut())
    css << "text-decoration:line-through";
  auto text = frag.text().toHtmlEscaped();
  text.replace('|', "&#124;")
      .replace('*', "&#42;")
      .replace('_', "&#95;")
      .replace('`', "&#96;");
  return "<span style=\"" + css.join(';') + "\">" + text + "</span>";
}

// Let Qt write the Markdown structure. Replace only runs its writer cannot
// express.
inline QString write(QTextDocument *doc) {
  struct Replacement {
    int pos, length;
    QString text;
  };
  QList<Replacement> replacements;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    if (code(b)) {
      if (b.text().isEmpty())
        replacements << Replacement{b.position(), 0, QString()};
      continue;
    }
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      auto frag = it.fragment();
      auto f = frag.charFormat();
      QString value;
      if (f.isImageFormat()) {
        auto img = f.toImageFormat();
        QString alt = img.stringProperty(QTextFormat::ImageAltText);
        alt.replace(']', "&#93;").replace('|', "&#124;");
        if (img.width() > 0) {
          alt += "|" + QString::number(qRound(img.width()));
          if (img.height() > 0)
            alt += "x" + QString::number(qRound(img.height()));
        }
        value = "![" + alt + "](" +
                encodeMarkdownImageDestination(img.name()) + ")";
      } else
        value = span(frag);
      if (!value.isEmpty())
        replacements << Replacement{frag.position(), frag.length(), value};
    }
  }
  QJsonArray sizes;
  for (auto *table : tables(doc)) {
    QJsonArray row{qRound(table->format().cellPadding())};
    for (int w : storedWidths(table))
      row.append(w);
    sizes.append(row);
  }
  QString result;
  if (replacements.isEmpty() && !hasMonoSpacing(doc))
    result = doc->toMarkdown();
  else if (replacements.isEmpty()) {
    // Markdown has no letter-spacing syntax, but serialize the
    // cleaned clone anyway so no derived state can leak through a
    // future Qt writer change.
    std::unique_ptr<QTextDocument> copy(doc->clone());
    stripMonoSpacing(copy.get());
    result = copy->toMarkdown();
  } else {
    std::unique_ptr<QTextDocument> copy(doc->clone());
    stripMonoSpacing(copy.get());
    QTextCursor c(copy.get());
    QString prefix = QChar(0xe000);
    const auto raw = doc->toRawText();
    while (raw.contains(prefix))
      prefix += QChar(0xe001);
    auto token = [&](int i) {
      return prefix + QString::number(i) + QChar(0xe002);
    };
    for (int i = replacements.size() - 1; i >= 0; --i) {
      auto &r = replacements[i];
      c.setPosition(r.pos);
      c.setPosition(r.pos + r.length, QTextCursor::KeepAnchor);
      c.insertText(token(i), QTextCharFormat());
    }
    result = copy->toMarkdown();
    for (int i = 0; i < replacements.size(); ++i)
      result.replace(token(i), replacements[i].text);
  }
  if (!sizes.isEmpty()) {
    // Qt emits a zero-width separator for blank header cells.
    auto lines = result.split('\n');
    bool fenced = false;
    for (int i = 1; i < lines.size(); ++i) {
      if (lines[i - 1].startsWith("```"))
        fenced = !fenced;
      if (fenced || !lines[i - 1].startsWith('|') || !lines[i].startsWith('|'))
        continue;
      static const QRegularExpression separator(R"(^\|[-:|]+\|$)");
      if (!separator.match(lines[i]).hasMatch())
        continue;
      auto cells = lines[i].split('|');
      for (int j = 1; j < cells.size() - 1; ++j)
        if (cells[j].isEmpty())
          cells[j] = "---";
      lines[i] = cells.join('|');
      while (i + 1 < lines.size() && lines[i + 1].startsWith('|'))
        ++i;
    }
    result = lines.join('\n');
    result += "\n<!--guidance-tables:" +
              QJsonDocument(sizes).toJson(QJsonDocument::Compact) + "-->\n";
  }
  return result;
}
} // namespace Markdown
