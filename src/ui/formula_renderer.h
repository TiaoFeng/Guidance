#pragma once
#include <QString>

// Read-only TeX-to-SVG rendering for external Markdown preview. Uses the
// bundled MathJax TeX->SVG component executed in a QJSEngine worker thread;
// no network access and no formula editing/serialization are involved.
namespace FormulaRenderer {
QString renderSvg(const QString &texSource, bool display);
void shutdown();
} // namespace FormulaRenderer
