#include "writing_page.h"
#include "document.h"
#include "image_utils.h"
#include "size_limits.h"
#include "markdown.h"
#include "monometrics.h"
#include "path_utils.h"
#include "preferences.h"
#include "undohistory.h"
#include <QSvgRenderer>
#include <QTextLayout>
#include <QtWidgets>
#include <climits>
#include <cmath>

namespace {
// A column width computed from HTML/QTextLength raw values,
// clamped to the accepted range before any int arithmetic on it.
int boundedTableColumnWidth(double value) {
  if (!std::isfinite(value))
    return 0;
  return qBound(0,
                qRound(qBound(0.0, value,
                              double(Markdown::kMaxTableColumnWidth))),
                Markdown::kMaxTableColumnWidth);
}

double boundedPercentage(double value) {
  if (!std::isfinite(value))
    return 0.0;
  return qBound(0.0, value, 100.0);
}

// Resize floor/ceiling shared with the picture dialog's spinboxes and
// the stored-image bounds. Keeps a dragged size representable and
// serializable.
constexpr double kMinResizeImageSize = 16.0;
constexpr double kMaxResizeImageSize = 8192.0;

QSizeF boundedResizeImageSize(QSizeF size) {
  if (!std::isfinite(size.width()) || !std::isfinite(size.height()))
    return {};
  size.setWidth(qBound(kMinResizeImageSize, size.width(),
                       kMaxResizeImageSize));
  size.setHeight(qBound(kMinResizeImageSize, size.height(),
                        kMaxResizeImageSize));
  const double pixels = size.width() * size.height();
  const double maxPixels = Markdown::kMaxStoredImagePixels;
  if (pixels > maxPixels) {
    const double scale = std::sqrt(maxPixels / pixels);
    size.setWidth(qMax(kMinResizeImageSize, size.width() * scale));
    size.setHeight(qMax(kMinResizeImageSize, size.height() * scale));
  }
  return size;
}
} // namespace

QCursor WritingPage::mirroredArrowCursor() {
    QCursor base(Qt::ArrowCursor);
    const QPixmap pixmap = base.pixmap();
    if (!pixmap.isNull()) {
      QImage image = pixmap.toImage()
                         .convertToFormat(QImage::Format_ARGB32)
                         .flipped(Qt::Horizontal);
      QPoint hotspot = base.hotSpot();
      hotspot.setX(qMax(0, image.width() - 1 - hotspot.x()));
      return QCursor(QPixmap::fromImage(image), hotspot.x(), hotspot.y());
    }
    QPixmap arrow(24, 24);
    arrow.fill(Qt::transparent);
    QPainter painter(&arrow);
    painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath path;
    const QList<QPointF> points = {
        {22, 1}, {22, 18}, {18, 14}, {14, 22},
        {11, 20}, {15, 13}, {9, 13}};
    path.moveTo(points.first());
    for (int i = 1; i < points.size(); ++i)
      path.lineTo(points.at(i));
    path.closeSubpath();
    painter.setPen(QPen(QColor("#202020"), 1.2));
    painter.setBrush(Qt::white);
    painter.drawPath(path);
    painter.end();
    return QCursor(arrow, 22, 1);
  }

bool WritingPage::inLeftMargin(const QPoint &pagePos) const {
    const QRect area = viewport()->geometry();
    return pagePos.x() >= 0 && pagePos.x() < area.left() &&
           pagePos.y() >= area.top() && pagePos.y() <= area.bottom();
  }

QTextBlock WritingPage::blockAtPageY(int pageY) const {
    int viewportY = pageY - viewport()->geometry().top();
    viewportY = qBound(0, viewportY, qMax(0, viewport()->height() - 1));
    auto *self = const_cast<WritingPage *>(this);
    return self->cursorForPosition(QPoint(0, viewportY)).block();
  }

void WritingPage::selectMarginLines(int pageY) {
    const QTextBlock current = blockAtPageY(pageY);
    if (!current.isValid() || marginAnchorBlock < 0 ||
        marginAnchorBlock >= document()->blockCount())
      return;
    const int first = qMin(marginAnchorBlock, current.blockNumber());
    const int last = qMax(marginAnchorBlock, current.blockNumber());
    const QTextBlock firstBlock = document()->findBlockByNumber(first);
    const QTextBlock lastBlock = document()->findBlockByNumber(last);
    if (!firstBlock.isValid() || !lastBlock.isValid())
      return;
    QTextCursor selection(document());
    selection.setPosition(firstBlock.position());
    selection.setPosition(lastBlock.position() + lastBlock.length() - 1,
                          QTextCursor::KeepAnchor);
    setTextCursor(selection);
  }

void WritingPage::updateSideMargins() {
    const int side =
        maxContentWidth > 0
            ? qMax(minSideMargin, (width() - maxContentWidth) / 2)
            : minSideMargin;
    setViewportMargins(side, 20, side, 16);
  }

bool WritingPage::imageRectFor(int imagePos, QRect *rect) const {
    if (imagePos < 0 || imagePos + 1 >= document()->characterCount())
      return false;
    if (document()->characterAt(imagePos) != QChar::ObjectReplacementCharacter)
      return false;
    QTextCursor a(document()), b(document());
    a.setPosition(imagePos);
    b.setPosition(imagePos + 1);
    QTextCursor test = a;
    test.setPosition(imagePos + 1, QTextCursor::KeepAnchor);
    const QTextCharFormat charFormat = test.charFormat();
    if (!charFormat.isImageFormat())
      return false;
    const QTextImageFormat image = charFormat.toImageFormat();
    const QRect r1 = cursorRect(a);
    const QRect r2 = cursorRect(b);
    // The format carries the size Qt actually lays out (fit and zoom
    // already applied); the resource size is the fallback for images
    // whose format has no explicit dimensions. Only when neither
    // knows a size do we read it off the cursor geometry.
    QSizeF display = imageDisplaySize(image);
    if (!(display.width() > 0))
      display.setWidth(qMax(1, r2.left() - r1.left()));
    if (!(display.height() > 0))
      display.setHeight(qMax(1, qMax(r1.height(), r2.height())));
    const int width = qMax(1, qRound(display.width()));
    const int height = qMax(1, qRound(display.height()));
    // Inline images sit on the line baseline, so a line box made tall
    // by surrounding text extends below a small image rather than
    // around it. Use the line containing the image to find the
    // baseline; the image's own ascent is its full height.
    int top = r1.top();
    const QTextBlock block = document()->findBlock(imagePos);
    if (block.isValid() && block.layout()) {
      const int offset = imagePos - block.position();
      const QTextLayout *layout = block.layout();
      for (int i = 0; i < layout->lineCount(); ++i) {
        const QTextLine line = layout->lineAt(i);
        if (offset < line.textStart() ||
            offset >= line.textStart() + line.textLength())
          continue;
        top = r1.top() + qMax(0, qRound(line.ascent() - display.height()));
        break;
      }
    }
    if (rect)
      *rect = QRect(r1.left(), top, width, height);
    return true;
  }

QSizeF WritingPage::imageDisplaySize(const QTextImageFormat &format) const {
    double width = format.width();
    double height = format.height();
    const bool hasWidth = std::isfinite(width) && width > 0;
    const bool hasHeight = std::isfinite(height) && height > 0;
    if (hasWidth && hasHeight)
      return QSizeF(width, height);
    QSizeF natural;
    auto *doc = document();
    if (doc) {
      QVariant resource =
          doc->resource(QTextDocument::ImageResource, QUrl(format.name()));
      if (!resource.isValid() && doc->baseUrl().isValid())
        resource = doc->resource(QTextDocument::ImageResource,
                                 doc->baseUrl().resolved(QUrl(format.name())));
      if (resource.isValid()) {
        const QImage image = resource.value<QImage>();
        if (!image.isNull())
          natural = image.deviceIndependentSize();
        else {
          const QPixmap pixmap = resource.value<QPixmap>();
          if (!pixmap.isNull() && pixmap.devicePixelRatio() > 0)
            natural = QSizeF(pixmap.size()) / pixmap.devicePixelRatio();
        }
      }
    }
    if (natural.isEmpty()) {
      const QString file = resolveAssetFile(format.name());
      if (!file.isEmpty()) {
        const QSize header = QImageReader(file).size();
        if (header.isValid() &&
            Markdown::storedImageSizeWithinBounds(header.width(),
                                                  header.height()))
          natural = QSizeF(header);
      }
    }
    if (natural.width() > 0 && natural.height() > 0) {
      if (hasWidth && !hasHeight)
        height = width * natural.height() / natural.width();
      else if (hasHeight && !hasWidth)
        width = height * natural.width() / natural.height();
    }
    if (!hasWidth && !hasHeight) {
      width = natural.width();
      height = natural.height();
    }
    const bool validWidth = std::isfinite(width) && width > 0;
    const bool validHeight = std::isfinite(height) && height > 0;
    if (!validWidth && !validHeight)
      return {};
    // Display geometry only, but it feeds QRect int arithmetic: keep
    // a crafted format's magnitude from overflowing coordinates.
    constexpr double kMaxDisplayDimension = 1.0e6;
    return QSizeF(validWidth ? qMin(width, kMaxDisplayDimension) : 0.0,
                  validHeight ? qMin(height, kMaxDisplayDimension) : 0.0);
  }

bool WritingPage::imageAt(const QPoint &pos, int *imagePos, QRect *rect) const {
    const QTextCursor c = cursorForPosition(pos);
    for (int p : {c.position(), c.position() - 1}) {
      QRect candidate;
      if (!imageRectFor(p, &candidate))
        continue;
      if (candidate.adjusted(-9, -9, 9, 9).contains(pos)) {
        if (imagePos)
          *imagePos = p;
        if (rect)
          *rect = candidate;
        return true;
      }
    }
    return false;
  }

bool WritingPage::nearImageHandle(const QRect &r, const QPoint &p, int &handle) {
    const int t = 8;
    // The three handles paintEvent draws, as (center, handle) pairs.
    // Only the right edge, bottom edge and bottom-right corner can
    // resize: exposing left/top handles would move the opposite edge
    // and contradict the drag direction. Hits are boxes around each
    // center, and overlapping boxes (small images) resolve to the
    // nearest center so a bottom drag never turns into a corner drag.
    const struct {
      QPoint center;
      int handle;
    } handles[] = {
        {QPoint(r.right(), r.center().y()), 2},
        {QPoint(r.center().x(), r.bottom()), 8},
        {r.bottomRight(), 2 | 8},
    };
    int best = 0;
    int bestDistance = INT_MAX;
    for (const auto &candidate : handles) {
      const QPoint delta = p - candidate.center;
      if (qAbs(delta.x()) > t || qAbs(delta.y()) > t)
        continue;
      const int distance = delta.x() * delta.x() + delta.y() * delta.y();
      if (distance < bestDistance) {
        bestDistance = distance;
        best = candidate.handle;
      }
    }
    if (best == 0)
      return false;
    handle = best;
    return true;
  }

bool WritingPage::tableBoundaryAt(const QPoint &pos, QTextTable **tableOut,
                       int *columnOut) const {
    auto c = cursorForPosition(pos);
    auto *table = c.currentTable();
    if (!table || table->columns() < 2)
      return false;
    const auto cell = table->cellAt(c);
    if (!cell.isValid())
      return false;
    const int pad = qRound(table->format().cellPadding());
    for (int col = 1; col < table->columns(); ++col) {
      const int x =
          cursorRect(table->cellAt(0, col).firstCursorPosition()).left() - pad;
      if (qAbs(pos.x() - x) <= 8) {
        if (tableOut)
          *tableOut = table;
        if (columnOut)
          *columnOut = col;
        return true;
      }
    }
    return false;
  }

QList<int> WritingPage::tableColumnWidths(QTextTable *table) const {
    QList<int> result;
    const auto constraints = table->format().columnWidthConstraints();
    const auto width = table->format().width();
    // Raw lengths from HTML can claim any magnitude; bound every
    // input before it enters width arithmetic.
    const double columnCap =
        double(Markdown::kMaxTableColumnWidth) *
        qMax(1, table->columns());
    qreal total =
        width.type() == QTextLength::FixedLength
            ? (std::isfinite(width.rawValue())
                   ? qBound(0.0, width.rawValue(), columnCap)
                   : 0.0)
            : document()->textWidth() * boundedPercentage(width.rawValue()) /
                  100.0;
    if (!(total > 0))
      total = qMax(1, viewport()->width());
    if (constraints.size() != table->columns()) {
      for (int i = 0; i < table->columns(); ++i)
        result << qMax(30, boundedTableColumnWidth(
                               total / qMax(1, table->columns())));
      return result;
    }
    for (const auto &length : constraints) {
      result << (length.type() == QTextLength::FixedLength
                     ? boundedTableColumnWidth(length.rawValue())
                     : boundedTableColumnWidth(
                           total * boundedPercentage(length.rawValue()) /
                           100.0));
    }
    return result;
  }

QList<int> WritingPage::resolvedWidths(QTextTable *table,
                            const QList<QTextLength> &constraints) const {
    if (constraints.size() != table->columns())
      return tableColumnWidths(table);
    qreal fixedSum = 0;
    for (const auto &length : constraints)
      if (length.type() == QTextLength::FixedLength)
        fixedSum += boundedTableColumnWidth(length.rawValue());
    qreal total = fixedSum;
    if (total <= 0) {
      const auto width = table->format().width();
      const double columnCap =
          double(Markdown::kMaxTableColumnWidth) *
          qMax(1, table->columns());
      total = width.type() == QTextLength::FixedLength
                  ? (std::isfinite(width.rawValue())
                         ? qBound(0.0, width.rawValue(), columnCap)
                         : 0.0)
                  : document()->textWidth() *
                        boundedPercentage(width.rawValue()) / 100.0;
      if (!(total > 0))
        total = qMax(1, viewport()->width());
    }
    QList<int> result;
    for (const auto &length : constraints) {
      result << (length.type() == QTextLength::FixedLength
                     ? boundedTableColumnWidth(length.rawValue())
                     : boundedTableColumnWidth(
                           total * boundedPercentage(length.rawValue()) /
                           100.0));
    }
    return result;
  }

void WritingPage::resizeTableTo(const QPoint &pos) {
    if (!dragTable || dragStartWidths.size() < dragTable->columns())
      return;
    if (dragColumn <= 0 || dragColumn >= dragTable->columns())
      return;
    const qint64 total = qint64(dragStartWidths[dragColumn - 1]) +
                         dragStartWidths[dragColumn];
    // dragStartWidths are original-scale widths; map the display
    // pixel delta onto that scale so dragging while fitted does
    // not shrink the stored originals to display size.
    const int delta =
        qRound((pos.x() - dragStartPos.x()) * dragWidthScale);
    const qint64 left64 =
        qBound<qint64>(30, qint64(dragStartWidths[dragColumn - 1]) + delta,
                       qMax<qint64>(30, total - 30));
    const int left = int(left64);
    QList<int> widths = dragStartWidths;
    widths[dragColumn - 1] = left;
    widths[dragColumn] = int(qMax<qint64>(30, total - left64));
    if (left64 + widths[dragColumn] != total)
      widths[dragColumn - 1] = int(total - widths[dragColumn]);
    QTextCursor edit(dragTable->firstCursorPosition());
    edit.beginEditBlock();
    // The dragged widths become the stored originals; only the
    // laid-out display widths are fitted to the window.
    Markdown::setOriginalConstraints(
        dragTable,
        Markdown::constraintsFromWidths(widths, dragTable->columns()));
    if (document()->textWidth() > 1)
      widths = Markdown::fitTableWidths(
          widths, qRound(document()->textWidth()));
    Markdown::layoutTable(dragTable, widths,
                          qRound(dragTable->format().cellPadding()),
                          palette().mid());
    edit.endEditBlock();
    viewport()->update();
  }

qreal WritingPage::imageZoomFactor() const {
  return ZoomMeta::factor(document());
}

QTextImageFormat WritingPage::imageFormatForLogicalSize(
    const QTextImageFormat &base, const QSizeF &logicalSize,
    int availableDisplayWidth, bool fitEnabled, qreal zoomFactor) {
  if (!std::isfinite(zoomFactor) || zoomFactor <= 0)
    zoomFactor = 1.0;
  QSizeF logical = boundedResizeImageSize(logicalSize);
  if (logical.isEmpty())
    return base;
  QTextImageFormat format = base;
  format.clearProperty(ZoomMeta::NaturalImage);
  ZoomMeta::setDisplayImageSize(format, logical.width(), logical.height(),
                                zoomFactor);
  const double displayW = logical.width() * zoomFactor;
  const double displayH = logical.height() * zoomFactor;
  const bool needStore = fitEnabled && availableDisplayWidth > 0 &&
                         displayW > double(availableDisplayWidth) + 0.01;
  if (needStore) {
    const double scale = double(availableDisplayWidth) / displayW;
    format.setWidth(double(availableDisplayWidth));
    format.setHeight(qMax(1.0, std::round(displayH * scale)));
    format.setProperty(ImageMeta::WantedWidth, logical.width());
    format.setProperty(ImageMeta::WantedHeight, logical.height());
  } else {
    format.clearProperty(ImageMeta::WantedWidth);
    format.clearProperty(ImageMeta::WantedHeight);
  }
  return format;
}

int WritingPage::imageAvailableWidth(const QTextBlock &block) const {
  auto *doc = document();
  if (!doc || doc->textWidth() <= 1)
    return 0;
  const auto format = block.blockFormat();
  return qMax(40, qRound(doc->textWidth() - format.leftMargin() -
                         format.rightMargin() -
                         qMax(0.0, format.textIndent())));
}

void WritingPage::resizeImageTo(const QPoint &pos) {
  if (dragMode != ImageResize || dragImagePos < 0 ||
      dragStartDisplaySize.width() < 1 || dragStartDisplaySize.height() < 1)
    return;
  if (dragHandle == 0)
    return;
  QTextCursor selected(document());
  selected.setPosition(dragImagePos);
  selected.setPosition(dragImagePos + 1, QTextCursor::KeepAnchor);
  if (!selected.charFormat().isImageFormat())
    return;
  const qreal zoom =
      std::isfinite(dragStartZoom) && dragStartZoom > 0 ? dragStartZoom : 1.0;
  const QPoint delta = pos - dragStartPos;
  // Top-left anchored handles only: right (2), bottom (8), corner (2|8).
  const bool right = dragHandle & 2;
  const bool bottom = dragHandle & 8;
  if (!right && !bottom)
    return;
  // Work from the display size captured at press, not from the stored
  // logical size: when fitting caps a wide image, the stored size is
  // larger than anything visible and would make the first pixels of
  // the drag do nothing.
  const double baseW = dragStartDisplaySize.width();
  const double baseH = dragStartDisplaySize.height();
  const double baseLogicalW = baseW / zoom;
  const double baseLogicalH = baseH / zoom;
  const double minSize = kMinResizeImageSize;
  const double maxDim = kMaxResizeImageSize;
  const double maxPixels = Markdown::kMaxStoredImagePixels;
  const bool fitEnabled =
      preferences().value(PreferenceKey::kFitLargeImages, PreferenceDefault::kFitLargeImages).toBool();
  const int available = imageAvailableWidth(selected.block());
  double newW = baseW, newH = baseH;
  if (right && bottom) {
    // Keep the displayed aspect ratio, following whichever axis the
    // pointer moved more (in relative terms).
    double scale = 1.0;
    if (qAbs(delta.x()) * baseH >= qAbs(delta.y()) * baseW)
      scale = (baseW + delta.x()) / baseW;
    else
      scale = (baseH + delta.y()) / baseH;
    double minScale = qMax(minSize / baseLogicalW, minSize / baseLogicalH);
    double maxScale = qMin(maxDim / baseLogicalW, maxDim / baseLogicalH);
    maxScale =
        qMin(maxScale, std::sqrt(maxPixels / (baseLogicalW * baseLogicalH)));
    if (fitEnabled && available > 0)
      maxScale = qMin(maxScale, double(available) / baseW);
    minScale = qMin(minScale, maxScale);
    scale = qBound(minScale, scale, qMax(minScale, maxScale));
    newW = baseW * scale;
    newH = baseH * scale;
  } else if (right) {
    const double logicalH = qBound(minSize, baseLogicalH, maxDim);
    const double maxLogicalW =
        qMin(maxDim, maxPixels / qMax(minSize, logicalH));
    const double logicalW = qBound(minSize, (baseW + delta.x()) / zoom,
                                  qMax(minSize, maxLogicalW));
    newW = logicalW * zoom;
    if (fitEnabled && available > 0)
      newW = qMin(newW, double(available));
  } else {
    const double logicalW = qBound(minSize, baseLogicalW, maxDim);
    const double maxLogicalH =
        qMin(maxDim, maxPixels / qMax(minSize, logicalW));
    const double logicalH = qBound(minSize, (baseH + delta.y()) / zoom,
                                  qMax(minSize, maxLogicalH));
    newH = logicalH * zoom;
  }
  // Under fit the visible width is the ceiling, and the logical size
  // committed there is exactly the visible size: no hidden larger
  // target is stored for later to jump back to.
  const QSizeF logical(newW / zoom, newH / zoom);
  QTextImageFormat format = imageFormatForLogicalSize(
      dragStartImageFormat, logical, available, fitEnabled, zoom);
  if (format == selected.charFormat())
    return;
  // Commit every move: an edit block held open across mouse events makes
  // Qt defer the document layout, so the line ascent (and with it the
  // painted image top) stays stale while the format height already
  // changed. Joining the previous block keeps the whole gesture as one
  // undo step without keeping anything open between events.
  if (imageResizeEditStarted)
    selected.joinPreviousEditBlock();
  else
    selected.beginEditBlock();
  selected.setCharFormat(format);
  selected.endEditBlock();
  imageResizeEditStarted = true;
  selectedImage = dragImagePos;
  viewport()->update();
}

void WritingPage::finishImageResize() {
  dragMode = None;
  dragImagePos = -1;
  dragHandle = 0;
  dragStartImageFormat = QTextImageFormat();
  dragStartDisplaySize = QSizeF();
  dragStartZoom = 1.0;
  imageResizeEditStarted = false;
  viewport()->setCursor(Qt::IBeamCursor);
  // Recompute derived display state after the gesture; the logical
  // size committed by the resize already matches the visible size, so
  // this cannot clobber the chosen stored size.
  fitLargeImages();
  viewport()->update();
}

void WritingPage::cancelImageDrag() {
  if (dragMode == ImageResize) {
    // A gesture that already committed format edits is restored in a
    // block joined to them, so the whole resize and its rollback stay a
    // single undo step. Nothing is left open afterwards.
    if (imageResizeEditStarted && dragImagePos >= 0) {
      QTextCursor selected(document());
      selected.setPosition(dragImagePos);
      selected.setPosition(dragImagePos + 1, QTextCursor::KeepAnchor);
      if (selected.charFormat().isImageFormat()) {
        selected.joinPreviousEditBlock();
        selected.setCharFormat(dragStartImageFormat);
        selected.endEditBlock();
      }
    }
    imageResizeEditStarted = false;
    fitLargeImages();
  }
  dragMode = None;
  imageMoveCandidate = false;
  dragImagePos = -1;
  dragHandle = 0;
  dragStartImageFormat = QTextImageFormat();
  dragStartDisplaySize = QSizeF();
  dragStartZoom = 1.0;
  imageDropPos = -1;
  imageDropIndicator = QRect();
  viewport()->setCursor(Qt::IBeamCursor);
  viewport()->update();
}

QTextCharFormat WritingPage::clearedMonoFormat(QTextCharFormat format) {
    format.clearProperty(QTextFormat::FontLetterSpacing);
    format.clearProperty(QTextFormat::FontLetterSpacingType);
    format.clearProperty(MonoMeta::CjkSpacing);
    return format;
  }

quint64 WritingPage::monoBlockSignature(const QTextBlock &block) const {
    quint64 hash = 1469598103934665603ULL;
    auto mix = [&hash](quint64 value) {
      hash ^= value;
      hash *= 1099511628211ULL;
    };
    mix(quint64(qHash(block.text())));
    mix(Markdown::code(block) ? 1 : 0);
    mix(quint64(qHash(document()->defaultFont().pointSizeF())));
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const auto frag = it.fragment();
      const auto cf = frag.charFormat();
      mix(quint64(frag.length()));
      mix(quint64(qHash(frag.text())));
      mix(cf.fontFixedPitch() ? 1 : 0);
      mix(cf.hasProperty(MonoMeta::CjkSpacing) ? 1 : 0);
      mix(quint64(qHash(cf.fontPointSize())));
      mix(quint64(qHash(cf.property(QTextFormat::FontFamilies)
                            .toStringList()
                            .join(QChar(0x1f)))));
      mix(quint64(qHash(cf.fontLetterSpacing())));
      mix(quint64(cf.fontLetterSpacingType()));
      mix(quint64(cf.fontWeight()));
      mix(cf.fontItalic() ? 1 : 0);
    }
    return hash;
  }

QList<WritingPage::MonoChange> WritingPage::monoChangesForBlock(
    const QTextBlock &block) const {
    QList<MonoChange> changes;
    const bool blockCode = Markdown::code(block);
    QHash<QString, MonoMetrics::Adjustment> adjustmentCache;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const auto frag = it.fragment();
      const auto cf = frag.charFormat();
      if (cf.isImageFormat())
        continue;
      const bool hasDerived = cf.hasProperty(MonoMeta::CjkSpacing);
      const bool codeFragment = blockCode || cf.fontFixedPitch();
      if (!codeFragment) {
        if (hasDerived)
          changes.append({frag.position(),
                          frag.position() + frag.length(),
                          clearedMonoFormat(cf)});
        continue;
      }
      const QFont font =
          MonoMetrics::codeFontFor(cf, document()->defaultFont());
      const QString fontKey =
          font.families().join(QChar(0x1f)) +
          QLatin1Char('|') + QString::number(font.pointSizeF()) +
          QLatin1Char('|') + QString::number(int(font.weight())) +
          QLatin1Char('|') + (font.italic() ? QLatin1Char('i')
                                             : QLatin1Char('n'));
      int runStart = -1;
      int runLength = 0;
      int runKind = 0; // 0 = clear derived, 1 = apply spacing
      double runSpacing = 0.0;
      const auto flushRun = [&]() {
        if (runLength <= 0) {
          runStart = -1;
          return;
        }
        QTextCharFormat nf = cf;
        if (runKind == 1) {
          nf.setFontLetterSpacingType(QFont::AbsoluteSpacing);
          nf.setFontLetterSpacing(runSpacing);
          nf.setProperty(MonoMeta::CjkSpacing, true);
        } else {
          nf = clearedMonoFormat(cf);
        }
        changes.append({frag.position() + runStart,
                        frag.position() + runStart + runLength, nf});
        runStart = -1;
        runLength = 0;
      };
      for (const auto &cluster : MonoMetrics::clusters(frag.text())) {
        int kind = 0;
        double spacing = 0.0;
        if (cluster.wide) {
          const QString key =
              fontKey + QLatin1Char('|') +
              frag.text().mid(cluster.start, cluster.length);
          auto cached = adjustmentCache.find(key);
          if (cached == adjustmentCache.end()) {
            cached = adjustmentCache.insert(
                key, MonoMetrics::adjustmentForFont(
                         font, frag.text().mid(cluster.start,
                                                cluster.length)));
          }
          if (cached->valid && cached->needsAdjustment) {
            kind = 1;
            spacing = cached->letterSpacingPoints;
          }
        }
        const bool already =
            kind == 1 ? (hasDerived &&
                         cf.fontLetterSpacingType() ==
                             QFont::AbsoluteSpacing &&
                         qFuzzyCompare(cf.fontLetterSpacing(), spacing))
                      : !hasDerived;
        if (already) {
          flushRun();
          continue;
        }
        if (runLength > 0 && runKind == kind &&
            (kind == 0 || qFuzzyCompare(spacing, runSpacing))) {
          runLength += cluster.length;
        } else {
          flushRun();
          runStart = cluster.start;
          runLength = cluster.length;
          runKind = kind;
          runSpacing = spacing;
        }
      }
      flushRun();
    }
    return changes;
  }

void WritingPage::noteMonoContentsChange(int position, int charsRemoved,
                              int charsAdded) {
    Q_UNUSED(charsRemoved);
    monoSawContentsChange = true;
    if (applyingDerivedState)
      return;
    auto *doc = document();
    if (!doc || !monoTrackingValid || monoKnownBlockCount <= 0) {
      monoFullScanNeeded = true;
      return;
    }
    const int count = doc->blockCount();
    const int charCount = doc->characterCount();
    if (count <= 0 || charCount <= 0) {
      monoFullScanNeeded = true;
      monoTrackingValid = false;
      return;
    }
    const int pos = qBound(0, position, charCount - 1);
    const int first = doc->findBlock(pos).blockNumber();
    int lastNew = first;
    if (charsAdded > 0) {
      const int endPos = qMin(position + charsAdded, charCount - 1);
      lastNew = doc->findBlock(qMax(pos, endPos)).blockNumber();
    }
    const int delta = count - monoKnownBlockCount;
    const int oldAffectedLast = lastNew - delta;
    if (first < 0 || lastNew < first || lastNew >= count ||
        oldAffectedLast < first || oldAffectedLast >= monoKnownBlockCount) {
      monoFullScanNeeded = true;
      monoTrackingValid = false;
      monoDirtyBlocks.clear();
      return;
    }
    QHash<int, quint64> shifted;
    shifted.reserve(monoBlockSignatures.size());
    for (auto it = monoBlockSignatures.begin();
         it != monoBlockSignatures.end(); ++it) {
      if (it.key() < first)
        shifted.insert(it.key(), it.value());
      else if (it.key() > oldAffectedLast)
        shifted.insert(it.key() + delta, it.value());
    }
    monoBlockSignatures = shifted;
    QSet<int> shiftedDirty;
    for (const int number : monoDirtyBlocks) {
      if (number < first)
        shiftedDirty.insert(number);
      else if (number > oldAffectedLast)
        shiftedDirty.insert(number + delta);
    }
    monoDirtyBlocks = shiftedDirty;
    for (int number = first; number <= lastNew; ++number)
      monoDirtyBlocks.insert(number);
    monoKnownBlockCount = count;
  }

void WritingPage::scheduleMonoApply() {
    if (applyingDerivedState || monoApplyPending)
      return;
    monoApplyPending = true;
    QTimer::singleShot(0, this, [this] {
      monoApplyPending = false;
      applyMonoSpacingBlocks(false);
      fitTablesToWidth();
    });
  }

void WritingPage::applyMonoSpacingBlocks(bool force) {
    auto *doc = document();
    if (applyingDerivedState || !doc)
      return;
    DerivedStateGuard guard(this);
    QList<int> processed;
    QList<MonoChange> changes;
    QList<QPair<int, QTextBlockFormat>> blockChanges;
    const bool full =
        force || monoFullScanNeeded || !monoTrackingValid;
    for (auto b = doc->begin(); b.isValid(); b = b.next()) {
      const int number = b.blockNumber();
      // Image-paragraph line heights ride along with the blocks this
      // pass already handles: a dirty block in range-tracking mode,
      // every block on a full pass. The scan is therefore bounded by
      // the edited range, never the whole document per keystroke.
      const auto appendImageChange = [&blockChanges](const QTextBlock &block) {
        const QTextBlockFormat imageFormat =
            Markdown::normalizedImageParagraphFormat(block);
        if (imageFormat != block.blockFormat())
          blockChanges.append({block.position(), imageFormat});
      };
      if (!full) {
        // Trusted range: blocks outside the dirty set keep their
        // cached signature and are not even re-hashed.
        if (!monoDirtyBlocks.contains(number) &&
            monoBlockSignatures.contains(number))
          continue;
        appendImageChange(b);
        processed.append(number);
        changes.append(monoChangesForBlock(b));
        continue;
      }
      appendImageChange(b);
      if (!force) {
        const quint64 signature = monoBlockSignature(b);
        const auto known = monoBlockSignatures.find(number);
        if (known != monoBlockSignatures.end() &&
            known.value() == signature)
          continue;
      }
      processed.append(number);
      changes.append(monoChangesForBlock(b));
    }
    if (!changes.isEmpty() || !blockChanges.isEmpty()) {
      applyWithoutUndo(doc, [&] {
        QTextCursor edit(doc);
        edit.beginEditBlock();
        for (const auto &change : changes) {
          edit.setPosition(change.from);
          edit.setPosition(change.to, QTextCursor::KeepAnchor);
          edit.setCharFormat(change.format);
        }
        for (const auto &change : blockChanges) {
          edit.setPosition(change.first);
          edit.setBlockFormat(change.second);
        }
        edit.endEditBlock();
      });
    }
    for (int number : processed) {
      const auto block = doc->findBlockByNumber(number);
      if (block.isValid())
        monoBlockSignatures[number] = monoBlockSignature(block);
    }
    for (auto it = monoBlockSignatures.begin();
         it != monoBlockSignatures.end();) {
      if (it.key() >= doc->blockCount())
        it = monoBlockSignatures.erase(it);
      else
        ++it;
    }
    // The pass brought every block up to date: signatures and the
    // tracked block count are the new baseline.
    monoDirtyBlocks.clear();
    monoFullScanNeeded = false;
    monoTrackingValid = true;
    monoKnownBlockCount = doc->blockCount();
    monoSawContentsChange = false;
    // List indentation is derived from marker fonts and numbering; keep it
    // in the same derived pass so edits, load, zoom and font changes all
    // refresh the gutter without separate hooks.
    applyListLayout();
    viewport()->update();
  }

WritingPage::WritingPage() {
    // GuidanceDocument confines image loading to bounded assets/
    // files; QTextEdit's own loadResource() override was fail-open
    // because an empty QVariant fell back to the document loader.
    setDocument(new GuidanceDocument(this));
    setFrameShape(QFrame::NoFrame);
    setBackgroundRole(QPalette::Base);
    setAutoFillBackground(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setMouseTracking(true);
    viewport()->setMouseTracking(true);
    viewport()->installEventFilter(this);
    installEventFilter(this);
    marginArrow = mirroredArrowCursor();
    document()->setBaseUrl(QUrl::fromLocalFile(dataDirectory() + "/"));
    document()->setDocumentMargin(0);
    connect(document(), &QTextDocument::contentsChanged, this, [this] {
      if (selectedImage < 0)
        return;
      if (selectedImage + 1 >= document()->characterCount()) {
        selectedImage = -1;
        return;
      }
      QTextCursor c(document());
      c.setPosition(selectedImage);
      c.setPosition(selectedImage + 1, QTextCursor::KeepAnchor);
      if (!c.charFormat().isImageFormat()) {
        selectedImage = -1;
        viewport()->update();
      }
    });
    // Typing, paste and format toggles all land here; the cached
    // pass only reworks blocks whose signature changed (the edited
    // code block, a block that gained/lost inline code, ...). The
    // pass is queued, never run inside contentsChanged: that signal
    // fires while Qt is still executing the originating edit
    // command (its edit block open, its undo command not yet
    // pushed), and nesting another edit there corrupts that command.
    connect(document(), &QTextDocument::contentsChange, this,
            [this](int position, int charsRemoved, int charsAdded) {
              noteMonoContentsChange(position, charsRemoved, charsAdded);
            });
    connect(document(), &QTextDocument::contentsChanged, this, [this] {
      // A change with no preceding contentsChange (e.g. a
      // block-format-only change) is not covered by the dirty
      // range: fall back to a full signature scan for it.
      if (!applyingDerivedState && monoTrackingValid &&
          !monoSawContentsChange)
        monoFullScanNeeded = true;
      monoSawContentsChange = false;
      scheduleMonoApply();
    });
  }

void WritingPage::setExternalImageRoot(const QString &rootDir) {
    auto *doc = static_cast<GuidanceDocument *>(document());
    if (!doc)
      return;
    doc->setExternalImageRoot(rootDir);
    QString base;
    if (!rootDir.isEmpty())
      base = QFileInfo(rootDir).canonicalFilePath();
    if (base.isEmpty())
      base = dataDirectory();
    if (!base.isEmpty() && !base.endsWith(QLatin1Char('/')) &&
        !base.endsWith(QLatin1Char('\\')))
      base += QLatin1Char('/');
    doc->setBaseUrl(base.isEmpty() ? QUrl() : QUrl::fromLocalFile(base));
  }

void WritingPage::applyMonoSpacing() {
  applyMonoSpacingBlocks(true);
  // List indentation and derived text spacing feed into table measurements;
  // refit after the derived pass so preview formula tables settle in one go.
  fitTablesToWidth();
}

QList<QPair<int, QTextBlockFormat>>
WritingPage::imageParagraphChanges() const {
  QList<QPair<int, QTextBlockFormat>> changes;
  auto *doc = document();
  if (!doc)
    return changes;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    const QTextBlockFormat format =
        Markdown::normalizedImageParagraphFormat(b);
    if (format != b.blockFormat())
      changes.append({b.position(), format});
  }
  return changes;
}

void WritingPage::normalizeImageParagraphs() {
  if (applyingDerivedState)
    return;
  auto *doc = document();
  if (!doc)
    return;
  const auto changes = imageParagraphChanges();
  if (changes.isEmpty())
    return;
  DerivedStateGuard guard(this);
  applyWithoutUndo(doc, [&] {
    QTextCursor edit(doc);
    edit.beginEditBlock();
    for (const auto &change : changes) {
      edit.setPosition(change.first);
      edit.setBlockFormat(change.second);
    }
    edit.endEditBlock();
  });
  viewport()->update();
}

void WritingPage::applyListLayout() {
  auto *doc = document();
  if (!doc)
    return;
  const qreal needed = Markdown::listIndentWidth(doc);
  if (qAbs(doc->indentWidth() - needed) <= 0.01)
    return;
  DerivedStateGuard guard(this);
  applyWithoutUndo(doc, [&] { doc->setIndentWidth(needed); });
  viewport()->update();
}

void WritingPage::refreshListFormatting(const QTextBlock &onlyBlock) {
  if (enforceListMarkerFonts)
    enforceListMarkerFonts(onlyBlock);
  applyListLayout();
}

void WritingPage::applyDerivedBlockCharFormats(
    const QList<QPair<int, QTextCharFormat>> &changes) {
  if (changes.isEmpty())
    return;
  auto *doc = document();
  if (!doc)
    return;
  DerivedStateGuard guard(this);
  applyWithoutUndo(doc, [&] {
    QTextCursor edit(doc);
    edit.beginEditBlock();
    for (const auto &change : changes) {
      edit.setPosition(change.first);
      edit.setBlockCharFormat(change.second);
    }
    edit.endEditBlock();
  });
  viewport()->update();
}

bool WritingPage::isApplyingDerivedState() const { return applyingDerivedState; }

void WritingPage::setSideLayout(int maxWidth, int minMargin) {
    maxContentWidth = qMax(0, maxWidth);
    minSideMargin = qMax(0, minMargin);
    updateSideMargins();
    // Viewport-width sync is derived state, like in resizeEvent:
    // it must not leave an undo step or a dirty mark behind.
    {
      DerivedStateGuard guard(this);
      applyWithoutUndo(document(), [&] {
        document()->setTextWidth(viewport()->width());
      });
    }
    fitLargeImages();
    fitTablesToWidth();
    scheduleMonoApply();
    viewport()->update();
  }

void WritingPage::setFitLargeImages(bool on) {
    preferences().setValue(PreferenceKey::kFitLargeImages, on);
    preferences().sync();
    fitLargeImages();
  }

void WritingPage::fitLargeImages() {
    if (fittingImages)
      return;
    auto *doc = document();
    if (!doc || doc->textWidth() <= 1)
      return;
    const bool fit = preferences().value(PreferenceKey::kFitLargeImages, PreferenceDefault::kFitLargeImages).toBool();
    const double factor = ZoomMeta::factor(doc);
    const bool zoomed = qAbs(factor - 1.0) > 1e-6;
    struct Change {
      int from, to;
      QTextCharFormat format;
    };
    QList<Change> changes;
    for (auto b = doc->begin(); b.isValid(); b = b.next()) {
      const int available = qMax(
          40, qRound(doc->textWidth() - b.blockFormat().leftMargin() -
                     b.blockFormat().rightMargin() -
                     qMax(0.0, b.blockFormat().textIndent())));
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        auto frag = it.fragment();
        auto cf = frag.charFormat();
        if (!cf.isImageFormat())
          continue;
        auto img = cf.toImageFormat();
        // Preview table formulas are sized by the content-aware table pass
        // from their immutable base dimensions; generic page-width fitting
        // must not overwrite those bases or add stored-size metadata.
        if (PreviewMeta::hasFormulaBase(img))
          continue;
        // Dimensions from metadata, HTML width/height attributes
        // or an image header are untrusted magnitudes (1e308, a
        // header claiming 100000x100000): only a finite pair
        // within the decode bounds may drive fitting or be stored
        // back as the wanted size. Anything else clears malformed
        // derived properties and skips this image.
        const auto boundedPair = [](double w, double h) {
          return Markdown::storedImageSizeWithinBounds(w, h);
        };
        const bool hasWantedProps =
            img.hasProperty(ImageMeta::WantedWidth) ||
            img.hasProperty(ImageMeta::WantedHeight);
        const bool natural = ZoomMeta::isNaturalImage(img);
        const bool hasZoomProps =
            img.hasProperty(ZoomMeta::ImageWidth) ||
            img.hasProperty(ZoomMeta::ImageHeight) || natural;
        double storedW = 0, storedH = 0;
        const bool hasWanted =
            ZoomMeta::validWantedSize(img, storedW, storedH);
        double wantedW =
            hasWanted ? storedW : ZoomMeta::baseImageWidth(img);
        double wantedH =
            hasWanted ? storedH : ZoomMeta::baseImageHeight(img);
        if (wantedW <= 0 || wantedH <= 0) {
          const QString file = resolveAssetFile(img.name());
          if (!file.isEmpty()) {
            const QSize size = QImageReader(file).size();
            // Same pre-decode bounds as decodeBoundedImage(): the
            // header alone must not be able to claim a size that
            // fitting would then trust.
            if (size.isValid() &&
                Markdown::storedImageSizeWithinBounds(size.width(),
                                                      size.height())) {
              if (wantedW <= 0 && wantedH > 0 && size.height() > 0)
                wantedW = wantedH * size.width() / size.height();
              if (wantedH <= 0 && wantedW > 0 && size.width() > 0)
                wantedH = wantedW * size.height() / size.width();
              if (wantedW <= 0)
                wantedW = size.width();
              if (wantedH <= 0)
                wantedH = size.height();
            }
          }
        }
        if (!boundedPair(wantedW, wantedH)) {
          if (hasWantedProps || hasZoomProps) {
            auto cleaned = img;
            cleaned.clearProperty(ImageMeta::WantedWidth);
            cleaned.clearProperty(ImageMeta::WantedHeight);
            cleaned.clearProperty(ZoomMeta::ImageWidth);
            cleaned.clearProperty(ZoomMeta::ImageHeight);
            cleaned.clearProperty(ZoomMeta::NaturalImage);
            if (cleaned != img)
              changes.append(
                  {frag.position(), frag.position() + frag.length(), cleaned});
          }
          continue;
        }
        const double displayW = wantedW * factor;
        const double displayH = wantedH * factor;
        double targetW = displayW, targetH = displayH;
        const bool needStore = fit && displayW > available;
        if (!needStore) {
          // Unzoomed images without fitted or zoom metadata were
          // already left untouched by the historical fitting pass
          // (natural images keep their unspecified size).
          if (!hasWantedProps && !hasZoomProps && !zoomed)
            continue;
        } else {
          const double scale = double(available) / displayW;
          targetW = available;
          targetH = qMax(1.0, std::round(displayH * scale));
        }
        auto desired = img;
        if (needStore) {
          desired.setProperty(ImageMeta::WantedWidth, wantedW);
          desired.setProperty(ImageMeta::WantedHeight, wantedH);
        } else {
          desired.clearProperty(ImageMeta::WantedWidth);
          desired.clearProperty(ImageMeta::WantedHeight);
        }
        desired.clearProperty(ZoomMeta::NaturalImage);
        ZoomMeta::setDisplayImageSize(desired, wantedW, wantedH, factor);
        if (zoomed && natural)
          desired.setProperty(ZoomMeta::NaturalImage, true);
        desired.setWidth(targetW);
        desired.setHeight(targetH);
        if (desired == img)
          continue;
        changes.append({frag.position(), frag.position() + frag.length(),
                        desired});
      }
    }
    if (changes.isEmpty())
      return;
    // Automatic fitting is display-derived state (the wanted
    // properties remember the original size): it must not leave
    // an undo step, a dirty mark, or an edited() callback behind.
    // A manual resize by the user goes through its own joined edit
    // blocks in resizeImageTo() and stays undoable.
    fittingImages = true;
    DerivedStateGuard guard(this);
    applyWithoutUndo(doc, [&] {
      QTextCursor edit(doc);
      edit.beginEditBlock();
      for (const auto &change : changes) {
        edit.setPosition(change.from);
        edit.setPosition(change.to, QTextCursor::KeepAnchor);
        edit.setCharFormat(change.format);
      }
      edit.endEditBlock();
    });
    fittingImages = false;
    viewport()->update();
  }

void WritingPage::fitTablesToWidth() {
    if (applyingDerivedState)
      return;
    auto *doc = document();
    if (!doc || doc->textWidth() <= 1)
      return;
    const int available = qRound(doc->textWidth());
    if (available <= 0)
      return;
    DerivedStateGuard guard(this);
    applyWithoutUndo(doc, [&] {
      for (auto *table : Markdown::tables(doc)) {
        if (table->format().property(PreviewMeta::FormulaTable).toBool()) {
          if (table->format()
                  .property(PreviewMeta::FormulaTablePending)
                  .toBool())
            continue;
          const double overhead = Markdown::tableFrameOverhead(
              table->format(), table->columns());
          const int columnsBudget =
              qMax(1, int(std::floor(double(available) - overhead)));
          Markdown::fitPreviewFormulaTable(table, columnsBudget,
                                           imageZoomFactor());
          continue;
        }
        QList<QTextLength> original = Markdown::originalConstraints(table);
        if (original.size() != table->columns()) {
          original = table->format().columnWidthConstraints();
          if (original.size() != table->columns())
            continue;
          Markdown::setOriginalConstraints(table, original);
        }
        const QList<int> px = resolvedWidths(table, original);
        qint64 sum = 0;
        for (int w : px)
          sum += w;
        const QList<QTextLength> desired =
            sum <= qint64(available) + table->columns()
                ? original
                : Markdown::constraintsFromWidths(
                      Markdown::fitTableWidths(px, available),
                      table->columns());
        if (desired != table->format().columnWidthConstraints() ||
            Markdown::tableWidthForConstraints(desired) !=
                table->format().width())
          Markdown::applyConstraints(table, desired);
      }
    });
    viewport()->update();
  }

bool WritingPage::selectedImageCursor(QTextCursor *cursor) const {
  if (selectedImage < 0 || selectedImage + 1 >= document()->characterCount())
    return false;
  const QTextCursor current = textCursor();
  if (!current.hasSelection() || current.selectionStart() != selectedImage ||
      current.selectionEnd() != selectedImage + 1)
    return false;
  QTextCursor image(document());
  image.setPosition(selectedImage);
  image.setPosition(selectedImage + 1, QTextCursor::KeepAnchor);
  if (!image.charFormat().isImageFormat())
    return false;
  if (cursor)
    *cursor = image;
  return true;
}

void WritingPage::setImageCursorKeepingScroll(const QTextCursor &cursor) {
  const int vertical = verticalScrollBar()->value();
  const int horizontal = horizontalScrollBar()->value();
  setTextCursor(cursor);
  // setTextCursor() scrolls the viewport synchronously to show the new
  // cursor. Restore both bars with plain setValue() rather than a
  // QSignalBlocker: the viewport has to scroll back with them so the
  // image stays where the user pressed it.
  verticalScrollBar()->setValue(vertical);
  horizontalScrollBar()->setValue(horizontal);
}

void WritingPage::updateImageMoveTarget(const QPoint &pos) {
  imageDropPos = -1;
  imageDropIndicator = QRect();
  if (dragMode != ImageMove || dragImagePos < 0)
    return;
  if (dragImagePos + 1 >= document()->characterCount() ||
      document()->characterAt(dragImagePos) !=
          QChar::ObjectReplacementCharacter)
    return;
  QTextCursor targetCursor;
  const QTextBlock last = document()->lastBlock();
  QTextCursor lastEnd(last);
  lastEnd.movePosition(QTextCursor::EndOfBlock);
  const QRect lastEndRect = cursorRect(lastEnd);
  if (last.isValid() && pos.y() > lastEndRect.bottom()) {
    // Below the last line (including the scroll-past-end area) means
    // document end, even when a wide image moves the line end far to
    // the right.
    targetCursor = lastEnd;
  } else {
    targetCursor = cursorForPosition(pos);
  }
  // Code blocks and tables do not accept dropped images.
  if (Markdown::code(targetCursor.block()) ||
      targetCursor.currentTable() != nullptr)
    return;
  const int targetPos = targetCursor.position();
  int finalPos = targetPos;
  if (targetPos > dragImagePos)
    --finalPos;
  if (finalPos == dragImagePos)
    return;
  if (finalPos < 0 ||
      finalPos > qMax(0, document()->characterCount() - 2))
    return;
  QRect indicator = cursorRect(targetCursor);
  if (indicator.height() < 16)
    indicator.setHeight(16);
  imageDropIndicator =
      QRect(indicator.left(), indicator.top(), 2, indicator.height());
  imageDropPos = finalPos;
}

void WritingPage::moveImageTo(int fromPos, int toPos) {
  if (fromPos < 0 || toPos < 0 || fromPos == toPos ||
      fromPos + 1 >= document()->characterCount() ||
      toPos > document()->characterCount() - 2)
    return;
  QTextCursor source(document());
  source.setPosition(fromPos);
  source.setPosition(fromPos + 1, QTextCursor::KeepAnchor);
  if (!source.charFormat().isImageFormat())
    return;
  const QTextImageFormat format = source.charFormat().toImageFormat();
  selectedImage = -1;
  // One undoable edit: remove the old image character and re-insert the
  // full format at the adjusted target position. Document image
  // resources are keyed by name and stay untouched.
  QTextCursor edit(document());
  edit.beginEditBlock();
  source.removeSelectedText();
  QTextCursor dest(document());
  dest.setPosition(toPos);
  dest.insertImage(format);
  edit.endEditBlock();
  QTextCursor selected(document());
  selected.setPosition(toPos);
  selected.setPosition(toPos + 1, QTextCursor::KeepAnchor);
  if (!selected.charFormat().isImageFormat()) {
    viewport()->update();
    return;
  }
  setImageCursorKeepingScroll(selected);
  selectedImage = toPos;
  viewport()->update();
}

bool WritingPage::insertParagraphAfterImage(int imagePos) {
  if (imagePos < 0 || imagePos + 1 >= document()->characterCount())
    return false;
  const QTextBlock block = document()->findBlock(imagePos);
  if (!block.isValid())
    return false;
  QTextCursor check(document());
  check.setPosition(imagePos);
  check.setPosition(imagePos + 1, QTextCursor::KeepAnchor);
  if (!check.charFormat().isImageFormat())
    return false;
  QTextCursor c(block);
  c.movePosition(QTextCursor::EndOfBlock);
  c.beginEditBlock();
  // The new paragraph is ordinary writable body text: it must not
  // inherit the image paragraph's 100% line height.
  c.insertBlock(Markdown::standardParagraphFormat(),
                QTextCharFormat());
  c.endEditBlock();
  setTextCursor(c);
  selectedImage = -1;
  viewport()->update();
  return true;
}

bool WritingPage::placeCaretBelowTrailingImage(const QPoint &pos) {
  // A trailing image block has its end-of-block caret off-screen to the
  // right when the image is wide. Clicking blank space below it means
  // "after the image", not before it.
  const QTextBlock last = document()->lastBlock();
  if (!last.isValid() || last.length() < 2)
    return false;
  const int lastCharPos = last.position() + last.length() - 2;
  QRect imageBox;
  if (!imageRectFor(lastCharPos, &imageBox) ||
      pos.y() <= imageBox.bottom())
    return false;
  QTextCursor c(document());
  c.setPosition(last.position() + last.length() - 1);
  setTextCursor(c);
  ensureCursorVisible();
  return true;
}

void WritingPage::clearImageSelection() {
    if (selectedImage >= 0) {
      selectedImage = -1;
      viewport()->update();
    }
  }

void WritingPage::normalizeInsertedZoom(int from, int to) {
    if (to <= from)
      return;
    auto *doc = document();
    if (!doc)
      return;
    const double factor = ZoomMeta::factor(doc);
    if (qAbs(factor - 1.0) <= 1e-6)
      return;
    struct FragmentChange {
      int from, to;
      QTextCharFormat format;
    };
    struct BlockChange {
      int position;
      QTextCharFormat format;
    };
    QList<FragmentChange> fragments;
    QList<BlockChange> blocks;
    const auto scaleImage = [&](QTextCharFormat &f) {
      auto img = f.toImageFormat();
      if (img.hasProperty(ZoomMeta::ImageWidth) ||
          img.hasProperty(ZoomMeta::ImageHeight) ||
          img.property(ZoomMeta::NaturalImage).toBool())
        return;
      double w = img.width();
      double h = img.height();
      bool natural = false;
      if (!(std::isfinite(w) && w > 0 && w <= Markdown::kMaxStoredImageDimension))
        w = 0;
      if (!(std::isfinite(h) && h > 0 && h <= Markdown::kMaxStoredImageDimension))
        h = 0;
      if (w <= 0 && h <= 0) {
        const QString file = resolveAssetFile(img.name());
        if (!file.isEmpty()) {
          const QSize size = QImageReader(file).size();
          if (size.isValid() &&
              Markdown::storedImageSizeWithinBounds(size.width(),
                                                    size.height())) {
            w = size.width();
            h = size.height();
            natural = true;
          }
        }
      }
      if (w <= 0 && h <= 0)
        return;
      if (w > 0 && h > 0 && !Markdown::storedImageSizeWithinBounds(w, h))
        return;
      ZoomMeta::setDisplayImageSize(img, w, h, factor);
      if (natural)
        img.setProperty(ZoomMeta::NaturalImage, true);
      img.clearProperty(ImageMeta::WantedWidth);
      img.clearProperty(ImageMeta::WantedHeight);
      f = img;
    };
    for (auto b = doc->findBlock(from); b.isValid() && b.position() < to;
         b = b.next()) {
      const int blockEnd = b.position() + b.length() - 1;
      if (b.position() >= from && blockEnd <= to) {
        auto bcf = b.charFormat();
        if (!bcf.isImageFormat() && !bcf.hasProperty(ZoomMeta::PointSize) &&
            bcf.fontPointSize() > 0) {
          auto nf = bcf;
          ZoomMeta::setDisplayPointSize(nf, bcf.fontPointSize(), factor);
          if (nf != bcf)
            blocks.append({b.position(), nf});
        }
      }
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const auto frag = it.fragment();
        const int a = qMax(from, frag.position());
        const int z = qMin(to, frag.position() + frag.length());
        if (a >= z)
          continue;
        auto cf = frag.charFormat();
        if (cf.isImageFormat()) {
          // Images are object characters; only scale a full fragment
          // (an image cannot be split meaningfully).
          if (a != frag.position() || z != frag.position() + frag.length())
            continue;
          auto nf = cf;
          scaleImage(nf);
          if (nf != cf)
            fragments.append({frag.position(), frag.position() + frag.length(),
                              nf});
        } else if (!cf.hasProperty(ZoomMeta::PointSize) &&
                   cf.fontPointSize() > 0) {
          auto nf = cf;
          ZoomMeta::setDisplayPointSize(nf, cf.fontPointSize(), factor);
          if (nf != cf)
            fragments.append({a, z, nf});
        }
      }
    }
    if (fragments.isEmpty() && blocks.isEmpty())
      return;
    QTextCursor edit(doc);
    edit.beginEditBlock();
    for (const auto &change : fragments) {
      edit.setPosition(change.from);
      edit.setPosition(change.to, QTextCursor::KeepAnchor);
      edit.setCharFormat(change.format);
    }
    for (const auto &change : blocks) {
      edit.setPosition(change.position);
      edit.setBlockCharFormat(change.format);
    }
    edit.endEditBlock();
  }

void WritingPage::copyPlain() {
    auto c = textCursor();
    if (!c.hasSelection())
      return;
    QApplication::clipboard()->setText(
        c.selectedText().replace(QChar::ParagraphSeparator, '\n'));
  }

void WritingPage::copyRich() {
    auto c = textCursor();
    if (!c.hasSelection())
      return;
    auto *mime = new QMimeData;
    mime->setText(c.selectedText().replace(QChar::ParagraphSeparator, '\n'));
    std::unique_ptr<QTextDocument> copy(document()->clone());
    copy->setProperty("guidanceZoomFactor", ZoomMeta::factor(document()));
    QTextCursor trim(copy.get());
    const int start = c.selectionStart(), end = c.selectionEnd(),
              len = end - start;
    if (start > 0) {
      trim.setPosition(0);
      trim.setPosition(start, QTextCursor::KeepAnchor);
      trim.removeSelectedText();
    }
    const int total = qMax(0, copy->characterCount() - 1);
    if (len < total) {
      trim.setPosition(len);
      trim.setPosition(total, QTextCursor::KeepAnchor);
      trim.removeSelectedText();
    }
    // Both clipboard flavors come from the trimmed clone without
    // runtime derived state: the Guidance payload is recomputed on
    // load, and the plain HTML flavor must not leak our derived
    // letter-spacing or AutoFamily fonts either. Table widths are
    // restored to the stored originals for the same reason
    // (RichDocument::write does it again for its own clone).
    Markdown::stripMonoSpacing(copy.get());
    Markdown::stripDerivedFontFamilies(copy.get());
    Markdown::restoreTableWidths(copy.get());
    Markdown::restoreImageSizes(copy.get());
    Markdown::stripZoomState(copy.get());
    {
      QTextCursor whole(copy.get());
      whole.setPosition(0);
      whole.setPosition(len, QTextCursor::KeepAnchor);
      mime->setHtml(QTextDocumentFragment(whole).toHtml());
    }
    mime->setData("application/x-guidance-rich",
                  RichDocument::write(copy.get()).toUtf8());
    QApplication::clipboard()->setMimeData(mime);
  }

bool WritingPage::pasteHtml(const QString &html) {
    if (html.size() > kMaxPasteHtmlSize) {
      if (pasteTooLarge)
        pasteTooLarge();
      return false;
    }
    auto c = textCursor();
    const int startPos = c.hasSelection() ? c.selectionStart() : c.position();
    QString normalized = normalizeClipboardHtml(html);
    if (preferences().value(PreferenceKey::kCopyPastedImages, PreferenceDefault::kCopyPastedImages).toBool())
      normalized = localizeEmbeddedImagesInHtml(normalized);
    c.beginEditBlock();
    c.insertHtml(normalized);
    const int endPos = c.position();
    {
      // Qt's HTML import leaves BlockBottomMargin unset when the pasted
      // CSS specifies only a line height (it reports bottomMargin() as 0
      // without the property). Restore the standard body gap for those
      // plain body paragraphs so pasted blocks do not collapse into one
      // continuous line block; explicit margins and non-body blocks keep
      // their imported formatting.
      const int gap =
          qRound(Markdown::standardParagraphFormat().bottomMargin());
      QList<QPair<int, QTextBlockFormat>> gaps;
      for (auto b = document()->findBlock(startPos);
           b.isValid() && b.position() < endPos; b = b.next()) {
        const auto format = b.blockFormat();
        if (format.hasProperty(QTextFormat::BlockBottomMargin) ||
            format.headingLevel() != 0 || b.textList())
          continue;
        QTextCursor cursorAt(b);
        if (cursorAt.currentTable() || Markdown::code(b) ||
            format.intProperty(QTextFormat::BlockQuoteLevel) > 0)
          continue;
        auto fixed = format;
        fixed.setBottomMargin(gap);
        gaps.append({b.position(), fixed});
      }
      for (const auto &change : gaps) {
        QTextCursor fix(document());
        fix.setPosition(change.first);
        fix.setBlockFormat(change.second);
      }
    }
    const auto removed = Markdown::stripInvalidImages(document());
    int shift = 0;
    for (int pos : removed)
      if (pos >= startPos && pos < endPos)
        ++shift;
    const int insertedEnd = qMax(startPos, endPos - shift);
    normalizeInsertedZoom(startPos, insertedEnd);
    c.setPosition(insertedEnd);
    c.endEditBlock();
    setTextCursor(c);
    if (shift > 0 && droppedPasteImages)
      droppedPasteImages(shift);
    return true;
  }

bool WritingPage::insertGuidanceRich(const QMimeData *mime) {
    if (!mime->hasFormat("application/x-guidance-rich") ||
        mime->data("application/x-guidance-rich").size() >
        kMaxRichClipboardBytes)
      return false;
    // GuidanceDocument confines loading during parsing; RichDocument
    // additionally strips any invalid image fragments.
    GuidanceDocument temp;
    temp.setBaseUrl(document()->baseUrl());
    if (!RichDocument::read(
            &temp, QString::fromUtf8(
                       mime->data("application/x-guidance-rich"))))
      return false;
    QTextCursor c = textCursor();
    const int startPos = c.hasSelection() ? c.selectionStart() : c.position();
    c.beginEditBlock();
    c.insertFragment(QTextDocumentFragment(&temp));
    const int endPos = c.position();
    normalizeInsertedZoom(startPos, endPos);
    c.endEditBlock();
    setTextCursor(c);
    return true;
  }

void WritingPage::pasteRich() {
    auto *mime = QApplication::clipboard()->mimeData();
    if (!mime)
      return;
    if (mime->hasFormat("application/x-guidance-rich") &&
        mime->data("application/x-guidance-rich").size() >
        kMaxRichClipboardBytes)
      return;
    if (insertGuidanceRich(mime))
      return;
    if (mime->hasHtml()) {
      pasteHtml(mime->html());
      return;
    }
    if (mime->hasImage() || mime->hasUrls()) {
      insertFromMimeData(mime);
      return;
    }
    if (mime->hasText()) {
      auto c = textCursor();
      c.insertText(mime->text());
      setTextCursor(c);
    }
  }

void WritingPage::pastePlain() {
    auto *mime = QApplication::clipboard()->mimeData();
    if (!mime)
      return;
    auto c = textCursor();
    c.insertText(mime->text());
    setTextCursor(c);
  }

QString WritingPage::normalizeClipboardHtml(QString html) const {
    static const QRegularExpression sizeRule(
        R"(font-size\s*:\s*([0-9]+(?:\.[0-9]+)?)\s*(px|pt|em|rem|%))",
        QRegularExpression::CaseInsensitiveOption);
    double baseSize = document()->defaultFont().pointSizeF();
    const double factor = ZoomMeta::factor(document());
    if (factor > 0.01)
      baseSize /= factor;
    if (baseSize <= 0)
      baseSize = 11.0;
    QString result;
    int last = 0;
    auto it = sizeRule.globalMatch(html);
    while (it.hasNext()) {
      const auto match = it.next();
      const double value = match.captured(1).toDouble();
      const QString unit = match.captured(2).toLower();
      double points = value;
      if (unit == "px")
        points = value * 0.75;
      else if (unit == "em" || unit == "rem")
        points = value * baseSize;
      else if (unit == "%")
        points = value * baseSize / 100.0;
      points = qBound(1.0, points, 400.0);
      result += html.mid(last, match.capturedStart() - last);
      result += QString("font-size:%1pt").arg(points, 0, 'g', 5);
      last = match.capturedEnd();
    }
    result += html.mid(last);
    return result;
  }

void WritingPage::keyPressEvent(QKeyEvent *event) {
    if (isReadOnly()) {
      QTextEdit::keyPressEvent(event);
      return;
    }
    if (event->key() == Qt::Key_Escape &&
        (dragMode != None || imageMoveCandidate)) {
      cancelImageDrag();
      event->accept();
      return;
    }
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
        selectedImage >= 0 && selectedImageCursor(nullptr)) {
      // Enter with an image character selected used to replace the
      // image with a paragraph break. Keep the image and put the caret
      // in a fresh paragraph after its block instead.
      if (insertParagraphAfterImage(selectedImage)) {
        event->accept();
        return;
      }
    }
    const bool ctrlOnly =
        (event->modifiers() & ~Qt::KeypadModifier) == Qt::ControlModifier;
    if (ctrlOnly && event->key() == Qt::Key_C) {
      if (preferences().value(PreferenceKey::kCopyRichByDefault, PreferenceDefault::kCopyRichByDefault).toBool())
        copyRich();
      else
        copyPlain();
      return;
    }
    if (ctrlOnly && event->key() == Qt::Key_V) {
      if (preferences().value(PreferenceKey::kPasteRichByDefault, PreferenceDefault::kPasteRichByDefault).toBool())
        pasteRich();
      else
        pastePlain();
      return;
    }
    if (ctrlOnly && event->key() == Qt::Key_X) {
      auto c = textCursor();
      if (!c.hasSelection()) {
        event->ignore();
        return;
      }
      const bool rich = preferences().value(PreferenceKey::kCopyRichByDefault, PreferenceDefault::kCopyRichByDefault).toBool();
      if (rich)
        copyRich();
      else
        copyPlain();
      c.removeSelectedText();
      setTextCursor(c);
      return;
    }
    const bool lineBreak = event->key() == Qt::Key_Return ||
                           event->key() == Qt::Key_Enter;
    const bool plainLineBreak =
        lineBreak &&
        !(event->modifiers() &
          (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier));
    // Qt's default Return on an empty paragraph clears the paragraph
    // format and returns without inserting a block. Body paragraphs
    // always carry explicit spacing here (standard 155% line height
    // and bottom margin), so that reset would swallow the second
    // Return and leave a following typed line without paragraph gap.
    // Insert the empty body paragraph ourselves while keeping the
    // format; lists, code, quotes and headings keep Qt's behavior.
    if (plainLineBreak &&
        (event->modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier) {
      const QTextCursor current = textCursor();
      const QTextBlock block = current.block();
      if (!current.hasSelection() && block.isValid() &&
          block.text().isEmpty() && !Markdown::code(block) &&
          !block.textList() &&
          block.blockFormat().headingLevel() == 0 &&
          block.blockFormat().intProperty(QTextFormat::BlockQuoteLevel) <= 0) {
        const auto standard = Markdown::standardParagraphFormat();
        auto format = block.blockFormat();
        if (format.lineHeight() <= 0 && format.topMargin() <= 0 &&
            format.bottomMargin() <= 0) {
          format.setTopMargin(standard.topMargin());
          format.setLineHeight(standard.lineHeight(),
                               standard.lineHeightType());
          format.setBottomMargin(standard.bottomMargin());
        }
        QTextCharFormat input = currentCharFormat();
        if (Markdown::special(input))
          input = QTextCharFormat();
        QTextCursor c = current;
        c.beginEditBlock();
        c.insertBlock(format, input);
        c.endEditBlock();
        setTextCursor(c);
        ensureCursorVisible();
        event->accept();
        return;
      }
    }
    QTextEdit::keyPressEvent(event);
    if (plainLineBreak) {
      const QTextBlock block = textCursor().block();
      if (block.isValid() && !Markdown::code(block) &&
          (block.textList() ||
           (block.previous().isValid() && block.previous().textList())))
        refreshListFormatting(block);
    }
  }

void WritingPage::contextMenuEvent(QContextMenuEvent *event) {
    if (isReadOnly()) {
      QMenu menu(this);
      const bool hasSelection = textCursor().hasSelection();
      auto *copyRichAction =
          menu.addAction("复制（保留格式）", this, [this] { copyRich(); });
      copyRichAction->setEnabled(hasSelection);
      auto *copyPlainAction =
          menu.addAction("复制为纯文本", this, [this] { copyPlain(); });
      copyPlainAction->setEnabled(hasSelection);
      menu.addSeparator();
      menu.addAction("全选", this, [this] { selectAll(); });
      menu.exec(event->globalPos());
      event->accept();
      return;
    }
    QMenu menu(this);
    const bool hasSelection = textCursor().hasSelection();
    auto *undoAction = menu.addAction("撤销", this, [this] { undo(); });
    undoAction->setEnabled(document()->isUndoAvailable());
    auto *redoAction = menu.addAction("重做", this, [this] { redo(); });
    redoAction->setEnabled(document()->isRedoAvailable());
    menu.addSeparator();
    auto *cutAction = menu.addAction("剪切", this, [this] { cut(); });
    cutAction->setEnabled(hasSelection);
    auto *copyRichAction =
        menu.addAction("复制（保留格式）", this, [this] { copyRich(); });
    copyRichAction->setEnabled(hasSelection);
    auto *copyPlainAction =
        menu.addAction("复制为纯文本", this, [this] { copyPlain(); });
    copyPlainAction->setEnabled(hasSelection);
    menu.addSeparator();
    menu.addAction("粘贴（保留格式）", this, [this] { pasteRich(); });
    menu.addAction("粘贴为纯文本", this, [this] { pastePlain(); });
    int imagePos = -1;
    QRect imageBox;
    const QPoint pos = event->pos();
    if (!imageAt(pos, &imagePos, &imageBox))
      imageAt(pos - viewport()->pos(), &imagePos, &imageBox);
    if (imagePos >= 0) {
      QTextCursor ic(document());
      ic.setPosition(imagePos);
      ic.setPosition(imagePos + 1, QTextCursor::KeepAnchor);
      if (ic.charFormat().isImageFormat()) {
        const QString name = ic.charFormat().toImageFormat().name();
        const QString filePath = resolveAssetFile(name);
        if (!filePath.isEmpty()) {
          menu.addSeparator();
          menu.addAction("打开图片", this, [filePath] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(filePath));
          });
          menu.addAction("打开所在目录", this, [filePath] {
            QDesktopServices::openUrl(
                QUrl::fromLocalFile(QFileInfo(filePath).absolutePath()));
          });
        }
        menu.addSeparator();
        menu.addAction("在图片后插入段落", this, [this, imagePos] {
          if (insertParagraphAfterImage(imagePos))
            setFocus();
        });
      }
    }
    menu.addSeparator();
    menu.addAction("全选", this, [this] { selectAll(); });
    menu.exec(event->globalPos());
    event->accept();
  }

bool WritingPage::canInsertFromMimeData(const QMimeData *data) const {
    if (isReadOnly())
      return false;
    return data->hasImage() || data->hasUrls() ||
           QTextEdit::canInsertFromMimeData(data);
  }

void WritingPage::insertFromMimeData(const QMimeData *data) {
    if (isReadOnly())
      return;
    if (data->hasImage()) {
      if (insertPicture)
        insertPicture(qvariant_cast<QImage>(data->imageData()));
      return;
    }
    if (data->hasUrls()) {
      bool handled = false;
      for (auto url : data->urls())
        if (url.isLocalFile()) {
          QImage image;
          decodeBoundedImageFile(url.toLocalFile(), true, image);
          if (!image.isNull() && insertPicture) {
            // Always store a copy under assets/: embedding the dropped
            // file's absolute path would leak local paths into saved
            // documents and exports, and display is asset-only now.
            insertPicture(image);
            handled = true;
          }
        }
      if (handled)
        return;
    }
    if (insertGuidanceRich(data))
      return;
    if (data->hasHtml()) {
      pasteHtml(data->html());
      return;
    }
    if (data->hasText()) {
      auto c = textCursor();
      c.insertText(data->text());
      setTextCursor(c);
      return;
    }
    QTextEdit::insertFromMimeData(data);
  }

void WritingPage::paintEvent(QPaintEvent *event) {
    QTextEdit::paintEvent(event);
    const bool showDrop =
        dragMode == ImageMove && imageDropPos >= 0 &&
        !imageDropIndicator.isNull();
    if (selectedImage < 0 && !showDrop)
      return;
    QPainter painter(viewport());
    const QColor color = palette().highlight().color();
    if (showDrop) {
      painter.setPen(QPen(color, 2));
      painter.drawLine(imageDropIndicator.topLeft(),
                       imageDropIndicator.bottomLeft());
    }
    if (selectedImage < 0)
      return;
    QRect rect;
    if (!imageRectFor(selectedImage, &rect))
      return;
    painter.setPen(QPen(color, 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(rect.adjusted(0, 0, -1, -1));
    painter.setBrush(color);
    // Only the right edge, bottom edge and bottom-right corner are
    // draggable handles; left/top stay fixed.
    for (const QPoint &point :
         {QPoint(rect.right(), rect.center().y()),
          QPoint(rect.center().x(), rect.bottom()), rect.bottomRight()}) {
      QRect handle(0, 0, 7, 7);
      handle.moveCenter(point);
      painter.drawRect(handle);
    }
  }

void WritingPage::mousePressEvent(QMouseEvent *event) {
    if (isReadOnly()) {
      imageMoveCandidate = false;
      clearImageSelection();
      QTextEdit::mousePressEvent(event);
      return;
    }
    if (event->button() == Qt::LeftButton &&
        event->modifiers().testFlag(Qt::ShiftModifier)) {
      // Shift+click bypasses image selection/move/resize so the base
      // text edit can place the caret next to or after an image.
      imageMoveCandidate = false;
      clearImageSelection();
      if (placeCaretBelowTrailingImage(event->position().toPoint())) {
        event->accept();
        return;
      }
      QTextCursor c = textCursor();
      if (c.hasSelection()) {
        c.clearSelection();
        setTextCursor(c);
      }
      // Let the base edit place a plain caret at the clicked position
      // instead of extending the previous (image) selection.
      QMouseEvent plain(event->type(), event->position(),
                        event->globalPosition(), event->button(),
                        event->buttons(),
                        event->modifiers() & ~Qt::ShiftModifier,
                        event->pointingDevice());
      QTextEdit::mousePressEvent(&plain);
      event->accept();
      return;
    }
    if (event->button() == Qt::LeftButton) {
      const QPoint pos = event->position().toPoint();
      int imagePos = -1;
      QRect rect;
      if (imageAt(pos, &imagePos, &rect)) {
        int handle = 0;
        // Read the image format through a local cursor; the widget
        // cursor is only moved for a body press below.
        QTextCursor c(document());
        c.setPosition(imagePos);
        c.setPosition(imagePos + 1, QTextCursor::KeepAnchor);
        if (nearImageHandle(rect, pos, handle)) {
          const QTextImageFormat imageFormat =
              c.charFormat().toImageFormat();
          QSizeF display = imageDisplaySize(imageFormat);
          if (!(display.width() > 0) || !(display.height() > 0))
            display = QSizeF(rect.size());
          // A handle drag must not select the image cursor: selecting a
          // tall image scrolls it back to its top, and the drag works
          // from the geometry captured here anyway.
          selectedImage = imagePos;
          dragMode = ImageResize;
          dragImagePos = imagePos;
          dragHandle = handle;
          dragStartPos = pos;
          dragStartImageFormat = imageFormat;
          // The drag base is what is on screen now (fit and zoom
          // included); the stored logical size may be much larger.
          dragStartDisplaySize =
              QSizeF(qMax(1.0, display.width()), qMax(1.0, display.height()));
          dragStartZoom = imageZoomFactor();
          imageResizeEditStarted = false;
          imageMoveCandidate = false;
          imageDropPos = -1;
          imageDropIndicator = QRect();
        } else {
          selectedImage = imagePos;
          setImageCursorKeepingScroll(c);
          // Arm a move drag; it only starts after the drag threshold
          // so a plain click still just selects the image.
          dragMode = None;
          dragImagePos = imagePos;
          dragStartPos = pos;
          imageMoveCandidate = true;
          imageDropPos = -1;
          imageDropIndicator = QRect();
        }
        viewport()->update();
        event->accept();
        return;
      }
      imageMoveCandidate = false;
      QTextTable *table = nullptr;
      int column = 0;
      if (tableBoundaryAt(pos, &table, &column)) {
        dragMode = TableResize;
        dragTable = table;
        dragColumn = column;
        dragStartPos = pos;
        // Drag from the stored original widths, not the fitted
        // display widths: scale converts display-pixel deltas to
        // original pixels (1.0 when the table is not fitted).
        const QList<int> displayWidths = tableColumnWidths(table);
        const QList<QTextLength> original =
            Markdown::originalConstraints(table);
        dragStartWidths =
            original.size() == table->columns()
                ? resolvedWidths(table, original)
                : displayWidths;
        qint64 displayTotal = 0, originalTotal = 0;
        for (int w : displayWidths)
          displayTotal += w;
        for (int w : dragStartWidths)
          originalTotal += w;
        dragWidthScale = displayTotal > 0 && originalTotal > 0
                             ? double(originalTotal) / double(displayTotal)
                             : 1.0;
        viewport()->setCursor(Qt::SplitHCursor);
        event->accept();
        return;
      }
      if (selectedImage >= 0) {
        selectedImage = -1;
        viewport()->update();
      }
      if (placeCaretBelowTrailingImage(pos)) {
        event->accept();
        return;
      }
    }
    QTextEdit::mousePressEvent(event);
  }

void WritingPage::mouseMoveEvent(QMouseEvent *event) {
    if (isReadOnly()) {
      QTextEdit::mouseMoveEvent(event);
      return;
    }
    const QPoint pos = event->position().toPoint();
    if (dragMode == ImageResize) {
      resizeImageTo(pos);
      event->accept();
      return;
    }
    if (dragMode == ImageMove) {
      updateImageMoveTarget(pos);
      viewport()->update();
      event->accept();
      return;
    }
    if (imageMoveCandidate) {
      if ((pos - dragStartPos).manhattanLength() >=
          QApplication::startDragDistance()) {
        int imagePos = -1;
        QRect rect;
        if (imageAt(dragStartPos, &imagePos, &rect) &&
            imagePos == dragImagePos) {
          dragMode = ImageMove;
          imageMoveCandidate = false;
          selectedImage = dragImagePos;
          viewport()->setCursor(Qt::ClosedHandCursor);
          updateImageMoveTarget(pos);
          viewport()->update();
        } else {
          imageMoveCandidate = false;
        }
      }
      event->accept();
      return;
    }
    if (dragMode == TableResize) {
      resizeTableTo(pos);
      event->accept();
      return;
    }
    int imagePos = -1, handle = 0;
    QRect imageBox;
    if (imageAt(pos, &imagePos, &imageBox) &&
        nearImageHandle(imageBox, pos, handle)) {
      const bool horizontal = handle & 2;
      const bool vertical = handle & 8;
      Qt::CursorShape shape = Qt::SizeHorCursor;
      if (horizontal && vertical)
        shape = Qt::SizeFDiagCursor;
      else if (vertical)
        shape = Qt::SizeVerCursor;
      viewport()->setCursor(shape);
      event->accept();
      return;
    }
    QTextTable *table = nullptr;
    int column = 0;
    if (tableBoundaryAt(pos, &table, &column)) {
      viewport()->setCursor(Qt::SplitHCursor);
      event->accept();
      return;
    }
    if (viewport()->cursor().shape() != Qt::IBeamCursor)
      viewport()->setCursor(Qt::IBeamCursor);
    QTextEdit::mouseMoveEvent(event);
  }

bool WritingPage::eventFilter(QObject *watched, QEvent *event) {
    if (watched == viewport() && event->type() == QEvent::Resize)
      updateScrollPastEnd();
    if (watched == viewport() && event->type() == QEvent::Leave &&
        dragMode == None)
      viewport()->setCursor(Qt::IBeamCursor);
    if (watched == this) {
      const auto type = event->type();
      if (type == QEvent::MouseButtonPress) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() == Qt::LeftButton &&
            inLeftMargin(mouse->position().toPoint())) {
          const QTextBlock block = blockAtPageY(mouse->position().toPoint().y());
          if (block.isValid()) {
            marginAnchorBlock = block.blockNumber();
            marginDragging = true;
            selectMarginLines(mouse->position().toPoint().y());
            setFocus();
            return true;
          }
        }
      } else if (type == QEvent::MouseMove) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        const QPoint pos = mouse->position().toPoint();
        if (inLeftMargin(pos)) {
          if (marginDragging)
            selectMarginLines(pos.y());
          if (!marginCursorActive) {
            setCursor(marginArrow);
            marginCursorActive = true;
          }
          return true;
        }
        if (marginCursorActive && !marginDragging) {
          setCursor(Qt::ArrowCursor);
          marginCursorActive = false;
        }
      } else if (type == QEvent::MouseButtonRelease) {
        if (marginDragging) {
          marginDragging = false;
          return true;
        }
      } else if (type == QEvent::Leave) {
        if (marginCursorActive && !marginDragging) {
          setCursor(Qt::ArrowCursor);
          marginCursorActive = false;
        }
      }
    }
    return QTextEdit::eventFilter(watched, event);
  }

void WritingPage::mouseReleaseEvent(QMouseEvent *event) {
    if (isReadOnly()) {
      QTextEdit::mouseReleaseEvent(event);
      return;
    }
    if (dragMode == ImageMove) {
      const QPoint pos = event->position().toPoint();
      updateImageMoveTarget(pos);
      const int fromPos = dragImagePos;
      const int toPos = imageDropPos;
      dragMode = None;
      dragImagePos = -1;
      imageDropPos = -1;
      imageDropIndicator = QRect();
      imageMoveCandidate = false;
      viewport()->setCursor(Qt::IBeamCursor);
      if (toPos >= 0 && fromPos >= 0 && toPos != fromPos) {
        moveImageTo(fromPos, toPos);
      } else if (fromPos >= 0) {
        selectedImage = fromPos;
      }
      viewport()->update();
      event->accept();
      return;
    }
    if (dragMode == ImageResize) {
      finishImageResize();
      event->accept();
      return;
    }
    if (dragMode == TableResize) {
      dragMode = None;
      dragTable = nullptr;
      dragColumn = 0;
      dragStartWidths.clear();
      dragWidthScale = 1.0;
      viewport()->setCursor(Qt::IBeamCursor);
      event->accept();
      return;
    }
    if (imageMoveCandidate) {
      imageMoveCandidate = false;
      event->accept();
      return;
    }
    QTextEdit::mouseReleaseEvent(event);
  }

void WritingPage::updateScrollPastEnd() {
    if (adjustingScrollMargin)
      return;
    auto format = document()->rootFrame()->frameFormat();
    const qreal extra = qMax(0, viewport()->height());
    if (qAbs(format.bottomMargin() - extra) <= 0.5)
      return;
    format.setBottomMargin(extra);
    // The extra scroll room is derived view state: writing the
    // root frame format must not leave a GroupFormatChange undo
    // step, a dirty mark, or an edited() callback behind.
    adjustingScrollMargin = true;
    DerivedStateGuard guard(this);
    applyWithoutUndo(document(), [&] {
      document()->rootFrame()->setFrameFormat(format);
    });
    adjustingScrollMargin = false;
  }

void WritingPage::resizeEvent(QResizeEvent *event) {
    // QTextEdit synchronizes the document text width with the
    // viewport inside its own resize handling (and a viewport
    // margin change can do the same before any nested resizeEvent
    // runs); that width sync changes the root frame format and
    // would otherwise leave a GroupFormatChange undo step and a
    // dirty mark for what is only a window resize. Treat the
    // margins/base/sync segment as derived state. A nested
    // resizeEvent triggered from inside it sees the flag already
    // set and restores it on the way out.
    {
      DerivedStateGuard guard(this);
      applyWithoutUndo(document(), [&] {
        updateSideMargins();
        QTextEdit::resizeEvent(event);
        document()->setTextWidth(viewport()->width());
      });
    }
    fitLargeImages();
    fitTablesToWidth();
    scheduleMonoApply();
    updateScrollPastEnd();
  }
