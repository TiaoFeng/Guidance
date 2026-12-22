#pragma once
#include <QList>
#include <QString>
#include <QtGlobal>

// One recognized $...$ or $$...$$ math span in a Markdown source string.
// start/end cover the complete delimiters; sourceStart/sourceEnd cover the
// trimmed TeX body. placeholder is the private-use token substituted in the
// preview Markdown.
struct MathSpan {
  QString placeholder;
  QString source;
  bool display = false;
  int start = 0;
  int end = 0;
  int sourceStart = 0;
  int sourceEnd = 0;
};

namespace MarkdownMath {
inline constexpr int kMaxFormulas = 5000;
inline constexpr qsizetype kMaxTotalSourceChars = 512 * 1024;
inline constexpr int kMaxSourceLength = 8192;

QString placeholderToken(int index);

// Replace math spans outside fenced/indented code, inline code, HTML tags,
// link destinations and link reference definitions with private-use
// placeholders. Shared by preview rendering and source-mode formula editing
// so both recognize exactly the same spans.
void extractMathSpans(const QString &markdown, QString *output,
                      QList<MathSpan> *spans, bool *limitReached);

// Convenience wrapper for source-mode lookup: scans text and returns the
// first span containing [position, position] (or strictly overlapping a
// non-empty selection).
bool spanAt(const QString &markdown, int selectionStart, int selectionEnd,
            MathSpan *span, bool *limitReached = nullptr);

} // namespace MarkdownMath
