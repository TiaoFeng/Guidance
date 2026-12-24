#include "markdown.h"
#include "document.h"
#include "image_utils.h"
#include <QDir>
#include <QFontMetricsF>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QTextCursor>
#include <QTextList>
#include <QUrl>
#include <cmath>

QString safeAssetRelativePath(const QString &name) {
  if (name.isEmpty() || name.contains(QChar('\\')))
    return {};
  const QString clean = QDir::cleanPath(name);
  if (!clean.startsWith(QStringLiteral("assets/")))
    return {};
  const QString rest = clean.mid(7);
  if (rest.isEmpty() || rest.contains(QChar('/')))
    return {};
  return clean;
}


namespace {

bool hasZoomDerivedProperties(const QTextCharFormat &format) {
  return format.hasProperty(ZoomMeta::PointSize) ||
         format.hasProperty(ZoomMeta::ImageWidth) ||
         format.hasProperty(ZoomMeta::ImageHeight) ||
         format.hasProperty(ZoomMeta::DocumentFactor) ||
         format.property(ZoomMeta::NaturalImage).toBool();
}

bool hasOutOfRangeHeading(QTextDocument *doc) {
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    const int level = b.blockFormat().headingLevel();
    if (level < 0 || level > RichDocument::kMaxHeadingLevel)
      return true;
  }
  return false;
}

// Qt's Markdown writer sizes heading prefixes from the raw block heading
// level. Metadata parsing rejects out-of-range levels, but a format set
// programmatically must not be able to make serialization allocate
// gigabytes, so clamp them on the private clone handed to Qt.
void clampHeadingLevels(QTextDocument *doc) {
  struct Change {
    int position;
    int level;
  };
  QList<Change> changes;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    const int level = b.blockFormat().headingLevel();
    if (level < 0 || level > RichDocument::kMaxHeadingLevel)
      changes.append({b.position(),
                      qBound(0, level, RichDocument::kMaxHeadingLevel)});
  }
  for (const auto &change : changes) {
    auto b = doc->findBlock(change.position);
    QTextBlockFormat format = b.blockFormat();
    format.setHeadingLevel(change.level);
    QTextCursor cursor(b);
    cursor.setBlockFormat(format);
  }
}

} // namespace

namespace Markdown {
bool code(const QTextBlock &b) {
  return b.isValid() &&
         (b.blockFormat().hasProperty(QTextFormat::BlockCodeLanguage) ||
          b.blockFormat().hasProperty(QTextFormat::BlockCodeFence));
}

bool special(const QTextCharFormat &f) {
  return f.isImageFormat() || f.fontFixedPitch() || f.isAnchor() ||
         f.objectType() != QTextFormat::NoObject;
}

bool hasImage(const QTextBlock &b) {
  if (!b.isValid())
    return false;
  for (auto it = b.begin(); !it.atEnd(); ++it) {
    const QTextFormat f = it.fragment().charFormat();
    if (f.isImageFormat() &&
        !f.property(PreviewMeta::FormulaImage).toBool())
      return true;
  }
  return false;
}

QTextBlockFormat normalizedImageParagraphFormat(const QTextBlock &b) {
  QTextBlockFormat format = b.blockFormat();
  if (!b.isValid() || code(b))
    return format;
  const bool marked = format.hasProperty(BlockMeta::ImageLineHeight);
  if (hasImage(b)) {
    format.setLineHeight(kImageLineHeightPercent,
                         QTextBlockFormat::ProportionalHeight);
    format.setProperty(BlockMeta::ImageLineHeight, true);
  } else if (marked) {
    format.setLineHeight(format.headingLevel() ? kHeadingLineHeightPercent
                                               : kBodyLineHeightPercent,
                         QTextBlockFormat::ProportionalHeight);
    format.clearProperty(BlockMeta::ImageLineHeight);
  }
  return format;
}

QTextBlockFormat codeBlockAppearance(QTextBlockFormat format,
                                     const QColor &background) {
  format.setBackground(background);
  // Qt paints a block background over the text layout rect, which does not
  // include extra proportional line-height leading. A 100% line height keeps
  // consecutive code lines continuously shaded (including empty and wrapped
  // lines); outer spacing is applied per code group instead of per line.
  format.setLineHeight(100, QTextBlockFormat::ProportionalHeight);
  format.setLeftMargin(12);
  format.setRightMargin(12);
  format.setBottomMargin(0);
  format.setTopMargin(0);
  format.setNonBreakableLines(true);
  return format;
}

void normalizeParagraphFormatting(QTextDocument *doc,
                                  const QColor &codeBackground,
                                  int bodyLineHeightPercent) {
  if (!doc)
    return;
  const int bodyLineHeight = qBound(80, bodyLineHeightPercent, 300);
  struct Change {
    int position = 0;
    QTextBlockFormat format;
  };
  QList<Change> changes;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    auto format = b.blockFormat();
    format.setTopMargin(0);
    if (!code(b)) {
      if (hasImage(b)) {
        // The body leading does not belong on an image line; the marker lets
        // the derived pass restore the body height once the image is gone.
        format.setLineHeight(kImageLineHeightPercent,
                             QTextBlockFormat::ProportionalHeight);
        format.setProperty(BlockMeta::ImageLineHeight, true);
      } else {
        format.setLineHeight(
            format.headingLevel() ? kHeadingLineHeightPercent
                                  : bodyLineHeight,
            QTextBlockFormat::ProportionalHeight);
        format.clearProperty(BlockMeta::ImageLineHeight);
      }
    }
    format.setBottomMargin(b.textList() ? 2 : kBodyBottomMargin);
    if (code(b)) {
      format = codeBlockAppearance(format, codeBackground);
      format.clearProperty(BlockMeta::ImageLineHeight);
    }
    if (format != b.blockFormat())
      changes.append({b.position(), format});
  }
  if (changes.isEmpty())
    return;
  QTextCursor edit(doc);
  edit.beginEditBlock();
  for (const auto &change : changes) {
    edit.setPosition(change.position);
    edit.setBlockFormat(change.format);
  }
  edit.endEditBlock();
  doc->clearUndoRedoStacks();
}

double headingPointSize(const QTextDocument *doc, int level,
                        double fallbackBaseSize) {
  static const double scale[] = {2.0, 1.6, 1.35, 1.2, 1.1, 1.0};
  double body = 0.0;
  if (doc) {
    const double factor = ZoomMeta::factor(doc);
    body = doc->defaultFont().pointSizeF();
    if (factor > 0.01)
      body /= factor;
  }
  if (body <= 0)
    body = fallbackBaseSize;
  return level > 0 ? body * scale[qBound(1, level, 6) - 1] : body;
}

void normalizeHeadingSizes(QTextDocument *doc, double fallbackBaseSize) {
  if (!doc)
    return;
  const double factor = ZoomMeta::factor(doc);
  QTextCursor edit(doc);
  edit.beginEditBlock();
  bool changed = false;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    const int level = b.blockFormat().headingLevel();
    if (level <= 0)
      continue;
    const double heading = headingPointSize(doc, level, fallbackBaseSize);
    const double expected = heading * factor;
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      auto frag = it.fragment();
      auto f = frag.charFormat();
      if (f.isImageFormat() && f.property(PreviewMeta::FormulaImage).toBool())
        continue;
      bool changedFormat = false;
      if (f.hasProperty(QTextFormat::FontSizeAdjustment)) {
        f.clearProperty(QTextFormat::FontSizeAdjustment);
        if (f.fontPointSize() <= 0 && !f.hasProperty(ZoomMeta::PointSize))
          ZoomMeta::setDisplayPointSize(f, heading, factor);
        f.setProperty(InlineMeta::HeadingSize, true);
        changedFormat = true;
      } else if (!f.property(InlineMeta::HeadingSize).toBool() &&
                 f.fontPointSize() > 0 &&
                 qAbs(f.fontPointSize() - expected) < 0.05) {
        // Loaded rich/Markdown headings carry the level size explicitly;
        // mark matching sizes as derived so later default-font changes can
        // re-derive them. The runtime-only marker is not persisted, so an
        // explicit user size equal to the preset is treated as derived.
        f.setProperty(InlineMeta::HeadingSize, true);
        changedFormat = true;
      }
      if (!changedFormat)
        continue;
      edit.setPosition(frag.position());
      edit.setPosition(frag.position() + frag.length(),
                       QTextCursor::KeepAnchor);
      edit.setCharFormat(f);
      changed = true;
    }
  }
  edit.endEditBlock();
  if (changed)
    doc->clearUndoRedoStacks();
}

QList<QPair<int, QTextBlockFormat>> normalizedCodeBlockChanges(
    const QTextDocument *doc, const QColor &codeBackground) {
  QList<QPair<int, QTextBlockFormat>> changes;
  if (!doc)
    return changes;
  const qreal gap = standardParagraphFormat().bottomMargin();
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    if (!code(b))
      continue;
    const bool nonBreakable = b.blockFormat().nonBreakableLines();
    auto format = b.blockFormat();
    format = codeBlockAppearance(format, codeBackground);
    // Keep the existing non-breakable choice on loaded blocks: a wrapped code
    // line still gets a continuous background at 100% line height.
    format.setNonBreakableLines(nonBreakable);
    const bool prevCode = sameCodeBlock(b, b.previous());
    const bool nextCode = sameCodeBlock(b, b.next());
    format.setTopMargin(prevCode ? 0 : gap);
    format.setBottomMargin(nextCode ? 0 : gap);
    if (format != b.blockFormat())
      changes.append({b.position(), format});
  }
  return changes;
}

void normalizeCodeBlockFormatting(QTextDocument *doc,
                                  const QColor &codeBackground) {
  if (!doc)
    return;
  const auto changes = normalizedCodeBlockChanges(doc, codeBackground);
  if (changes.isEmpty())
    return;
  QTextCursor edit(doc);
  edit.beginEditBlock();
  for (const auto &change : changes) {
    edit.setPosition(change.first);
    edit.setBlockFormat(change.second);
  }
  edit.endEditBlock();
  doc->clearUndoRedoStacks();
}

void normalizeImageParagraphFormatting(QTextDocument *doc) {
  if (!doc)
    return;
  struct Change {
    int position = 0;
    QTextBlockFormat format;
  };
  QList<Change> changes;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    QTextBlockFormat format = normalizedImageParagraphFormat(b);
    if (format != b.blockFormat())
      changes.append({b.position(), format});
  }
  if (changes.isEmpty())
    return;
  QTextCursor edit(doc);
  edit.beginEditBlock();
  for (const auto &change : changes) {
    edit.setPosition(change.position);
    edit.setBlockFormat(change.format);
  }
  edit.endEditBlock();
}

QList<QPair<int, QTextCharFormat>> listMarkerFontChanges(
    const QTextDocument *doc, const QStringList &globalPrimary,
    const QString &globalEnglish, const QTextBlock &onlyBlock) {
  QList<QPair<int, QTextCharFormat>> changes;
  if (!doc || (globalPrimary.isEmpty() && globalEnglish.isEmpty()))
    return changes;
  for (auto b = onlyBlock.isValid() ? onlyBlock : doc->begin();
       b.isValid(); b = onlyBlock.isValid() ? QTextBlock() : b.next()) {
    if (code(b) || !b.textList())
      continue;
    int style = b.textList()->format().style();
    if (b.blockFormat().hasProperty(QTextFormat::ListStyle))
      style = b.blockFormat().intProperty(QTextFormat::ListStyle);
    const bool asciiMarker =
        style != QTextListFormat::ListDisc &&
        style != QTextListFormat::ListCircle &&
        style != QTextListFormat::ListSquare &&
        style != QTextListFormat::ListStyleUndefined;
    QTextCursor bc(b);
    auto cf = bc.blockCharFormat();
    // A per-block queue/English selection from the font dialog is explicit
    // user formatting: derive the marker family from it and never let a later
    // default refresh replace it.
    const bool explicitQueue =
        cf.hasProperty(FontMeta::Queue) || cf.hasProperty(FontMeta::English);
    const QStringList primary =
        explicitQueue ? cf.property(FontMeta::Queue).toStringList()
                      : globalPrimary;
    const QString english =
        explicitQueue ? cf.property(FontMeta::English).toString()
                      : globalEnglish;
    QStringList wanted =
        asciiMarker && !english.isEmpty() ? QStringList{english} : primary;
    if (wanted.isEmpty() && !english.isEmpty())
      wanted = QStringList{english};
    if (wanted.isEmpty())
      continue;
    const bool autoMarked = cf.property(FontMeta::AutoFamily).toBool();
    if (!explicitQueue && cf.hasProperty(QTextFormat::FontFamilies) &&
        !autoMarked) {
      const QStringList families = cf.fontFamilies().toStringList();
      const bool autoFamily =
          families.isEmpty() || families == globalPrimary ||
          (!globalEnglish.isEmpty() &&
           families == QStringList{globalEnglish});
      if (!autoFamily)
        continue;
    }
    if (cf.fontFamilies().toStringList() == wanted &&
        (explicitQueue ? !autoMarked : autoMarked))
      continue;
    cf.setFontFamilies(wanted);
    if (explicitQueue) {
      cf.clearProperty(FontMeta::AutoFamily);
    } else {
      cf.setProperty(FontMeta::AutoFamily, true);
      cf.clearProperty(FontMeta::Queue);
      cf.clearProperty(FontMeta::English);
    }
    // Point size is intentionally left alone: an unset size follows the
    // document default/zoom, while an explicit marker size (synced by
    // formatting) must not be overwritten by a default font refresh.
    changes.append({b.position(), cf});
  }
  return changes;
}

qreal listIndentWidth(const QTextDocument *doc) {
  constexpr qreal kDefaultIndentWidth = 40.0;
  constexpr qreal kMarkerPadding = 4.0;
  if (!doc)
    return kDefaultIndentWidth;
  qreal needed = kDefaultIndentWidth;
  const QFont defaultFont = doc->defaultFont();
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    if (code(b) || !b.textList())
      continue;
    QTextList *list = b.textList();
    const QTextBlockFormat bf = b.blockFormat();
    const int indentUnits = bf.indent() + list->format().indent();
    if (indentUnits <= 0)
      continue;
    int style = list->format().style();
    if (bf.hasProperty(QTextFormat::ListStyle))
      style = bf.intProperty(QTextFormat::ListStyle);
    const bool bullet = style == QTextListFormat::ListDisc ||
                        style == QTextListFormat::ListCircle ||
                        style == QTextListFormat::ListSquare;
    const bool undefined = style == QTextListFormat::ListStyleUndefined;
    if (undefined)
      continue;
    QFont font = b.charFormat().font();
    if (font.families().isEmpty() && font.family().isEmpty())
      font = defaultFont;
    const QFontMetricsF metrics(font);
    const qreal space = metrics.horizontalAdvance(QLatin1Char(' '));
    qreal markerWidth = 0.0;
    if (bullet) {
      const qreal box = metrics.lineSpacing() / 3.0;
      markerWidth = box;
      if (bf.marker() != QTextBlockFormat::MarkerType::NoMarker) {
        // Qt draws task boxes as a centered outline around the bullet,
        // extending the painted left edge by another lineSpacing()/3.
        const qreal adj = metrics.lineSpacing() / 6.0;
        markerWidth += 2.0 * adj;
      }
    } else {
      markerWidth = metrics.horizontalAdvance(list->itemText(b));
    }
    const qreal required =
        (space + markerWidth + kMarkerPadding - bf.leftMargin() -
         bf.textIndent()) /
        qreal(indentUnits);
    needed = qMax(needed, required);
  }
  return std::ceil(needed);
}

QList<QTextTable *> tables(QTextDocument *doc) {
  QList<QTextTable *> result;
  for (auto *frame : doc->rootFrame()->childFrames())
    if (auto *table = qobject_cast<QTextTable *>(frame))
      result << table;
  return result;
}

// A raw fixed width from a QTextLength (HTML import or crafted
// metadata) clamped to the accepted column range before it can
// reach an int sum anywhere downstream.
int boundedTableColumnWidth(double raw) {
  if (!std::isfinite(raw))
    return 0;
  return qBound(0, qRound(qBound(0.0, raw, double(kMaxTableColumnWidth))),
                kMaxTableColumnWidth);
}

QList<QTextLength> constraintsFromWidths(const QList<int> &widths,
                                                int columns) {
  QList<QTextLength> sizes;
  for (int i = 0; i < columns; ++i) {
    const int w = qBound(0, widths.value(i), kMaxTableColumnWidth);
    sizes << (w > 0 ? QTextLength(QTextLength::FixedLength, w)
                    : QTextLength(QTextLength::PercentageLength,
                                  columns > 0 ? 100.0 / columns : 100.0));
  }
  return sizes;
}

QTextLength tableWidthForConstraints(
    const QList<QTextLength> &constraints) {
  qreal total = 0;
  for (const auto &length : constraints)
    if (length.type() == QTextLength::FixedLength)
      total += length.rawValue();
  return total > 0 ? QTextLength(QTextLength::FixedLength, total)
                   : QTextLength(QTextLength::PercentageLength, 100);
}

double tableFrameOverhead(const QTextTableFormat &format, int columns) {
  const auto nonNegative = [](double value) {
    return std::isfinite(value) ? qMax(0.0, value) : 0.0;
  };
  const double border = nonNegative(format.border());
  const double spacing = nonNegative(format.cellSpacing());
  const double padding = nonNegative(format.padding());
  const double margins = nonNegative(format.leftMargin()) +
                         nonNegative(format.rightMargin());
  const int count = qMax(1, columns);
  if (format.borderCollapse())
    return margins + 3.0 * padding + 4.0 * border;
  return margins + 3.0 * padding +
         (2.0 * border + spacing) * double(count + 1);
}

QStringList encodeConstraints(const QList<QTextLength> &constraints) {
  QStringList tokens;
  for (const auto &length : constraints) {
    const bool fixed = length.type() == QTextLength::FixedLength;
    tokens << (fixed ? QStringLiteral("F:%1") : QStringLiteral("P:%1"))
                  .arg(length.rawValue(), 0, 'g', 17);
  }
  return tokens;
}

QList<QTextLength> decodeConstraints(const QStringList &tokens) {
  QList<QTextLength> constraints;
  for (const QString &token : tokens) {
    // Strict token grammar: exactly "F:<fixed>" or "P:<percent>"
    // (the forms encodeConstraints produces), finite, non-negative,
    // and within the range the matching width kind can mean --
    // a fixed column at most kMaxTableColumnWidth, a percentage
    // at most 100. Anything else discards the whole list.
    if (token.size() < 3 || token.at(1) != QChar(':') ||
        (token.at(0) != QChar('F') && token.at(0) != QChar('P')))
      return {};
    bool ok = false;
    const double raw = token.mid(2).toDouble(&ok);
    const double limit = token.at(0) == QChar('F')
                             ? double(kMaxTableColumnWidth)
                             : 100.0;
    if (!ok || !std::isfinite(raw) || raw < 0 || raw > limit)
      return {};
    constraints << QTextLength(
        token.at(0) == QChar('F') ? QTextLength::FixedLength
                                  : QTextLength::PercentageLength,
        raw);
  }
  return constraints;
}

QList<QTextLength> originalConstraints(QTextTable *table) {
  if (!table || !table->format().hasProperty(
                     TableMeta::OriginalConstraints))
    return {};
  return decodeConstraints(
      table->format().property(TableMeta::OriginalConstraints).toStringList());
}

void setOriginalConstraints(QTextTable *table,
                                   const QList<QTextLength> &constraints) {
  if (!table)
    return;
  auto format = table->format();
  if (constraints.isEmpty())
    format.clearProperty(TableMeta::OriginalConstraints);
  else
    format.setProperty(TableMeta::OriginalConstraints,
                       encodeConstraints(constraints));
  table->setFormat(format);
}

void applyConstraints(QTextTable *table,
                               const QList<QTextLength> &constraints) {
  if (!table)
    return;
  auto format = table->format();
  format.setColumnWidthConstraints(constraints);
  format.setWidth(tableWidthForConstraints(constraints));
  table->setFormat(format);
}

void restoreTableWidths(QTextDocument *doc) {
  for (auto *table : tables(doc)) {
    const QList<QTextLength> original = originalConstraints(table);
    if (original.size() == table->columns())
      applyConstraints(table, original);
  }
}

void restoreImageSizes(QTextDocument *doc) {
  if (!doc)
    return;
  struct Change {
    int from, to;
    QTextCharFormat format;
  };
  QList<Change> changes;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      const auto frag = it.fragment();
      if (!frag.charFormat().isImageFormat())
        continue;
      auto img = frag.charFormat().toImageFormat();
      const bool hasWantedProps =
          img.hasProperty(ImageMeta::WantedWidth) ||
          img.hasProperty(ImageMeta::WantedHeight);
      const bool hasZoomProps =
          img.hasProperty(ZoomMeta::ImageWidth) ||
          img.hasProperty(ZoomMeta::ImageHeight) ||
          img.property(ZoomMeta::NaturalImage).toBool();
      if (!hasWantedProps && !hasZoomProps)
        continue;
      double logicalW = 0, logicalH = 0;
      bool restore = false;
      if (ZoomMeta::validWantedSize(img, logicalW, logicalH)) {
        restore = true;
      } else if (img.property(ZoomMeta::NaturalImage).toBool()) {
        // Both dimensions were unspecified: restore the natural state.
        logicalW = 0;
        logicalH = 0;
        restore = true;
      } else if (img.hasProperty(ZoomMeta::ImageWidth) ||
                 img.hasProperty(ZoomMeta::ImageHeight)) {
        logicalW = img.property(ZoomMeta::ImageWidth).toDouble();
        logicalH = img.property(ZoomMeta::ImageHeight).toDouble();
        if (!std::isfinite(logicalW) || logicalW <= 0 ||
            logicalW > kMaxStoredImageDimension)
          logicalW = 0;
        if (!std::isfinite(logicalH) || logicalH <= 0 ||
            logicalH > kMaxStoredImageDimension)
          logicalH = 0;
        if (logicalW > 0 || logicalH > 0)
          restore = true;
      }
      if (restore) {
        if (logicalW > 0)
          img.setWidth(logicalW);
        else
          img.clearProperty(QTextFormat::ImageWidth);
        if (logicalH > 0)
          img.setHeight(logicalH);
        else
          img.clearProperty(QTextFormat::ImageHeight);
      }
      img.clearProperty(ImageMeta::WantedWidth);
      img.clearProperty(ImageMeta::WantedHeight);
      img.clearProperty(ZoomMeta::ImageWidth);
      img.clearProperty(ZoomMeta::ImageHeight);
      img.clearProperty(ZoomMeta::NaturalImage);
      changes.append(
          {frag.position(), frag.position() + frag.length(), img});
    }
  }
  if (changes.isEmpty())
    return;
  QTextCursor cursor(doc);
  cursor.beginEditBlock();
  for (const auto &change : changes) {
    cursor.setPosition(change.from);
    cursor.setPosition(change.to, QTextCursor::KeepAnchor);
    cursor.setCharFormat(change.format);
  }
  cursor.endEditBlock();
}

void stripZoomState(QTextDocument *doc) {
  if (!doc)
    return;
  double factor = ZoomMeta::factor(doc);
  const bool hasFactorProperty =
      (doc->property("guidanceZoomFactor").isValid() &&
       doc->property("guidanceZoomFactor").toDouble() > 0.01) ||
      (doc->begin().isValid() &&
       doc->begin().charFormat().hasProperty(ZoomMeta::DocumentFactor)) ||
      (doc->rootFrame() &&
       doc->rootFrame()->frameFormat().hasProperty(ZoomMeta::DocumentFactor));
  if (!hasFactorProperty) {
    // QTextDocument::clone() does not copy dynamic properties. Infer
    // the factor from the first zoomed explicit format so a cloned
    // zoomed document still restores its default font logically even
    // if a caller forgot to copy the property.
    bool inferred = false;
    for (auto b = doc->begin(); b.isValid() && !inferred; b = b.next()) {
      const auto bcf = b.charFormat();
      if (bcf.hasProperty(ZoomMeta::PointSize) &&
          bcf.fontPointSize() > 0.01 &&
          bcf.property(ZoomMeta::PointSize).toDouble() > 0.01) {
        const double ratio =
            bcf.fontPointSize() /
            bcf.property(ZoomMeta::PointSize).toDouble();
        if (std::isfinite(ratio) && ratio > 0.01) {
          factor = ratio;
          inferred = true;
        }
      }
      for (auto it = b.begin(); !it.atEnd() && !inferred; ++it) {
        const auto cf = it.fragment().charFormat();
        if (cf.hasProperty(ZoomMeta::PointSize) &&
            cf.fontPointSize() > 0.01 &&
            cf.property(ZoomMeta::PointSize).toDouble() > 0.01) {
          const double ratio =
              cf.fontPointSize() /
              cf.property(ZoomMeta::PointSize).toDouble();
          if (std::isfinite(ratio) && ratio > 0.01) {
            factor = ratio;
            inferred = true;
          }
        }
      }
    }
  }
  const bool scaled = qAbs(factor - 1.0) > 1e-6;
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
  bool hasZoom = scaled;
  auto unzoomFormat = [&](QTextCharFormat f) {
    if (f.hasProperty(ZoomMeta::DocumentFactor)) {
      hasZoom = true;
      f.clearProperty(ZoomMeta::DocumentFactor);
    }
    if (f.hasProperty(ZoomMeta::PointSize)) {
      hasZoom = true;
      const double base = f.property(ZoomMeta::PointSize).toDouble();
      if (std::isfinite(base) && base > 0)
        f.setFontPointSize(base);
      else
        f.clearProperty(QTextFormat::FontPointSize);
      f.clearProperty(ZoomMeta::PointSize);
    } else if (scaled && f.fontPointSize() > 0) {
      f.setFontPointSize(f.fontPointSize() / factor);
    }
    return f;
  };
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    auto bcf = b.charFormat();
    if (hasZoomDerivedProperties(bcf)) {
      hasZoom = true;
      auto nf = unzoomFormat(bcf);
      if (nf != bcf)
        blocks.append({b.position(), nf});
    } else if (scaled && bcf.fontPointSize() > 0) {
      hasZoom = true;
      blocks.append({b.position(), unzoomFormat(bcf)});
    }
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      const auto frag = it.fragment();
      auto cf = frag.charFormat();
      const bool hasZoomProps = hasZoomDerivedProperties(cf);
      if (hasZoomProps)
        hasZoom = true;
      auto nf = cf;
      if (cf.isImageFormat()) {
        // Images are restored by restoreImageSizes() below.
        if (hasZoomProps) {
          nf.clearProperty(ZoomMeta::PointSize);
          nf.clearProperty(ZoomMeta::DocumentFactor);
        }
      } else {
        nf = unzoomFormat(cf);
      }
      if (nf != cf)
        fragments.append({frag.position(), frag.position() + frag.length(),
                          nf});
    }
  }
  if (!hasZoom)
    return;
  if (scaled) {
    QFont font = doc->defaultFont();
    if (font.pointSizeF() > 0)
      font.setPointSizeF(font.pointSizeF() / factor);
    doc->setDefaultFont(font);
  }
  const QVariant prop = doc->property("guidanceZoomFactor");
  if (!prop.isValid() || qAbs(prop.toDouble() - 1.0) > 1e-6)
    doc->setProperty("guidanceZoomFactor", 1.0);
  if (QTextFrame *root = doc->rootFrame()) {
    auto format = root->frameFormat();
    if (format.hasProperty(ZoomMeta::DocumentFactor)) {
      format.clearProperty(ZoomMeta::DocumentFactor);
      root->setFrameFormat(format);
    }
  }
  if (!fragments.isEmpty() || !blocks.isEmpty()) {
    QTextCursor cursor(doc);
    cursor.beginEditBlock();
    for (const auto &change : fragments) {
      cursor.setPosition(change.from);
      cursor.setPosition(change.to, QTextCursor::KeepAnchor);
      cursor.setCharFormat(change.format);
    }
    for (const auto &change : blocks) {
      cursor.setPosition(change.position);
      cursor.setBlockCharFormat(change.format);
    }
    cursor.endEditBlock();
  }
  restoreImageSizes(doc);
}

void layoutTable(QTextTable *table, const QList<int> &widths,
                        int padding, const QBrush &borderBrush) {
  auto f = table->format();
  f.setHeaderRowCount(1);
  // Shared cell edges form one grid line: split borders leave gaps at
  // intersections or duplicate the outer bottom and right edges.
  f.setBorderCollapse(true);
  f.setBorder(1);
  f.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
  f.setBorderBrush(borderBrush);
  f.setCellPadding(padding);
  f.setCellSpacing(0);
  const QList<QTextLength> sizes =
      constraintsFromWidths(widths, table->columns());
  f.setWidth(tableWidthForConstraints(sizes));
  f.setColumnWidthConstraints(sizes);
  table->setFormat(f);
  for (int r = 0; r < table->rows(); ++r)
    for (int col = 0; col < table->columns(); ++col) {
      auto cell = table->cellAt(r, col);
      auto fmt = cell.format().toTableCellFormat();
      fmt.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
      fmt.setBorderBrush(borderBrush);
      fmt.setBorder(1);
      cell.setFormat(fmt);
    }
}

QList<int> widths(QTextTable *table) {
  QList<int> result;
  for (auto w : table->format().columnWidthConstraints())
    result << (w.type() == QTextLength::FixedLength
                   ? boundedTableColumnWidth(w.rawValue())
                   : 0);
  return result;
}

QList<int> storedWidths(QTextTable *table) {
  const QList<QTextLength> original = originalConstraints(table);
  if (table && original.size() == table->columns()) {
    QList<int> result;
    for (const auto &length : original)
      result << (length.type() == QTextLength::FixedLength
                     ? boundedTableColumnWidth(length.rawValue())
                     : 0);
    return result;
  }
  return widths(table);
}

QList<int> fitTableWidths(QList<int> widths, int availableWidth,
                          int minimumColumnWidth) {
  if (availableWidth <= 0 || widths.isEmpty())
    return widths;
  // Accepted widths only: clamping here keeps every downstream
  // sum, average and excess computation far from int overflow,
  // whatever a caller scraped together.
  for (int &w : widths)
    w = qBound(0, w, kMaxTableColumnWidth);
  qint64 positiveSum = 0;
  int positiveCount = 0;
  for (int w : widths)
    if (w > 0) {
      positiveSum += w;
      ++positiveCount;
    }
  if (positiveCount == 0 || positiveSum <= availableWidth)
    return widths;
  if (positiveCount < widths.size()) {
    const int average =
        qMax(1, qRound(double(positiveSum) / positiveCount));
    for (int &w : widths)
      if (w <= 0)
        w = average;
  }
  const int count = widths.size();
  const int minimum = qBound(1, minimumColumnWidth, kMaxTableColumnWidth);
  const qint64 minimumTotal = qint64(minimum) * count;
  if (availableWidth < minimumTotal)
    return QList<int>(count, minimum);
  qint64 excessTotal = 0;
  QList<int> excesses;
  for (int w : widths) {
    const int excess = qMax(0, w - minimum);
    excesses << excess;
    excessTotal += excess;
  }
  const qint64 remaining = availableWidth - minimumTotal;
  QList<int> result;
  qint64 allocated = 0;
  for (int i = 0; i < count; ++i) {
    const qint64 extra = excessTotal > 0
                             ? remaining * excesses.at(i) / excessTotal
                             : remaining / count;
    result << minimum + int(extra);
    allocated += minimum + extra;
  }
  for (int i = 0, leftover = int(availableWidth - allocated); leftover > 0;
       ++i) {
    result[i % count] += 1;
    --leftover;
  }
  return result;
}

namespace {

struct ContentSegment {
  double fixed = 0.0;
  double formula = 0.0;

  double widthAt(double scale) const { return fixed + formula * scale; }
};

struct ContentColumn {
  QList<ContentSegment> minimumSegments;
  QList<ContentSegment> preferredLines;
  double overhead = 0.0;

  double minimumAt(double scale) const {
    double width = 0.0;
    for (const ContentSegment &segment : minimumSegments)
      width = qMax(width, segment.widthAt(scale));
    return width;
  }

  double preferredAt(double scale) const {
    double width = 0.0;
    for (const ContentSegment &line : preferredLines)
      width = qMax(width, line.widthAt(scale));
    return width;
  }
};

bool isBreakableCjk(QChar ch) {
  const ushort u = ch.unicode();
  return (u >= 0x3400 && u <= 0x9FFF) || (u >= 0xF900 && u <= 0xFAFF) ||
         (u >= 0x3040 && u <= 0x30FF) || (u >= 0xAC00 && u <= 0xD7AF);
}

bool isBreakableSpace(QChar ch) {
  const ushort u = ch.unicode();
  // NBSP, figure space and narrow no-break space are non-breaking in Qt.
  if (u == 0x00A0 || u == 0x2007 || u == 0x202F)
    return false;
  return ch.isSpace();
}

// Closing punctuation may break after it (UAX #14 class CL/EX-ish) but never
// before it. Opening punctuation may not break after it, so it stays attached
// to the content that follows. ASCII punctuation is left alone: e.g. ":" in
// 12:30 and "." in file.txt must not create false break opportunities.
bool isClosingPunctuation(QChar ch) {
  switch (ch.unicode()) {
  case 0x3001: // 、
  case 0x3002: // 。
  case 0x3009: // 〉
  case 0x300B: // 》
  case 0x300D: // 」
  case 0x300F: // 』
  case 0x3011: // 】
  case 0x3015: // 〕
  case 0xFF01: // ！
  case 0xFF09: // ）
  case 0xFF0C: // ，
  case 0xFF0E: // ．
  case 0xFF1A: // ：
  case 0xFF1B: // ；
  case 0xFF1F: // ？
  case 0xFF3D: // ］
  case 0xFF5D: // ｝
    return true;
  default:
    return false;
  }
}

bool isOpeningPunctuation(QChar ch) {
  switch (ch.unicode()) {
  case 0x3008: // 〈
  case 0x300A: // 《
  case 0x300C: // 「
  case 0x300E: // 『
  case 0x3010: // 【
  case 0x3014: // 〔
  case 0xFF08: // （
  case 0xFF3B: // ［
  case 0xFF5B: // ｛
    return true;
  default:
    return false;
  }
}

double positiveFinite(double value, double fallback) {
  return std::isfinite(value) && value > 0 ? value : fallback;
}

double cellChrome(const QTextTableCell &cell, double tablePadding) {
  const QTextTableCellFormat format = cell.format().toTableCellFormat();
  const auto padding = [&format, tablePadding](int property) {
    if (!format.hasProperty(property))
      return tablePadding;
    const double value = format.doubleProperty(property);
    return std::isfinite(value) && value >= 0 ? value : tablePadding;
  };
  const auto border = [&format](int property) {
    if (!format.hasProperty(property))
      return 0.0;
    const double value = format.doubleProperty(property);
    return std::isfinite(value) && value > 0 ? value : 0.0;
  };
  // One pixel of rounding slack keeps ceil()'d column widths at or above
  // the measured content once Qt subtracts padding and borders.
  return padding(QTextFormat::TableCellLeftPadding) +
         padding(QTextFormat::TableCellRightPadding) +
         border(QTextFormat::TableCellLeftBorder) +
         border(QTextFormat::TableCellRightBorder) + 1.0;
}

double contentImageWidth(const QTextDocument *doc,
                         const QTextCharFormat &format, double zoomFactor) {
  if (PreviewMeta::hasFormulaBase(format)) {
    return positiveFinite(
               format.property(PreviewMeta::FormulaBaseWidth).toDouble(),
               1.0) *
           zoomFactor;
  }
  const QTextImageFormat image = format.toImageFormat();
  const double explicitWidth = image.width();
  if (std::isfinite(explicitWidth) && explicitWidth > 0)
    return explicitWidth;
  if (doc) {
    const QVariant resource = doc->resource(QTextDocument::ImageResource,
                                           QUrl(image.name()));
    if (resource.canConvert<QImage>()) {
      const QSizeF natural =
          resource.value<QImage>().deviceIndependentSize();
      if (natural.width() > 0 && std::isfinite(natural.width()))
        return natural.width();
    }
  }
  return 1.0;
}

QFont resolvedFragmentFont(const QTextBlock &block,
                           const QTextCharFormat &format,
                           const QFont &defaultFont) {
  return format.font()
      .resolve(block.charFormat().font())
      .resolve(defaultFont);
}

void measureTableColumns(QTextTable *table, QTextDocument *doc,
                         double zoomFactor, QList<ContentColumn> *columns) {
  const int count = table->columns();
  columns->clear();
  columns->resize(count);
  if (count <= 0 || !doc)
    return;
  const QFont defaultFont = doc->defaultFont();
  const double indentWidth = qMax(0.0, doc->indentWidth());
  const double tablePadding =
      qMax(0.0, positiveFinite(table->format().cellPadding(), 0.0));
  for (int row = 0; row < table->rows(); ++row) {
    for (int col = 0; col < count; ++col) {
      const QTextTableCell cell = table->cellAt(row, col);
      if (!cell.isValid() || cell.row() != row || cell.column() != col)
        continue;
      ContentColumn &column = (*columns)[col];
      column.overhead =
          qMax(column.overhead, cellChrome(cell, tablePadding));
      QTextBlock block = cell.firstCursorPosition().block();
      const QTextBlock last = cell.lastCursorPosition().block();
      for (; block.isValid(); block = block.next()) {
        const QTextBlockFormat blockFormat = block.blockFormat();
        int indentUnits = blockFormat.indent();
        if (QTextList *list = block.textList())
          indentUnits += list->format().indent();
        const double indent =
            qMax(0.0, positiveFinite(blockFormat.leftMargin(), 0.0)) +
            qMax(0.0, positiveFinite(blockFormat.rightMargin(), 0.0)) +
            qMax(0.0, positiveFinite(blockFormat.textIndent(), 0.0)) +
            qMax(0, indentUnits) * indentWidth;
        const bool nonBreakable = blockFormat.nonBreakableLines();
        ContentSegment preferred;
        preferred.fixed = indent;
        ContentSegment current;
        // Opening punctuation forbids a break immediately after it; closing
        // punctuation forbids a break before it and defers the break until
        // the following non-punctuation unit (so "），" stays one segment).
        bool openingPending = false;
        bool closePending = false;
        const auto flush = [&] {
          if (current.fixed > 0.0 || current.formula > 0.0) {
            ContentSegment segment = current;
            segment.fixed += indent;
            column.minimumSegments.append(segment);
          }
          current = ContentSegment{};
        };
        for (auto it = block.begin(); !it.atEnd(); ++it) {
          const QTextFragment fragment = it.fragment();
          if (!fragment.isValid())
            continue;
          const QTextCharFormat format = fragment.charFormat();
          if (format.isImageFormat()) {
            if (!nonBreakable) {
              if (closePending) {
                flush();
                closePending = false;
              }
              openingPending = false;
            }
            const double width = contentImageWidth(doc, format, zoomFactor);
            if (PreviewMeta::hasFormulaBase(format)) {
              current.formula += width;
              preferred.formula += width;
            } else {
              current.fixed += width;
              preferred.fixed += width;
            }
            continue;
          }
          const QFontMetricsF metrics(
              resolvedFragmentFont(block, format, defaultFont));
          const QString text = fragment.text();
          preferred.fixed += metrics.horizontalAdvance(text);
          for (int i = 0; i < text.size();) {
            const bool surrogatePair =
                text.at(i).isHighSurrogate() && i + 1 < text.size() &&
                text.at(i + 1).isLowSurrogate();
            const int length = surrogatePair ? 2 : 1;
            const QString cluster = text.mid(i, length);
            i += length;
            const double advance = metrics.horizontalAdvance(cluster);
            const QChar ch = cluster.size() == 1 ? cluster.at(0) : QChar();
            if (!nonBreakable && cluster.size() == 1 &&
                isBreakableSpace(ch)) {
              // Include whitespace in the segment so leading/trailing
              // preserved spaces cannot make a column narrower than its
              // painted line. Spaces after opening punctuation remain glued
              // to the following content (UAX #14: OP SP* x).
              if (openingPending) {
                current.fixed += advance;
                continue;
              }
              if (closePending) {
                flush();
                closePending = false;
              }
              current.fixed += advance;
              flush();
              continue;
            }
            if (!nonBreakable && cluster.size() == 1 && ch.isSpace()) {
              // Non-breaking space is glue on both sides: attach it to the
              // segment and prevent a break before the following unit.
              closePending = false;
              current.fixed += advance;
              openingPending = true;
              continue;
            }
            if (!nonBreakable && cluster.size() == 1 &&
                isBreakableCjk(ch)) {
              if (closePending) {
                flush();
                closePending = false;
              }
              // Qt may not break between an inline image and adjacent CJK
              // text; keep the CJK character attached to the formula segment
              // and end the segment after it.
              if (openingPending) {
                current.fixed += advance;
                openingPending = false;
              } else if (current.formula > 0.0) {
                current.fixed += advance;
                flush();
              } else {
                flush();
                current.fixed += advance;
              }
              continue;
            }
            if (!nonBreakable && cluster.size() == 1 &&
                isClosingPunctuation(ch)) {
              current.fixed += advance;
              closePending = true;
              openingPending = false;
              continue;
            }
            if (!nonBreakable && cluster.size() == 1 &&
                isOpeningPunctuation(ch)) {
              // Opening punctuation stays with the following content; if a
              // closing mark was pending, fold it into this segment so no
              // break is introduced before the opening mark either.
              closePending = false;
              current.fixed += advance;
              openingPending = true;
              continue;
            }
            if (!nonBreakable) {
              if (closePending) {
                flush();
                closePending = false;
              }
              openingPending = false;
            }
            current.fixed += advance;
          }
        }
        flush();
        column.preferredLines.append(preferred);
        if (block == last)
          break;
      }
    }
  }
}

int contentWidthAt(const ContentColumn &column, double scale,
                   bool preferred, qint64 *sum) {
  const double content = preferred ? column.preferredAt(scale)
                                   : column.minimumAt(scale);
  const double raw = content + column.overhead;
  double value = 1.0;
  if (std::isnan(raw) || raw < 1.0)
    value = 1.0;
  else if (std::isinf(raw) || raw > double(kMaxTableColumnWidth))
    value = double(kMaxTableColumnWidth);
  else
    value = std::ceil(raw - 1e-6);
  const int width = int(qBound(1.0, value, double(kMaxTableColumnWidth)));
  if (sum)
    *sum += width;
  return width;
}

QList<int> minimumWidthsAt(const QList<ContentColumn> &columns, double scale,
                           int availableWidth, bool *fits) {
  QList<int> widths;
  widths.reserve(columns.size());
  qint64 total = 0;
  for (const ContentColumn &column : columns)
    widths.append(contentWidthAt(column, scale, false, &total));
  if (fits)
    *fits = total <= qint64(availableWidth);
  return widths;
}

QList<int> preferredWidthsAt(const QList<ContentColumn> &columns, double scale,
                             int availableWidth, bool *fits) {
  QList<int> widths;
  widths.reserve(columns.size());
  qint64 total = 0;
  for (const ContentColumn &column : columns)
    widths.append(contentWidthAt(column, scale, true, &total));
  if (fits)
    *fits = total <= qint64(availableWidth);
  return widths;
}

void distributeWidths(QList<int> *widths, const QList<int> &weights,
                      qint64 extra) {
  if (extra <= 0 || widths->isEmpty())
    return;
  const int count = widths->size();
  qint64 weightSum = 0;
  for (int weight : weights)
    weightSum += qMax(0, weight);
  if (weightSum <= 0) {
    const qint64 even = extra / count;
    int remainder = int(extra % count);
    for (int i = 0; i < count; ++i) {
      qint64 value = qint64(widths->at(i)) + even + (remainder > 0 ? 1 : 0);
      if (remainder > 0)
        --remainder;
      (*widths)[i] = int(qMin<qint64>(value, kMaxTableColumnWidth));
    }
    return;
  }
  qint64 allocated = 0;
  for (int i = 0; i < count; ++i) {
    const int weight = qMax(0, weights.value(i));
    const qint64 add = extra * qint64(weight) / weightSum;
    const qint64 oldWidth = widths->at(i);
    const qint64 value =
        qMin<qint64>(oldWidth + add, kMaxTableColumnWidth);
    (*widths)[i] = int(value);
    allocated += value - oldWidth;
  }
  qint64 leftover = extra - allocated;
  // The floor division leaves fewer pixels than columns; hand them out
  // deterministically to columns that still have room to grow.
  int passes = 0;
  int index = 0;
  while (leftover > 0 && passes < count * 2) {
    if ((weights.value(index) > 0 || weightSum <= 0) &&
        widths->at(index) < kMaxTableColumnWidth) {
      ++(*widths)[index];
      --leftover;
    }
    index = (index + 1) % count;
    if (index == 0)
      ++passes;
  }
}

QList<int> allocateContentWidths(const QList<ContentColumn> &columns,
                                 double formulaScale, int availableWidth) {
  const int count = columns.size();
  QList<int> minimum;
  QList<int> preferred;
  minimum.reserve(count);
  preferred.reserve(count);
  for (const ContentColumn &column : columns)
    minimum.append(contentWidthAt(column, formulaScale, false, nullptr));
  for (int i = 0; i < count; ++i) {
    const int pref =
        contentWidthAt(columns.at(i), formulaScale, true, nullptr);
    preferred.append(qMax(minimum.at(i), pref));
  }
  qint64 minimumTotal = 0;
  qint64 preferredTotal = 0;
  for (int width : minimum)
    minimumTotal += width;
  for (int width : preferred)
    preferredTotal += width;
  const qint64 target = qMax(0, availableWidth);
  if (minimumTotal >= target)
    return minimum;
  if (preferredTotal <= target) {
    const QList<int> weights = preferred;
    distributeWidths(&preferred, weights, target - preferredTotal);
    return preferred;
  }
  QList<int> growth;
  growth.reserve(count);
  for (int i = 0; i < count; ++i)
    growth.append(qMax(0, preferred.at(i) - minimum.at(i)));
  distributeWidths(&minimum, growth, target - minimumTotal);
  return minimum;
}

} // namespace

void fitPreviewFormulaTable(QTextTable *table, int availableWidth,
                            double zoomFactor) {
  if (!table || availableWidth <= 0 || table->columns() <= 0)
    return;
  QTextDocument *doc = table->document();
  if (!doc)
    return;
  if (originalConstraints(table).size() != table->columns()) {
    const QList<QTextLength> current =
        table->format().columnWidthConstraints();
    if (current.size() == table->columns())
      setOriginalConstraints(table, current);
  }
  const double zoom =
      std::isfinite(zoomFactor) && zoomFactor > 0.01 ? zoomFactor : 1.0;
  QList<ContentColumn> columns;
  measureTableColumns(table, doc, zoom, &columns);
  bool fitsAtFullSize = false;
  minimumWidthsAt(columns, 1.0, availableWidth, &fitsAtFullSize);
  double formulaScale = 1.0;
  QList<int> widths;
  if (fitsAtFullSize) {
    // Formulas stay at their natural size: keep the breakable minimum widths
    // as floors and distribute the remaining space toward preferred widths.
    widths = allocateContentWidths(columns, 1.0, availableWidth);
  } else {
    // Shrinking all formulas just enough to make the sum of minimum widths
    // equal the page budget leaves no room for breakable text columns, which
    // collapses them to single characters. Allocate the column widths from
    // preferred widths (keeping fixed-content floors) first, then derive the
    // largest uniform formula scale that fits each column's minimum segments.
    const QList<int> fixedMinimums =
        minimumWidthsAt(columns, 0.0, availableWidth, nullptr);
    qint64 fixedTotal = 0;
    for (int width : fixedMinimums)
      fixedTotal += width;
    if (fixedMinimums.size() == columns.size() &&
        fixedTotal <= qint64(availableWidth)) {
      const QList<int> preferredFull =
          preferredWidthsAt(columns, 1.0, availableWidth, nullptr);
      QList<int> growth;
      growth.reserve(columns.size());
      for (int i = 0; i < columns.size(); ++i) {
        growth.append(
            qMax(0, preferredFull.at(i) - fixedMinimums.at(i)));
      }
      widths = fixedMinimums;
      distributeWidths(&widths, growth, qint64(availableWidth) - fixedTotal);
      for (int i = 0; i < columns.size(); ++i) {
        const double contentWidth =
            qMax(0.0, double(widths.at(i)) -
                          std::ceil(columns.at(i).overhead));
        for (const ContentSegment &segment :
             columns.at(i).minimumSegments) {
          if (segment.formula <= 1e-9)
            continue;
          const double allowed = contentWidth - segment.fixed;
          const double columnScale =
              allowed > 0.0 ? allowed / segment.formula : 0.0;
          formulaScale = qMin(formulaScale, columnScale);
        }
      }
      formulaScale = qBound(0.0, formulaScale, 1.0);
    } else {
      // Even fixed text alone exceeds the available width; keep the old
      // fallback behavior for pathologically narrow pages.
      formulaScale = 0.0;
      widths = fitTableWidths(fixedMinimums, availableWidth, 1);
    }
  }
  if (widths.size() != table->columns())
    return;
  qint64 minimumTotal = 0;
  for (int width : minimumWidthsAt(columns, formulaScale, availableWidth,
                                   nullptr))
    minimumTotal += width;
  qint64 widthTotal = 0;
  for (int width : widths)
    widthTotal += width;
  if (minimumTotal > qint64(availableWidth) ||
      widthTotal > qint64(availableWidth))
    widths = fitTableWidths(widths, availableWidth, 1);

  struct FormulaChange {
    int position = 0;
    int length = 0;
    QTextCharFormat format;
  };
  QList<FormulaChange> changes;
  for (int row = 0; row < table->rows(); ++row) {
    for (int col = 0; col < table->columns(); ++col) {
      const QTextTableCell cell = table->cellAt(row, col);
      if (!cell.isValid() || cell.row() != row || cell.column() != col)
        continue;
      const double chrome =
          cellChrome(cell, qMax(0.0, positiveFinite(
                                      table->format().cellPadding(), 0.0)));
      const double contentWidth =
          qMax(1.0, double(widths.at(col)) - std::ceil(chrome));
      QTextBlock block = cell.firstCursorPosition().block();
      const QTextBlock last = cell.lastCursorPosition().block();
      for (; block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
          const QTextFragment fragment = it.fragment();
          if (!fragment.isValid())
            continue;
          const QTextCharFormat format = fragment.charFormat();
          if (!format.isImageFormat() ||
              !PreviewMeta::hasFormulaBase(format))
            continue;
          const double baseWidth = positiveFinite(
              format.property(PreviewMeta::FormulaBaseWidth).toDouble(), 0.0);
          const double baseHeight = positiveFinite(
              format.property(PreviewMeta::FormulaBaseHeight).toDouble(), 0.0);
          if (baseWidth <= 0.0 || baseHeight <= 0.0)
            continue;
          const double scaledWidth = baseWidth * zoom * formulaScale;
          const double displayWidth =
              qMax(1.0, qMin(scaledWidth, contentWidth));
          const double displayHeight =
              qMax(1.0, baseHeight * displayWidth / baseWidth);
          QTextImageFormat image = format.toImageFormat();
          if (qAbs(image.width() - displayWidth) < 1e-6 &&
              qAbs(image.height() - displayHeight) < 1e-6)
            continue;
          image.setWidth(displayWidth);
          image.setHeight(displayHeight);
          changes.append({fragment.position(), fragment.length(), image});
        }
        if (block == last)
          break;
      }
    }
  }
  if (!changes.isEmpty()) {
    QTextCursor edit(doc);
    edit.beginEditBlock();
    for (const FormulaChange &change : changes) {
      edit.setPosition(change.position);
      edit.setPosition(change.position + change.length,
                       QTextCursor::KeepAnchor);
      edit.setCharFormat(change.format);
    }
    edit.endEditBlock();
  }
  const QList<QTextLength> desired =
      constraintsFromWidths(widths, table->columns());
  if (desired != table->format().columnWidthConstraints() ||
      tableWidthForConstraints(desired) != table->format().width())
    applyConstraints(table, desired);
}

QList<int> stripInvalidImagesForRoot(QTextDocument *doc,
                                     const QString &imageRoot,
                                     int maxImages = -1) {
  QList<int> invalid;
  int kept = 0;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      const auto frag = it.fragment();
      const auto format = frag.charFormat();
      if (!format.isImageFormat())
        continue;
      bool valid = false;
      if (imageRoot.isEmpty()) {
        valid =
            !safeAssetRelativePath(format.toImageFormat().name()).isEmpty();
      } else if (maxImages < 0 || kept < maxImages) {
        valid = !resolveExternalDocumentImage(
                     imageRoot, format.toImageFormat().name())
                     .isEmpty();
        if (valid)
          ++kept;
      }
      if (!valid)
        invalid << frag.position();
    }
  }
  if (invalid.isEmpty())
    return invalid;
  QTextCursor cursor(doc);
  cursor.beginEditBlock();
  for (int i = invalid.size() - 1; i >= 0; --i) {
    cursor.setPosition(invalid.at(i));
    cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
    cursor.removeSelectedText();
  }
  cursor.endEditBlock();
  return invalid;
}

QList<int> stripInvalidImages(QTextDocument *doc) {
  return stripInvalidImagesForRoot(doc, QString());
}

bool hasMonoSpacing(const QTextDocument *doc) {
  if (!doc)
    return false;
  for (auto b = doc->begin(); b.isValid(); b = b.next())
    for (auto it = b.begin(); !it.atEnd(); ++it)
      if (it.fragment().charFormat().hasProperty(MonoMeta::CjkSpacing))
        return true;
  return false;
}

void stripMonoSpacing(QTextDocument *doc) {
  if (!doc)
    return;
  struct Range {
    int from, to;
    QTextCharFormat format;
  };
  QList<Range> ranges;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      const auto frag = it.fragment();
      auto cf = frag.charFormat();
      if (!cf.hasProperty(MonoMeta::CjkSpacing))
        continue;
      cf.clearProperty(QTextFormat::FontLetterSpacing);
      cf.clearProperty(QTextFormat::FontLetterSpacingType);
      cf.clearProperty(MonoMeta::CjkSpacing);
      ranges.append({frag.position(), frag.position() + frag.length(), cf});
    }
  }
  if (ranges.isEmpty())
    return;
  QTextCursor cursor(doc);
  cursor.beginEditBlock();
  for (const auto &range : ranges) {
    cursor.setPosition(range.from);
    cursor.setPosition(range.to, QTextCursor::KeepAnchor);
    cursor.setCharFormat(range.format);
  }
  cursor.endEditBlock();
}

bool hasDerivedFontFamilies(const QTextDocument *doc) {
  if (!doc)
    return false;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    if (b.charFormat().property(FontMeta::AutoFamily).toBool())
      return true;
    for (auto it = b.begin(); !it.atEnd(); ++it)
      if (it.fragment().charFormat().property(FontMeta::AutoFamily).toBool())
        return true;
  }
  return false;
}

void stripDerivedFontFamilies(QTextDocument *doc) {
  if (!doc)
    return;
  struct Range {
    int from, to;
    QTextCharFormat format;
  };
  QList<Range> ranges;
  struct BlockChange {
    int position;
    QTextCharFormat format;
  };
  QList<BlockChange> blocks;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    auto bcf = b.charFormat();
    if (bcf.property(FontMeta::AutoFamily).toBool()) {
      bcf.clearProperty(QTextFormat::FontFamilies);
      bcf.clearProperty(FontMeta::AutoFamily);
      blocks.append({b.position(), bcf});
    }
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      const auto frag = it.fragment();
      auto cf = frag.charFormat();
      if (!cf.property(FontMeta::AutoFamily).toBool())
        continue;
      cf.clearProperty(QTextFormat::FontFamilies);
      cf.clearProperty(FontMeta::AutoFamily);
      ranges.append({frag.position(), frag.position() + frag.length(), cf});
    }
  }
  if (ranges.isEmpty() && blocks.isEmpty())
    return;
  QTextCursor cursor(doc);
  cursor.beginEditBlock();
  for (const auto &range : ranges) {
    cursor.setPosition(range.from);
    cursor.setPosition(range.to, QTextCursor::KeepAnchor);
    cursor.setCharFormat(range.format);
  }
  for (const auto &block : blocks) {
    cursor.setPosition(block.position);
    cursor.setBlockCharFormat(block.format);
  }
  cursor.endEditBlock();
}

QString encodeMarkdownImageDestination(const QString &name) {
  const auto needsPercent = [&name] {
    for (const QChar ch : name)
      if (ch == QChar('%') || ch == QChar('<') || ch == QChar('>') ||
          ch.unicode() < 0x20 || ch.unicode() == 0x7f)
        return true;
    return false;
  };
  if (needsPercent()) {
    QString encoded;
    for (const QChar ch : name) {
      if (ch == QChar('%') || ch == QChar('<') || ch == QChar('>') ||
          ch == QChar(' ') || ch == QChar('(') || ch == QChar(')') ||
          ch.unicode() < 0x20 || ch.unicode() == 0x7f) {
        encoded += QChar('%');
        encoded += QString::number(int(ch.unicode()), 16)
                       .rightJustified(2, QChar('0'))
                       .toUpper();
      } else
        encoded += ch;
    }
    return encoded;
  }
  if (name.contains(QChar(' ')) || name.contains(QChar('(')) ||
      name.contains(QChar(')')))
    return QChar('<') + name + QChar('>');
  return name;
}

QString decodeMarkdownImageName(const QString &name) {
  static const QRegularExpression marker(
      QStringLiteral("%[0-9a-f]{2}"),
      QRegularExpression::CaseInsensitiveOption);
  if (!marker.match(name).hasMatch())
    return name;
  return QUrl::fromPercentEncoding(name.toUtf8());
}

void readImpl(QTextDocument *doc, QString source, const QBrush &borderBrush,
              const QString &imageRoot, int maxImages,
              int *removedImages = nullptr) {
  // Table layout is an optional comment; the table itself stays ordinary GFM.
  static const QRegularExpression layout(
      R"(\n*<!--guidance-tables:(\[[^\n]*\])-->\s*$)");
  auto match = layout.match(source);
  QJsonArray sizes;
  if (match.hasMatch()) {
    sizes = QJsonDocument::fromJson(match.captured(1).toUtf8()).array();
    source.truncate(match.capturedStart());
  }
  // Qt skips empty fences entirely. Preserve their insertion point.
  static const QRegularExpression emptyFence(
      "(?m)^(```[^\\n`]*)\\n(?:\\n)?```[ \\t]*$");
  source.replace(emptyFence, "\\1\n\u200b\n```");
  doc->setMarkdown(source);
  int n = 0;
  for (auto *table : tables(doc)) {
    QList<int> w;
    int padding = 5;
    if (n < sizes.size()) {
      const auto values = sizes.at(n).toArray();
      if (!values.isEmpty()) {
        padding = qBound(0, values.at(0).toInt(5), 60);
        // Only the table's actual columns are read: a crafted
        // sizes row with thousands of surplus entries must not
        // allocate a width list to match.
        for (int i = 1; i < values.size() && i <= table->columns(); ++i)
          w << qBound(0, values.at(i).toInt(), kMaxTableColumnWidth);
      }
    }
    ++n;
    layoutTable(table, w, padding, borderBrush);
  }
  static const QRegularExpression dimensions(R"(\|(\d{1,5})(?:x(\d{1,5}))?$)");
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    if (code(b) && b.text() == "\u200b") {
      QTextCursor empty(b);
      empty.deleteChar();
    }
    auto text = b.text();
    for (int i = 0; i < text.size(); ++i) {
      if (text.at(i) != QChar::ObjectReplacementCharacter)
        continue;
      QTextCursor c(b);
      c.setPosition(b.position() + i);
      c.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
      auto f = c.charFormat().toImageFormat();
      if (!f.isValid())
        continue;
      QString alt = f.stringProperty(QTextFormat::ImageAltText);
      auto m = dimensions.match(alt);
      if (!m.hasMatch())
        continue;
      const int width = qBound(
          1, m.captured(1).toInt(),
          int(kMaxStoredImageDimension));
      const bool hasHeight = !m.captured(2).isEmpty();
      const int height = hasHeight
                             ? qBound(1, m.captured(2).toInt(),
                                      int(kMaxStoredImageDimension))
                             : 0;
      // Width-only syntax is bounded by the shared dimension limit;
      // its pixel product depends on the decoded natural height and is
      // checked by the bounded image decode/fit paths.
      const bool valid =
          !hasHeight || storedImageSizeWithinBounds(width, height);
      if (valid) {
        f.setWidth(width);
        if (hasHeight)
          f.setHeight(height);
      } else {
        f.clearProperty(QTextFormat::ImageWidth);
        f.clearProperty(QTextFormat::ImageHeight);
      }
      f.setProperty(QTextFormat::ImageAltText, alt.left(m.capturedStart()));
      c.setCharFormat(f);
    }
  }
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      const auto frag = it.fragment();
      auto f = frag.charFormat();
      if (!f.isImageFormat())
        continue;
      auto image = f.toImageFormat();
      const QString decoded = decodeMarkdownImageName(image.name());
      if (decoded == image.name())
        continue;
      QTextCursor c(b);
      c.setPosition(frag.position());
      c.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
      image.setName(decoded);
      c.setCharFormat(image);
    }
  }
  const QList<int> removed =
      stripInvalidImagesForRoot(doc, imageRoot, maxImages);
  if (removedImages)
    *removedImages += removed.size();
}

void read(QTextDocument *doc, QString source, const QBrush &borderBrush) {
  readImpl(doc, std::move(source), borderBrush, QString(), -1);
}

void readPreview(QTextDocument *doc, QString source, const QString &imageRoot,
                 const QBrush &borderBrush, int *removedImages) {
  // Keep the preview image budget bounded even for documents full of images.
  readImpl(doc, std::move(source), borderBrush, imageRoot, kMaxPreviewImages,
           removedImages);
}

QString span(const QTextFragment &frag) {
  auto f = frag.charFormat();
  if (special(f))
    return {};
  QStringList css;
  // An AutoFamily-derived family is load-time state, not user
  // formatting: it never reaches serialized Markdown. Other
  // explicit styling on the same fragment still produces a span.
  if (f.hasProperty(QTextFormat::FontFamilies) &&
      !f.property(FontMeta::AutoFamily).toBool()) {
    auto family = f.fontFamilies().toStringList().value(0);
    if (!family.isEmpty())
      css << "font-family:" + family.toHtmlEscaped();
  }
  const double basePoints = ZoomMeta::basePointSize(f);
  if (basePoints > 0)
    css << "font-size:" + QString::number(basePoints) + "pt";
  if (f.fontUnderline())
    css << "text-decoration:underline";
  if (f.hasProperty(QTextFormat::BackgroundBrush))
    css << "background-color:" + f.background().color().name();
  if (f.hasProperty(QTextFormat::ForegroundBrush))
    css << "color:" + f.foreground().color().name();
  if (f.verticalAlignment() == QTextCharFormat::AlignSuperScript)
    css << "vertical-align:super";
  if (f.verticalAlignment() == QTextCharFormat::AlignSubScript)
    css << "vertical-align:sub";
  if (css.isEmpty())
    return {};
  if (f.fontWeight() >= QFont::Bold)
    css << "font-weight:700";
  if (f.fontItalic())
    css << "font-style:italic";
  if (f.fontStrikeOut())
    css << "text-decoration:line-through";
  auto text = frag.text().toHtmlEscaped();
  text.replace('|', "&#124;")
      .replace('*', "&#42;")
      .replace('_', "&#95;")
      .replace('`', "&#96;");
  return "<span style=\"" + css.join(';') + "\">" + text + "</span>";
}

QString write(QTextDocument *doc) {
  struct Replacement {
    int pos, length;
    QString text;
  };
  QList<Replacement> replacements;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    if (code(b)) {
      if (b.text().isEmpty())
        replacements << Replacement{b.position(), 0, QString()};
      continue;
    }
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      auto frag = it.fragment();
      auto f = frag.charFormat();
      QString value;
      if (f.isImageFormat()) {
        auto img = f.toImageFormat();
        QString alt = img.stringProperty(QTextFormat::ImageAltText);
        alt.replace(']', "&#93;").replace('|', "&#124;");
        // Stored logical dimensions win over the display-fitted and
        // zoomed ones, exactly like storedWidths() for tables: neither
        // a narrow-window compression nor the document zoom may shrink
        // or grow what gets saved. A natural image that was only
        // zoomed (never fitted) keeps its unspecified dimensions.
        double storedW = 0, storedH = 0;
        double wantedW = 0, wantedH = 0;
        const bool hasWanted =
            ZoomMeta::validWantedSize(img, wantedW, wantedH);
        if (hasWanted) {
          storedW = wantedW;
          storedH = wantedH;
        } else if (!ZoomMeta::isNaturalImage(img)) {
          storedW = ZoomMeta::baseImageWidth(img);
          storedH = ZoomMeta::baseImageHeight(img);
        }
        if (storedW > 0) {
          alt += "|" + QString::number(qRound(storedW));
          if (storedH > 0)
            alt += "x" + QString::number(qRound(storedH));
        }
        value = "![" + alt + "](" +
                encodeMarkdownImageDestination(img.name()) + ")";
      } else
        value = span(frag);
      if (!value.isEmpty())
        replacements << Replacement{frag.position(), frag.length(), value};
    }
  }
  QJsonArray sizes;
  for (auto *table : tables(doc)) {
    QJsonArray row{qRound(table->format().cellPadding())};
    for (int w : storedWidths(table))
      row.append(w);
    sizes.append(row);
  }
  QString result;
  if (replacements.isEmpty() && !hasMonoSpacing(doc) &&
      !hasDerivedFontFamilies(doc) && !ZoomMeta::hasZoomState(doc) &&
      !hasOutOfRangeHeading(doc))
    result = doc->toMarkdown();
  else if (replacements.isEmpty()) {
    // Markdown has no letter-spacing syntax, but serialize the
    // cleaned clone anyway so no derived state (mono spacing,
    // AutoFamily fonts or zoom display sizes) can leak through a
    // future Qt writer change.
    const double sourceFactor = ZoomMeta::factor(doc);
    std::unique_ptr<QTextDocument> copy(doc->clone());
    copy->setProperty("guidanceZoomFactor", sourceFactor);
    stripMonoSpacing(copy.get());
    stripDerivedFontFamilies(copy.get());
    restoreImageSizes(copy.get());
    stripZoomState(copy.get());
    clampHeadingLevels(copy.get());
    result = copy->toMarkdown();
  } else {
    const double sourceFactor = ZoomMeta::factor(doc);
    std::unique_ptr<QTextDocument> copy(doc->clone());
    copy->setProperty("guidanceZoomFactor", sourceFactor);
    stripMonoSpacing(copy.get());
    stripDerivedFontFamilies(copy.get());
    restoreImageSizes(copy.get());
    stripZoomState(copy.get());
    clampHeadingLevels(copy.get());
    QTextCursor c(copy.get());
    QString prefix = QChar(0xe000);
    const auto raw = doc->toRawText();
    // The placeholder prefix must occur neither in the raw
    // document text nor in any replacement text (image alt text
    // and asset names are user-controlled): replacements are
    // substituted back one token at a time, so a token pattern
    // inside an earlier replacement would otherwise be rewritten
    // when its turn in the substitution loop comes.
    auto conflicts = [&raw, &replacements](const QString &candidate) {
      if (raw.contains(candidate))
        return true;
      for (const auto &replacement : replacements)
        if (replacement.text.contains(candidate))
          return true;
      return false;
    };
    while (conflicts(prefix))
      prefix += QChar(0xe001);
    auto token = [&](int i) {
      return prefix + QString::number(i) + QChar(0xe002);
    };
    for (int i = replacements.size() - 1; i >= 0; --i) {
      auto &r = replacements[i];
      c.setPosition(r.pos);
      c.setPosition(r.pos + r.length, QTextCursor::KeepAnchor);
      c.insertText(token(i), QTextCharFormat());
    }
    result = copy->toMarkdown();
    for (int i = 0; i < replacements.size(); ++i)
      result.replace(token(i), replacements[i].text);
  }
  if (!sizes.isEmpty()) {
    // Qt emits a zero-width separator for blank header cells.
    auto lines = result.split('\n');
    bool fenced = false;
    for (int i = 1; i < lines.size(); ++i) {
      if (lines[i - 1].startsWith("```"))
        fenced = !fenced;
      if (fenced || !lines[i - 1].startsWith('|') || !lines[i].startsWith('|'))
        continue;
      static const QRegularExpression separator(R"(^\|[-:|]+\|$)");
      if (!separator.match(lines[i]).hasMatch())
        continue;
      auto cells = lines[i].split('|');
      for (int j = 1; j < cells.size() - 1; ++j)
        if (cells[j].isEmpty())
          cells[j] = "---";
      lines[i] = cells.join('|');
      while (i + 1 < lines.size() && lines[i + 1].startsWith('|'))
        ++i;
    }
    result = lines.join('\n');
    result += "\n<!--guidance-tables:" +
              QJsonDocument(sizes).toJson(QJsonDocument::Compact) + "-->\n";
  }
  return result;
}

} // namespace Markdown

namespace PreviewMeta {

bool hasFormulaBase(const QTextCharFormat &format) {
  if (!format.hasProperty(FormulaBaseWidth) ||
      !format.hasProperty(FormulaBaseHeight))
    return false;
  const double width = format.property(FormulaBaseWidth).toDouble();
  const double height = format.property(FormulaBaseHeight).toDouble();
  return Markdown::storedImageSizeWithinBounds(width, height);
}

} // namespace PreviewMeta

namespace ZoomMeta {

double factor(const QTextDocument *doc) {
  if (!doc)
    return 1.0;
  const QVariant prop = doc->property("guidanceZoomFactor");
  double value = prop.isValid() ? prop.toDouble() : 0.0;
  if (!(prop.isValid() && std::isfinite(value) && value > 0.01)) {
    const QTextBlock first = doc->begin();
    if (first.isValid() && first.charFormat().hasProperty(DocumentFactor))
      value = first.charFormat().property(DocumentFactor).toDouble();
    else if (doc->rootFrame() &&
             doc->rootFrame()->frameFormat().hasProperty(DocumentFactor))
      value = doc->rootFrame()->frameFormat().property(DocumentFactor).toDouble();
    if (!(std::isfinite(value) && value > 0.01)) {
      // A clone without the mirrored marker: infer from an explicit
      // zoomed fragment/block format when one is present.
      bool found = false;
      for (auto b = doc->begin(); b.isValid() && !found; b = b.next()) {
        const auto bcf = b.charFormat();
        if (bcf.hasProperty(PointSize) && bcf.fontPointSize() > 0.01 &&
            bcf.property(PointSize).toDouble() > 0.01) {
          const double ratio =
              bcf.fontPointSize() / bcf.property(PointSize).toDouble();
          if (std::isfinite(ratio) && ratio > 0.01) {
            value = ratio;
            found = true;
          }
        }
        for (auto it = b.begin(); !it.atEnd() && !found; ++it) {
          const auto cf = it.fragment().charFormat();
          if (cf.hasProperty(PointSize) && cf.fontPointSize() > 0.01 &&
              cf.property(PointSize).toDouble() > 0.01) {
            const double ratio =
                cf.fontPointSize() / cf.property(PointSize).toDouble();
            if (std::isfinite(ratio) && ratio > 0.01) {
              value = ratio;
              found = true;
            }
          }
        }
      }
    }
  }
  return std::isfinite(value) && value > 0.01 ? value : 1.0;
}

void setDocumentZoomFactor(QTextDocument *doc, double value) {
  if (!doc)
    return;
  const double zoom =
      std::isfinite(value) && value > 0.01 ? value : 1.0;
  const QVariant prop = doc->property("guidanceZoomFactor");
  if (!prop.isValid() || qAbs(prop.toDouble() - zoom) > 1e-9)
    doc->setProperty("guidanceZoomFactor", zoom);
  const QTextBlock first = doc->begin();
  if (!first.isValid())
    return;
  auto format = first.charFormat();
  const bool hasMirror = format.hasProperty(DocumentFactor);
  if (qAbs(zoom - 1.0) > 1e-6) {
    if (!hasMirror ||
        qAbs(format.property(DocumentFactor).toDouble() - zoom) > 1e-9) {
      format.setProperty(DocumentFactor, zoom);
      QTextCursor cursor(doc);
      cursor.setPosition(first.position());
      cursor.setBlockCharFormat(format);
    }
  } else if (hasMirror) {
    format.clearProperty(DocumentFactor);
    QTextCursor cursor(doc);
    cursor.setPosition(first.position());
    cursor.setBlockCharFormat(format);
  }
}

bool validWantedSize(const QTextCharFormat &f, double &width, double &height) {
  if (!f.hasProperty(ImageMeta::WantedWidth) ||
      !f.hasProperty(ImageMeta::WantedHeight))
    return false;
  const double w = f.property(ImageMeta::WantedWidth).toDouble();
  const double h = f.property(ImageMeta::WantedHeight).toDouble();
  if (!Markdown::storedImageSizeWithinBounds(w, h))
    return false;
  width = w;
  height = h;
  return true;
}

double basePointSize(const QTextCharFormat &f) {
  if (f.hasProperty(PointSize)) {
    const double base = f.property(PointSize).toDouble();
    if (std::isfinite(base) && base > 0)
      return base;
  }
  return f.fontPointSize();
}

void setDisplayPointSize(QTextCharFormat &f, double logicalPoints,
                         double factor) {
  const double zoom =
      std::isfinite(factor) && factor > 0.01 ? factor : 1.0;
  if (!std::isfinite(logicalPoints) || logicalPoints <= 0) {
    f.clearProperty(QTextFormat::FontPointSize);
    f.clearProperty(PointSize);
    return;
  }
  f.setFontPointSize(logicalPoints * zoom);
  if (qAbs(zoom - 1.0) > 1e-6)
    f.setProperty(PointSize, logicalPoints);
  else
    f.clearProperty(PointSize);
}

double baseImageWidth(const QTextCharFormat &f) {
  double w = 0, h = 0;
  if (validWantedSize(f, w, h))
    return w;
  if (f.hasProperty(ImageWidth)) {
    const double value = f.property(ImageWidth).toDouble();
    if (std::isfinite(value) && value > 0)
      return value;
  }
  return f.toImageFormat().width();
}

double baseImageHeight(const QTextCharFormat &f) {
  double w = 0, h = 0;
  if (validWantedSize(f, w, h))
    return h;
  if (f.hasProperty(ImageHeight)) {
    const double value = f.property(ImageHeight).toDouble();
    if (std::isfinite(value) && value > 0)
      return value;
  }
  return f.toImageFormat().height();
}

void setDisplayImageSize(QTextCharFormat &f, double logicalW, double logicalH,
                         double factor) {
  auto img = f.toImageFormat();
  const double zoom =
      std::isfinite(factor) && factor > 0.01 ? factor : 1.0;
  const bool zoomed = qAbs(zoom - 1.0) > 1e-6;
  if (std::isfinite(logicalW) && logicalW > 0) {
    img.setWidth(logicalW * zoom);
    if (zoomed)
      img.setProperty(ImageWidth, logicalW);
    else
      img.clearProperty(ImageWidth);
  } else {
    img.clearProperty(QTextFormat::ImageWidth);
    img.clearProperty(ImageWidth);
  }
  if (std::isfinite(logicalH) && logicalH > 0) {
    img.setHeight(logicalH * zoom);
    if (zoomed)
      img.setProperty(ImageHeight, logicalH);
    else
      img.clearProperty(ImageHeight);
  } else {
    img.clearProperty(QTextFormat::ImageHeight);
    img.clearProperty(ImageHeight);
  }
  f = img;
}

bool isNaturalImage(const QTextCharFormat &f) {
  return f.property(NaturalImage).toBool();
}

bool hasZoomState(const QTextDocument *doc) {
  if (!doc)
    return false;
  if (qAbs(factor(doc) - 1.0) > 1e-6)
    return true;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    if (hasZoomDerivedProperties(b.charFormat()))
      return true;
    for (auto it = b.begin(); !it.atEnd(); ++it)
      if (hasZoomDerivedProperties(it.fragment().charFormat()))
        return true;
  }
  return false;
}

void stripZoomState(QTextDocument *doc) {
  Markdown::stripZoomState(doc);
}

} // namespace ZoomMeta
