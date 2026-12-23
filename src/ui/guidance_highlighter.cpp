#include "guidance_highlighter.h"
#include "markdown.h"
#include "monometrics.h"
#include <QFont>
#include <QFontDatabase>
#include <QHash>
#include <QString>
#include <QTextCharFormat>
#include <QTextDocument>

GuidanceMarkdownHighlighter::GuidanceMarkdownHighlighter(
    QTextDocument *parent)
    : MarkdownHighlighter(parent) {
  // The base constructor ran initTextFormats() with the default
  // size (12); apply the Guidance code sizes on top of it.
  applyGuidanceCodeFormats(12, {});
}

void GuidanceMarkdownHighlighter::refreshTextFormats(
    double defaultFontSize, const QStringList &codeFamilies) {
  MarkdownHighlighter::refreshTextFormats(qMax(1, qRound(defaultFontSize)));
  applyGuidanceCodeFormats(defaultFontSize, codeFamilies);
}

// Code formats use the synced default size, not the system font's
// own point size, so source view matches the rich view's code size
// at every zoom level. (Moved out of the vendored initTextFormats;
// see PATCHES.md.)
void GuidanceMarkdownHighlighter::applyGuidanceCodeFormats(
    double defaultFontSize, const QStringList &codeFamilies) {
  QStringList families = codeFamilies;
  if (families.isEmpty()) {
    const QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    families = fixed.families();
    if (families.isEmpty() && !fixed.family().isEmpty())
      families << fixed.family();
  }
  const HighlighterState states[] = {
      CodeBlock,      InlineCodeBlock, CodeKeyWord, CodeString,
      CodeComment,    CodeType,        CodeOther,   CodeNumLiteral,
      CodeBuiltIn};
  for (const HighlighterState state : states) {
    _formats[state].setFontPointSize(defaultFontSize);
    _formats[state].setFontFixedPitch(true);
    _formats[state].setFontStyleHint(QFont::Monospace);
    if (!families.isEmpty())
      _formats[state].setFontFamilies(families);
    else
      _formats[state].clearProperty(QTextFormat::FontFamilies);
  }
  // The vendored table format defaults to FixedFont. Tables are ordinary
  // Markdown text in the source view and must inherit the standard source
  // font instead of the code font.
  _formats[Table].clearProperty(QTextFormat::FontFamilies);
  _formats[Table].clearProperty(QTextFormat::FontFamily);
  _formats[Table].clearProperty(QTextFormat::FontFixedPitch);
  _formats[Table].clearProperty(QTextFormat::FontStyleHint);
  _formats[Table].clearProperty(QTextFormat::FontStyleStrategy);
  _formats[Table].clearProperty(QTextFormat::FontPointSize);
}

// Runtime CJK monospace spacing for source-mode code ranges: wide
// clusters (CJK/fullwidth/emoji presentation) inside this block's
// code ranges (fenced/indented code blocks and inline code spans)
// receive the absolute letter spacing MonoMetrics computes for the
// block's effective code font, putting each wide glyph on exactly
// two monospace cells. Runs inside highlightBlock (via the
// MarkdownHighlighter::applyMonoSpacing hook), so only the block
// being (re)highlighted is ever measured. This code was moved here
// from the vendored markdownhighlighter.cpp; see PATCHES.md.
void GuidanceMarkdownHighlighter::applyMonoSpacing(const QString &text) {
    if (text.isEmpty() || isCodeBlockEnd(currentBlockState()) ||
        text.startsWith(QLatin1String("```")) ||
        text.startsWith(QLatin1String("~~~")))
        return;
    const bool blockCode = isCodeBlock(currentBlockState()) ||
                           currentBlockState() == CodeBlockIndented;
    if (!blockCode && !text.contains(QLatin1Char('`')))
        return;
    bool anyNonAscii = false;
    for (const QChar ch : text) {
        if (ch.unicode() > 0x7F) {
            anyNonAscii = true;
            break;
        }
    }
    if (!anyNonAscii)
        return;

    const auto fontForFormat = [this](const QTextCharFormat &f) {
        return MonoMetrics::codeFontFor(
            f, document() ? document()->defaultFont() : QFont());
    };

    QHash<QString, MonoMetrics::Adjustment> cache;
    for (const auto &cluster : MonoMetrics::clusters(text)) {
        if (!cluster.wide)
            continue;
        QTextCharFormat f = format(cluster.start);
        if (!blockCode && !f.fontFixedPitch())
            continue;
        const QFont font = fontForFormat(f);
        const QString key =
            font.families().join(QChar(0x1f)) +
            QLatin1Char('|') + QString::number(font.pointSizeF()) +
            QLatin1Char('|') + text.mid(cluster.start, cluster.length);
        auto cached = cache.find(key);
        if (cached == cache.end()) {
            cached = cache.insert(
                key, MonoMetrics::adjustmentForFont(
                         font, text.mid(cluster.start, cluster.length)));
        }
        if (!cached->valid || !cached->needsAdjustment)
            continue;
        f.setFontLetterSpacingType(QFont::AbsoluteSpacing);
        f.setFontLetterSpacing(cached->letterSpacingPoints);
        f.setProperty(MonoMeta::CjkSpacing, true);
        setFormat(cluster.start, cluster.length, f);
    }
}
