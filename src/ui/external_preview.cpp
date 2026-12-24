#include "external_preview.h"
#include "formula_renderer.h"
#include "markdown_math.h"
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
#include <QTextEdit>
#include <QTextImageFormat>
#include <QUuid>
#include <QUrl>
#include <cmath>

namespace {
using MarkdownMath::extractMathSpans;
using MarkdownMath::placeholderToken;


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
  QStringList lru;
  qsizetype bytes = 0;
};

FormulaImageCache &formulaImageCache() {
  static FormulaImageCache cache;
  return cache;
}

bool cachedFormulaImage(FormulaImageCache &cache, const QString &key,
                        CachedFormulaImage *out) {
  const auto it = cache.entries.constFind(key);
  if (it == cache.entries.constEnd())
    return false;
  cache.lru.removeAll(key);
  cache.lru.append(key);
  if (out)
    *out = it.value();
  return true;
}

void storeFormulaImage(FormulaImageCache &cache, const QString &key,
                       const CachedFormulaImage &value) {
  if (value.image.isNull())
    return;
  const qsizetype bytes = value.image.sizeInBytes();
  if (bytes > kMaxFormulaImageCacheBytes)
    return;
  const auto existing = cache.entries.find(key);
  if (existing != cache.entries.end()) {
    cache.bytes -= existing.value().image.sizeInBytes();
    cache.entries.erase(existing);
    cache.lru.removeAll(key);
  }
  while (!cache.lru.isEmpty() &&
         (cache.entries.size() >= kMaxFormulaImageCacheEntries ||
          cache.bytes + bytes > kMaxFormulaImageCacheBytes)) {
    const QString oldest = cache.lru.takeFirst();
    const auto it = cache.entries.find(oldest);
    if (it != cache.entries.end()) {
      cache.bytes -= it.value().image.sizeInBytes();
      cache.entries.erase(it);
    }
  }
  cache.entries.insert(key, value);
  cache.lru.append(key);
  cache.bytes += bytes;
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

QString formulaKey(const QString &source, bool display) {
  return (display ? QStringLiteral("D\n") : QStringLiteral("I\n")) + source;
}

enum class FormulaMode { Sync, Deferred };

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

QStringList formulaFontFamilies(const QFont &font) {
  QStringList families = font.families();
  families.removeAll(QString());
  if (families.isEmpty() && !font.family().isEmpty())
    families << font.family();
  return families;
}

QString formulaFontFamiliesKey(const QStringList &families) {
  QString key;
  for (const QString &rawFamily : families) {
    const QString family = rawFamily.trimmed();
    if (family.isEmpty())
      continue;
    if (!key.isEmpty())
      key += QLatin1Char(';');
    key += QString::number(family.size()) + QLatin1Char(':') + family;
  }
  return key;
}

bool formulaBaseSize(const MathSpan &span, double basePx, const QString &svg,
                     bool standalone, double *width, double *height) {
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
  *width = w;
  *height = h;
  return true;
}

// Rasterize directly at the physical pixel size the widget will paint the
// formula image at (logical display size times devicePixelRatio). Qt paints
// document images without SmoothPixmapTransform, so matching the target pixel
// grid is what keeps glyph edges sharp at 1x, fractional and HiDPI scales.
bool rasterizeFormulaImage(const QString &svg, double logicalWidth,
                           double logicalHeight, double pixelRatio,
                           const QColor &textColor,
                           const QStringList &fontFamilies, QImage *image) {
  if (svg.isEmpty() || !image || !std::isfinite(logicalWidth) ||
      !std::isfinite(logicalHeight) || logicalWidth <= 0 ||
      logicalHeight <= 0)
    return false;
  if (!std::isfinite(pixelRatio) || pixelRatio <= 0)
    pixelRatio = 1.0;
  const double maxByDimension =
      qMin((kMaxFormulaRasterDimension - 1.0) / logicalWidth,
           (kMaxFormulaRasterDimension - 1.0) / logicalHeight);
  const double maxByPixels =
      std::sqrt(double(kMaxFormulaRasterPixels) /
                (logicalWidth * logicalHeight));
  const double maxRatio = qMin(maxByDimension, maxByPixels);
  double ratio = pixelRatio;
  if (ratio > maxRatio) {
    // Never drop the formula just because a high-DPI target exceeds the
    // raster budget: cap the scale to what the existing budgets allow.
    // Extremely large formulas that cannot even fit at 1x keep their old
    // graceful literal-source fallback.
    if (maxRatio < qMin(1.0, pixelRatio))
      return false;
    ratio = maxRatio;
  }
  const double rawPixelW = std::round(logicalWidth * ratio);
  const double rawPixelH = std::round(logicalHeight * ratio);
  if (!(std::isfinite(rawPixelW) && std::isfinite(rawPixelH) &&
        rawPixelW >= 1.0 && rawPixelH >= 1.0 &&
        rawPixelW <= kMaxFormulaRasterDimension &&
        rawPixelH <= kMaxFormulaRasterDimension &&
        rawPixelW * rawPixelH <= double(kMaxFormulaRasterPixels)))
    return false;
  QString colored = FormulaRenderer::textFontSubstitutedSvg(svg, fontFamilies);
  colored.replace(QLatin1String("currentColor"), textColor.name());
  QSvgRenderer renderer(colored.toUtf8());
  if (!renderer.isValid())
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
  return true;
}

QString formulaImageCacheKey(const QString &source, bool display,
                             double baseWidth, double baseHeight,
                             double logicalWidth, double logicalHeight,
                             double pixelRatio, const QColor &textColor,
                             const QStringList &fontFamilies) {
  return QStringLiteral("%1|%2|%3|%4|%5|%6|%7|%8|%9")
      .arg(display ? 1 : 0)
      .arg(source)
      .arg(baseWidth, 0, 'g', 17)
      .arg(baseHeight, 0, 'g', 17)
      .arg(logicalWidth, 0, 'g', 17)
      .arg(logicalHeight, 0, 'g', 17)
      .arg(pixelRatio, 0, 'g', 17)
      .arg(static_cast<qulonglong>(textColor.rgba()))
      .arg(formulaFontFamiliesKey(fontFamilies));
}

// Deferred previews show literal TeX until MathJax results arrive. A newline
// inside span.source would split the literal across QTextBlocks, and every
// split fragment inherits the FormulaSpan marker; applying the result would
// then insert the same formula image once per source line. Keep the visible
// placeholder in a single block/fragment while leaving the original source and
// render request untouched.
QString deferredFormulaLiteral(const MathSpan &span) {
  const auto isLineBreak = [](QChar ch) {
    const ushort u = ch.unicode();
    return u == 0x000A || u == 0x000D || u == 0x2028 || u == 0x2029;
  };
  QString source;
  source.reserve(span.source.size());
  bool afterBreak = false;
  for (int i = 0; i < span.source.size(); ++i) {
    const QChar ch = span.source.at(i);
    if (isLineBreak(ch)) {
      afterBreak = true;
      while (i + 1 < span.source.size() &&
             isLineBreak(span.source.at(i + 1)))
        ++i;
      continue;
    }
    if (afterBreak && !ch.isSpace() && !source.endsWith(QLatin1Char(' ')))
      source += QLatin1Char(' ');
    afterBreak = false;
    source += ch;
  }
  const QString delimiter = span.display ? QStringLiteral("$$")
                                         : QStringLiteral("$");
  return delimiter + source + delimiter;
}

void replaceFormulaTokens(QTextDocument *doc, const QList<MathSpan> &spans,
                          const QFont &baseFont, const QColor &textColor,
                          ExternalPreviewStats *stats, FormulaMode mode,
                          double pixelRatio,
                          QList<QPair<QString, bool>> *pendingRequests) {
  if (spans.isEmpty())
    return;
  if (!std::isfinite(pixelRatio) || pixelRatio <= 0.01)
    pixelRatio = 1.0;
  struct TokenOccurrence {
    int position = 0;
    int spanIndex = 0;
    int tableIndex = -1;
    int request = -1;
    bool standalone = false;
  };
  QHash<QTextTable *, int> tableIndices;
  const QList<QTextTable *> tables = Markdown::tables(doc);
  for (int i = 0; i < tables.size(); ++i)
    tableIndices.insert(tables.at(i), i);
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
          match.captured(0) != spans.at(spanIndex).placeholder)
        continue;
      TokenOccurrence occurrence;
      occurrence.position = block.position() + int(match.capturedStart(0));
      occurrence.spanIndex = spanIndex;
      occurrence.standalone =
          spans.at(spanIndex).display &&
          blockText.trimmed() == spans.at(spanIndex).placeholder;
      QTextCursor owner(doc);
      owner.setPosition(occurrence.position);
      if (QTextTable *table = owner.currentTable())
        occurrence.tableIndex = tableIndices.value(table, -1);
      occurrences.append(occurrence);
    }
  }

  // Repeated formulas reuse the cached SVG and rasterized image. Deferred
  // previews scope deduplication to the owning table (or outside any table):
  // a formula table is an atomic layout group, so a shared formula in another
  // table or prose must not apply results into this table piecemeal or pull
  // its offscreen rows into the viewport batch.
  QList<QPair<QString, bool>> requests;
  QHash<QString, int> requestIndex;
  for (TokenOccurrence &occurrence : occurrences) {
    const MathSpan &span = spans.at(occurrence.spanIndex);
    const QString formula = formulaKey(span.source, span.display);
    const QString key =
        mode == FormulaMode::Deferred
            ? QString::number(occurrence.tableIndex) + QLatin1Char('\n') +
                  formula
            : formula;
    const auto it = requestIndex.constFind(key);
    if (it == requestIndex.constEnd()) {
      const int index = requests.size();
      requestIndex.insert(key, index);
      requests.append(qMakePair(span.source, span.display));
      occurrence.request = index;
    } else {
      occurrence.request = it.value();
    }
  }
  QVector<QString> renderedSvgs(requests.size());
  if (mode == FormulaMode::Sync) {
    renderedSvgs = FormulaRenderer::renderBatch(requests);
  } else if (mode == FormulaMode::Deferred && pendingRequests) {
    *pendingRequests = requests;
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
    const QString svg = renderedSvgs.value(occurrence.request);
    QTextCursor tokenCursor(doc);
    tokenCursor.setPosition(pos);
    tokenCursor.setPosition(pos + span.placeholder.size(), QTextCursor::KeepAnchor);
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
      const QStringList fontFamilies = formulaFontFamilies(formulaFont);
      double baseWidth = 0, baseHeight = 0;
      if (formulaBaseSize(span, basePx, svg, occurrence.standalone,
                          &baseWidth, &baseHeight)) {
        const double logicalWidth =
            qMax(1.0, double(qRound(baseWidth)));
        const double logicalHeight =
            qMax(1.0, double(qRound(baseHeight)));
        cacheKey = formulaImageCacheKey(
            span.source, span.display, baseWidth, baseHeight, logicalWidth,
            logicalHeight, pixelRatio, textColor, fontFamilies);
        CachedFormulaImage cachedValue;
        if (cachedFormulaImage(imageCache, cacheKey, &cachedValue)) {
          image = cachedValue.image;
          width = baseWidth;
          height = baseHeight;
        } else {
          CachedFormulaImage computed;
          computed.width = baseWidth;
          computed.height = baseHeight;
          if (rasterizeFormulaImage(svg, logicalWidth, logicalHeight,
                                    pixelRatio, textColor, fontFamilies,
                                    &computed.image)) {
            storeFormulaImage(imageCache, cacheKey, computed);
            image = computed.image;
            width = baseWidth;
            height = baseHeight;
          }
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
    edit.setPosition(pos + span.placeholder.size(), QTextCursor::KeepAnchor);
    if (image.isNull()) {
      QTextCharFormat literalFormat = tokenFormat;
      literalFormat.setProperty(PreviewMeta::SourceStart, span.start);
      literalFormat.setProperty(PreviewMeta::SourceEnd, span.end);
      if (mode == FormulaMode::Deferred) {
        // Keep the literal source visible now, but mark it so later formula
        // result chunks can replace exactly this run without rebuilding the
        // whole document.
        literalFormat.setProperty(PreviewMeta::FormulaSpan,
                                  occurrence.spanIndex);
        literalFormat.setProperty(PreviewMeta::FormulaRequest,
                                  occurrence.request);
        literalFormat.setProperty(PreviewMeta::FormulaStandalone,
                                  occurrence.standalone);
      }
      const QString literalText =
          mode == FormulaMode::Deferred
              ? deferredFormulaLiteral(span)
              : (span.display ? QStringLiteral("$$") + span.source +
                                    QStringLiteral("$$")
                              : QStringLiteral("$") + span.source +
                                    QStringLiteral("$"));
      edit.insertText(literalText, literalFormat);
      continue;
    }
    const QString name = formulaNamePrefix + QString::number(serial++);
    addPreviewImageResource(doc, QUrl(name), image);
    QTextImageFormat format;
    format.merge(tokenFormat);
    format.setProperty(PreviewMeta::SourceStart, span.start);
    format.setProperty(PreviewMeta::SourceEnd, span.end);
    format.setName(name);
    format.setWidth(width);
    format.setHeight(height);
    // Every rendered formula keeps its unzoomed size as the immutable base so
    // document zoom scales body formulas as well as table formulas.
    format.setProperty(PreviewMeta::FormulaBaseWidth, width);
    format.setProperty(PreviewMeta::FormulaBaseHeight, height);
    format.setProperty(PreviewMeta::FormulaSource, span.source);
    format.setProperty(PreviewMeta::FormulaDisplay, span.display);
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

void markPendingFormulaTables(QTextDocument *doc) {
  for (QTextTable *table : Markdown::tables(doc)) {
    bool pending = false;
    for (int row = 0; row < table->rows() && !pending; ++row) {
      for (int col = 0; col < table->columns() && !pending; ++col) {
        const QTextTableCell cell = table->cellAt(row, col);
        if (!cell.isValid() || cell.row() != row || cell.column() != col)
          continue;
        QTextBlock block = cell.firstCursorPosition().block();
        const QTextBlock last = cell.lastCursorPosition().block();
        for (; block.isValid() && !pending; block = block.next()) {
          for (auto it = block.begin(); !it.atEnd(); ++it) {
            if (it.fragment().charFormat().hasProperty(
                    PreviewMeta::FormulaSpan)) {
              pending = true;
              break;
            }
          }
          if (block == last)
            break;
        }
      }
    }
    if (!pending)
      continue;
    QTextTableFormat format = table->format();
    format.setProperty(PreviewMeta::FormulaTable, true);
    format.setProperty(PreviewMeta::FormulaTablePending, true);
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
    ExternalPreviewStats *stats, FormulaMode mode, double pixelRatio,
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
                       pixelRatio, pendingRequests);
  markFormulaTables(doc);
  if (mode == FormulaMode::Deferred)
    markPendingFormulaTables(doc);
  resolvePreviewImages(doc, imageRoot, stats);
}

} // namespace

bool previewFormulaRangeAtPosition(QTextEdit *view, const QPoint &viewportPos,
                                   int *sourceStart, int *sourceEnd) {
  if (!view || !view->document() || !sourceStart || !sourceEnd)
    return false;
  QTextDocument *doc = view->document();
  const QTextCursor hit = view->cursorForPosition(viewportPos);
  const int position = hit.position();
  const int x = viewportPos.x();
  auto matchBlock = [&](const QTextBlock &block) -> bool {
    if (!block.isValid())
      return false;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const QTextFragment fragment = it.fragment();
      if (!fragment.isValid())
        continue;
      const QTextCharFormat format = fragment.charFormat();
      if (!format.hasProperty(PreviewMeta::SourceStart) ||
          !format.hasProperty(PreviewMeta::SourceEnd))
        continue;
      const int start = fragment.position();
      const int end = start + fragment.length();
      bool hitFragment = position > start && position < end;
      if (!hitFragment && (position == start || position == end)) {
        QTextCursor startCursor(doc);
        startCursor.setPosition(start);
        QTextCursor endCursor(doc);
        endCursor.setPosition(end);
        const QRect startRect = view->cursorRect(startCursor);
        const QRect endRect = view->cursorRect(endCursor);
        const int left = qMin(startRect.x(), endRect.x());
        const int right = qMax(startRect.x(), endRect.x());
        hitFragment = right > left ? (x >= left && x < right)
                                   : qAbs(x - left) <= 1;
      }
      if (!hitFragment)
        continue;
      const int rangeStart = format.property(PreviewMeta::SourceStart).toInt();
      const int rangeEnd = format.property(PreviewMeta::SourceEnd).toInt();
      if (rangeStart > rangeEnd)
        continue;
      *sourceStart = rangeStart;
      *sourceEnd = rangeEnd;
      return true;
    }
    return false;
  };
  const QTextBlock block = hit.block();
  if (matchBlock(block))
    return true;
  if (position == block.position() && block.previous().isValid())
    return matchBlock(block.previous());
  return false;
}

void buildExternalMarkdownPreview(QTextDocument *doc, const QString &markdown,
                                  const QString &imageRoot,
                                  const QFont &baseFont,
                                  const QColor &textColor,
                                  const QBrush &borderBrush,
                                  ExternalPreviewStats *stats,
                                  double pixelRatio) {
  renderPreviewImpl(doc, markdown, imageRoot, baseFont, textColor, borderBrush,
                    stats, FormulaMode::Sync, pixelRatio, nullptr);
}

void buildExternalMarkdownPreviewDeferred(
    QTextDocument *doc, const QString &markdown, const QString &imageRoot,
    const QFont &baseFont, const QColor &textColor, const QBrush &borderBrush,
    ExternalPreviewStats *stats,
    QList<QPair<QString, bool>> *pendingRequests) {
  renderPreviewImpl(doc, markdown, imageRoot, baseFont, textColor, borderBrush,
                    stats, FormulaMode::Deferred, 1.0, pendingRequests);
}

bool buildExternalMarkdownOutputDocument(
    QTextDocument *doc, const QString &markdown, const QString &imageRoot,
    const QFont &baseFont, const QColor &textColor, const QBrush &borderBrush,
    ExternalPreviewStats *stats, int bodyLineHeightPercent,
    double pixelRatio) {
  if (!doc)
    return false;
  doc->setDefaultFont(baseFont);
  buildExternalMarkdownPreview(doc, markdown, imageRoot, baseFont, textColor,
                               borderBrush, stats, pixelRatio);
  {
    LayoutSuspension layout(doc);
    // Match the live preview's derived layout (print/export always uses a
    // light code-block background rather than the editor theme palette).
    const QColor codeBackground(QStringLiteral("#edf1f6"));
    const double baseSize =
        baseFont.pointSizeF() > 0 ? baseFont.pointSizeF() : 11.0;
    Markdown::normalizeParagraphFormatting(doc, codeBackground,
                                           bodyLineHeightPercent);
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
  // The single edit block coalesces the whole pass into one layout update;
  // suspending layout would force a full-document relayout on restore.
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
    double zoomFactor, double pixelRatio,
    const QList<QPair<QString, bool>> &requests,
    const QHash<int, QString> &renderedSvgs,
    ExternalPreviewFormulaState *state, ExternalPreviewStats *stats,
    bool *touchedTable) {
  if (!doc || !state)
    return false;
  if (!std::isfinite(zoomFactor) || zoomFactor <= 0.01)
    zoomFactor = 1.0;
  if (!std::isfinite(pixelRatio) || pixelRatio <= 0.01)
    pixelRatio = 1.0;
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
    int sourceStart = -1;
    int sourceEnd = -1;
    bool standalone = false;
    QTextCharFormat format;
  };
  auto onlyLineBreaksBetween = [doc](int from, int to) {
    if (to <= from)
      return true;
    QTextCursor gap(doc);
    gap.setPosition(from);
    gap.setPosition(to, QTextCursor::KeepAnchor);
    const QString gapText = gap.selectedText();
    for (const QChar ch : gapText) {
      const ushort u = ch.unicode();
      if (u != 0x2028 && u != 0x2029 && !ch.isSpace())
        return false;
    }
    return true;
  };
  QList<Occurrence> occurrences;
  QHash<int, int> occurrenceBySpan;
  for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const QTextFragment fragment = it.fragment();
      const QTextCharFormat format = fragment.charFormat();
      if (!format.hasProperty(PreviewMeta::FormulaSpan))
        continue;
      const int request = format.property(PreviewMeta::FormulaRequest).toInt();
      if (!renderedSvgs.contains(request))
        continue;
      const int spanIndex = format.property(PreviewMeta::FormulaSpan).toInt();
      const int sourceStart =
          format.hasProperty(PreviewMeta::SourceStart)
              ? format.property(PreviewMeta::SourceStart).toInt()
              : -1;
      const int sourceEnd =
          format.hasProperty(PreviewMeta::SourceEnd)
              ? format.property(PreviewMeta::SourceEnd).toInt()
              : -1;
      const auto existing = occurrenceBySpan.constFind(spanIndex);
      if (existing != occurrenceBySpan.constEnd()) {
        Occurrence &previous = occurrences[existing.value()];
        const int fragmentEnd = fragment.position() + fragment.length();
        if (previous.request == request &&
            previous.sourceStart == sourceStart &&
            previous.sourceEnd == sourceEnd &&
            fragment.position() >= previous.position + previous.length &&
            onlyLineBreaksBetween(previous.position + previous.length,
                                  fragment.position())) {
          previous.length = fragmentEnd - previous.position;
          continue;
        }
      }
      Occurrence occurrence;
      occurrence.position = fragment.position();
      occurrence.length = fragment.length();
      occurrence.request = request;
      occurrence.sourceStart = sourceStart;
      occurrence.sourceEnd = sourceEnd;
      occurrence.standalone =
          format.property(PreviewMeta::FormulaStandalone).toBool();
      occurrence.format = format;
      occurrenceBySpan.insert(spanIndex, occurrences.size());
      occurrences.append(occurrence);
    }
  }
  if (occurrences.isEmpty())
    return false;

  bool insertedAny = false;
  bool tableTouched = false;
  // Do not suspend document layout here. Re-enabling layout calls
  // QTextDocument::setLayoutEnabled(true), which relayouts the whole document
  // from the start; on long previews that temporarily swaps the scroll range
  // for a partial/extrapolated size and clamps the user's scroll position.
  // One edit block already coalesces all replacements into a single
  // documentChanged() pass.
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
    const QStringList fontFamilies = formulaFontFamilies(formulaFont);
    QImage image;
    double width = 0, height = 0;
    QString cacheKey;
    MathSpan rasterSpan;
    rasterSpan.source = source;
    rasterSpan.display = display;
    double baseWidth = 0, baseHeight = 0;
    if (formulaBaseSize(rasterSpan, basePx, svg, occurrence.standalone,
                        &baseWidth, &baseHeight)) {
      const double logicalWidth =
          qMax(1.0, double(qRound(baseWidth * zoomFactor)));
      const double logicalHeight =
          qMax(1.0, double(qRound(baseHeight * zoomFactor)));
      cacheKey = formulaImageCacheKey(
          source, display, baseWidth, baseHeight, logicalWidth, logicalHeight,
          pixelRatio, textColor, fontFamilies);
      CachedFormulaImage cachedValue;
      if (cachedFormulaImage(imageCache, cacheKey, &cachedValue)) {
        image = cachedValue.image;
        width = baseWidth;
        height = baseHeight;
      } else {
        CachedFormulaImage computed;
        computed.width = baseWidth;
        computed.height = baseHeight;
        if (rasterizeFormulaImage(svg, logicalWidth, logicalHeight,
                                  pixelRatio, textColor, fontFamilies,
                                  &computed.image)) {
          storeFormulaImage(imageCache, cacheKey, computed);
          image = computed.image;
          width = baseWidth;
          height = baseHeight;
        }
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
    format.setProperty(PreviewMeta::FormulaSource, source);
    format.setProperty(PreviewMeta::FormulaDisplay, display);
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

bool refreshExternalPreviewFormulaImages(
    QTextDocument *doc, const QColor &textColor, double pixelRatio,
    ExternalPreviewFormulaState *state, ExternalPreviewStats *stats,
    bool *touchedTable, const QStringList &fontFamilies) {
  if (touchedTable)
    *touchedTable = false;
  Q_UNUSED(stats);
  if (!doc)
    return false;
  if (!std::isfinite(pixelRatio) || pixelRatio <= 0.01)
    pixelRatio = 1.0;

  struct FormulaImageRef {
    QString name;
    QString source;
    bool display = false;
    double baseWidth = 0;
    double baseHeight = 0;
    double logicalWidth = 0;
    double logicalHeight = 0;
    int request = -1;
  };
  QList<FormulaImageRef> refs;
  QList<QPair<QString, bool>> requests;
  QHash<QString, int> requestIndex;
  auto requestFor = [&](const QString &source, bool display) {
    const QString key = formulaKey(source, display);
    const auto existing = requestIndex.constFind(key);
    if (existing != requestIndex.constEnd())
      return existing.value();
    const int index = requests.size();
    requestIndex.insert(key, index);
    requests.append(qMakePair(source, display));
    return index;
  };
  QSet<QString> seenNames;
  for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const QTextCharFormat format = it.fragment().charFormat();
      if (!format.isImageFormat() || !PreviewMeta::hasFormulaBase(format) ||
          !format.hasProperty(PreviewMeta::FormulaSource))
        continue;
      const QTextImageFormat imageFormat = format.toImageFormat();
      const QString name = imageFormat.name();
      const QString source = format.property(PreviewMeta::FormulaSource).toString();
      if (name.isEmpty() || source.isEmpty() || seenNames.contains(name))
        continue;
      const double baseWidth =
          format.property(PreviewMeta::FormulaBaseWidth).toDouble();
      const double baseHeight =
          format.property(PreviewMeta::FormulaBaseHeight).toDouble();
      if (!(std::isfinite(baseWidth) && std::isfinite(baseHeight) &&
            baseWidth > 0 && baseHeight > 0))
        continue;
      const double logicalWidth =
          std::isfinite(imageFormat.width()) && imageFormat.width() > 0
              ? imageFormat.width()
              : baseWidth;
      const double logicalHeight =
          std::isfinite(imageFormat.height()) && imageFormat.height() > 0
              ? imageFormat.height()
              : baseHeight;
      FormulaImageRef ref;
      ref.name = name;
      ref.source = source;
      ref.display = format.property(PreviewMeta::FormulaDisplay).toBool();
      ref.baseWidth = baseWidth;
      ref.baseHeight = baseHeight;
      ref.logicalWidth = logicalWidth;
      ref.logicalHeight = logicalHeight;
      ref.request = requestFor(source, ref.display);
      seenNames.insert(name);
      refs.append(ref);
    }
  }
  if (refs.isEmpty())
    return false;

  const QVector<QString> svgs = FormulaRenderer::renderBatch(requests);
  QStringList effectiveFamilies = fontFamilies;
  effectiveFamilies.removeAll(QString());
  if (effectiveFamilies.isEmpty()) {
    const QFont defaultFont = doc->defaultFont();
    effectiveFamilies = formulaFontFamilies(defaultFont);
  }
  QList<QPair<QString, QImage>> updates;
  QSet<QString> billedKeys;
  qsizetype newBytes = 0;
  auto &imageCache = formulaImageCache();
  for (const FormulaImageRef &ref : refs) {
    const QString svg = svgs.value(ref.request);
    if (svg.isEmpty())
      continue;
    const double logicalWidth = qMax(1.0, double(qRound(ref.logicalWidth)));
    const double logicalHeight = qMax(1.0, double(qRound(ref.logicalHeight)));
    const QString cacheKey = formulaImageCacheKey(
        ref.source, ref.display, ref.baseWidth, ref.baseHeight, logicalWidth,
        logicalHeight, pixelRatio, textColor, effectiveFamilies);
    QImage image;
    CachedFormulaImage cachedValue;
    if (cachedFormulaImage(imageCache, cacheKey, &cachedValue)) {
      image = cachedValue.image;
    } else {
      CachedFormulaImage computed;
      computed.width = ref.baseWidth;
      computed.height = ref.baseHeight;
      if (rasterizeFormulaImage(svg, logicalWidth, logicalHeight, pixelRatio,
                                textColor, effectiveFamilies,
                                &computed.image)) {
        storeFormulaImage(imageCache, cacheKey, computed);
        image = computed.image;
      }
    }
    if (image.isNull())
      continue;
    if (!billedKeys.contains(cacheKey)) {
      const qsizetype bytes = image.sizeInBytes();
      if (newBytes + bytes > kMaxPreviewFormulaRasterBytes)
        continue;
      newBytes += bytes;
      billedKeys.insert(cacheKey);
    }
    updates.append(qMakePair(ref.name, image));
  }
  if (updates.isEmpty())
    return false;
  for (const auto &update : updates)
    addPreviewImageResource(doc, QUrl(update.first), update.second);
  if (state) {
    state->rasterBytes = newBytes;
    state->billedImages = billedKeys;
  }
  return true;
}
