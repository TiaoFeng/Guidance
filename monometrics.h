#pragma once
#include <QApplication>
#include <QFont>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetrics>
#include <QTextFormat>
#include <QString>
#include <QList>
#include <algorithm>
#include <cmath>
#include <unicode/uchar.h>

// Pure monospace metrics for mixed ASCII/CJK code text. Nothing here
// depends on editor state: callers pass a font (and text), and the
// answers are derived from font metrics plus the Unicode tables in
// ICU (already a build dependency). The editor side (segment 2)
// applies the resulting letter spacing at runtime only; these
// functions never write documents.
//
// Goal invariant: an ASCII character occupies one monospace cell and
// a wide (CJK/fullwidth/emoji-presentation) cluster occupies two.
// Letter spacing on the wide cluster closes the gap
// 2 * asciiAdvance - wideAdvance, so the following character starts
// exactly two cells later regardless of the fallback font Qt picked
// for the glyph. A font-size alternative is reported alongside for
// completeness, but the editor uses spacing so glyph heights stay
// matched with the surrounding ASCII.
namespace MonoMetrics {

inline constexpr double kMaxLetterSpacingEm = 1.0;
inline constexpr double kMinFontScale = 0.5;
inline constexpr double kMaxFontScale = 2.0;
inline constexpr double kSpacingEpsilonPx = 0.01;
// Font sizes above this are treated as unmeasurable: the app's own
// size settings stay well below it (dialogs cap at 200pt, headings
// scale to at most twice that), while a crafted document could
// otherwise make the derived spacing astronomically large.
inline constexpr double kMaxMeasurablePointSize = 400.0;

// One grapheme-ish cluster: a base code point plus its combining
// marks / variation selectors / modifiers, a regional-indicator
// pair, or a ZWJ sequence. start/length are QString (UTF-16) offsets
// so they map directly onto QTextFragment positions.
struct Cluster {
  int start = 0;
  int length = 0;
  bool wide = false;
};

// A run of consecutive clusters with the same width class.
struct Segment {
  int start = 0;
  int length = 0;
  bool wide = false;
};

namespace Detail {

inline bool decodeCodePoint(const QString &text, int pos, char32_t &cp,
                            int &length) {
  if (pos < 0 || pos >= text.size())
    return false;
  const ushort first = text.at(pos).unicode();
  if (first >= 0xD800 && first <= 0xDBFF && pos + 1 < text.size()) {
    const ushort second = text.at(pos + 1).unicode();
    if (second >= 0xDC00 && second <= 0xDFFF) {
      cp = char32_t(0x10000 + ((first - 0xD800) << 10) + (second - 0xDC00));
      length = 2;
      return true;
    }
  }
  cp = char32_t(first);
  length = 1;
  return true;
}

inline bool isRegionalIndicator(char32_t cp) {
  return cp >= 0x1F1E6 && cp <= 0x1F1FF;
}

// Combining marks (Mn/Mc/Me) per ICU, plus the grapheme extenders
// ICU classifies differently: skin-tone modifiers and tag bytes.
inline bool isExtendCodePoint(char32_t cp) {
  if (cp >= 0x1F3FB && cp <= 0x1F3FF)
    return true;
  if (cp >= 0xE0020 && cp <= 0xE007F)
    return true;
  const UCharCategory category =
      UCharCategory(u_getIntPropertyValue(UChar32(cp), UCHAR_GENERAL_CATEGORY));
  return category == U_NON_SPACING_MARK ||
         category == U_COMBINING_SPACING_MARK ||
         category == U_ENCLOSING_MARK;
}

} // namespace Detail

inline bool isWideCodePoint(char32_t cp) {
  if (cp <= 0x7F || cp == 0)
    return false;
  if (cp >= 0xD800 && cp <= 0xDFFF)
    return false;
  const UEastAsianWidth width = UEastAsianWidth(
      u_getIntPropertyValue(UChar32(cp), UCHAR_EAST_ASIAN_WIDTH));
  if (width == U_EA_WIDE || width == U_EA_FULLWIDTH)
    return true;
  // Pictographic blocks whose East Asian Width is still neutral in
  // some Unicode versions; terminals render these two cells wide.
  return (cp >= 0x1F000 && cp <= 0x1F02F) ||   // mahjong/domino
         (cp >= 0x1F0A0 && cp <= 0x1F0FF) ||   // playing cards
         (cp >= 0x1F100 && cp <= 0x1F1FF) ||   // enclosed alphanumeric+
         (cp >= 0x1F200 && cp <= 0x1F2FF) ||   // enclosed ideographic
         (cp >= 0x1F300 && cp <= 0x1FAFF);     // pictographs/emoji
}

inline QList<Cluster> clusters(const QString &text) {
  QList<Cluster> result;
  int pos = 0;
  while (pos < text.size()) {
    char32_t base = 0;
    int baseLength = 0;
    if (!Detail::decodeCodePoint(text, pos, base, baseLength))
      break;
    const int start = pos;
    pos += baseLength;
    bool wide = isWideCodePoint(base);
    bool sawEmojiPresentation = false;
    bool sawKeycap = false;
    char32_t currentBase = base;
    // A regional-indicator pair forms a single flag glyph.
    if (Detail::isRegionalIndicator(base) && pos < text.size()) {
      char32_t next = 0;
      int nextLength = 0;
      if (Detail::decodeCodePoint(text, pos, next, nextLength) &&
          Detail::isRegionalIndicator(next)) {
        pos += nextLength;
        currentBase = next;
      }
    }
    while (pos < text.size()) {
      char32_t cp = 0;
      int length = 0;
      if (!Detail::decodeCodePoint(text, pos, cp, length))
        break;
      if (cp == 0x200D) {
        // ZWJ joins the next base (and its extenders) into this glyph.
        pos += length;
        if (pos >= text.size())
          break;
        char32_t joined = 0;
        int joinedLength = 0;
        if (!Detail::decodeCodePoint(text, pos, joined, joinedLength))
          break;
        pos += joinedLength;
        currentBase = joined;
        wide = wide || isWideCodePoint(joined);
        continue;
      }
      if (!Detail::isExtendCodePoint(cp))
        break;
      if (cp == 0xFE0F)
        sawEmojiPresentation = true;
      if (cp == 0x20E3)
        sawKeycap = true;
      pos += length;
    }
    if (sawKeycap)
      wide = true;
    else if (sawEmojiPresentation && currentBase >= 0x2000)
      wide = true;
    result.append(Cluster{start, pos - start, wide});
  }
  return result;
}

inline QList<Segment> segments(const QString &text) {
  QList<Segment> result;
  for (const Cluster &cluster : clusters(text)) {
    if (!result.isEmpty() && result.last().wide == cluster.wide) {
      result.last().length += cluster.length;
    } else {
      result.append(Segment{cluster.start, cluster.length, cluster.wide});
    }
  }
  return result;
}

struct Adjustment {
  bool valid = false;
  bool needsAdjustment = false;
  double letterSpacingPoints = 0.0; // AbsoluteSpacing value, capped.
  double letterSpacingPixels = 0.0; // Capped spacing, in pixels.
  double adjustedFontPointSize = 0.0; // Alternative scaling, capped.
};

inline bool sane(double value) { return std::isfinite(value) && value > 0; }

// Core arithmetic on measured advances; independent of any font, so
// tests can pin the invariants exactly. Any non-positive or
// non-finite input yields an invalid (no-op) adjustment instead of a
// division by zero or a negative size.
inline Adjustment adjustmentFromAdvances(double asciiAdvancePx,
                                         double wideAdvancePx,
                                         double fontPointSize,
                                         double pixelsPerPoint) {
  Adjustment result;
  if (!sane(asciiAdvancePx) || !sane(wideAdvancePx) ||
      !sane(fontPointSize) || !sane(pixelsPerPoint))
    return result;
  result.valid = true;
  const double rawSpacingPx = 2.0 * asciiAdvancePx - wideAdvancePx;
  const double capPx =
      fontPointSize * pixelsPerPoint * kMaxLetterSpacingEm;
  const double spacingPx = std::clamp(rawSpacingPx, -capPx, capPx);
  result.letterSpacingPixels = spacingPx;
  result.letterSpacingPoints = spacingPx / pixelsPerPoint;
  result.needsAdjustment = std::abs(spacingPx) > kSpacingEpsilonPx;
  const double scale = std::clamp(2.0 * asciiAdvancePx / wideAdvancePx,
                                  kMinFontScale, kMaxFontScale);
  result.adjustedFontPointSize = fontPointSize * scale;
  return result;
}

// Pixels per point implied by the font itself (its resolved pixel
// size over its point size). Zero when the font carries no usable
// point size, which callers treat as "cannot measure, skip".
inline double pixelsPerPointForFont(const QFont &font) {
  const double points = font.pointSizeF();
  if (!sane(points))
    return 0.0;
  const int pixels = QFontInfo(font).pixelSize();
  if (pixels <= 0)
    return 0.0;
  return double(pixels) / points;
}

// Advance of one monospace cell. 'M' is the canonical cell glyph;
// fixed-pitch fonts give every ASCII character this advance.
inline double asciiAdvancePx(const QFont &font) {
  const double advance =
      QFontMetricsF(font).horizontalAdvance(QLatin1Char('M'));
  return sane(advance) ? advance : 0.0;
}

inline double advancePx(const QFont &font, const QString &text) {
  if (text.isEmpty())
    return 0.0;
  const double advance = QFontMetricsF(font).horizontalAdvance(text);
  return sane(advance) ? advance : 0.0;
}

inline Adjustment adjustmentForFont(const QFont &font, const QString &text) {
  if (text.isEmpty() ||
      !sane(font.pointSizeF()) ||
      font.pointSizeF() > kMaxMeasurablePointSize)
    return {};
  return adjustmentFromAdvances(asciiAdvancePx(font), advancePx(font, text),
                                font.pointSizeF(),
                                pixelsPerPointForFont(font));
}

inline Adjustment adjustmentForCodePoint(const QFont &font, char32_t cp) {
  if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
    return {};
  char32_t buffer[1] = {cp};
  return adjustmentForFont(font, QString::fromUcs4(buffer, 1));
}

// The font a code fragment will actually be laid out with: its own
// families/point size when set, the document default size (zoom
// lives there) otherwise, and the system fixed font family when
// the fragment carries none (Markdown-loaded code blocks). Shared
// by the rich editor, the source highlighter and the tests so all
// three measure spacing against the same effective font.
inline QFont codeFontFor(const QTextCharFormat &format,
                         const QFont &defaultFont) {
  QFont font = defaultFont;
  const QStringList families =
      format.property(QTextFormat::FontFamilies).toStringList();
  if (!families.isEmpty()) {
    font.setFamilies(families);
  } else {
    const QFont fixed =
        QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (!fixed.families().isEmpty())
      font.setFamilies(fixed.families());
  }
  font.setFixedPitch(true);
  font.setStyleHint(QFont::Monospace);
  if (format.fontPointSize() > 0) {
    font.setPointSizeF(format.fontPointSize());
  } else if (!(font.pointSizeF() > 0)) {
    const double fixedSize =
        QFontInfo(QFontDatabase::systemFont(QFontDatabase::FixedFont))
            .pointSizeF();
    font.setPointSizeF(fixedSize > 0 ? fixedSize
                                     : QFontInfo(QApplication::font())
                                           .pointSizeF());
  }
  if (format.hasProperty(QTextFormat::FontWeight))
    font.setWeight(QFont::Weight(format.fontWeight()));
  if (format.hasProperty(QTextFormat::FontItalic))
    font.setItalic(format.fontItalic());
  return font;
}

} // namespace MonoMetrics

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
