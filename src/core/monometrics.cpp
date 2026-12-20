#include "monometrics.h"
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetrics>
#include <QTextCharFormat>
#include <algorithm>
#include <cmath>

namespace {

#include "eaw_wide_ranges.inc"

bool inWideRange(char32_t cp) {
  size_t lo = 0;
  size_t hi = sizeof(kWideRanges) / sizeof(kWideRanges[0]);
  while (lo < hi) {
    const size_t mid = lo + (hi - lo) / 2;
    if (cp < kWideRanges[mid].first)
      hi = mid;
    else if (cp > kWideRanges[mid].last)
      lo = mid + 1;
    else
      return true;
  }
  return false;
}

bool sane(double value) { return std::isfinite(value) && value > 0; }

bool decodeCodePoint(const QString &text, int pos, char32_t &cp,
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

bool isRegionalIndicator(char32_t cp) {
  return cp >= 0x1F1E6 && cp <= 0x1F1FF;
}

// Combining marks (Mn/Mc/Me) per Qt's Unicode tables, plus the grapheme
// extenders that are not general-category marks: skin-tone modifiers
// and tag bytes.
bool isExtendCodePoint(char32_t cp) {
  if (cp >= 0x1F3FB && cp <= 0x1F3FF)
    return true;
  if (cp >= 0xE0020 && cp <= 0xE007F)
    return true;
  const QChar::Category category = QChar::category(cp);
  return category == QChar::Mark_NonSpacing ||
         category == QChar::Mark_SpacingCombining ||
         category == QChar::Mark_Enclosing;
}

} // namespace

namespace MonoMetrics {

bool isWideCodePoint(char32_t cp) {
  if (cp <= 0x7F || cp == 0)
    return false;
  if (cp >= 0xD800 && cp <= 0xDFFF)
    return false;
  if (inWideRange(cp))
    return true;
  // Pictographic blocks whose East Asian Width is still neutral in
  // some Unicode versions; terminals render these two cells wide.
  return (cp >= 0x1F000 && cp <= 0x1F02F) ||   // mahjong/domino
         (cp >= 0x1F0A0 && cp <= 0x1F0FF) ||   // playing cards
         (cp >= 0x1F100 && cp <= 0x1F1FF) ||   // enclosed alphanumeric+
         (cp >= 0x1F200 && cp <= 0x1F2FF) ||   // enclosed ideographic
         (cp >= 0x1F300 && cp <= 0x1FAFF);     // pictographs/emoji
}

QList<Cluster> clusters(const QString &text) {
  QList<Cluster> result;
  int pos = 0;
  while (pos < text.size()) {
    char32_t base = 0;
    int baseLength = 0;
    if (!decodeCodePoint(text, pos, base, baseLength))
      break;
    const int start = pos;
    pos += baseLength;
    bool wide = isWideCodePoint(base);
    bool sawEmojiPresentation = false;
    bool sawKeycap = false;
    char32_t currentBase = base;
    // A regional-indicator pair forms a single flag glyph.
    if (isRegionalIndicator(base) && pos < text.size()) {
      char32_t next = 0;
      int nextLength = 0;
      if (decodeCodePoint(text, pos, next, nextLength) &&
          isRegionalIndicator(next)) {
        pos += nextLength;
        currentBase = next;
      }
    }
    while (pos < text.size()) {
      char32_t cp = 0;
      int length = 0;
      if (!decodeCodePoint(text, pos, cp, length))
        break;
      if (cp == 0x200D) {
        // ZWJ joins the next base (and its extenders) into this glyph.
        pos += length;
        if (pos >= text.size())
          break;
        char32_t joined = 0;
        int joinedLength = 0;
        if (!decodeCodePoint(text, pos, joined, joinedLength))
          break;
        pos += joinedLength;
        currentBase = joined;
        wide = wide || isWideCodePoint(joined);
        continue;
      }
      if (!isExtendCodePoint(cp))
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

QList<Segment> segments(const QString &text) {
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

Adjustment adjustmentFromAdvances(double asciiAdvancePx,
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

double pixelsPerPointForFont(const QFont &font) {
  const double points = font.pointSizeF();
  if (!sane(points))
    return 0.0;
  const int pixels = QFontInfo(font).pixelSize();
  if (pixels <= 0)
    return 0.0;
  return double(pixels) / points;
}

double asciiAdvancePx(const QFont &font) {
  const double advance =
      QFontMetricsF(font).horizontalAdvance(QLatin1Char('M'));
  return sane(advance) ? advance : 0.0;
}

double advancePx(const QFont &font, const QString &text) {
  if (text.isEmpty())
    return 0.0;
  const double advance = QFontMetricsF(font).horizontalAdvance(text);
  return sane(advance) ? advance : 0.0;
}

Adjustment adjustmentForFont(const QFont &font, const QString &text) {
  if (text.isEmpty() ||
      !sane(font.pointSizeF()) ||
      font.pointSizeF() > kMaxMeasurablePointSize)
    return {};
  return adjustmentFromAdvances(asciiAdvancePx(font), advancePx(font, text),
                                font.pointSizeF(),
                                pixelsPerPointForFont(font));
}

Adjustment adjustmentForCodePoint(const QFont &font, char32_t cp) {
  if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
    return {};
  char32_t buffer[1] = {cp};
  return adjustmentForFont(font, QString::fromUcs4(buffer, 1));
}

QFont codeFontFor(const QTextCharFormat &format,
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
    if (fixedSize > 0)
      font.setPointSizeF(fixedSize);
  }
  if (format.hasProperty(QTextFormat::FontWeight))
    font.setWeight(QFont::Weight(format.fontWeight()));
  if (format.hasProperty(QTextFormat::FontItalic))
    font.setItalic(format.fontItalic());
  return font;
}

} // namespace MonoMetrics
