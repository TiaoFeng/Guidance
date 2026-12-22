#pragma once
#include <QBrush>
#include <QColor>
#include <QFont>
#include <QList>
#include <QPair>
#include <QString>
#include <QVector>

class QTextDocument;

struct ExternalPreviewStats {
  int formulaCount = 0;
  int renderedFormulaCount = 0;
  int removedImageCount = 0;
  bool formulaLimitReached = false;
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
