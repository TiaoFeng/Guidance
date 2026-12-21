#include "external_preview.h"
#include "formula_renderer.h"
#include "image_utils.h"
#include "markdown.h"
#include <QFontMetricsF>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QRegularExpression>
#include <QSvgRenderer>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextImageFormat>
#include <QUrl>
#include <cmath>

namespace {

// High safety budgets for pathological input; normal documents (including
// long lab reports with ~1000 formulas) stay far below these limits.
constexpr int kMaxPreviewFormulas = 5000;
constexpr qsizetype kMaxTotalFormulaSourceChars = 512 * 1024;
constexpr int kMaxFormulaSourceLength = 8192;
constexpr int kMaxFormulaImageCacheEntries = 2048;
constexpr int kMaxPreviewImages = 256;
constexpr double kMaxFormulaDisplayWidth = 640.0;
// Same level sizes as Editor::headingSize().
constexpr double kHeadingScale[6] = {2.0, 1.6, 1.35, 1.2, 1.1, 1.0};

struct CachedFormulaImage {
  QImage image;
  double width = 0;
  double height = 0;
};

QHash<QString, CachedFormulaImage> &formulaImageCache() {
  static QHash<QString, CachedFormulaImage> cache;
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

QString stripOptionalCarriageReturn(QStringView line) {
  if (line.endsWith(QLatin1Char('\r')))
    line.chop(1);
  return line.toString();
}

struct FenceState {
  bool inFence = false;
  QChar marker;
  int length = 0;
};

// Return true when a complete line at [start, end) is code and was copied
// verbatim (including its newline); *next receives the index after it.
bool copyCodeLine(const QString &markdown, int start, int end, FenceState *fence,
                  QString *out, int *next) {
  const QString line = stripOptionalCarriageReturn(
      QStringView(markdown).mid(start, end - start));
  int pos = 0;
  while (pos < line.size() && pos < 3 && line.at(pos) == QLatin1Char(' '))
    ++pos;
  if (fence->inFence) {
    if (pos < line.size() && line.at(pos) == fence->marker) {
      int run = 0;
      while (pos + run < line.size() && line.at(pos + run) == fence->marker)
        ++run;
      const QString rest = line.mid(pos + run).trimmed();
      if (run >= fence->length && rest.isEmpty())
        fence->inFence = false;
    }
    *out += QStringView(markdown).mid(start, end - start);
    *out += QLatin1Char('\n');
    *next = end < markdown.size() ? end + 1 : end;
    return true;
  }
  if (pos < line.size() &&
      (line.at(pos) == QLatin1Char('`') || line.at(pos) == QLatin1Char('~'))) {
    const QChar marker = line.at(pos);
    int run = 0;
    while (pos + run < line.size() && line.at(pos + run) == marker)
      ++run;
    if (run >= 3) {
      fence->inFence = true;
      fence->marker = marker;
      fence->length = run;
      *out += QStringView(markdown).mid(start, end - start);
      *out += QLatin1Char('\n');
      *next = end < markdown.size() ? end + 1 : end;
      return true;
    }
  }
  if (line.startsWith(QLatin1String("    ")) ||
      line.startsWith(QLatin1Char('\t'))) {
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
  FenceState fence;
  while (i < n) {
    if (i == 0 || markdown.at(i - 1) == QLatin1Char('\n')) {
      int end = markdown.indexOf(QLatin1Char('\n'), i);
      if (end < 0)
        end = n;
      int next = i;
      if (copyCodeLine(markdown, i, end, &fence, &out, &next)) {
        i = next;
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
        if (closeRun == run) {
          close = candidate + closeRun;
          break;
        }
        search = candidate + closeRun;
      }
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
        int search = i + 2;
        int close = -1;
        while (search + 1 < n) {
          const int candidate = markdown.indexOf(QLatin1String("$$"), search);
          if (candidate < 0)
            break;
          if (!isEscapedAt(markdown, candidate)) {
            close = candidate;
            break;
          }
          search = candidate + 2;
        }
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
        int lineEnd = markdown.indexOf(QLatin1Char('\n'), i);
        if (lineEnd < 0)
          lineEnd = n;
        int close = -1;
        for (int j = i + 1; j < lineEnd; ++j) {
          if (markdown.at(j) != QLatin1Char('$') ||
              markdown.at(j - 1).isSpace() || isEscapedAt(markdown, j))
            continue;
          if (j + 1 < lineEnd && markdown.at(j + 1).isDigit())
            continue;
          close = j;
          break;
        }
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
  const int pixelW = qMax(1, int(std::ceil(w * 2.0)));
  const int pixelH = qMax(1, int(std::ceil(h * 2.0)));
  if (pixelW > 8192 || pixelH > 8192)
    return false;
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
                          ExternalPreviewStats *stats) {
  if (spans.isEmpty())
    return;
  // Render all unique formulas in one parallel batch before touching the
  // document; repeated formulas reuse the cached SVG and rasterized image.
  QList<QPair<QString, bool>> requests;
  QVector<int> spanRequest(spans.size(), -1);
  QHash<QString, int> requestIndex;
  for (int i = 0; i < spans.size(); ++i) {
    const QString key =
        QString(spans.at(i).display ? QStringLiteral("D\n")
                                    : QStringLiteral("I\n")) +
        spans.at(i).source;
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
  const QVector<QString> renderedSvgs = FormulaRenderer::renderBatch(requests);
  int serial = 0;
  auto &imageCache = formulaImageCache();
  for (int spanIndex = 0; spanIndex < spans.size(); ++spanIndex) {
    const MathSpan &span = spans.at(spanIndex);
    const QString svg = renderedSvgs.value(spanRequest.at(spanIndex));
    int from = 0;
    for (;;) {
      const QTextCursor found = doc->find(span.token, from);
      if (found.isNull() || !found.hasSelection())
        break;
      const int pos = found.selectionStart();
      const QTextBlock block = doc->findBlock(pos);
      const bool standalone =
          span.display && block.text().trimmed() == span.token;
      QTextCursor location(doc);
      location.setPosition(pos);
      QTextTable *containingTable = location.currentTable();
      // Only top-level tables are fitted by the preview layout pass; nested
      // tables keep the generic image behaviour instead of holding an
      // unmanaged formula base.
      const bool inTable = containingTable &&
                           containingTable->parentFrame() == doc->rootFrame();
      QFont formulaFont = baseFont;
      const int headingLevel = block.blockFormat().headingLevel();
      if (headingLevel > 0 && baseFont.pointSizeF() > 0) {
        const int level = qBound(1, headingLevel, 6) - 1;
        formulaFont.setPointSizeF(baseFont.pointSizeF() *
                                  kHeadingScale[level]);
      } else if (found.charFormat().fontPointSize() > 0) {
        formulaFont.setPointSizeF(found.charFormat().fontPointSize());
      }
      QImage image;
      double width = 0, height = 0;
      if (!svg.isEmpty()) {
        const double basePx = formulaBasePx(formulaFont);
        const QString cacheKey =
            QStringLiteral("%1|%2|%3|%4|%5")
                .arg(span.display ? 1 : 0)
                .arg(span.source)
                .arg(basePx, 0, 'g', 17)
                .arg(standalone ? 1 : 0)
                .arg(static_cast<qulonglong>(textColor.rgba()));
        const auto cached = imageCache.constFind(cacheKey);
        if (cached != imageCache.constEnd()) {
          image = cached.value().image;
          width = cached.value().width;
          height = cached.value().height;
        } else {
          CachedFormulaImage computed;
          if (rasterizeFormulaImage(span, basePx, textColor, svg, standalone,
                                    &computed.image, &computed.width,
                                    &computed.height)) {
            if (imageCache.size() >= kMaxFormulaImageCacheEntries)
              imageCache.clear();
            imageCache.insert(cacheKey, computed);
            image = computed.image;
            width = computed.width;
            height = computed.height;
          }
        }
      }
      QTextCursor edit(doc);
      edit.setPosition(pos);
      edit.setPosition(pos + span.token.size(), QTextCursor::KeepAnchor);
      if (image.isNull()) {
        edit.insertText(span.display ? QStringLiteral("$$") + span.source +
                                            QStringLiteral("$$")
                                      : QStringLiteral("$") + span.source +
                                            QStringLiteral("$"),
                        QTextCharFormat());
        from = pos + 1;
        continue;
      }
      const QString name =
          QStringLiteral("guidance-formula-%1").arg(serial++);
      addPreviewImageResource(doc, QUrl(name), image);
      QTextImageFormat format;
      format.setName(name);
      format.setWidth(width);
      format.setHeight(height);
      if (inTable) {
        format.setProperty(PreviewMeta::FormulaBaseWidth, width);
        format.setProperty(PreviewMeta::FormulaBaseHeight, height);
      }
      if (!standalone) {
        format.setVerticalAlignment(QTextCharFormat::AlignMiddle);
        format.setProperty(PreviewMeta::FormulaImage, true);
      }
      edit.insertImage(format);
      if (stats)
        ++stats->renderedFormulaCount;
      if (standalone) {
        const QTextBlock updated = doc->findBlock(pos);
        QTextBlockFormat blockFormat = updated.blockFormat();
        blockFormat.setAlignment(Qt::AlignHCenter);
        QTextCursor apply(doc);
        apply.setPosition(updated.position());
        apply.setBlockFormat(blockFormat);
      }
      from = pos + 1;
    }
  }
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

void resolvePreviewImages(QTextDocument *doc, const QString &imageRoot) {
  struct Fix {
    int position = 0;
    QTextImageFormat format;
    bool remove = false;
  };
  QList<Fix> fixes;
  int validCount = 0;
  for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const QTextFragment fragment = it.fragment();
      const QTextCharFormat charFormat = fragment.charFormat();
      if (!charFormat.isImageFormat())
        continue;
      QTextImageFormat imageFormat = charFormat.toImageFormat();
      const QString name = imageFormat.name();
      if (name.startsWith(QLatin1String("guidance-formula-")))
        continue;
      Fix fix;
      fix.position = fragment.position();
      fix.format = imageFormat;
      if (validCount >= kMaxPreviewImages) {
        fix.remove = true;
        fixes.append(fix);
        continue;
      }
      const QString file = resolveExternalDocumentImage(imageRoot, name);
      QImage image;
      if (file.isEmpty() || !decodeBoundedImageFile(file, false, image)) {
        fix.remove = true;
        fixes.append(fix);
        continue;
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
      fix.format = imageFormat;
      fixes.append(fix);
    }
  }
  for (int i = fixes.size() - 1; i >= 0; --i) {
    const Fix &fix = fixes.at(i);
    if (fix.position < 0 || fix.position + 1 > doc->characterCount())
      continue;
    QTextCursor cursor(doc);
    cursor.setPosition(fix.position);
    cursor.setPosition(fix.position + 1, QTextCursor::KeepAnchor);
    if (fix.remove)
      cursor.removeSelectedText();
    else
      cursor.setCharFormat(fix.format);
  }
}

} // namespace

void buildExternalMarkdownPreview(QTextDocument *doc, const QString &markdown,
                                  const QString &imageRoot,
                                  const QFont &baseFont,
                                  const QColor &textColor,
                                  const QBrush &borderBrush,
                                  ExternalPreviewStats *stats) {
  if (stats)
    *stats = ExternalPreviewStats{};
  if (!doc)
    return;
  QString placeholderText;
  QList<MathSpan> spans;
  bool limitReached = false;
  extractMathSpans(markdown, &placeholderText, &spans, &limitReached);
  if (stats) {
    stats->formulaCount = spans.size();
    stats->formulaLimitReached = limitReached;
  }
  Markdown::readPreview(doc, placeholderText, imageRoot, borderBrush);
  replaceFormulaTokens(doc, spans, baseFont, textColor, stats);
  markFormulaTables(doc);
  resolvePreviewImages(doc, imageRoot);
}
