#include "image_utils.h"
#include <QBuffer>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTransform>
#include <QTextCursor>
#include <QVariant>
#include <cmath>

QString storeImageAsset(const QImage &image) {
  QByteArray bytes;
  QBuffer buffer(&bytes);
  buffer.open(QIODevice::WriteOnly);
  if (image.isNull() || !image.save(&buffer, "PNG"))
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
  if (assetsInfo.isSymLink() || !assetsInfo.isDir())
    return {};
  const QString canonicalData =
      normalizedPathSeparators(QFileInfo(dataDirectory()).canonicalFilePath());
  const QString canonicalAssets =
      normalizedPathSeparators(assetsInfo.canonicalFilePath());
  QString dataPrefix = canonicalData;
  while (dataPrefix.size() > 1 && dataPrefix.endsWith(QChar('/')))
    dataPrefix.chop(1);
  if (!dataPrefix.endsWith(QChar('/')))
    dataPrefix += QChar('/');
  if (canonicalData.isEmpty() || canonicalAssets.isEmpty() ||
      !canonicalAssets.startsWith(dataPrefix))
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
  const QString canonicalAssets =
      normalizedPathSeparators(assetsInfo.canonicalFilePath());
  const QString canonicalFile =
      normalizedPathSeparators(info.canonicalFilePath());
  const QFileInfo targetInfo(canonicalFile);
  if (canonicalAssets.isEmpty() || canonicalFile.isEmpty() ||
      targetInfo.isSymLink() || !targetInfo.isFile() ||
      normalizedPathSeparators(targetInfo.absolutePath()) != canonicalAssets)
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

QVariant GuidanceDocument::loadResource(int type, const QUrl &name) {
    if (type != QTextDocument::ImageResource)
      return {};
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
