#pragma once
#include "monometrics.h"
#include <cmath>
#include <QBrush>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextTable>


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
QString safeAssetRelativePath(const QString &name);

namespace Markdown {
bool code(const QTextBlock &b);
bool special(const QTextCharFormat &f);
// Paragraph format used for ordinary body paragraphs and when leaving a
// special block style (code) restores the standard paragraph spacing.
inline QTextBlockFormat standardParagraphFormat(const QTextDocument *doc) {
  Q_UNUSED(doc);
  QTextBlockFormat format;
  format.setTopMargin(0);
  format.setLineHeight(155, QTextBlockFormat::ProportionalHeight);
  format.setBottomMargin(10);
  return format;
}
// True when two consecutive code blocks belong to the same visual group:
// both are code, carry the same language and live in the same container
// (same table cell or both outside tables).
inline bool sameCodeBlock(const QTextBlock &a, const QTextBlock &b) {
  if (!code(a) || !code(b))
    return false;
  if (a.blockFormat().stringProperty(QTextFormat::BlockCodeLanguage) !=
      b.blockFormat().stringProperty(QTextFormat::BlockCodeLanguage))
    return false;
  QTextCursor ca(a), cb(b);
  QTextTable *table = ca.currentTable();
  if (table != cb.currentTable())
    return false;
  return !table || table->cellAt(a.position()) == table->cellAt(b.position());
}
// Minimal document indentWidth that keeps every list marker (at its list /
// block indent level, with its actual marker font, numbering and task box)
// inside the left content edge. Never below QTextDocument's 40px default.
qreal listIndentWidth(const QTextDocument *doc);
QList<QTextTable *> tables(QTextDocument *doc);
// Column constraints for a pixel-width list, the rule layoutTable
// has always used: a positive width is a fixed column, a missing
// or zero width shares the table equally as a percentage.
QList<QTextLength> constraintsFromWidths(const QList<int> &widths,
                                                int columns);
// Table width matching a constraint list under the same rule: the
// fixed total when any column is fixed, otherwise 100%.
QTextLength tableWidthForConstraints(
    const QList<QTextLength> &constraints);
QStringList encodeConstraints(const QList<QTextLength> &constraints);
// Empty result for a malformed token list, which callers treat as
// "no original constraints recorded".
QList<QTextLength> decodeConstraints(const QStringList &tokens);
// The decoded original constraints, or empty when none (or only
// malformed ones) are recorded on the table.
QList<QTextLength> originalConstraints(QTextTable *table);
void setOriginalConstraints(QTextTable *table,
                                   const QList<QTextLength> &constraints);
// Apply column constraints (and the matching table width) only:
// cell formats, borders and padding are left alone, unlike
// layoutTable. This is the display-only fitting primitive.
void applyConstraints(QTextTable *table,
                               const QList<QTextLength> &constraints);
// Restore every table's original widths on the given document
// (a clone, before serializing or exporting it).
void restoreTableWidths(QTextDocument *doc);
// The one shared bound for an image size that may be stored,
// restored or fitted: finite, each dimension within the decode
// bound, and the pixel product within the decode pixel ceiling.
// Rich metadata reading, size restoration and display fitting
// all use storedImageSizeWithinBounds() so a size accepted in
// one place is never rejected in another (16384x16384 metadata
// would otherwise pass a dimension-only check and then be
// refused by the fitter).
inline constexpr double kMaxStoredImageDimension = 16384.0;
inline constexpr double kMaxStoredImagePixels = 50'000'000.0;
inline bool storedImageSizeWithinBounds(double width, double height) {
  return std::isfinite(width) && std::isfinite(height) && width >= 1 &&
         height >= 1 && width <= kMaxStoredImageDimension &&
         height <= kMaxStoredImageDimension &&
         width * height <= kMaxStoredImagePixels;
}
// Restore every image's original size on the given document
// (a clone, before serializing or exporting it): images carrying
// the derived WantedWidth/WantedHeight display-fit properties go
// back to those dimensions and the properties are cleared, the
// same rule restoreTableWidths applies to tables. Images whose
// wanted pair is missing or malformed keep their current size;
// the properties are cleared either way so derived display state
// never reaches a saved or exported document.
void restoreImageSizes(QTextDocument *doc);
// Lay out one table (header row, solid borders, cell padding,
// column constraints). The border brush is supplied by the UI
// caller from its palette; core reads no application palette,
// so the default is a plain gray for headless/test use.
void layoutTable(QTextTable *table, const QList<int> &widths,
                        int padding,
                        const QBrush &borderBrush = QBrush(Qt::gray));
QList<int> widths(QTextTable *table);
// Widths as they must be written back to storage: the original
// widths when recorded for this column count (fixed columns at
// their pixel value, percentage columns as 0/auto, exactly as
// widths() has always reported them), otherwise the current ones.
QList<int> storedWidths(QTextTable *table);
// Smallest width a column is shrunk to when a table must fit a
// narrower area; the drag-to-resize boundary uses the same floor.
inline constexpr int kMinimumTableColumnWidth = 30;
// Largest fixed column width any entry point accepts. This is
// the table dialog's spinbox maximum and the clamp the
// guidance-tables metadata already applied on read; widths
// arriving via HTML/QTextLength raw values beyond it are clamped
// here so width sums downstream can never overflow an int.
inline constexpr int kMaxTableColumnWidth = 4000;
// Compress widths proportionally only when their total exceeds the
// available width. Widths that already fit -- including automatic
// (zero) columns and positive totals at or below the available
// width -- are returned untouched, so stored user widths are never
// rewritten unconditionally. Shrinking keeps every column at or
// above the minimum readable width (which wins when the available
// width cannot hold even the minimums) and lands exactly on the
// available width otherwise.
QList<int> fitTableWidths(QList<int> widths, int availableWidth);
// Remove image fragments whose name is not a plain assets/ file.
// Returns the ascending positions that were removed.
QList<int> stripInvalidImages(QTextDocument *doc);
// The runtime CJK letter spacing (MonoMeta::CjkSpacing plus the
// standard letter-spacing properties it sets) is derived state:
// recomputed after every load and never serialized. Exporters call
// this on their working clone so saved/exported HTML and Markdown
// stay clean; the live document keeps its spacing. Letter spacing
// without our marker is not ours and is left alone.
bool hasMonoSpacing(const QTextDocument *doc);
void stripMonoSpacing(QTextDocument *doc);
// The AutoFamily marker means the fragment's FontFamilies were
// derived at load time from the configured font queue / English
// override (see Editor::applyDefaultScriptFonts): recomputed on
// every load and never serialized, exactly like the runtime mono
// spacing above. Exporters and serializers call these on their
// working clone so saved/exported Markdown, HTML and clipboard
// flavors stay clean, while fragments carrying a user's explicit
// family (no AutoFamily marker) are left alone.
bool hasDerivedFontFamilies(const QTextDocument *doc);
void stripDerivedFontFamilies(QTextDocument *doc);
// Markdown image destination for an asset name. Plain names keep
// the historical form. Names with spaces or parentheses go into
// an angle-bracket destination (<assets/a b.png>), which Qt's
// Markdown parser reads back verbatim (spaces, parentheses,
// '&' and non-ASCII included); a plain destination would end the
// image at the space. Names containing '<', '>' or control
// characters cannot use angle brackets either, so those (plus
// '%', spaces and parentheses) are percent-encoded instead and
// decodeMarkdownImageName() restores them on read.
QString encodeMarkdownImageDestination(const QString &name);
// Restore a percent-encoded image name (see above). Qt leaves
// %XX sequences untouched when parsing, and legacy files may
// contain literal '%' names (a%20b.png is a real file name), so
// decoding applies only to names carrying the fallback markers
// for '<', '>' or control characters.
QString decodeMarkdownImageName(const QString &name);

// Parse Markdown into doc. Tables are laid out with
// borderBrush (the UI passes its palette midtone so a table
// loaded in the editor matches one later edited or dragged;
// headless/test callers get the plain gray default).
void read(QTextDocument *doc, QString source,
          const QBrush &borderBrush = QBrush(Qt::gray));

QString span(const QTextFragment &frag);

// Let Qt write the Markdown structure. Replace only runs its writer cannot
// express.
QString write(QTextDocument *doc);
} // namespace Markdown
