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

// Update the hidden guidance-tables metadata entry for one table after its
// column count changed. Other tables, padding and unaffected widths stay.
QString updateMetadata(const QString &markdown, int ordinal, int columns);
} // namespace MarkdownTableEdit
