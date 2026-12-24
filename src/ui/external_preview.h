#pragma once
#include "markdown.h"
#include <QBrush>
#include <QColor>
#include <QFont>
#include <QHash>
#include <QList>
#include <QPair>
#include <QPoint>
#include <QSet>
#include <QString>
#include <QVector>

class QTextDocument;
class QTextEdit;

struct ExternalPreviewStats {
  int formulaCount = 0;
  int renderedFormulaCount = 0;
  int removedImageCount = 0;
  bool formulaLimitReached = false;
};

// Export-only overrides for mounted Markdown PDF output. Empty/zero fields
// mean "follow the live preview/source preferences".
struct ExternalMarkdownExportStyle {
  bool overrideFonts = false;
  QStringList bodyFamilies;
  QString englishFamily;
  QStringList codeFamilies;
  bool overrideBaseSize = false;
  double baseSizePx = 0.0;
  bool overrideLineHeight = false;
  double lineHeight = 0.0;
};

// Per-preview state shared by incremental formula result chunks. The preview
// raster budget and generated formula resource names must span all chunks of
// one document rather than resetting for every batch.
struct ExternalPreviewFormulaState {
  qsizetype rasterBytes = 0;
  QSet<QString> billedImages;
  QString namePrefix;
  int nextSerial = 0;
};

// Build a read-only rich preview of an external Markdown document into doc.
// The source string is never modified: TeX math ($...$ / $$...$$) is rendered
// through the bundled MathJax QJSEngine bridge, and relative image references
// are resolved only inside imageRoot's canonical subtree with bounded decode.
// Formula or image failures degrade to the literal source text / omission
// without touching the user's file.
void buildExternalMarkdownPreview(QTextDocument *doc, const QString &markdown,
                                  const QString &imageRoot,
                                  const QFont &baseFont, const QColor &textColor,
                                  const QBrush &borderBrush = QBrush(Qt::gray),
                                  ExternalPreviewStats *stats = nullptr,
                                  double pixelRatio = 1.0);

// Same preview without waiting for formula rendering: every formula is shown
// as its literal $...$ / $$...$$ source (with line breaks flattened so one
// formula stays a single fragment) and the unique (TeX, display) requests
// that still need rendering are written to pendingRequests in first-seen
// order. Apply rendered results incrementally with
// applyExternalPreviewFormulaResults().
void buildExternalMarkdownPreviewDeferred(
    QTextDocument *doc, const QString &markdown, const QString &imageRoot,
    const QFont &baseFont, const QColor &textColor, const QBrush &borderBrush,
    ExternalPreviewStats *stats,
    QList<QPair<QString, bool>> *pendingRequests);

// Build a print/export document for a mounted Markdown source. Formula results
// are rendered synchronously (reusing the normal renderer cache), relative
// images and formulas stay embedded as validated QImage resources, and the
// preview layout normalization is applied with print-safe colors. Unlike the
// internal asset-only export path this rebuilds from the external source while
// keeping the preview font.
bool buildExternalMarkdownOutputDocument(
    QTextDocument *doc, const QString &markdown, const QString &imageRoot,
    const QFont &baseFont, const QColor &textColor, const QBrush &borderBrush,
    ExternalPreviewStats *stats = nullptr,
    int bodyLineHeightPercent = Markdown::kBodyLineHeightPercent,
    double pixelRatio = 2.0);

// Apply the configured code/monospace font queue to every fenced/indented
// code block and inline code span in a preview or export document. Code blocks
// and inline code are identified by Markdown::code() and FontFixedPitch; all
// other text keeps the preview's standard font. An empty queue falls back to
// the system fixed font.
void applyExternalPreviewCodeFont(QTextDocument *doc,
                                  const QStringList &codeFamilies);

// Replace the marked literal formula source runs of a deferred preview with
// rendered images for the given request results. `requests` is the full unique
// request list used to build the deferred preview; `renderedSvgs` maps request
// indices to SVG results. Marked fragments that belong to the same logical
// formula are merged before replacement; unmarked/non-matching fragments are
// left untouched, and failed requests keep their literal source. Returns true
// when at least one formula image was inserted and a table was touched.
bool applyExternalPreviewFormulaResults(
    QTextDocument *doc, const QFont &baseFont, const QColor &textColor,
    double zoomFactor, double pixelRatio,
    const QList<QPair<QString, bool>> &requests,
    const QHash<int, QString> &renderedSvgs,
    ExternalPreviewFormulaState *state, ExternalPreviewStats *stats = nullptr,
    bool *touchedTable = nullptr);

// Re-rasterize the formula images already present in a preview document for
// the current physical pixel ratio and the logical sizes recorded on their
// formats (which include preview zoom and any table fitting). Vector SVGs are
// re-fetched from the formula renderer cache; callers normally invoke this
// after zoom or devicePixelRatio changes. Returns true when an image resource
// was updated. Runtime-only; does not change Markdown/source content.
bool refreshExternalPreviewFormulaImages(
    QTextDocument *doc, const QColor &textColor, double pixelRatio,
    ExternalPreviewFormulaState *state = nullptr,
    ExternalPreviewStats *stats = nullptr, bool *touchedTable = nullptr,
    const QStringList &fontFamilies = {});

// Resolve the formula source range (or literal fallback range) at a viewport
// position. Uses the fragment's horizontal extent so clicks on adjacent
// formulas ($a$$b$) attribute the boundary to the formula actually under the
// pointer instead of always preferring the right-hand neighbour.
bool previewFormulaRangeAtPosition(QTextEdit *view, const QPoint &viewportPos,
                                   int *sourceStart, int *sourceEnd);
