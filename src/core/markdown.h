#pragma once
#include <QBrush>
#include <QColor>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include <cmath>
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
// Derived heading size follows the document default font size; explicit
// user sizes clear this marker.
constexpr int HeadingSize = QTextFormat::UserProperty + 53;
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

// Runtime markers on block formats produced by the editor's derived
// passes. They are never serialized: a saved document carries only the
// user's own block formats, and the passes re-derive the rest on load.
namespace BlockMeta {
// The block's line height was normalized by the image-paragraph pass
// (100% proportional while the block holds an image). When the image
// goes away only a block carrying this marker returns to the standard
// body/heading line height; a user's own line height is never touched.
constexpr int ImageLineHeight = QTextFormat::UserProperty + 91;
}

// Runtime-only marker for a derived CJK letter-spacing format. The
// letter spacing itself lives in the standard FontLetterSpacing
// property; this flag distinguishes our derived value from any other
// spacing, so exporters can strip exactly the runtime part and the
// editor can recognise already-adjusted runs. Values are never
// written to Markdown/rich metadata (see RichDocument::write) and
// are recomputed after every load.
namespace MonoMeta {
constexpr int CjkSpacing = QTextFormat::UserProperty + 80;
} // namespace MonoMeta

// Runtime-only markers for images inserted by the read-only external Markdown
// preview. Inline formula images must not make hasImage() / image-paragraph
// normalization treat the surrounding paragraph as an image paragraph.
// Table formulas keep their unzoomed rendered size as the immutable base for
// display-only fitting; FormulaTable marks the containing table for the
// content-aware preview layout. None of these properties are serialized.
namespace PreviewMeta {
constexpr int FormulaImage = QTextFormat::UserProperty + 105;
constexpr int FormulaBaseWidth = QTextFormat::UserProperty + 106;
constexpr int FormulaBaseHeight = QTextFormat::UserProperty + 107;
constexpr int FormulaTable = QTextFormat::UserProperty + 108;
// Runtime marker for a literal formula source run waiting for an incremental
// render result. FormulaSpan/FormulaRequest identify the occurrence/request;
// FormulaStandalone records whether a display formula occupies its own block.
constexpr int FormulaSpan = QTextFormat::UserProperty + 109;
constexpr int FormulaRequest = QTextFormat::UserProperty + 110;
constexpr int FormulaStandalone = QTextFormat::UserProperty + 111;
// Runtime-only source anchors carried by formula literal/source-image formats
// for source/preview navigation. Never serialized.
constexpr int SourceStart = QTextFormat::UserProperty + 112;
constexpr int SourceEnd = QTextFormat::UserProperty + 113;
// Runtime-only TeX source and display flag kept on rendered formula images so
// zoom or screen-DPR changes can re-rasterize the cached vector result at the
// new physical resolution without reparsing the Markdown. Never serialized.
constexpr int FormulaSource = QTextFormat::UserProperty + 114;
constexpr int FormulaDisplay = QTextFormat::UserProperty + 115;
// Set on a table containing Deferred-mode formula placeholders. The table is
// a layout group: its column widths must not be fitted from a mix of rendered
// images and literal source, so fitTablesToWidth skips it until all of the
// group's formulas have settled and the editor clears this marker.
constexpr int FormulaTablePending = QTextFormat::UserProperty + 116;
// True for a valid table-formula image format whose recorded base dimensions
// satisfy the same stored-image bounds as every other image path.
bool hasFormulaBase(const QTextCharFormat &format);
} // namespace PreviewMeta

// Only plain files directly under assets/ are trusted image references.
// Anything absolute, parent-traversing or nested is rejected at the
// document boundary so a crafted file cannot point the editor at
// arbitrary local paths.
QString safeAssetRelativePath(const QString &name);

namespace Markdown {
bool code(const QTextBlock &b);
bool special(const QTextCharFormat &f);
// True when the block contains at least one image fragment.
bool hasImage(const QTextBlock &block);
// Line-height normalization for paragraphs holding images: such a
// paragraph gets a 100% proportional line height (the 155% body leading
// would inflate the image line box). A block that was normalized before
// and no longer contains an image returns to the standard body (155%)
// or heading (130%) height. Alignment, indents and margins are
// preserved; code blocks are left alone.
QTextBlockFormat normalizedImageParagraphFormat(const QTextBlock &block);
// Shared code-block appearance (shading, margins, 100% line height and
// non-breaking lines) for a caller-selected background color. The editor
// chooses a palette-aware background; print/export passes a light paper color.
QTextBlockFormat codeBlockAppearance(QTextBlockFormat format,
                                     const QColor &background);
// Shared paragraph line-height percentages and body spacing. These are
// stored document formatting (not derived state), so every producer and
// cleanup pass must agree on them.
inline constexpr int kBodyLineHeightPercent = 155;
inline constexpr int kHeadingLineHeightPercent = 130;
inline constexpr int kImageLineHeightPercent = 100;
inline constexpr int kBodyBottomMargin = 10;
// Shared derived layout passes applied after loading Markdown (and mirrored
// for print/export documents): paragraph line heights/margins, heading sizes,
// code-block appearance/group spacing, and image-paragraph normalization.
// bodyLineHeightPercent only overrides ordinary body/list paragraphs; headings,
// code blocks and image/formula paragraphs keep their own line heights.
void normalizeParagraphFormatting(QTextDocument *doc,
                                  const QColor &codeBackground,
                                  int bodyLineHeightPercent =
                                      kBodyLineHeightPercent);
double headingPointSize(const QTextDocument *doc, int level,
                        double fallbackBaseSize);
void normalizeHeadingSizes(QTextDocument *doc, double fallbackBaseSize);
QList<QPair<int, QTextBlockFormat>> normalizedCodeBlockChanges(
    const QTextDocument *doc, const QColor &codeBackground);
void normalizeCodeBlockFormatting(QTextDocument *doc,
                                  const QColor &codeBackground);
void normalizeImageParagraphFormatting(QTextDocument *doc);
// List marker block-char-format changes derived from the primary/English
// script-font configuration. Shared by the editor and output documents.
QList<QPair<int, QTextCharFormat>> listMarkerFontChanges(
    const QTextDocument *doc, const QStringList &globalPrimary,
    const QString &globalEnglish,
    const QTextBlock &onlyBlock = QTextBlock());
// Paragraph format used for ordinary body paragraphs and when leaving a
// special block style (code) restores the standard paragraph spacing.
inline QTextBlockFormat standardParagraphFormat() {
  QTextBlockFormat format;
  format.setTopMargin(0);
  format.setLineHeight(kBodyLineHeightPercent,
                       QTextBlockFormat::ProportionalHeight);
  format.setBottomMargin(kBodyBottomMargin);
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
// Restore every image's logical size on the given document (a clone,
// before serializing or exporting it): images carrying a valid
// ImageMeta::WantedWidth/WantedHeight pair go back to those stored
// dimensions (or, when zoomed, to the logical ZoomMeta base or the
// unspecified natural size), and all derived image properties are
// cleared. Images without stored derived state keep their current
// size. The properties are cleared either way so derived display
// state never reaches a saved or exported document.
void restoreImageSizes(QTextDocument *doc);
// Restore every zoom-derived size on a clone: the default font is
// divided back to its logical size, fragment and block character
// formats carrying a ZoomMeta::PointSize return to that logical size
// and clear the marker, images return to their logical/stored size
// (Wanted pair first, then ZoomMeta base, then natural), and the
// document zoom factor is cleared to 1.0. A document that was never
// zoomed is left untouched.
void stripZoomState(QTextDocument *doc);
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
// Clamp a raw column-width value to the accepted fixed-width range.
int boundedTableColumnWidth(double raw);
// Compress widths proportionally only when their total exceeds the
// available width. Widths that already fit -- including automatic
// (zero) columns and positive totals at or below the available
// width -- are returned untouched, so stored user widths are never
// rewritten unconditionally. Shrinking keeps every column at or
// above minimumColumnWidth (which wins when the available width
// cannot hold even the minimums) and lands exactly on the available
// width otherwise. minimumColumnWidth is clamped to
// [1, kMaxTableColumnWidth].
QList<int> fitTableWidths(QList<int> widths, int availableWidth,
                          int minimumColumnWidth = kMinimumTableColumnWidth);
// Width Qt adds around the column constraints when laying out a QTextTable:
// frame margins, padding, cell borders and spacing. Callers that fit columns
// into a page/editor width must subtract this overhead from the column budget.
double tableFrameOverhead(const QTextTableFormat &format, int columns);
// Display-only layout for a preview table containing rendered formula images
// (marked with PreviewMeta::FormulaTable). Column widths are derived from the
// cell contents: formulas are unbreakable, ordinary text may wrap, and if the
// table still cannot fit availableWidth all formulas in the table are scaled
// down uniformly around their PreviewMeta::FormulaBaseWidth/Height. Every call
// recomputes from those immutable bases, so repeated resizes and zoom changes
// are idempotent. The first call snapshots the source constraints as the
// table's original widths, so copy/serialization clones restore source widths
// rather than the fitted display widths; source Markdown is never touched.
void fitPreviewFormulaTable(QTextTable *table, int availableWidth,
                            double zoomFactor = 1.0);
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
// %XX sequences untouched when parsing; every %XX sequence is decoded here
// (a literal '%' is written as %25 by encodeMarkdownImageDestination()).
// Legacy hand-written files with literal '%' names are decoded as well, so
// such names must be written with %25 to stay literal.
QString decodeMarkdownImageName(const QString &name);

// Parse Markdown into doc. Tables are laid out with
// borderBrush (the UI passes its palette midtone so a table
// loaded in the editor matches one later edited or dragged;
// headless/test callers get the plain gray default).
void read(QTextDocument *doc, QString source,
          const QBrush &borderBrush = QBrush(Qt::gray));

// Shared bound on preview image references (external preview and readPreview).
inline constexpr int kMaxPreviewImages = 256;

// Read-only preview variant for an external Markdown document: image
// references stay relative to the document and are kept only when they
// resolve inside imageRoot's canonical subtree (bounded count). The default
// assets-only behavior of read() is unchanged.
void readPreview(QTextDocument *doc, QString source, const QString &imageRoot,
                 const QBrush &borderBrush = QBrush(Qt::gray),
                 int *removedImages = nullptr);

QString span(const QTextFragment &frag);

// Let Qt write the Markdown structure. Replace only runs its writer cannot
// express.
QString write(QTextDocument *doc);
} // namespace Markdown

// Derived display sizing for the document zoom factor. The live
// document stores display sizes (the default font is scaled and each
// explicit fragment/block size or image size is scaled), while the
// logical sizes needed for saving, exporting and re-applying a new
// zoom factor are kept in these format properties:
//   * PointSize    - logical point size of an explicitly sized
//                    fragment or block character format;
//   * ImageWidth/Height - logical (unfitted) image dimensions;
//   * NaturalImage - the image had neither width nor height stored
//                    (its natural intrinsic size is displayed zoomed).
// ImageMeta::WantedWidth/Height keep the logical original size while
// display-only fitting is active, exactly like before zoom existed.
// The document property "guidanceZoomFactor" stores the multiplier
// from logical to display sizes (1.0 when unzoomed).
namespace ZoomMeta {
// Keep clear of InlineMeta/ImageMeta/FontMeta (+50..72), MonoMeta::CjkSpacing
// (+80), TableMeta (+90) and BlockMeta (+91).
constexpr int PointSize = QTextFormat::UserProperty + 100;
constexpr int ImageWidth = QTextFormat::UserProperty + 101;
constexpr int ImageHeight = QTextFormat::UserProperty + 102;
constexpr int NaturalImage = QTextFormat::UserProperty + 103;
// Mirrors the document zoom factor on the first block's character
// format because QTextDocument::clone() copies formats but not dynamic
// properties; cleanup clears it and the document property is
// authoritative.
constexpr int DocumentFactor = QTextFormat::UserProperty + 104;

double factor(const QTextDocument *doc);
void setDocumentZoomFactor(QTextDocument *doc, double value);
bool validWantedSize(const QTextCharFormat &f, double &width, double &height);
// Logical/base point size of an explicitly sized fragment or block
// character format (0 when the format inherits the document default).
double basePointSize(const QTextCharFormat &f);
// Set the display point size from a logical point size. logicalPoints
// <= 0 clears both the display size and any stored logical size.
void setDisplayPointSize(QTextCharFormat &f, double logicalPoints, double factor);
// Logical/base image dimensions: a valid fitted Wanted pair wins
// (existing restoreImageSizes rule), then the recorded zoom base,
// then the format's current width/height.
double baseImageWidth(const QTextCharFormat &f);
double baseImageHeight(const QTextCharFormat &f);
// Set the display image dimensions from logical dimensions. The
// format's ImageMeta::WantedWidth/Height pair (fit state) is left to
// the caller/fitting pass; NaturalImage is also preserved when set.
void setDisplayImageSize(QTextCharFormat &f, double logicalW, double logicalH,
                         double factor);
bool isNaturalImage(const QTextCharFormat &f);
// True when the document carries a non-unit zoom factor or any zoom
// format metadata (including a stray marker on an otherwise unzoomed
// document).
bool hasZoomState(const QTextDocument *doc);
void stripZoomState(QTextDocument *doc);
} // namespace ZoomMeta
