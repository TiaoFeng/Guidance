#pragma once
#include <QBrush>
#include <QColor>
#include <QFont>
#include <QHash>
#include <QList>
#include <QPair>
#include <QSet>
#include <QString>
#include <QVector>

class QTextDocument;

struct ExternalPreviewStats {
  int formulaCount = 0;
  int renderedFormulaCount = 0;
  int removedImageCount = 0;
  bool formulaLimitReached = false;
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
                                  ExternalPreviewStats *stats = nullptr);

// Same preview without waiting for formula rendering: every formula is shown
// as its literal $...$ / $$...$$ source and the unique (TeX, display) requests
// that still need rendering are written to pendingRequests in first-seen
// order. Call buildExternalMarkdownPreviewWithResults() once they are ready.
void buildExternalMarkdownPreviewDeferred(
    QTextDocument *doc, const QString &markdown, const QString &imageRoot,
    const QFont &baseFont, const QColor &textColor, const QBrush &borderBrush,
    ExternalPreviewStats *stats,
    QList<QPair<QString, bool>> *pendingRequests);

// Rebuild the preview using results aligned with the pendingRequests order
// returned by buildExternalMarkdownPreviewDeferred(). Missing or empty
// results fall back to the literal formula source.
void buildExternalMarkdownPreviewWithResults(
    QTextDocument *doc, const QString &markdown, const QString &imageRoot,
    const QFont &baseFont, const QColor &textColor, const QBrush &borderBrush,
    ExternalPreviewStats *stats,
    const QList<QPair<QString, bool>> &requests,
    const QVector<QString> &results);

// Build a print/export document for a mounted Markdown source. Formula results
// are rendered synchronously (reusing the normal renderer cache), relative
// images and formulas stay embedded as validated QImage resources, and only
// display-derived state (fitted tables/images, zoom, CJK spacing) is stripped.
// Unlike the internal asset-only export path this intentionally keeps the
// preview's font and its already-validated external/formula images.
bool buildExternalMarkdownOutputDocument(
    QTextDocument *doc, const QString &markdown, const QString &imageRoot,
    const QFont &baseFont, const QColor &textColor, const QBrush &borderBrush,
    ExternalPreviewStats *stats = nullptr);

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
// indices to SVG results. Unmarked/non-matching fragments are left untouched,
// and failed requests keep their literal source. Returns true when at least
// one formula image was inserted and a table was touched.
bool applyExternalPreviewFormulaResults(
    QTextDocument *doc, const QFont &baseFont, const QColor &textColor,
    double zoomFactor,
    const QList<QPair<QString, bool>> &requests,
    const QHash<int, QString> &renderedSvgs,
    ExternalPreviewFormulaState *state, ExternalPreviewStats *stats = nullptr,
    bool *touchedTable = nullptr);
