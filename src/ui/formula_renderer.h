#pragma once
#include <QList>
#include <QPair>
#include <QString>
#include <QVector>

// Read-only TeX-to-SVG rendering for external Markdown preview. Uses the
// bundled MathJax TeX->SVG component executed in QJSEngine worker threads;
// no network access and no formula editing/serialization are involved.
namespace FormulaRenderer {
QString renderSvg(const QString &texSource, bool display);
// Render a deduplicated batch of (TeX, display) requests in parallel across
// worker threads. The returned vector matches the request order; invalid or
// failed requests yield an empty string.
QVector<QString> renderBatch(
    const QList<QPair<QString, bool>> &requests);
void shutdown();
} // namespace FormulaRenderer
