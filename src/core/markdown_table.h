#pragma once
#include <QList>
#include <QString>
#include <QStringList>

// Parsed top-level GFM pipe table in source Markdown. start/end cover the
// complete table (from the header line start through the last body row end,
// excluding its trailing newline). rows[0] is the header; rows[1..] are body
// rows. alignments use 0=default, 1=left, 2=center, 3=right.
struct MarkdownTable {
  int start = 0;
  int end = 0;
  int ordinal = -1;
  // False for tables nested in blockquotes or list items: they still occupy a
  // slot in guidance-tables metadata but are not rewritten by the source
  // editor.
  bool topLevel = true;
  // True when a body row has more cells than the header. rows are truncated to
  // the header column count for preview, so the grid editor must refuse such
  // tables rather than silently dropping the extra cell text.
  bool hasExtraCells = false;
  QList<QStringList> rows;
  QList<int> alignments;
};

namespace MarkdownTableEdit {
// Parse top-level pipe tables outside fenced/indented code and blockquotes.
// Nested/complex tables are intentionally left as raw text rather than
// risking corruption on rewrite.
QList<MarkdownTable> parseTables(const QString &markdown);
bool findTableAt(const QString &markdown, int selectionStart, int selectionEnd,
                 MarkdownTable *table);

// Serialize a table with normalized cell spacing and escaped cell pipes.
QString writeTable(const MarkdownTable &table);

// A serialized cell's content range within writeTable() output. start/end
// address the escaped, trimmed single-line cell text (not the surrounding
// pipes or separators).
struct TableCellRange {
  int start = 0;
  int end = 0;
};
QList<QList<TableCellRange>> writeTableCellRanges(const MarkdownTable &table);
// Map an offset in escapeCell()'s serialized cell text back to the original
// grid cell text (undoing trim/newline replacement/escaped pipe insertion).
// Returns -1 when writtenOffset is outside the serialized cell.
int writtenCellOffsetToOriginal(const QString &cell, int writtenOffset);

// Update the hidden guidance-tables metadata entry for one table after its
// column count changed. columnOrigins, when provided, maps each resulting
// column back to its original index so deleting a middle column preserves
// the surviving columns' widths (new columns copy the preceding width).
QString updateMetadata(const QString &markdown, int ordinal, int columns,
                       const QList<int> &columnOrigins = QList<int>());
// Insert a default metadata row for a newly inserted table so existing
// tables keep their recorded widths at their shifted ordinals.
QString insertMetadataEntry(const QString &markdown, int ordinal);
// Start offset (including leading newlines) of the trailing guidance-tables
// metadata comment, or -1 when absent. Source-mode insertions use this to
// keep the comment last so readImpl/insertMetadataEntry can still match it.
int trailingMetadataStart(const QString &markdown);
} // namespace MarkdownTableEdit
