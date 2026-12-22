#include "external_preview.h"
#include "formula_renderer.h"
#include "image_utils.h"
#include "markdown.h"
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QHash>
#include <QImage>
#include <QImageReader>
#include <QPainter>
#include <QRegularExpression>
#include <QSet>
#include <QSvgRenderer>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextImageFormat>
#include <QUuid>
#include <QUrl>
#include <cmath>

namespace {

// Suspend QTextDocument layout while a preview is being assembled or patched:
// layout is derived state and recomputing it after every cursor edit makes
// formula-heavy documents unnecessarily slow. The previous state is restored
// on scope exit, including for documents whose layout was already disabled.
struct LayoutSuspension {
  QTextDocument *doc = nullptr;
  bool previous = true;
  explicit LayoutSuspension(QTextDocument *document)
      : doc(document), previous(document && document->isLayoutEnabled()) {
    if (doc)
      doc->setLayoutEnabled(false);
  }
  ~LayoutSuspension() {
    if (doc)
      doc->setLayoutEnabled(previous);
  }
  LayoutSuspension(const LayoutSuspension &) = delete;
  LayoutSuspension &operator=(const LayoutSuspension &) = delete;
};

// High safety budgets for pathological input; normal documents (including
// long lab reports with ~1000 formulas) stay far below these limits.
constexpr int kMaxPreviewFormulas = 5000;
constexpr qsizetype kMaxTotalFormulaSourceChars = 512 * 1024;
constexpr int kMaxFormulaSourceLength = 8192;
constexpr int kMaxFormulaImageCacheEntries = 2048;
constexpr qsizetype kMaxFormulaImageCacheBytes = 64 * 1024 * 1024;
constexpr qsizetype kMaxPreviewFormulaRasterBytes = 128 * 1024 * 1024;
constexpr qsizetype kMaxPreviewImageBytes = 64 * 1024 * 1024;
constexpr double kMaxFormulaDisplayWidth = 640.0;
constexpr double kMaxFormulaRasterDimension = 8192.0;
constexpr qint64 kMaxFormulaRasterPixels = 4 * 1024 * 1024;
// Same level sizes as Editor::headingSize().
constexpr double kHeadingScale[6] = {2.0, 1.6, 1.35, 1.2, 1.1, 1.0};

struct CachedFormulaImage {
  QImage image;
  double width = 0;
  double height = 0;
};

struct FormulaImageCache {
  QHash<QString, CachedFormulaImage> entries;
  qsizetype bytes = 0;
};

FormulaImageCache &formulaImageCache() {
  static FormulaImageCache cache;
  return cache;
}

// Register an image under both its relative name and the URL QTextDocument
// resolves from baseUrl() before consulting the cache/loadResource().
void addPreviewImageResource(QTextDocument *doc, const QUrl &url,
                             const QImage &image) {
  if (!doc || image.isNull())
    return;
  doc->addResource(QTextDocument::ImageResource, url, image);
  const QUrl resolved = doc->baseUrl().resolved(url);
  if (resolved != url)
    doc->addResource(QTextDocument::ImageResource, resolved, image);
}

struct MathSpan {
  QString token;
  QString source;
  bool display = false;
};

QString formulaKey(const QString &source, bool display) {
  return (display ? QStringLiteral("D\n") : QStringLiteral("I\n")) + source;
}

enum class FormulaMode { Sync, Deferred, PreRendered };

QString placeholderToken(int index) {
  return QString(QChar(0xE100)) + QStringLiteral("G") + QString::number(index) +
         QChar(0xE101);
}

bool isEscapedAt(const QString &text, int index) {
  int slashes = 0;
  for (int i = index - 1; i >= 0 && text.at(i) == QLatin1Char('\\'); --i)
    ++slashes;
  return (slashes % 2) == 1;
}

// If an HTML tag or comment starts at start, return the index just past it;
// otherwise return start. Math inside tag attributes is not visible text.
int skipHtmlTagAt(const QString &text, int start, int end) {
  if (start >= end || text.at(start) != QLatin1Char('<'))
    return start;
  if (start + 3 < end && QStringView(text).mid(start, 4) == u"<!--") {
    const int close = text.indexOf(QLatin1String("-->"), start + 4);
    return close < 0 ? end : close + 3;
  }
  if (start + 1 >= end)
    return start;
  const QChar next = text.at(start + 1);
  if (!(next.isLetter() || next == QLatin1Char('/') ||
        next == QLatin1Char('!') || next == QLatin1Char('?')))
    return start;
  QChar quote;
  for (int i = start + 1; i < end; ++i) {
    const QChar c = text.at(i);
    if (c == QLatin1Char('\n'))
      return start;
    if (!quote.isNull()) {
      if (c == quote)
        quote = QChar();
      continue;
    }
    if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
      quote = c;
    } else if (c == QLatin1Char('>')) {
      return i + 1;
    }
  }
  return start;
}

// If an inline link/image destination starts at parenStart, return the index
// just past its closing parenthesis; otherwise return parenStart. Destinations
// and titles are not visible text and may legitimately contain '$'.
int skipLinkDestinationAt(const QString &text, int parenStart, int end) {
  if (parenStart >= end || text.at(parenStart) != QLatin1Char('('))
    return parenStart;
  int depth = 0;
  QChar quote;
  for (int i = parenStart; i < end; ++i) {
    const QChar c = text.at(i);
    if (c == QLatin1Char('\n'))
      return parenStart;
    if (!quote.isNull()) {
      if (c == quote)
        quote = QChar();
      continue;
    }
    if (c == QLatin1Char('\\') && i + 1 < end) {
      ++i;
      continue;
    }
    if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
      quote = c;
    } else if (c == QLatin1Char('(')) {
      ++depth;
    } else if (c == QLatin1Char(')')) {
      --depth;
      if (depth == 0)
        return i + 1;
    }
  }
  return parenStart;
}

bool isLinkReferenceDefinitionLine(const QString &text, int start, int end) {
  int p = start;
  int spaces = 0;
  while (p < end && spaces < 3 && text.at(p) == QLatin1Char(' ')) {
    ++p;
    ++spaces;
  }
  if (p >= end || text.at(p) != QLatin1Char('['))
    return false;
  for (int i = p + 1; i < end; ++i) {
    const QChar c = text.at(i);
    if (c == QLatin1Char('\\') && i + 1 < end) {
      ++i;
      continue;
    }
    if (c == QLatin1Char('['))
      return false;
    if (c == QLatin1Char(']'))
      return i + 1 < end && text.at(i + 1) == QLatin1Char(':');
  }
  return false;
}

QString stripOptionalCarriageReturn(QStringView line) {
  if (line.endsWith(QLatin1Char('\r')))
    line.chop(1);
  return line.toString();
}

struct FencePrefix {
  int afterQuote = 0;
  int content = 0;
  int quoteDepth = 0;
};

FencePrefix fencePrefix(const QString &line) {
  FencePrefix prefix;
  int pos = 0;
  while (true) {
    int spaces = 0;
    while (pos + spaces < line.size() && spaces < 3 &&
           line.at(pos + spaces) == QLatin1Char(' '))
      ++spaces;
    if (pos + spaces < line.size() && line.at(pos + spaces) == QLatin1Char('>')) {
      pos += spaces + 1;
      ++prefix.quoteDepth;
      if (pos < line.size() && line.at(pos) == QLatin1Char(' '))
        ++pos;
      continue;
    }
    break;
  }
  prefix.afterQuote = pos;
  prefix.content = pos;
  int spaces = 0;
  while (prefix.content < line.size() && spaces < 3 &&
         line.at(prefix.content) == QLatin1Char(' ')) {
    ++prefix.content;
    ++spaces;
  }
  return prefix;
}

struct FenceState {
  bool inFence = false;
  QChar marker;
  int length = 0;
  int quoteDepth = 0;
};

// Return true when a complete line at [start, end) is code and was copied
// verbatim (including its newline); *next receives the index after it.
bool copyCodeLine(const QString &markdown, int start, int end, FenceState *fence,
                  QString *out, int *next) {
  const QString line = stripOptionalCarriageReturn(
      QStringView(markdown).mid(start, end - start));
  const FencePrefix prefix = fencePrefix(line);
  if (fence->inFence) {
    if (prefix.quoteDepth < fence->quoteDepth) {
      fence->inFence = false;
    } else {
      if (prefix.content < line.size() &&
          line.at(prefix.content) == fence->marker) {
        int run = 0;
        while (prefix.content + run < line.size() &&
               line.at(prefix.content + run) == fence->marker)
          ++run;
        const QString rest = line.mid(prefix.content + run).trimmed();
        if (run >= fence->length && rest.isEmpty())
          fence->inFence = false;
      }
      *out += QStringView(markdown).mid(start, end - start);
      *out += QLatin1Char('\n');
      *next = end < markdown.size() ? end + 1 : end;
      return true;
    }
  }
  if (prefix.content < line.size() &&
      (line.at(prefix.content) == QLatin1Char('`') ||
       line.at(prefix.content) == QLatin1Char('~'))) {
    const QChar marker = line.at(prefix.content);
    int run = 0;
    while (prefix.content + run < line.size() &&
           line.at(prefix.content + run) == marker)
      ++run;
    if (run >= 3) {
      fence->inFence = true;
      fence->marker = marker;
      fence->length = run;
      fence->quoteDepth = prefix.quoteDepth;
      *out += QStringView(markdown).mid(start, end - start);
      *out += QLatin1Char('\n');
      *next = end < markdown.size() ? end + 1 : end;
      return true;
    }
  }
  const QStringView afterQuote = QStringView(line).mid(prefix.afterQuote);
  if (afterQuote.startsWith(QLatin1String("    ")) ||
      afterQuote.startsWith(QLatin1Char('\t'))) {
    *out += QStringView(markdown).mid(start, end - start);
    *out += QLatin1Char('\n');
    *next = end < markdown.size() ? end + 1 : end;
    return true;
  }
  return false;
}

// Replace math spans outside fenced/indented code and inline code with
// private-use placeholder tokens. The original source is never modified.
void extractMathSpans(const QString &markdown, QString *output,
                      QList<MathSpan> *spans, bool *limitReached) {
  *limitReached = false;
  QString out;
  out.reserve(markdown.size());
  int i = 0;
  const int n = markdown.size();
  qsizetype totalSourceChars = 0;
  qsizetype scanChars = 0;
  const qsizetype scanBudget =
      qMax<qsizetype>(512 * 1024, qsizetype(n) * 4);
  bool scanBudgetExceeded = false;
  auto chargeScan = [&](qsizetype amount) {
    scanChars += qMax<qsizetype>(1, amount);
    return scanChars <= scanBudget;
  };
  // Skip a fenced code block starting on the line at lineStart when scanning
  // for a closing math delimiter. Returns false when the line does not open a
  // fence; otherwise *after is the index just past the closing fence line.
  auto skipFencedBlockAt = [&](int lineStart, int *after) -> bool {
    int lineEnd = markdown.indexOf(QLatin1Char('\n'), lineStart);
    if (lineEnd < 0)
      lineEnd = n;
    const QString line = stripOptionalCarriageReturn(
        QStringView(markdown).mid(lineStart, lineEnd - lineStart));
    const FencePrefix prefix = fencePrefix(line);
    if (prefix.content >= line.size())
      return false;
    const QChar marker = line.at(prefix.content);
    if (marker != QLatin1Char('`') && marker != QLatin1Char('~'))
      return false;
    int run = 0;
    while (prefix.content + run < line.size() &&
           line.at(prefix.content + run) == marker)
      ++run;
    if (run < 3)
      return false;
    int pos = lineEnd < n ? lineEnd + 1 : n;
    if (!chargeScan((lineEnd - lineStart) + 1)) {
      scanBudgetExceeded = true;
      *after = n;
      return true;
    }
    while (pos < n) {
      int end = markdown.indexOf(QLatin1Char('\n'), pos);
      if (end < 0)
        end = n;
      const QString nextLine = stripOptionalCarriageReturn(
          QStringView(markdown).mid(pos, end - pos));
      const FencePrefix nextPrefix = fencePrefix(nextLine);
      if (!chargeScan((end - pos) + 1)) {
        scanBudgetExceeded = true;
        *after = n;
        return true;
      }
      if (nextPrefix.quoteDepth < prefix.quoteDepth) {
        *after = pos;
        return true;
      }
      const int next = end < n ? end + 1 : n;
      if (nextPrefix.content < nextLine.size() &&
          nextLine.at(nextPrefix.content) == marker) {
        int closeRun = 0;
        while (nextPrefix.content + closeRun < nextLine.size() &&
               nextLine.at(nextPrefix.content + closeRun) == marker)
          ++closeRun;
        const QString rest =
            nextLine.mid(nextPrefix.content + closeRun).trimmed();
        if (closeRun >= run && rest.isEmpty()) {
          *after = next;
          return true;
        }
      }
      pos = next;
    }
    *after = n;
    return true;
  };
  FenceState fence;
  int cachedLineEnd = -1;
  while (i < n) {
    if (!chargeScan(1)) {
      scanBudgetExceeded = true;
      break;
    }
    if (i == 0 || markdown.at(i - 1) == QLatin1Char('\n')) {
      int end = markdown.indexOf(QLatin1Char('\n'), i);
      if (end < 0)
        end = n;
      int next = i;
      if (copyCodeLine(markdown, i, end, &fence, &out, &next)) {
        i = next;
        continue;
      }
      if (isLinkReferenceDefinitionLine(markdown, i, end)) {
        out += QStringView(markdown).mid(i, end - i);
        if (end < n)
          out += QLatin1Char('\n');
        i = end < n ? end + 1 : n;
        continue;
      }
    }
    if (markdown.at(i) == QLatin1Char('<')) {
      const int after = skipHtmlTagAt(markdown, i, n);
      if (after > i) {
        out += QStringView(markdown).mid(i, after - i);
        i = after;
        continue;
      }
    }
    if (markdown.at(i) == QLatin1Char(']') && i + 1 < n &&
        markdown.at(i + 1) == QLatin1Char('(') &&
        !isEscapedAt(markdown, i)) {
      const int after = skipLinkDestinationAt(markdown, i + 1, n);
      if (after > i + 1) {
        out += QStringView(markdown).mid(i, after - i);
        i = after;
        continue;
      }
    }
    const QChar ch = markdown.at(i);
    if (ch == QLatin1Char('`')) {
      int run = 0;
      while (i + run < n && markdown.at(i + run) == QLatin1Char('`'))
        ++run;
      int search = i + run;
      int close = -1;
      while (search < n) {
        const int candidate = markdown.indexOf(QLatin1Char('`'), search);
        if (candidate < 0)
          break;
        int closeRun = 0;
        while (candidate + closeRun < n &&
               markdown.at(candidate + closeRun) == QLatin1Char('`'))
          ++closeRun;
        if (!chargeScan(candidate - search + closeRun)) {
          scanBudgetExceeded = true;
          break;
        }
        if (closeRun == run) {
          close = candidate + closeRun;
          break;
        }
        search = candidate + closeRun;
      }
      if (scanBudgetExceeded)
        break;
      if (close < 0) {
        out += QStringView(markdown).mid(i, run);
        i += run;
      } else {
        out += QStringView(markdown).mid(i, close - i);
        i = close;
      }
      continue;
    }
    if (ch == QLatin1Char('\\') && i + 1 < n) {
      out += markdown.at(i);
      out += markdown.at(i + 1);
      i += 2;
      continue;
    }
    if (ch == QLatin1Char('$')) {
      if (spans->size() >= kMaxPreviewFormulas ||
          totalSourceChars >= kMaxTotalFormulaSourceChars) {
        *limitReached = true;
        out += QStringView(markdown).mid(i);
        i = n;
        break;
      }
      if (i + 1 < n && markdown.at(i + 1) == QLatin1Char('$')) {
        int scan = i + 2;
        int close = -1;
        while (scan < n) {
          if (scan == 0 || markdown.at(scan - 1) == QLatin1Char('\n')) {
            int after = scan;
            if (skipFencedBlockAt(scan, &after)) {
              if (scanBudgetExceeded)
                break;
              scan = after > scan ? after : scan + 1;
              continue;
            }
          }
          const QChar scanChar = markdown.at(scan);
          if (scanChar == QLatin1Char('`')) {
            int run = 0;
            while (scan + run < n &&
                   markdown.at(scan + run) == QLatin1Char('`'))
              ++run;
            int search = scan + run;
            int afterCode = -1;
            while (search < n) {
              const int candidate = markdown.indexOf(QLatin1Char('`'), search);
              if (candidate < 0)
                break;
              int closeRun = 0;
              while (candidate + closeRun < n &&
                     markdown.at(candidate + closeRun) == QLatin1Char('`'))
                ++closeRun;
              if (!chargeScan(candidate - search + closeRun)) {
                scanBudgetExceeded = true;
                break;
              }
              if (closeRun == run) {
                afterCode = candidate + closeRun;
                break;
              }
              search = candidate + closeRun;
            }
            if (scanBudgetExceeded)
              break;
            scan = afterCode >= 0 ? afterCode : scan + run;
            continue;
          }
          if (!chargeScan(1)) {
            scanBudgetExceeded = true;
            break;
          }
          if (scanChar == QLatin1Char('$') && scan + 1 < n &&
              markdown.at(scan + 1) == QLatin1Char('$') &&
              !isEscapedAt(markdown, scan)) {
            close = scan;
            break;
          }
          ++scan;
        }
        if (scanBudgetExceeded)
          break;
        if (close > i + 2) {
          const QString source = markdown.mid(i + 2, close - (i + 2)).trimmed();
          if (!source.isEmpty() && source.size() <= kMaxFormulaSourceLength) {
            if (totalSourceChars + source.size() >
                kMaxTotalFormulaSourceChars) {
              *limitReached = true;
              out += QStringView(markdown).mid(i);
              i = n;
              break;
            }
            MathSpan span;
            span.source = source;
            span.display = true;
            span.token = placeholderToken(spans->size());
            spans->append(span);
            totalSourceChars += source.size();
            out += span.token;
            i = close + 2;
            continue;
          }
        }
      } else if (i + 1 < n && !markdown.at(i + 1).isSpace() &&
                 markdown.at(i + 1) != QLatin1Char('$')) {
        // i only moves forward, so reuse the cached line end until the scan
        // crosses it; rescanning the tail for every formula start is O(n^2).
        if (cachedLineEnd < i) {
          cachedLineEnd = markdown.indexOf(QLatin1Char('\n'), i);
          if (cachedLineEnd < 0)
            cachedLineEnd = n;
        }
        const int lineEnd = cachedLineEnd;
        int scan = i + 1;
        int close = -1;
        while (scan < lineEnd) {
          const QChar scanChar = markdown.at(scan);
          if (scanChar == QLatin1Char('`')) {
            int run = 0;
            while (scan + run < lineEnd &&
                   markdown.at(scan + run) == QLatin1Char('`'))
              ++run;
            int search = scan + run;
            int afterCode = -1;
            while (search < lineEnd) {
              const int candidate = markdown.indexOf(QLatin1Char('`'), search);
              if (candidate < 0 || candidate >= lineEnd)
                break;
              int closeRun = 0;
              while (candidate + closeRun < lineEnd &&
                     markdown.at(candidate + closeRun) == QLatin1Char('`'))
                ++closeRun;
              if (!chargeScan(candidate - search + closeRun)) {
                scanBudgetExceeded = true;
                break;
              }
              if (closeRun == run) {
                afterCode = candidate + closeRun;
                break;
              }
              search = candidate + closeRun;
            }
            if (scanBudgetExceeded)
              break;
            if (afterCode < 0) {
              scan = lineEnd;
              break;
            }
            scan = afterCode;
            continue;
          }
          if (!chargeScan(1)) {
            scanBudgetExceeded = true;
            break;
          }
          if (scanChar == QLatin1Char('$') &&
              !markdown.at(scan - 1).isSpace() &&
              !isEscapedAt(markdown, scan) &&
              !(scan + 1 < lineEnd && markdown.at(scan + 1).isDigit())) {
            close = scan;
            break;
          }
          ++scan;
        }
        if (scanBudgetExceeded)
          break;
        if (close > i + 1) {
          const QString source = markdown.mid(i + 1, close - (i + 1));
          if (!source.isEmpty() && source.size() <= kMaxFormulaSourceLength) {
            if (totalSourceChars + source.size() >
                kMaxTotalFormulaSourceChars) {
              *limitReached = true;
              out += QStringView(markdown).mid(i);
              i = n;
              break;
            }
            MathSpan span;
            span.source = source;
            span.token = placeholderToken(spans->size());
            spans->append(span);
            totalSourceChars += source.size();
            out += span.token;
            i = close + 1;
            continue;
          }
        }
      }
    }
    out += ch;
    ++i;
  }
  if (scanBudgetExceeded) {
    *limitReached = true;
    out += QStringView(markdown).mid(i);
  }
  *output = out;
}

bool svgViewBox(const QString &svg, double *width, double *height) {
  static const QRegularExpression viewBox(
      QStringLiteral("viewBox=\"([^\"]+)\""));
  const auto match = viewBox.match(svg);
  if (!match.hasMatch())
    return false;
  const QStringList parts =
      match.captured(1).split(QLatin1Char(' '), Qt::SkipEmptyParts);
  if (parts.size() != 4)
    return false;
  bool okW = false, okH = false;
  const double w = parts.at(2).toDouble(&okW);
  const double h = parts.at(3).toDouble(&okH);
  if (!okW || !okH || !std::isfinite(w) || !std::isfinite(h) || w <= 0 ||
      h <= 0)
    return false;
  *width = w;
  *height = h;
  return true;
}

double formulaBasePx(const QFont &font) {
  return font.pointSizeF() > 0
             ? font.pointSizeF() * 96.0 / 72.0
             : qMax(10.0, QFontMetricsF(font).height());
}

bool rasterizeFormulaImage(const MathSpan &span, double basePx,
                           const QColor &textColor, const QString &svg,
                           bool standalone, QImage *image, double *width,
                           double *height) {
  if (svg.isEmpty())
    return false;
  double viewW = 0, viewH = 0;
  if (!svgViewBox(svg, &viewW, &viewH))
    return false;
  double scale = basePx / 1000.0;
  if (span.display && standalone)
    scale *= 1.2;
  double w = viewW * scale;
  double h = viewH * scale;
  if (w > kMaxFormulaDisplayWidth) {
    const double clamp = kMaxFormulaDisplayWidth / w;
    w *= clamp;
    h *= clamp;
  }
  if (!(std::isfinite(w) && std::isfinite(h) && w >= 1 && h >= 1))
    return false;
  QString colored = svg;
  colored.replace(QLatin1String("currentColor"), textColor.name());
  QSvgRenderer renderer(colored.toUtf8());
  if (!renderer.isValid())
    return false;
  const double rawPixelW = std::ceil(w * 2.0);
  const double rawPixelH = std::ceil(h * 2.0);
  if (!(std::isfinite(rawPixelW) && std::isfinite(rawPixelH) &&
        rawPixelW >= 1.0 && rawPixelH >= 1.0 &&
        rawPixelW <= kMaxFormulaRasterDimension &&
        rawPixelH <= kMaxFormulaRasterDimension &&
        rawPixelW * rawPixelH <= double(kMaxFormulaRasterPixels)))
    return false;
  const int pixelW = int(rawPixelW);
  const int pixelH = int(rawPixelH);
  QImage rendered(pixelW, pixelH, QImage::Format_ARGB32_Premultiplied);
  rendered.fill(Qt::transparent);
  QPainter painter(&rendered);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
  renderer.render(&painter, QRectF(0, 0, pixelW, pixelH));
  painter.end();
  if (rendered.isNull())
    return false;
  *image = rendered;
  *width = w;
  *height = h;
  return true;
}

void replaceFormulaTokens(QTextDocument *doc, const QList<MathSpan> &spans,
                          const QFont &baseFont, const QColor &textColor,
                          ExternalPreviewStats *stats, FormulaMode mode,
                          const QList<QPair<QString, bool>> &providedRequests,
                          const QVector<QString> &providedResults,
                          QList<QPair<QString, bool>> *pendingRequests) {
  if (spans.isEmpty())
    return;
  // Render all unique formulas once; repeated formulas reuse the cached SVG
  // and rasterized image.
  QList<QPair<QString, bool>> requests;
  QVector<int> spanRequest(spans.size(), -1);
  QHash<QString, int> requestIndex;
  for (int i = 0; i < spans.size(); ++i) {
    const QString key = formulaKey(spans.at(i).source, spans.at(i).display);
    const auto it = requestIndex.constFind(key);
    if (it == requestIndex.constEnd()) {
      const int index = requests.size();
      requestIndex.insert(key, index);
      requests.append(qMakePair(spans.at(i).source, spans.at(i).display));
      spanRequest[i] = index;
    } else {
      spanRequest[i] = it.value();
    }
  }
  QVector<QString> renderedSvgs(requests.size());
  if (mode == FormulaMode::Sync) {
    renderedSvgs = FormulaRenderer::renderBatch(requests);
  } else if (mode == FormulaMode::Deferred) {
    if (pendingRequests)
      *pendingRequests = requests;
  } else {
    QHash<QString, QString> provided;
    const int count = qMin(providedRequests.size(), providedResults.size());
    for (int i = 0; i < count; ++i)
      provided.insert(formulaKey(providedRequests.at(i).first,
                                 providedRequests.at(i).second),
                      providedResults.at(i));
    for (int i = 0; i < requests.size(); ++i)
      renderedSvgs[i] = provided.value(
          formulaKey(requests.at(i).first, requests.at(i).second));
  }

  struct TokenOccurrence {
    int position = 0;
    int spanIndex = 0;
    bool standalone = false;
  };
  const QString tokenPatternSource = QString(QChar(0xE100)) +
                                     QStringLiteral("G(\\d+)") +
                                     QString(QChar(0xE101));
  const QRegularExpression tokenPattern(tokenPatternSource);
  QList<TokenOccurrence> occurrences;
  for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
    const QString blockText = block.text();
    if (!blockText.contains(QChar(0xE100)))
      continue;
    auto matches = tokenPattern.globalMatch(blockText);
    while (matches.hasNext()) {
      const QRegularExpressionMatch match = matches.next();
      bool ok = false;
      const int spanIndex = match.captured(1).toInt(&ok);
      if (!ok || spanIndex < 0 || spanIndex >= spans.size() ||
          match.captured(0) != spans.at(spanIndex).token)
        continue;
      TokenOccurrence occurrence;
      occurrence.position = block.position() + int(match.capturedStart(0));
      occurrence.spanIndex = spanIndex;
      occurrence.standalone =
          spans.at(spanIndex).display &&
          blockText.trimmed() == spans.at(spanIndex).token;
      occurrences.append(occurrence);
    }
  }

  const QString formulaNamePrefix =
      QStringLiteral("guidance-formula-") +
      QUuid::createUuid().toString(QUuid::WithoutBraces) + QLatin1Char('-');
  int serial = 0;
  qsizetype previewRasterBytes = 0;
  QSet<QString> billedFormulaImages;
  auto &imageCache = formulaImageCache();
  // Replace from the end so earlier token positions stay valid in one pass.
  // All edits share one edit block so the document is laid out once, not once
  // per formula.
  QTextCursor edit(doc);
  edit.beginEditBlock();
  for (int oi = occurrences.size() - 1; oi >= 0; --oi) {
    const TokenOccurrence &occurrence = occurrences.at(oi);
    const int pos = occurrence.position;
    const MathSpan &span = spans.at(occurrence.spanIndex);
    const QString svg = renderedSvgs.value(spanRequest.at(occurrence.spanIndex));
    QTextCursor tokenCursor(doc);
    tokenCursor.setPosition(pos);
    tokenCursor.setPosition(pos + span.token.size(), QTextCursor::KeepAnchor);
    const QTextCharFormat tokenFormat = tokenCursor.charFormat();
    const QTextBlock block = doc->findBlock(pos);
    if (!block.isValid())
      continue;
    QFont formulaFont = baseFont;
    const int headingLevel = block.blockFormat().headingLevel();
    if (headingLevel > 0 && baseFont.pointSizeF() > 0) {
      const int level = qBound(1, headingLevel, 6) - 1;
      formulaFont.setPointSizeF(baseFont.pointSizeF() * kHeadingScale[level]);
    } else if (tokenFormat.fontPointSize() > 0) {
      formulaFont.setPointSizeF(tokenFormat.fontPointSize());
    }
    QImage image;
    double width = 0, height = 0;
    QString cacheKey;
    if (!svg.isEmpty()) {
      const double basePx = formulaBasePx(formulaFont);
      cacheKey = QStringLiteral("%1|%2|%3|%4|%5")
                     .arg(span.display ? 1 : 0)
                     .arg(span.source)
                     .arg(basePx, 0, 'g', 17)
                     .arg(occurrence.standalone ? 1 : 0)
                     .arg(static_cast<qulonglong>(textColor.rgba()));
      const auto cached = imageCache.entries.constFind(cacheKey);
      if (cached != imageCache.entries.constEnd()) {
        image = cached.value().image;
        width = cached.value().width;
        height = cached.value().height;
      } else {
        CachedFormulaImage computed;
        if (rasterizeFormulaImage(span, basePx, textColor, svg,
                                  occurrence.standalone, &computed.image,
                                  &computed.width, &computed.height)) {
          const qsizetype bytes = computed.image.sizeInBytes();
          if (imageCache.entries.size() >= kMaxFormulaImageCacheEntries ||
              imageCache.bytes + bytes > kMaxFormulaImageCacheBytes) {
            imageCache.entries.clear();
            imageCache.bytes = 0;
          }
          imageCache.entries.insert(cacheKey, computed);
          imageCache.bytes += bytes;
          image = computed.image;
          width = computed.width;
          height = computed.height;
        }
      }
      if (!image.isNull() && !billedFormulaImages.contains(cacheKey)) {
        const qsizetype bytes = image.sizeInBytes();
        if (previewRasterBytes + bytes > kMaxPreviewFormulaRasterBytes) {
          image = QImage();
        } else {
          previewRasterBytes += bytes;
          billedFormulaImages.insert(cacheKey);
        }
      }
    }
    edit.setPosition(pos);
    edit.setPosition(pos + span.token.size(), QTextCursor::KeepAnchor);
    if (image.isNull()) {
      QTextCharFormat literalFormat = tokenFormat;
      if (mode == FormulaMode::Deferred) {
        // Keep the literal source visible now, but mark it so later formula
        // result chunks can replace exactly this run without rebuilding the
        // whole document.
        literalFormat.setProperty(PreviewMeta::FormulaSpan,
                                  occurrence.spanIndex);
        literalFormat.setProperty(
            PreviewMeta::FormulaRequest,
            spanRequest.at(occurrence.spanIndex));
        literalFormat.setProperty(PreviewMeta::FormulaStandalone,
                                  occurrence.standalone);
      }
      edit.insertText(span.display ? QStringLiteral("$$") + span.source +
                                          QStringLiteral("$$")
                                    : QStringLiteral("$") + span.source +
                                          QStringLiteral("$"),
                      literalFormat);
      continue;
    }
    const QString name = formulaNamePrefix + QString::number(serial++);
    addPreviewImageResource(doc, QUrl(name), image);
    QTextImageFormat format;
    format.merge(tokenFormat);
    format.setName(name);
    format.setWidth(width);
    format.setHeight(height);
    // Every rendered formula keeps its unzoomed size as the immutable base so
    // document zoom scales body formulas as well as table formulas.
    format.setProperty(PreviewMeta::FormulaBaseWidth, width);
    format.setProperty(PreviewMeta::FormulaBaseHeight, height);
    if (!occurrence.standalone) {
      format.setVerticalAlignment(QTextCharFormat::AlignMiddle);
      format.setProperty(PreviewMeta::FormulaImage, true);
    }
    edit.insertImage(format);
    if (stats)
      ++stats->renderedFormulaCount;
    if (occurrence.standalone) {
      const QTextBlock updated = doc->findBlock(pos);
      QTextBlockFormat blockFormat = updated.blockFormat();
      blockFormat.setAlignment(Qt::AlignHCenter);
      edit.setPosition(updated.position());
      edit.setBlockFormat(blockFormat);
    }
  }
  edit.endEditBlock();
}

void markFormulaTables(QTextDocument *doc) {
  for (QTextTable *table : Markdown::tables(doc)) {
    bool hasFormula = false;
    for (int row = 0; row < table->rows() && !hasFormula; ++row) {
      for (int col = 0; col < table->columns() && !hasFormula; ++col) {
        const QTextTableCell cell = table->cellAt(row, col);
        if (!cell.isValid() || cell.row() != row || cell.column() != col)
          continue;
        QTextBlock block = cell.firstCursorPosition().block();
        const QTextBlock last = cell.lastCursorPosition().block();
        for (; block.isValid() && !hasFormula; block = block.next()) {
          for (auto it = block.begin(); !it.atEnd(); ++it) {
            if (PreviewMeta::hasFormulaBase(it.fragment().charFormat())) {
              hasFormula = true;
              break;
            }
          }
          if (block == last)
            break;
        }
      }
    }
    if (!hasFormula)
      continue;
    QTextTableFormat format = table->format();
    format.setProperty(PreviewMeta::FormulaTable, true);
    table->setFormat(format);
  }
}

void resolvePreviewImages(QTextDocument *doc, const QString &imageRoot,
                          ExternalPreviewStats *stats = nullptr) {
  struct Fix {
    int position = 0;
    QTextImageFormat format;
    bool remove = false;
  };
  QList<Fix> fixes;
  int validCount = 0;
  qsizetype decodedBytes = 0;
  QHash<QString, QImage> decodedByPath;
  for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const QTextFragment fragment = it.fragment();
      const QTextCharFormat charFormat = fragment.charFormat();
      if (!charFormat.isImageFormat())
        continue;
      QTextImageFormat imageFormat = charFormat.toImageFormat();
      const QString name = imageFormat.name();
      if (PreviewMeta::hasFormulaBase(imageFormat))
        continue;
      Fix fix;
      fix.position = fragment.position();
      fix.format = imageFormat;
      if (validCount >= Markdown::kMaxPreviewImages) {
        fix.remove = true;
        fixes.append(fix);
        continue;
      }
      const QString file = resolveExternalDocumentImage(imageRoot, name);
      if (file.isEmpty()) {
        fix.remove = true;
        fixes.append(fix);
        continue;
      }
      QImage image;
      const auto cached = decodedByPath.constFind(file);
      if (cached != decodedByPath.constEnd()) {
        image = cached.value();
      } else {
        // Reject images whose declared size alone would exceed the remaining
        // decoded budget before allocating pixels for them.
        QImageReader reader(file);
        const QSize declared = reader.size();
        if (declared.isValid()) {
          if (!Markdown::storedImageSizeWithinBounds(declared.width(),
                                                     declared.height())) {
            fix.remove = true;
            fixes.append(fix);
            continue;
          }
          const qint64 estimated =
              qint64(declared.width()) * declared.height() * 4;
          if (estimated > 0 &&
              qint64(decodedBytes) + estimated > kMaxPreviewImageBytes) {
            fix.remove = true;
            fixes.append(fix);
            continue;
          }
        }
        if (!decodeBoundedImageFile(file, false, image) || image.isNull()) {
          fix.remove = true;
          fixes.append(fix);
          continue;
        }
        const qsizetype bytes = image.sizeInBytes();
        if (decodedBytes + bytes > kMaxPreviewImageBytes) {
          fix.remove = true;
          fixes.append(fix);
          continue;
        }
        decodedBytes += bytes;
        decodedByPath.insert(file, image);
      }
      ++validCount;
      addPreviewImageResource(doc, QUrl(name), image);
      double w = imageFormat.width();
      double h = imageFormat.height();
      const bool hasWidth = std::isfinite(w) && w > 0;
      const bool hasHeight = std::isfinite(h) && h > 0;
      const QSizeF natural = image.deviceIndependentSize();
      if (!(natural.width() > 0 && natural.height() > 0)) {
        fix.remove = true;
        fixes.append(fix);
        continue;
      }
      if (!hasWidth && !hasHeight) {
        w = natural.width();
        h = natural.height();
      } else if (hasWidth && !hasHeight) {
        h = w * natural.height() / natural.width();
      } else if (hasHeight && !hasWidth) {
        w = h * natural.width() / natural.height();
      }
      if (!Markdown::storedImageSizeWithinBounds(w, h)) {
        fix.remove = true;
        fixes.append(fix);
        continue;
      }
      imageFormat.setWidth(w);
      imageFormat.setHeight(h);
      // Record the unzoomed display size so Editor::applyDocumentZoom can
      // scale relative preview images without an assets/-only lookup.
      imageFormat.setProperty(ZoomMeta::ImageWidth, w);
      imageFormat.setProperty(ZoomMeta::ImageHeight, h);
      imageFormat.clearProperty(ZoomMeta::NaturalImage);
      fix.format = imageFormat;
      fixes.append(fix);
    }
  }
  if (stats) {
    for (const Fix &fix : fixes)
      if (fix.remove)
        ++stats->removedImageCount;
  }
  if (fixes.isEmpty())
    return;
  QTextCursor cursor(doc);
  cursor.beginEditBlock();
  for (int i = fixes.size() - 1; i >= 0; --i) {
    const Fix &fix = fixes.at(i);
    if (fix.position < 0 || fix.position + 1 > doc->characterCount())
      continue;
    cursor.setPosition(fix.position);
    cursor.setPosition(fix.position + 1, QTextCursor::KeepAnchor);
    if (fix.remove)
      cursor.removeSelectedText();
    else
      cursor.setCharFormat(fix.format);
  }
  cursor.endEditBlock();
}

void renderPreviewImpl(
    QTextDocument *doc, const QString &markdown, const QString &imageRoot,
    const QFont &baseFont, const QColor &textColor, const QBrush &borderBrush,
    ExternalPreviewStats *stats, FormulaMode mode,
    const QList<QPair<QString, bool>> &providedRequests,
    const QVector<QString> &providedResults,
    QList<QPair<QString, bool>> *pendingRequests) {
  if (stats)
    *stats = ExternalPreviewStats{};
  if (pendingRequests)
    pendingRequests->clear();
  if (!doc)
    return;
  LayoutSuspension layout(doc);
  QString placeholderText;
  QList<MathSpan> spans;
  bool limitReached = false;
  extractMathSpans(markdown, &placeholderText, &spans, &limitReached);
  if (stats) {
    stats->formulaCount = spans.size();
    stats->formulaLimitReached = limitReached;
  }
  Markdown::readPreview(doc, placeholderText, imageRoot, borderBrush,
                        stats ? &stats->removedImageCount : nullptr);
  replaceFormulaTokens(doc, spans, baseFont, textColor, stats, mode,
                       providedRequests, providedResults, pendingRequests);
  markFormulaTables(doc);
  resolvePreviewImages(doc, imageRoot, stats);
}

} // namespace

void buildExternalMarkdownPreview(QTextDocument *doc, const QString &markdown,
                                  const QString &imageRoot,
                                  const QFont &baseFont,
                                  const QColor &textColor,
                                  const QBrush &borderBrush,
                                  ExternalPreviewStats *stats) {
  renderPreviewImpl(doc, markdown, imageRoot, baseFont, textColor, borderBrush,
                    stats, FormulaMode::Sync, {}, {}, nullptr);
}

void buildExternalMarkdownPreviewDeferred(
    QTextDocument *doc, const QString &markdown, const QString &imageRoot,
    const QFont &baseFont, const QColor &textColor, const QBrush &borderBrush,
    ExternalPreviewStats *stats,
    QList<QPair<QString, bool>> *pendingRequests) {
  renderPreviewImpl(doc, markdown, imageRoot, baseFont, textColor, borderBrush,
                    stats, FormulaMode::Deferred, {}, {}, pendingRequests);
}

void buildExternalMarkdownPreviewWithResults(
    QTextDocument *doc, const QString &markdown, const QString &imageRoot,
    const QFont &baseFont, const QColor &textColor, const QBrush &borderBrush,
    ExternalPreviewStats *stats,
    const QList<QPair<QString, bool>> &requests,
    const QVector<QString> &results) {
  renderPreviewImpl(doc, markdown, imageRoot, baseFont, textColor, borderBrush,
                    stats, FormulaMode::PreRendered, requests, results,
                    nullptr);
}

bool buildExternalMarkdownOutputDocument(
    QTextDocument *doc, const QString &markdown, const QString &imageRoot,
    const QFont &baseFont, const QColor &textColor, const QBrush &borderBrush,
    ExternalPreviewStats *stats) {
  if (!doc)
    return false;
  doc->setDefaultFont(baseFont);
  buildExternalMarkdownPreview(doc, markdown, imageRoot, baseFont, textColor,
                               borderBrush, stats);
  {
    LayoutSuspension layout(doc);
    // Match the live preview's derived layout (print/export always uses a
    // light code-block background rather than the editor theme palette).
    const QColor codeBackground(QStringLiteral("#edf1f6"));
    const double baseSize =
        baseFont.pointSizeF() > 0 ? baseFont.pointSizeF() : 11.0;
    Markdown::normalizeParagraphFormatting(doc, codeBackground);
    Markdown::normalizeHeadingSizes(doc, baseSize);
    Markdown::normalizeCodeBlockFormatting(doc, codeBackground);
    Markdown::normalizeImageParagraphFormatting(doc);
    // Keep preview fonts (including AutoFamily script splits), formulas and
    // validated external images; remove only runtime display state that would
    // otherwise bake the current viewport fit into the printed page.
    Markdown::stripMonoSpacing(doc);
    Markdown::restoreTableWidths(doc);
    Markdown::restoreImageSizes(doc);
    Markdown::stripZoomState(doc);
    doc->setIndentWidth(Markdown::listIndentWidth(doc));
  }
  return true;
}

void applyExternalPreviewCodeFont(QTextDocument *doc,
                                  const QStringList &codeFamilies) {
  if (!doc)
    return;
  QStringList families = codeFamilies;
  families.removeAll(QString());
  if (families.isEmpty()) {
    const QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    families = fixed.families();
    if (families.isEmpty() && !fixed.family().isEmpty())
      families << fixed.family();
  }
  if (families.isEmpty())
    return;

  struct FragmentChange {
    int from = 0;
    int to = 0;
    QTextCharFormat format;
  };
  struct BlockChange {
    int position = 0;
    QTextCharFormat format;
  };
  QList<FragmentChange> fragments;
  QList<BlockChange> blocks;
  auto codeFormat = [&](QTextCharFormat format) {
    format.setFontFamilies(families);
    format.setFontFixedPitch(true);
    format.setFontStyleHint(QFont::Monospace);
    format.clearProperty(QTextFormat::FontFamily);
    return format;
  };
  for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
    if (Markdown::code(block)) {
      const QTextCharFormat blockFormat = block.charFormat();
      const QTextCharFormat wanted = codeFormat(blockFormat);
      if (wanted != blockFormat)
        blocks.append({block.position(), wanted});
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment fragment = it.fragment();
        const QTextCharFormat format = fragment.charFormat();
        if (format.isImageFormat())
          continue;
        const QTextCharFormat updated = codeFormat(format);
        if (updated != format)
          fragments.append({fragment.position(),
                            fragment.position() + fragment.length(), updated});
      }
      continue;
    }
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const QTextFragment fragment = it.fragment();
      const QTextCharFormat format = fragment.charFormat();
      if (format.isImageFormat() || !format.fontFixedPitch())
        continue;
      const QTextCharFormat updated = codeFormat(format);
      if (updated != format)
        fragments.append({fragment.position(),
                          fragment.position() + fragment.length(), updated});
    }
  }
  if (fragments.isEmpty() && blocks.isEmpty())
    return;
  LayoutSuspension layout(doc);
  QTextCursor edit(doc);
  edit.beginEditBlock();
  for (const FragmentChange &change : fragments) {
    edit.setPosition(change.from);
    edit.setPosition(change.to, QTextCursor::KeepAnchor);
    edit.setCharFormat(change.format);
  }
  for (const BlockChange &change : blocks) {
    edit.setPosition(change.position);
    edit.setBlockCharFormat(change.format);
  }
  edit.endEditBlock();
}

bool applyExternalPreviewFormulaResults(
    QTextDocument *doc, const QFont &baseFont, const QColor &textColor,
    double zoomFactor, const QList<QPair<QString, bool>> &requests,
    const QHash<int, QString> &renderedSvgs,
    ExternalPreviewFormulaState *state, ExternalPreviewStats *stats,
    bool *touchedTable) {
  if (!doc || !state)
    return false;
  if (!std::isfinite(zoomFactor) || zoomFactor <= 0.01)
    zoomFactor = 1.0;
  if (state->namePrefix.isEmpty()) {
    state->namePrefix = QStringLiteral("guidance-formula-") +
                        QUuid::createUuid().toString(QUuid::WithoutBraces) +
                        QLatin1Char('-');
  }
  if (touchedTable)
    *touchedTable = false;

  struct Occurrence {
    int position = 0;
    int length = 0;
    int request = -1;
    bool standalone = false;
    QTextCharFormat format;
  };
  QList<Occurrence> occurrences;
  for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const QTextFragment fragment = it.fragment();
      const QTextCharFormat format = fragment.charFormat();
      if (!format.hasProperty(PreviewMeta::FormulaSpan))
        continue;
      const int request = format.property(PreviewMeta::FormulaRequest).toInt();
      if (!renderedSvgs.contains(request))
        continue;
      Occurrence occurrence;
      occurrence.position = fragment.position();
      occurrence.length = fragment.length();
      occurrence.request = request;
      occurrence.standalone =
          format.property(PreviewMeta::FormulaStandalone).toBool();
      occurrence.format = format;
      occurrences.append(occurrence);
    }
  }
  if (occurrences.isEmpty())
    return false;

  bool insertedAny = false;
  bool tableTouched = false;
  LayoutSuspension layout(doc);
  QTextCursor edit(doc);
  edit.beginEditBlock();
  auto &imageCache = formulaImageCache();
  for (int oi = occurrences.size() - 1; oi >= 0; --oi) {
    const Occurrence &occurrence = occurrences.at(oi);
    const QString svg = renderedSvgs.value(occurrence.request);
    const auto request = requests.value(occurrence.request);
    const QString source = request.first;
    const bool display = request.second;
    QTextCharFormat literalFormat = occurrence.format;
    literalFormat.clearProperty(PreviewMeta::FormulaSpan);
    literalFormat.clearProperty(PreviewMeta::FormulaRequest);
    literalFormat.clearProperty(PreviewMeta::FormulaStandalone);
    if (svg.isEmpty() || source.isEmpty()) {
      // Failed/timed-out requests keep their literal source and lose the
      // pending marker so later chunks do not scan them again.
      edit.setPosition(occurrence.position);
      edit.setPosition(occurrence.position + occurrence.length,
                       QTextCursor::KeepAnchor);
      edit.setCharFormat(literalFormat);
      continue;
    }

    QTextCursor owner(doc);
    owner.setPosition(occurrence.position);
    const QTextBlock block = owner.block();
    if (!block.isValid())
      continue;
    if (owner.currentTable())
      tableTouched = true;
    QFont formulaFont = baseFont;
    const int headingLevel = block.blockFormat().headingLevel();
    if (headingLevel > 0 && baseFont.pointSizeF() > 0) {
      const int level = qBound(1, headingLevel, 6) - 1;
      formulaFont.setPointSizeF(baseFont.pointSizeF() * kHeadingScale[level]);
    } else {
      const double logicalSize = ZoomMeta::basePointSize(occurrence.format);
      if (logicalSize > 0)
        formulaFont.setPointSizeF(logicalSize);
    }
    const double basePx = formulaBasePx(formulaFont);
    const QString cacheKey =
        QStringLiteral("%1|%2|%3|%4|%5")
            .arg(display ? 1 : 0)
            .arg(source)
            .arg(basePx, 0, 'g', 17)
            .arg(occurrence.standalone ? 1 : 0)
            .arg(static_cast<qulonglong>(textColor.rgba()));
    QImage image;
    double width = 0, height = 0;
    const auto cached = imageCache.entries.constFind(cacheKey);
    if (cached != imageCache.entries.constEnd()) {
      image = cached.value().image;
      width = cached.value().width;
      height = cached.value().height;
    } else {
      CachedFormulaImage computed;
      MathSpan rasterSpan;
      rasterSpan.source = source;
      rasterSpan.display = display;
      if (rasterizeFormulaImage(rasterSpan, basePx, textColor, svg,
                                occurrence.standalone, &computed.image,
                                &computed.width, &computed.height)) {
        const qsizetype bytes = computed.image.sizeInBytes();
        if (imageCache.entries.size() >= kMaxFormulaImageCacheEntries ||
            imageCache.bytes + bytes > kMaxFormulaImageCacheBytes) {
          imageCache.entries.clear();
          imageCache.bytes = 0;
        }
        imageCache.entries.insert(cacheKey, computed);
        imageCache.bytes += bytes;
        image = computed.image;
        width = computed.width;
        height = computed.height;
      }
    }
    if (!image.isNull() && !state->billedImages.contains(cacheKey)) {
      const qsizetype bytes = image.sizeInBytes();
      if (state->rasterBytes + bytes > kMaxPreviewFormulaRasterBytes) {
        image = QImage();
      } else {
        state->rasterBytes += bytes;
        state->billedImages.insert(cacheKey);
      }
    }
    if (image.isNull()) {
      edit.setPosition(occurrence.position);
      edit.setPosition(occurrence.position + occurrence.length,
                       QTextCursor::KeepAnchor);
      edit.setCharFormat(literalFormat);
      continue;
    }

    const QString name =
        state->namePrefix + QString::number(state->nextSerial++);
    addPreviewImageResource(doc, QUrl(name), image);
    QTextImageFormat format;
    format.merge(occurrence.format);
    format.clearProperty(PreviewMeta::FormulaSpan);
    format.clearProperty(PreviewMeta::FormulaRequest);
    format.clearProperty(PreviewMeta::FormulaStandalone);
    format.setName(name);
    format.setWidth(width * zoomFactor);
    format.setHeight(height * zoomFactor);
    format.setProperty(PreviewMeta::FormulaBaseWidth, width);
    format.setProperty(PreviewMeta::FormulaBaseHeight, height);
    if (!occurrence.standalone) {
      format.setVerticalAlignment(QTextCharFormat::AlignMiddle);
      format.setProperty(PreviewMeta::FormulaImage, true);
    }
    edit.setPosition(occurrence.position);
    edit.setPosition(occurrence.position + occurrence.length,
                     QTextCursor::KeepAnchor);
    edit.insertImage(format);
    if (stats)
      ++stats->renderedFormulaCount;
    insertedAny = true;
    if (occurrence.standalone) {
      const QTextBlock updated = doc->findBlock(occurrence.position);
      if (updated.isValid()) {
        QTextBlockFormat blockFormat = updated.blockFormat();
        blockFormat.setAlignment(Qt::AlignHCenter);
        blockFormat.setLineHeight(Markdown::kImageLineHeightPercent,
                                  QTextBlockFormat::ProportionalHeight);
        blockFormat.setProperty(BlockMeta::ImageLineHeight, true);
        edit.setPosition(updated.position());
        edit.setBlockFormat(blockFormat);
      }
    }
  }
  edit.endEditBlock();
  if (tableTouched)
    markFormulaTables(doc);
  if (touchedTable)
    *touchedTable = tableTouched;
  return insertedAny;
}
