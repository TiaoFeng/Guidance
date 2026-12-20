#pragma once
#include <QFont>
#include <QList>
#include <QString>

class QTextCharFormat;

// Pure monospace metrics for mixed ASCII/CJK code text. Nothing here
// depends on editor state: callers pass a font (and text), and the
// answers are derived from font metrics plus the Unicode tables
// compiled into Qt and the local East Asian Width range table. The
// editor side (segment 2)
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

struct Adjustment {
  bool valid = false;
  bool needsAdjustment = false;
  double letterSpacingPoints = 0.0; // AbsoluteSpacing value, capped.
  double letterSpacingPixels = 0.0; // Capped spacing, in pixels.
  double adjustedFontPointSize = 0.0; // Alternative scaling, capped.
};

bool isWideCodePoint(char32_t cp);

QList<Cluster> clusters(const QString &text);

QList<Segment> segments(const QString &text);

// Core arithmetic on measured advances; independent of any font, so
// tests can pin the invariants exactly. Any non-positive or
// non-finite input yields an invalid (no-op) adjustment instead of a
// division by zero or a negative size.
Adjustment adjustmentFromAdvances(double asciiAdvancePx,
                                  double wideAdvancePx,
                                  double fontPointSize,
                                  double pixelsPerPoint);

// Pixels per point implied by the font itself (its resolved pixel
// size over its point size). Zero when the font carries no usable
// point size, which callers treat as "cannot measure, skip".
double pixelsPerPointForFont(const QFont &font);

// Advance of one monospace cell. 'M' is the canonical cell glyph;
// fixed-pitch fonts give every ASCII character this advance.
double asciiAdvancePx(const QFont &font);

double advancePx(const QFont &font, const QString &text);

Adjustment adjustmentForFont(const QFont &font, const QString &text);

Adjustment adjustmentForCodePoint(const QFont &font, char32_t cp);

QFont codeFontFor(const QTextCharFormat &format,
                  const QFont &defaultFont);

} // namespace MonoMetrics
