#pragma once
#include <QBrush>
#include <QColor>
#include <QFont>
#include <QString>

class QTextDocument;

struct ExternalPreviewStats {
  int formulaCount = 0;
  int renderedFormulaCount = 0;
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
