#include "image_utils.h"
#include "markdown.h"
#include "path_utils.h"
#include "preferences.h"
#include <QBuffer>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QHash>
#include <QImageReader>
#include <QRawFont>
#include <QPixmap>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTextTable>
#include <QTransform>
#include <QTextCursor>
#include <QVariant>
#include <cmath>

QString storeImageAsset(const QImage &image) {
  QByteArray bytes;
  QBuffer buffer(&bytes);
  buffer.open(QIODevice::WriteOnly);
  if (image.isNull() || !image.save(&buffer, "PNG") ||
      bytes.size() > kMaxImageBytes)
    return {};
  const QString name =
      "assets/" +
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex() +
      ".png";
  QDir dir(dataDirectory());
  const QString assetsPath = dir.filePath("assets");
  // Never write through a planted assets/ link: the directory
  // itself must be a real directory inside the data directory,
  // before and after creation.
  const QFileInfo assetsBefore(assetsPath);
  if (assetsBefore.isSymLink() ||
      (assetsBefore.exists() && !assetsBefore.isDir()))
    return {};
  if (!dir.mkpath("assets"))
    return {};
  const QFileInfo assetsInfo(assetsPath);
  if (assetsInfo.isSymLink() || !assetsInfo.isDir() ||
      !pathInsideCanonicalDirectory(dataDirectory(), assetsPath))
    return {};
  const QString targetPath = dir.filePath(name);
  const QFileInfo targetInfo(targetPath);
  // A pre-existing entry under the content-hash name is trusted
  // only as a plain regular file: a symlink (dangling or not)
  // must neither be followed nor reported as a stored asset.
  if (targetInfo.isSymLink() ||
      (targetInfo.exists() && !targetInfo.isFile()))
    return {};
  if (!targetInfo.exists()) {
    QSaveFile file(targetPath);
    if (!file.open(QIODevice::WriteOnly) ||
        !file.setPermissions(QFileDevice::ReadOwner |
                             QFileDevice::WriteOwner) ||
        file.write(bytes) != bytes.size() || !file.commit())
      return {};
  }
  return name;
}

QString resolveExternalDocumentImage(const QString &rootDir,
                                     const QString &name) {
  if (rootDir.isEmpty() || name.isEmpty() || name.contains(QChar('\0')) ||
      name.contains(QChar('\\')) || QDir::isAbsolutePath(name) ||
      name.startsWith(QLatin1Char('/')) || name.contains(QLatin1Char(':')))
    return {};
  const QFileInfo rootInfo(rootDir);
  if (!rootInfo.exists() || !rootInfo.isDir())
    return {};
  const QString canonicalRoot = rootInfo.canonicalFilePath();
  if (canonicalRoot.isEmpty())
    return {};
  const QString clean = QDir::cleanPath(name);
  if (clean.isEmpty() || clean == QLatin1String(".") ||
      clean == QLatin1String("..") || clean.startsWith(QLatin1String("../")) ||
      QDir::isAbsolutePath(clean))
    return {};
  // Reject Windows device names in any path component even on other
  // platforms so a mounted document behaves the same everywhere.
  static const QRegularExpression deviceName(
      QStringLiteral(R"(^(?:con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\..*)?$)"),
      QRegularExpression::CaseInsensitiveOption);
  for (const QString &part : clean.split(QLatin1Char('/'))) {
    if (part.isEmpty() || part == QLatin1String(".") ||
        part == QLatin1String("..") || deviceName.match(part).hasMatch())
      return {};
  }
  const QString absolute = QDir(canonicalRoot).filePath(clean);
  const QFileInfo info(absolute);
  if (!info.exists() || !info.isFile())
    return {};
  const QString canonicalTarget = info.canonicalFilePath();
  if (canonicalTarget.isEmpty())
    return {};
  const QFileInfo targetInfo(canonicalTarget);
  if (!targetInfo.exists() || !targetInfo.isFile() || targetInfo.isSymLink())
    return {};
  if (!pathInsideCanonicalDirectory(canonicalRoot, canonicalTarget))
    return {};
  return canonicalTarget;
}

QString resolveAssetFile(const QString &name) {
  const QString rel = safeAssetRelativePath(name);
  if (rel.isEmpty())
    return {};
  const QString assetsDir = QDir(dataDirectory()).filePath("assets");
  const QFileInfo assetsInfo(assetsDir);
  if (assetsInfo.isSymLink())
    return {};
  const QString absolute = QDir(dataDirectory()).filePath(rel);
  const QFileInfo info(absolute);
  if (!info.isFile())
    return {};
  const QString canonicalAssets = canonicalPath(assetsDir);
  const QString canonicalFile = canonicalPath(absolute);
  const QFileInfo targetInfo(canonicalFile);
  if (canonicalAssets.isEmpty() || canonicalFile.isEmpty() ||
      targetInfo.isSymLink() || !targetInfo.isFile() ||
      canonicalPath(targetInfo.absolutePath()) != canonicalAssets)
    return {};
  return absolute;
}

QSize rotatedImageSize(const QSize &size, double degrees) {
  if (size.isEmpty() || !std::isfinite(degrees))
    return size;
  const QRectF rotated = QTransform().rotate(degrees).mapRect(
      QRectF(QPointF(0, 0), QSizeF(size)));
  return QSize(qMax(1, qRound(rotated.width())),
               qMax(1, qRound(rotated.height())));
}

double rotatedImageAspect(const QSize &size, double degrees) {
  const QSize rotated = rotatedImageSize(size, degrees);
  return double(rotated.width()) / qMax(1, rotated.height());
}

bool decodeBoundedImage(QImageReader &reader, bool allowSvg,
                               QImage &image) {
  reader.setAutoTransform(true);
  // Compressed SVG ("svgz") is rejected unconditionally, even
  // where plain SVG is allowed: it must be decompressed before
  // its real size is visible, so the bounded reader cannot vet
  // it. Plain SVG obeys the caller's allowlist.
  const QByteArray format = reader.format().toLower();
  if (format == "svgz")
    return false;
  if (!allowSvg && format == "svg")
    return false;
  const QSize size = reader.size();
  if (size.isValid() &&
      !Markdown::storedImageSizeWithinBounds(size.width(), size.height()))
    return false;
  image = reader.read();
  return !image.isNull();
}

bool decodeBoundedImageData(const QByteArray &bytes, bool allowSvg,
                                   QImage &image) {
  if (bytes.isEmpty() || bytes.size() > kMaxImageBytes)
    return false;
  // Belt and braces alongside the format check in
  // decodeBoundedImage(): a gzip header is how a compressed SVG
  // payload starts, whatever name or format a plugin reports.
  // Rejected unconditionally, like the "svgz" format itself.
  if (bytes.size() >= 2 && static_cast<uchar>(bytes.at(0)) == 0x1f &&
      static_cast<uchar>(bytes.at(1)) == 0x8b)
    return false;
  QBuffer buffer;
  buffer.setData(bytes);
  buffer.open(QIODevice::ReadOnly);
  QImageReader reader(&buffer);
  return decodeBoundedImage(reader, allowSvg, image);
}

bool decodeBoundedImageFile(const QString &path, bool allowSvg,
                                   QImage &image) {
  if (QFileInfo(path).size() > kMaxImageBytes)
    return false;
  {
    // Gzip magic means a compressed SVG payload: rejected even
    // when plain SVG is allowed (see decodeBoundedImage()).
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
      const QByteArray magic = file.read(2);
      if (magic.size() == 2 && static_cast<uchar>(magic.at(0)) == 0x1f &&
          static_cast<uchar>(magic.at(1)) == 0x8b)
        return false;
    }
  }
  QImageReader reader(path);
  return decodeBoundedImage(reader, allowSvg, image);
}

int stripImagesFailingExportValidation(QTextDocument *doc) {
  QList<int> invalid;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      const auto frag = it.fragment();
      const auto format = frag.charFormat();
      if (!format.isImageFormat())
        continue;
      const QString name = format.toImageFormat().name();
      const QString file = resolveAssetFile(name);
      bool ok = !file.isEmpty();
      if (ok) {
        QImage image;
        ok = decodeBoundedImageFile(file, false, image);
        if (ok) {
          // Pre-resolve into the clone's resource cache (under
          // both the fragment name and its base-url resolution):
          // PDF/ODT writers then use exactly the image validated
          // here instead of re-reading the file from disk, which
          // also closes the validate-then-load TOCTOU window.
          const QUrl url(name);
          doc->addResource(QTextDocument::ImageResource, url, image);
          const QUrl resolved = doc->baseUrl().resolved(url);
          if (resolved != url)
            doc->addResource(QTextDocument::ImageResource, resolved, image);
        }
      }
      if (!ok)
        invalid << frag.position();
    }
  }
  for (int i = invalid.size() - 1; i >= 0; --i) {
    QTextCursor cursor(doc);
    cursor.setPosition(invalid.at(i));
    cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
    cursor.removeSelectedText();
  }
  return invalid.size();
}

std::unique_ptr<QTextDocument> prepareOutputDocument(QTextDocument *doc,
                                                     int *removed) {
  if (!doc) {
    if (removed)
      *removed = 0;
    return nullptr;
  }
  std::unique_ptr<QTextDocument> cleaned(doc->clone());
  cleaned->setProperty("guidanceZoomFactor", ZoomMeta::factor(doc));
  const int stripped = stripImagesFailingExportValidation(cleaned.get());
  // Runtime CJK spacing and display fitting (tables and images)
  // are derived view state: output carries the clean document at
  // the stored sizes, exactly like a saved entry.
  Markdown::stripMonoSpacing(cleaned.get());
  Markdown::stripDerivedFontFamilies(cleaned.get());
  Markdown::restoreTableWidths(cleaned.get());
  Markdown::restoreImageSizes(cleaned.get());
  Markdown::stripZoomState(cleaned.get());
  // List gutter geometry is derived display state too; recompute it for the
  // cleaned clone (its marker fonts may differ from the live document) so
  // print/PDF output keeps markers inside the content margin as well.
  cleaned->setIndentWidth(Markdown::listIndentWidth(cleaned.get()));
  if (removed)
    *removed = stripped;
  return cleaned;
}

namespace {
constexpr double kPagedFitEpsilon = 0.01;

double nonNegativeFinite(double value) {
  return std::isfinite(value) ? qMax(0.0, value) : 0.0;
}

double boundedFitPercentage(double value) {
  if (!std::isfinite(value))
    return 0.0;
  return qBound(0.0, value, 100.0);
}

// Width Qt adds around the column constraints when laying out a
// QTextTable without border collapse: frame margins/padding plus the
// per-cell border and spacing Qt repeats on both sides of every
// column (and once more at the table edges).
double tableFrameOverhead(const QTextTableFormat &format, int columns) {
  const double border = nonNegativeFinite(format.border());
  const double spacing = nonNegativeFinite(format.cellSpacing());
  const double padding = nonNegativeFinite(format.padding());
  const double margins =
      nonNegativeFinite(format.leftMargin()) +
      nonNegativeFinite(format.rightMargin());
  const int count = qMax(1, columns);
  if (format.borderCollapse())
    return margins + 3.0 * padding + 4.0 * border;
  return margins + 3.0 * padding +
         (2.0 * border + spacing) * double(count + 1);
}

QList<double> resolveColumnWidths(const QList<QTextLength> &constraints,
                                  int columns, double columnBudget) {
  QList<double> widths;
  widths.reserve(columns);
  for (int i = 0; i < columns; ++i) {
    const QTextLength length = constraints.value(i);
    double width = 0.0;
    if (length.type() == QTextLength::FixedLength) {
      width = double(Markdown::boundedTableColumnWidth(length.rawValue()));
    } else if (length.type() == QTextLength::PercentageLength) {
      const double pct = boundedFitPercentage(length.rawValue());
      width = qMax(0.0, columnBudget) * pct / 100.0;
    }
    widths << width;
  }
  return widths;
}

QSize intrinsicOutputImageSize(QTextDocument *doc, const QString &name) {
  if (!doc || safeAssetRelativePath(name).isEmpty())
    return {};
  const QVariant resource =
      doc->resource(QTextDocument::ImageResource, QUrl(name));
  if (resource.isValid()) {
    const QImage image = resource.value<QImage>();
    if (!image.isNull() &&
        Markdown::storedImageSizeWithinBounds(image.width(), image.height()))
      return image.size();
    const QPixmap pixmap = resource.value<QPixmap>();
    if (!pixmap.isNull() &&
        Markdown::storedImageSizeWithinBounds(pixmap.width(), pixmap.height()))
      return pixmap.size();
  }
  const QString file = resolveAssetFile(name);
  if (!file.isEmpty()) {
    const QSize header = QImageReader(file).size();
    if (header.isValid() &&
        Markdown::storedImageSizeWithinBounds(header.width(), header.height()))
      return header;
  }
  return {};
}
} // namespace

void stabilizeVariableFontWeights(QTextDocument *doc) {
  if (!doc || doc->property("guidanceVariableFontWeightsStabilized").toBool())
    return;
  // Runtime-only marker used to keep repeated calls (export, print and print
  // preview all reach final output through different paths) idempotent. The
  // original effective weight survives a QTextDocument clone with the format.
  constexpr int kOriginalWeightProperty = QTextFormat::UserProperty + 140;
  // Qt 6.10's PDF engine caches one embedded subset per QFontEngine::FaceId.
  // All weights of a variable font share a face id because QTextCharFormat
  // does not carry QFont variable axes, so the first text weight in the
  // document is reused for every run. QTextCharFormat cannot fix that via
  // setVariableAxis(). Keep variable-font text at one real weight (Normal)
  // so the PDF contains a single correct face, and emulate heavier weights
  // with a text outline pen. The outline is rendered as vector paths, so
  // bold headings stay bold and selectable regular text keeps its real font.
  QHash<QString, bool> variableCache;
  const QFont defaultFont = doc->defaultFont();
  const QStringList defaultFamilies =
      defaultFont.families().isEmpty() && !defaultFont.family().isEmpty()
          ? QStringList{defaultFont.family()}
          : defaultFont.families();
  const double defaultPixelSize =
      defaultFont.pixelSize() > 0
          ? double(defaultFont.pixelSize())
          : (defaultFont.pointSizeF() > 0
                 ? defaultFont.pointSizeF() * 96.0 / 72.0
                 : 16.0);
  auto firstFamily = [&](const QTextCharFormat &format) {
    const QStringList families = format.fontFamilies().toStringList();
    for (const QString &family : families)
      if (!family.trimmed().isEmpty())
        return family;
    for (const QString &family : defaultFamilies)
      if (!family.trimmed().isEmpty())
        return family;
    return QString();
  };
  auto isVariable = [&](const QTextCharFormat &format) {
    const QString family = firstFamily(format);
    if (family.isEmpty())
      return false;
    const auto cached = variableCache.constFind(family);
    if (cached != variableCache.constEnd())
      return cached.value();
    QFont probe;
    probe.setFamilies({family});
    const bool variable =
        !QRawFont::fromFont(probe).fontTable("fvar").isEmpty();
    variableCache.insert(family, variable);
    return variable;
  };
  QTextCharFormat defaultProbe;
  defaultProbe.setFontFamilies(defaultFamilies);
  if (isVariable(defaultProbe) &&
      defaultFont.weight() != QFont::Normal) {
    QFont normalized = defaultFont;
    normalized.setWeight(QFont::Normal);
    doc->setDefaultFont(normalized);
  }
  auto stabilized = [&](QTextCharFormat format, int inheritedWeight,
                        bool *changed) {
    *changed = false;
    if (!isVariable(format))
      return format;
    const int weight =
        format.hasProperty(kOriginalWeightProperty)
            ? format.property(kOriginalWeightProperty).toInt()
            : (format.hasProperty(QTextFormat::FontWeight)
                   ? format.fontWeight()
                   : inheritedWeight);
    if (!format.hasProperty(kOriginalWeightProperty)) {
      format.setProperty(kOriginalWeightProperty, weight);
      *changed = true;
    }
    if (format.fontWeight() != int(QFont::Normal)) {
      format.setFontWeight(int(QFont::Normal));
      *changed = true;
    }
    if (weight < 600) {
      if (format.hasProperty(QTextFormat::TextOutline)) {
        format.clearProperty(QTextFormat::TextOutline);
        *changed = true;
      }
      return format;
    }
    QFont font = format.font();
    const double pixelSize =
        font.pixelSize() > 0
            ? double(font.pixelSize())
            : (font.pointSizeF() > 0 ? font.pointSizeF() * 96.0 / 72.0
                                     : defaultPixelSize);
    const double strength = weight >= 800 ? 0.045 : 0.032;
    QBrush outlineBrush = format.foreground();
    if (outlineBrush.style() == Qt::NoBrush)
      outlineBrush = QBrush(Qt::black);
    QPen outline(outlineBrush, qBound(0.25, pixelSize * strength, 2.0));
    outline.setJoinStyle(Qt::RoundJoin);
    outline.setCapStyle(Qt::RoundCap);
    if (!format.hasProperty(QTextFormat::TextOutline) ||
        format.textOutline() != outline) {
      format.setTextOutline(outline);
      *changed = true;
    }
    return format;
  };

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
  const int defaultWeight = int(doc->defaultFont().weight());
  for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
    QTextCharFormat blockFormat = block.charFormat();
    bool blockChanged = false;
    blockFormat = stabilized(blockFormat, defaultWeight, &blockChanged);
    if (blockChanged)
      blocks.append({block.position(), blockFormat});
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const QTextFragment fragment = it.fragment();
      const QTextCharFormat format = fragment.charFormat();
      if (format.isImageFormat())
        continue;
      bool changed = false;
      const QTextCharFormat updated = stabilized(format, defaultWeight,
                                                 &changed);
      if (changed)
        fragments.append({fragment.position(),
                          fragment.position() + fragment.length(), updated});
    }
  }
  doc->setProperty("guidanceVariableFontWeightsStabilized", true);
  if (fragments.isEmpty() && blocks.isEmpty())
    return;
  QTextCursor edit(doc);
  edit.beginEditBlock();
  // Update block defaults before fragments so explicit outlines on fragments
  // are not disturbed by the inherited block char format.
  for (const BlockChange &change : blocks) {
    edit.setPosition(change.position);
    edit.setBlockCharFormat(change.format);
  }
  for (const FragmentChange &change : fragments) {
    edit.setPosition(change.from);
    edit.setPosition(change.to, QTextCursor::KeepAnchor);
    edit.setCharFormat(change.format);
  }
  edit.endEditBlock();
}

void fitOutputDocumentToPage(QTextDocument *doc, double pageContentWidth) {
  if (!doc)
    return;
  if (QTextFrame *root = doc->rootFrame()) {
    auto format = root->frameFormat();
    if (format.topMargin() != 0.0 || format.bottomMargin() != 0.0) {
      format.setTopMargin(0);
      format.setBottomMargin(0);
      root->setFrameFormat(format);
    }
  }
  if (!std::isfinite(pageContentWidth) || pageContentWidth <= 0.0)
    return;

  QHash<QTextTable *, QList<double>> effectiveColumns;
  for (auto *table : Markdown::tables(doc)) {
    if (!table)
      continue;
    const int columns = table->columns();
    if (columns <= 0)
      continue;
    const QTextTableFormat format = table->format();
    QList<QTextLength> constraints = Markdown::originalConstraints(table);
    if (constraints.size() != columns)
      constraints = format.columnWidthConstraints();
    if (constraints.size() != columns)
      continue;
    const double overhead = tableFrameOverhead(format, columns);
    const double budget = pageContentWidth - overhead;
    if (!(budget > 0.0))
      continue;
    if (format.property(PreviewMeta::FormulaTable).toBool()) {
      // Preview formula tables use content-aware column widths and
      // proportional formula scaling instead of the generic page fit. Keep
      // the fitted widths available to the image pass below so ordinary
      // images in the same table still fit inside their cell columns.
      Markdown::fitPreviewFormulaTable(
          table, qMax(1, int(std::floor(budget))), 1.0);
      const QList<QTextLength> fitted =
          table->format().columnWidthConstraints();
      if (fitted.size() == columns) {
        const QList<double> resolved =
            resolveColumnWidths(fitted, columns, budget);
        QList<double> recorded;
        recorded.reserve(columns);
        for (double width : resolved)
          recorded << qMax(0.0, width);
        effectiveColumns.insert(table, recorded);
      }
      continue;
    }

    bool anyFixed = false, anyPercentage = false;
    for (const auto &length : constraints) {
      anyFixed = anyFixed || length.type() == QTextLength::FixedLength;
      anyPercentage =
          anyPercentage || length.type() == QTextLength::PercentageLength;
    }
    const QList<double> resolved =
        resolveColumnWidths(constraints, columns, budget);
    double total = 0.0;
    for (double width : resolved)
      total += width;

    const bool mixed = anyFixed && anyPercentage;
    if (!mixed && total <= budget + kPagedFitEpsilon) {
      QList<double> recorded;
      recorded.reserve(columns);
      for (double width : resolved)
        recorded << qMax(0.0, std::floor(width));
      effectiveColumns.insert(table, recorded);
      continue;
    }

    const int target = qMax(0, int(std::floor(budget)));
    QList<int> integerWidths;
    integerWidths.reserve(columns);
    for (double width : resolved) {
      const double bounded =
          qBound(0.0, width, double(Markdown::kMaxTableColumnWidth));
      int value = int(std::floor(bounded));
      if (target >= columns)
        value = qMax(1, value);
      integerWidths << value;
    }
    qint64 sum = 0;
    for (int width : integerWidths)
      sum += width;
    if (sum > target) {
      QList<int> fitted = Markdown::fitTableWidths(integerWidths, target);
      qint64 fittedSum = 0;
      for (int width : fitted)
        fittedSum += width;
      if (fittedSum > target) {
        if (target >= columns) {
          fitted = Markdown::fitTableWidths(fitted, target, 1);
          fittedSum = 0;
          for (int width : fitted)
            fittedSum += width;
        } else {
          // Extreme column counts can leave fewer than one pixel per
          // column: emit fractional fixed widths so the table still
          // stays within the page budget instead of forcing the
          // 30px readable minimum (or even 1px per column) over it.
          const double share = qMax(0.0, budget) / double(columns);
          QList<QTextLength> desired;
          desired.reserve(columns);
          for (int i = 0; i < columns; ++i)
            desired << QTextLength(QTextLength::FixedLength, share);
          Markdown::applyConstraints(table, desired);
          effectiveColumns.insert(table, QList<double>(columns, share));
          continue;
        }
      }
      integerWidths = fitted;
    }
    Markdown::applyConstraints(
        table, Markdown::constraintsFromWidths(integerWidths, columns));
    QList<double> recorded;
    recorded.reserve(columns);
    for (int width : integerWidths)
      recorded << double(width);
    effectiveColumns.insert(table, recorded);
  }

  struct ImageChange {
    int from, to;
    QTextCharFormat format;
  };
  QList<ImageChange> imageChanges;
  for (auto block = doc->begin(); block.isValid(); block = block.next()) {
    const QTextBlockFormat blockFormat = block.blockFormat();
    QTextTable *table = nullptr;
    QTextTableCell cell;
    const QList<double> *columnWidths = nullptr;
    {
      QTextCursor owner(block);
      table = owner.currentTable();
      if (table) {
        cell = table->cellAt(owner);
        if (cell.isValid()) {
          const auto found = effectiveColumns.constFind(table);
          if (found != effectiveColumns.constEnd())
            columnWidths = &found.value();
        }
      }
    }
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const QTextFragment fragment = it.fragment();
      const QTextCharFormat format = fragment.charFormat();
      if (!format.isImageFormat())
        continue;
      auto image = format.toImageFormat();
      double width = image.width();
      double height = image.height();
      if (!std::isfinite(width) || width < 0.0)
        width = 0.0;
      if (!std::isfinite(height) || height < 0.0)
        height = 0.0;
      QSize intrinsic;
      if (width <= 0.0 && height <= 0.0) {
        intrinsic = intrinsicOutputImageSize(doc, image.name());
        if (intrinsic.isEmpty())
          continue;
        width = intrinsic.width();
        height = intrinsic.height();
      } else if (width <= 0.0 || height <= 0.0) {
        intrinsic = intrinsicOutputImageSize(doc, image.name());
        if (width <= 0.0) {
          if (intrinsic.isEmpty())
            continue;
          width = height * double(intrinsic.width()) /
                  double(intrinsic.height());
        }
      }
      if (!(width > 0.0))
        continue;

      double available = pageContentWidth;
      if (columnWidths && cell.isValid() &&
          columnWidths->size() >= cell.column() + cell.columnSpan()) {
        double spanWidth = 0.0;
        for (int i = 0; i < cell.columnSpan(); ++i)
          spanWidth += columnWidths->value(cell.column() + i);
        const double tablePadding =
            nonNegativeFinite(table->format().cellPadding());
        const QTextTableCellFormat cellFormat =
            cell.format().toTableCellFormat();
        const double leftPadding =
            cellFormat.hasProperty(QTextFormat::TableCellLeftPadding)
                ? nonNegativeFinite(cellFormat.leftPadding())
                : tablePadding;
        const double rightPadding =
            cellFormat.hasProperty(QTextFormat::TableCellRightPadding)
                ? nonNegativeFinite(cellFormat.rightPadding())
                : tablePadding;
        const double leftBorder =
            cellFormat.hasProperty(QTextFormat::TableCellLeftBorder)
                ? nonNegativeFinite(cellFormat.leftBorder())
                : 0.0;
        const double rightBorder =
            cellFormat.hasProperty(QTextFormat::TableCellRightBorder)
                ? nonNegativeFinite(cellFormat.rightBorder())
                : 0.0;
        available = spanWidth - leftPadding - rightPadding - leftBorder -
                    rightBorder;
      }
      available -= nonNegativeFinite(blockFormat.leftMargin()) +
                   nonNegativeFinite(blockFormat.rightMargin()) +
                   qMax(0.0, blockFormat.textIndent());
      available = qMax(1.0, available);
      if (width <= available + kPagedFitEpsilon)
        continue;

      const double scale = available / width;
      const double targetWidth = available;
      double targetHeight = 0.0;
      if (height > 0.0) {
        targetHeight = qMax(1.0, height * scale);
      } else if (!intrinsic.isEmpty() && intrinsic.width() > 0) {
        targetHeight = qMax(1.0, double(intrinsic.height()) *
                                     targetWidth / double(intrinsic.width()));
      }
      if (!std::isfinite(targetWidth) || targetWidth <= 0.0 ||
          !std::isfinite(targetHeight) || targetHeight < 0.0)
        continue;
      auto updated = image;
      updated.setWidth(targetWidth);
      if (targetHeight > 0.0)
        updated.setHeight(targetHeight);
      updated.clearProperty(ImageMeta::WantedWidth);
      updated.clearProperty(ImageMeta::WantedHeight);
      updated.clearProperty(ZoomMeta::ImageWidth);
      updated.clearProperty(ZoomMeta::ImageHeight);
      updated.clearProperty(ZoomMeta::NaturalImage);
      if (updated == image)
        continue;
      imageChanges.append(
          {fragment.position(), fragment.position() + fragment.length(),
           updated});
    }
  }
  if (!imageChanges.isEmpty()) {
    QTextCursor cursor(doc);
    cursor.beginEditBlock();
    for (const auto &change : imageChanges) {
      cursor.setPosition(change.from);
      cursor.setPosition(change.to, QTextCursor::KeepAnchor);
      cursor.setCharFormat(change.format);
    }
    cursor.endEditBlock();
  }
}

QString mimeTypeForImageFile(const QString &path) {
  const QByteArray format = QImageReader(path).format().toLower();
  if (format == "png")
    return QStringLiteral("image/png");
  if (format == "jpeg" || format == "jpg")
    return QStringLiteral("image/jpeg");
  if (format == "gif")
    return QStringLiteral("image/gif");
  if (format == "bmp")
    return QStringLiteral("image/bmp");
  if (format == "webp")
    return QStringLiteral("image/webp");
  if (format == "tif" || format == "tiff")
    return QStringLiteral("image/tiff");
  if (format == "svg" || format == "svgz")
    return QStringLiteral("image/svg+xml");
  QFile file(path);
  if (file.open(QIODevice::ReadOnly)) {
    const QByteArray magic = file.read(12);
    if (magic.startsWith(QByteArray("\x89PNG\r\n\x1a\n", 8)))
      return QStringLiteral("image/png");
    if (magic.size() >= 2 && static_cast<uchar>(magic.at(0)) == 0xff &&
        static_cast<uchar>(magic.at(1)) == 0xd8)
      return QStringLiteral("image/jpeg");
    if (magic.startsWith("GIF8"))
      return QStringLiteral("image/gif");
    if (magic.startsWith("BM"))
      return QStringLiteral("image/bmp");
    if (magic.startsWith("RIFF") && magic.size() >= 12 &&
        magic.mid(8, 4) == "WEBP")
      return QStringLiteral("image/webp");
  }
  return QStringLiteral("image/png");
}

QString embedAssetImagesInHtml(const QString &html,
                                        QTextDocument *doc) {
  QString result = html;
  QSet<QString> done;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      const auto format = it.fragment().charFormat();
      if (!format.isImageFormat())
        continue;
      const QString src = format.toImageFormat().name();
      if (done.contains(src))
        continue;
      done.insert(src);
      const QString file = resolveAssetFile(src);
      if (file.isEmpty())
        continue;
      QFile imageFile(file);
      if (!imageFile.open(QIODevice::ReadOnly))
        continue;
      const QString embedded =
          QStringLiteral("src=\"data:%1;base64,%2\"")
              .arg(mimeTypeForImageFile(file),
                   QString::fromLatin1(imageFile.readAll().toBase64()));
      const QString escapedNeedle =
          QStringLiteral("src=\"%1\"").arg(src.toHtmlEscaped());
      if (result.contains(escapedNeedle))
        result.replace(escapedNeedle, embedded);
      else
        result.replace(QStringLiteral("src=\"%1\"").arg(src), embedded);
    }
  }
  return result;
}

void GuidanceDocument::setExternalImageRoot(const QString &rootDir) {
    const QString canonical =
        rootDir.isEmpty() ? QString() : QFileInfo(rootDir).canonicalFilePath();
    externalImageRoot_ = canonical;
  }

QVariant GuidanceDocument::loadResource(int type, const QUrl &name) {
    if (type != QTextDocument::ImageResource)
      return {};
    if (!externalImageRoot_.isEmpty()) {
      QString relative;
      if (name.isRelative() && name.scheme().isEmpty() &&
          name.host().isEmpty()) {
        relative = name.path();
      } else if (name.isLocalFile()) {
        // QTextDocument resolves relative image names against baseUrl()
        // before consulting the resource cache or calling loadResource().
        // Accept that resolved local URL only when its canonical target stays
        // inside the external document's directory subtree.
        const QString local = QFileInfo(name.toLocalFile()).canonicalFilePath();
        if (local.isEmpty())
          return {};
        const QString rel =
            QDir(externalImageRoot_).relativeFilePath(local);
        if (rel.isEmpty() || rel == QLatin1String(".") ||
            rel == QLatin1String("..") ||
            rel.startsWith(QLatin1String("../")) ||
            QDir::isAbsolutePath(rel))
          return {};
        relative = rel;
      } else {
        return {};
      }
      const QString file =
          resolveExternalDocumentImage(externalImageRoot_, relative);
      if (file.isEmpty())
        return {};
      QImage image;
      return decodeBoundedImageFile(file, false, image) ? QVariant(image)
                                                       : QVariant();
    }
    const QUrl resolved = baseUrl().resolved(name);
    QString localPath;
    if (resolved.isLocalFile())
      localPath = resolved.toLocalFile();
    else if (name.isRelative() && name.scheme().isEmpty())
      localPath = QDir(dataDirectory()).filePath(name.path());
    else
      return {};
    const QString rel =
        QDir(dataDirectory()).relativeFilePath(localPath);
    const QString file = resolveAssetFile(rel);
    if (file.isEmpty())
      return {};
    QImage image;
    return decodeBoundedImageFile(file, false, image) ? QVariant(image)
                                                     : QVariant();
  }

QString saveEmbeddedImageSource(const QString &source) {
  const QString src = source.trimmed();
  if (src.isEmpty())
    return {};
  const QString safe = safeAssetRelativePath(src);
  if (!safe.isEmpty())
    return resolveAssetFile(src).isEmpty() ? QString() : safe;
  if (!src.startsWith("data:", Qt::CaseInsensitive))
    return {};
  const int comma = src.indexOf(',');
  if (comma < 0)
    return {};
  const QString header = src.left(comma).toLower();
  if (!header.startsWith("data:image/") || header.contains("svg") ||
      !header.contains(";base64"))
    return {};
  const QString payload = src.mid(comma + 1);
  if (payload.size() > kMaxImageBytes / 3 * 4 + 1024)
    return {};
  const auto decoded = QByteArray::fromBase64Encoding(
      payload.toLatin1(),
      QByteArray::Base64Option::AbortOnBase64DecodingErrors);
  if (decoded.decodingStatus != QByteArray::Base64DecodingStatus::Ok)
    return {};
  QImage image;
  if (!decodeBoundedImageData(decoded.decoded, false, image))
    return {};
  return storeImageAsset(image);
}

QString localizeEmbeddedImagesInHtml(const QString &html) {
  static const QRegularExpression tagRe(
      "<img\\b[^>]*>", QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression srcRe(
      "\\bsrc\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)'|([^\\s>]+))",
      QRegularExpression::CaseInsensitiveOption);
  QString result;
  int last = 0;
  int attempts = 0;
  auto it = tagRe.globalMatch(html);
  while (it.hasNext() && attempts < kMaxEmbeddedDataImagesPerPaste) {
    const auto match = it.next();
    const QString tag = match.captured(0);
    const auto srcMatch = srcRe.match(tag);
    if (!srcMatch.hasMatch())
      continue;
    QString src = srcMatch.captured(1);
    if (src.isEmpty())
      src = srcMatch.captured(2);
    if (src.isEmpty())
      src = srcMatch.captured(3);
    if (!src.trimmed().startsWith("data:", Qt::CaseInsensitive))
      continue;
    ++attempts;
    const QString stored = saveEmbeddedImageSource(src);
    if (stored.isEmpty())
      continue;
    QString newTag = tag;
    newTag.replace(srcMatch.capturedStart(), srcMatch.capturedLength(),
                   "src=\"" + stored + "\"");
    result += html.mid(last, match.capturedStart() - last) + newTag;
    last = match.capturedEnd();
  }
  result += html.mid(last);
  return result;
}
