#pragma once
#include "markdown.h"
#include <QApplication>
#include <QDateTime>
#include <QFontDatabase>
#include <QDesktopServices>
#include <QImageReader>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>
#include <algorithm>
#include <functional>

// The effective code font for a fragment (its own families/size
// when set, the document default size otherwise, the system fixed
// family when it carries none). Lives here rather than in
// monometrics.h so that header stays a pure, application-free
// metrics module; reopening the MonoMetrics namespace keeps the
// call sites (rich editor, source highlighter, tests) unchanged.
namespace MonoMetrics {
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

inline QSettings &preferences() {
  static QSettings prefs(QSettings::IniFormat, QSettings::UserScope, "Guidance",
                         "preferences");
  return prefs;
}

inline QString &systemStyleName() {
  static QString name;
  return name;
}

inline QString &dataDirectory() {
  static QString dir =
      QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
  return dir;
}

inline QString dataDirForLocationKey(const QString &key) {
  if (key == "portable")
    return QDir::current().filePath(".Guidance");
  if (key == "custom") {
    const QString custom = preferences().value("customDataLocation").toString();
    if (!custom.isEmpty())
      return custom;
  }
  return QDir(QDir::homePath()).filePath(".Guidance");
}

// Write a JSON object atomically with owner-only permissions
// where the platform supports them. Permissions are restricted
// after opening the QSaveFile target (setting them before open
// does not reliably apply on Unix); failure there only warns and
// never blocks the save (e.g. Windows relies on directory ACLs).
inline bool writeJson(const QString &filePath, const QJsonObject &object,
                      QString *error = nullptr) {
  const QByteArray data = QJsonDocument(object).toJson();
  QSaveFile file(filePath);
  if (!file.open(QIODevice::WriteOnly)) {
    if (error)
      *error = file.errorString();
    return false;
  }
  if (!file.setPermissions(QFileDevice::ReadOwner |
                           QFileDevice::WriteOwner))
    qWarning("Could not restrict permissions on %s", qPrintable(filePath));
  if (file.write(data) != data.size() || !file.commit()) {
    if (error)
      *error = file.errorString();
    return false;
  }
  return true;
}

inline void applyInterfaceStyle(const QString &key) {
  preferences().setValue("style", key);
  preferences().sync();
  const QString target = key.isEmpty() ? systemStyleName() : key;
  if (target.isEmpty())
    return;
  QString match;
  for (const QString &candidate : QStyleFactory::keys())
    if (candidate.compare(target, Qt::CaseInsensitive) == 0) {
      match = candidate;
      break;
    }
  if (auto *style = QStyleFactory::create(match.isEmpty() ? target : match))
    QApplication::setStyle(style);
}

inline QString normalizedPathSeparators(QString path) {
  return path.replace(QChar('\\'), QChar('/'));
}

// Canonical path when the target exists (resolves links), otherwise the
// cleaned absolute path. Separators are normalized for prefix compares.
inline QString containmentPath(const QString &path) {
  const QFileInfo info(path);
  QString result = info.canonicalFilePath();
  if (result.isEmpty())
    result = QDir::cleanPath(info.absoluteFilePath());
  return normalizedPathSeparators(result);
}

inline bool pathInsideDirectory(const QString &dir, const QString &path) {
  const QString root = containmentPath(dir);
  const QString target = containmentPath(path);
  return target == root || target.startsWith(root + QChar('/'));
}

// Resolve a document image reference to a file that must live directly
// under <dataDirectory>/assets. Returns {} for anything else,
// including a symlinked assets/ directory and files whose final
// target (after resolving any symlink) is not directly inside the
// canonical assets directory -- a string-prefix check alone would
// happily read through a link planted inside assets/ to anywhere on
// disk. Missing directories/files simply yield {}.
inline QString resolveAssetFile(const QString &name) {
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
  if (canonicalAssets.isEmpty() || canonicalFile.isEmpty() ||
      QFileInfo(canonicalFile).absolutePath() != canonicalAssets)
    return {};
  return absolute;
}

inline constexpr int kMaxImageBytes = 32 * 1024 * 1024;
inline constexpr qint64 kMaxImagePixels = 50'000'000;
// Upper bound on data: images decoded per HTML paste; excess images are
// left for stripInvalidImages() to remove.
inline constexpr int kMaxEmbeddedDataImagesPerPaste = 20;

// Decode with pre-read size checks so crafted headers cannot force
// unbounded allocations. The global QImageReader limit set in main()
// is a second backstop.
inline bool decodeBoundedImage(QImageReader &reader, bool allowSvg,
                               QImage &image) {
  reader.setAutoTransform(true);
  // Compressed SVG variants report as "svgz", not "svg"; both are
  // SVG to the plugin and must obey the same allowlist.
  const QByteArray format = reader.format().toLower();
  if (!allowSvg && (format == "svg" || format == "svgz"))
    return false;
  const QSize size = reader.size();
  if (size.isValid()) {
    const qint64 pixels = qint64(size.width()) * size.height();
    if (pixels < 1 || pixels > kMaxImagePixels || size.width() > 16384 ||
        size.height() > 16384)
      return false;
  }
  image = reader.read();
  return !image.isNull();
}

inline bool decodeBoundedImageData(const QByteArray &bytes, bool allowSvg,
                                   QImage &image) {
  if (bytes.isEmpty() || bytes.size() > kMaxImageBytes)
    return false;
  // Belt and braces alongside the format check in
  // decodeBoundedImage(): a gzip header is how a compressed SVG
  // payload starts, whatever name or format a plugin reports.
  if (!allowSvg && bytes.size() >= 2 &&
      static_cast<uchar>(bytes.at(0)) == 0x1f &&
      static_cast<uchar>(bytes.at(1)) == 0x8b)
    return false;
  QBuffer buffer;
  buffer.setData(bytes);
  buffer.open(QIODevice::ReadOnly);
  QImageReader reader(&buffer);
  return decodeBoundedImage(reader, allowSvg, image);
}

inline bool decodeBoundedImageFile(const QString &path, bool allowSvg,
                                   QImage &image) {
  if (QFileInfo(path).size() > kMaxImageBytes)
    return false;
  if (!allowSvg) {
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

// Pre-resolve every image fragment of an export clone before any
// format writer (HTML, Markdown, PDF, ODT, plain text) sees it,
// and remove the ones that cannot be exported safely: names that
// are not plain assets/ files, asset files whose final target
// leaves assets/ (symlinks included), oversized files, and files
// that do not decode within the same bounds the document loader
// applies. Checking only the name is not enough -- a clone handed
// to a printer or ODF writer must never be able to pull an
// outside-system file through a link planted in assets/, and an
// undecodable or oversized asset must not reach any format as a
// dangling reference either. Returns how many fragments were
// removed so the caller can report them.
inline int stripImagesFailingExportValidation(QTextDocument *doc) {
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

// MIME type of a validated asset file, from the image plugin's
// format name with a magic-byte fallback. Never assumed PNG:
// assets written by older versions may be JPEG/GIF/etc.
inline QString mimeTypeForImageFile(const QString &path) {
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

// Embed every resolvable asset image of `doc` into serialized
// HTML as a data: URI with the file's actual MIME type. The src
// needle is matched in its HTML-escaped form first (Qt escapes
// e.g. '&' in asset names to "&amp;" in attributes, which a raw
// string replace would miss and leave a dangling relative path),
// then in raw form. Unresolvable names are left alone (export
// validation has already stripped those fragments).
inline QString embedAssetImagesInHtml(const QString &html,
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

// Document resource backstop: only plain files under
// <dataDirectory>/assets may be loaded as images, within the
// size/pixel/decode limits. Returning an invalid QVariant for
// everything else (including data: URIs and local files outside
// assets/) prevents QTextDocument's default data:/file fallback
// from loading resources the document should never reference.
class GuidanceDocument : public QTextDocument {
public:
  using QTextDocument::QTextDocument;
  QVariant loadResource(int type, const QUrl &name) override {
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
};

inline bool isAllowedExternalUrl(const QUrl &url) {
  if (!url.isValid())
    return false;
  const QString scheme = url.scheme();
  if (scheme == "mailto")
    return !url.path().isEmpty();
  if (scheme != "http" && scheme != "https")
    return false;
  return !url.host().isEmpty() && url.userName().isEmpty() &&
         url.password().isEmpty();
}

// Resolve a document hyperlink to an openable URL. Deliberately uses
// plain QUrl parsing, not QUrl::fromUserInput(): its path/domain
// guessing would turn relative link targets such as "notes/book.md"
// or bare "www.example.com" into guessed http:// requests. Only
// explicit http/https/mailto URLs pass isAllowedExternalUrl().
inline QUrl allowedExternalUrlFromHref(const QString &href) {
  const QUrl url(href.trimmed());
  if (!isAllowedExternalUrl(url))
    return {};
  return url;
}

inline bool openExternalUrl(const QString &href) {
  const QUrl url = allowedExternalUrlFromHref(href);
  if (url.isEmpty()) {
    qWarning("Refusing to open disallowed URL in link");
    return false;
  }
  return QDesktopServices::openUrl(url);
}

inline QString entryBaseNameForTitle(const QString &title) {
  QString name = title.trimmed();
  name.remove(QRegularExpression(QStringLiteral("^关于\\s*")));
  name.replace(QRegularExpression(QStringLiteral(R"([/\\:*?"<>|\x00-\x1f])")),
               "_");
  name.remove(QRegularExpression(QStringLiteral(R"(\.+$)")));
  name = name.trimmed();
  while (name.startsWith('.'))
    name.remove(0, 1);
  if (name.size() > 80) {
    int cut = 80;
    // Do not split a surrogate pair at the boundary (e.g. 79 ASCII
    // units followed by an emoji): backing off one unit keeps the
    // file name free of a lone high surrogate.
    if (name.at(cut - 1).isHighSurrogate() &&
        name.at(cut).isLowSurrogate())
      --cut;
    name.truncate(cut);
  }
  name = name.trimmed();
  static const QSet<QString> reserved = [] {
    QSet<QString> names = {"con", "prn", "aux", "nul"};
    for (int i = 1; i <= 9; ++i) {
      names.insert("com" + QString::number(i));
      names.insert("lpt" + QString::number(i));
    }
    return names;
  }();
  // Windows reserves the stem before the first dot as well, so
  // the underscore goes before that dot: con.txt -> con_.txt,
  // nul.tar.gz -> nul_.tar.gz. Trailing spaces/dots on the stem
  // itself are stripped first ("con .txt" is still reserved).
  const int dot = name.indexOf('.');
  QString stem = (dot < 0 ? name : name.left(dot)).trimmed();
  while (stem.endsWith('.'))
    stem.chop(1);
  if (reserved.contains(stem.toLower())) {
    name = stem + "_" + (dot < 0 ? QString() : name.mid(dot));
  }
  return name.isEmpty() ? QStringLiteral("未命名") : name;
}

// Tracked entry files that are no longer referenced. `tracked` keeps
// the original case of the paths as loaded from disk; `used` holds
// case-folded paths (as in allocateEntryRelPath), so membership is
// tested case-insensitively. Files that were never tracked (e.g.
// created after a restored backup) are never returned here.
inline QSet<QString> staleTrackedEntryFiles(const QSet<QString> &tracked,
                                            const QSet<QString> &used) {
  QSet<QString> stale;
  for (const QString &rel : tracked)
    if (!used.contains(rel.toCaseFolded()))
      stale.insert(rel);
  return stale;
}

// Entry files on disk that the tracked (loaded) set does not
// reference, e.g. entries created after the backup a restored
// index came from. Counted case-insensitively so recovery can
// tell the user about them instead of silently ignoring them;
// they are never deleted by tracked-only cleanup.
inline int countUntrackedEntryFiles(const QString &dir,
                                    const QSet<QString> &tracked) {
  QSet<QString> folded;
  for (const QString &rel : tracked)
    folded.insert(QDir::cleanPath(rel).toCaseFolded());
  int count = 0;
  const QStringList names =
      QDir(QDir(dir).filePath("entries")).entryList({"*.json"}, QDir::Files);
  for (const QString &name : names)
    if (!folded.contains(
            (QStringLiteral("entries/") + name).toCaseFolded()))
      ++count;
  return count;
}

// First free <prefix><stamp>[-n]<suffix> path in dir: timestamped
// backup/corrupt-index names stay unique even when two operations
// land in the same millisecond (a plain QFile::copy/rename to an
// existing destination would fail or overwrite instead).
inline QString uniqueStampedPath(const QString &dir, const QString &prefix,
                                 const QString &stamp,
                                 const QString &suffix) {
  QString dest = QDir(dir).filePath(prefix + stamp + suffix);
  for (int n = 1; QFile::exists(dest); ++n)
    dest = QDir(dir).filePath(
        QStringLiteral("%1%2-%3%4").arg(prefix, stamp).arg(n).arg(suffix));
  return dest;
}

// Backup files in dir, oldest first, ordered by (timestamp,
// numeric collision suffix). Plain lexicographic order is wrong
// here: '-' sorts before '.', so diary.before-<stamp>-1.json
// would precede the plain <stamp>.json from the same millisecond
// and "latest backup" / pruning would pick the older file.
inline QStringList sortedBackupFiles(const QString &dir) {
  static const QRegularExpression pattern(
      QStringLiteral(R"(^diary\.before-(\d{8}-\d{6}-\d{3})(?:-(\d+))?\.json$)"));
  struct Keyed {
    QString stamp;
    int suffix = 0;
    QString path;
  };
  QList<Keyed> keyed;
  const QStringList names =
      QDir(dir).entryList({"diary.before-*.json"}, QDir::Files);
  for (const QString &name : names) {
    const auto match = pattern.match(name);
    Keyed entry;
    entry.path = QDir(dir).filePath(name);
    if (match.hasMatch()) {
      entry.stamp = match.captured(1);
      entry.suffix = match.captured(2).toInt();
    }
    keyed << entry;
  }
  std::sort(keyed.begin(), keyed.end(), [](const Keyed &a, const Keyed &b) {
    if (a.stamp != b.stamp)
      return a.stamp < b.stamp;
    if (a.suffix != b.suffix)
      return a.suffix < b.suffix;
    return a.path < b.path;
  });
  QStringList result;
  for (const auto &entry : keyed)
    result << entry.path;
  return result;
}

// Newest backup not in `tried` (full paths), or empty.
inline QString latestBackupFile(const QString &dir,
                                const QSet<QString> &tried) {
  const QStringList backups = sortedBackupFiles(dir);
  for (int i = backups.size() - 1; i >= 0; --i)
    if (!tried.contains(backups.at(i)))
      return backups.at(i);
  return {};
}

// Timestamp parsed from a diary.before-<stamp>[-n].json backup
// file name; invalid when the name carries no parseable stamp.
// Backup throttling compares these stamps, so it survives process
// restarts and stays consistent across platforms.
inline QDateTime backupDateTime(const QString &backupPath) {
  static const QRegularExpression pattern(
      QStringLiteral(R"(^diary\.before-(\d{8})-(\d{6})-(\d{3})(?:-\d+)?\.json$)"));
  const QRegularExpressionMatch match =
      pattern.match(QFileInfo(backupPath).fileName());
  if (!match.hasMatch())
    return {};
  const QString date = match.captured(1), time = match.captured(2);
  const QDateTime stamp(
      QDate(date.left(4).toInt(), date.mid(4, 2).toInt(), date.right(2).toInt()),
      QTime(time.left(2).toInt(), time.mid(2, 2).toInt(), time.right(2).toInt(),
            match.captured(3).toInt()));
  return stamp.isValid() ? stamp : QDateTime{};
}

// Human-readable timestamp of a backup file, for showing in the
// recovery dialog. Empty when the name has no parseable stamp.
inline QString backupTimestampText(const QString &backupPath) {
  const QDateTime stamp = backupDateTime(backupPath);
  if (!stamp.isValid())
    return {};
  return stamp.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
}

// `used` holds case-folded relative paths so allocation stays unique
// on case-insensitive filesystems. `unavailable` is the set of files
// already present on disk (also case-folded by the caller, though
// this function folds defensively): a freshly restored backup must
// never allocate over an untracked entry file that happens to share
// the new title's base name. Callers keep storedFile reuse separate
// from allocation, so loaded entries can still reuse their own file.
inline QString allocateEntryRelPath(const QString &base,
                                    const QSet<QString> &used,
                                    const QSet<QString> &unavailable) {
  QSet<QString> blocked;
  blocked.reserve(unavailable.size());
  for (const QString &rel : unavailable)
    blocked.insert(rel.toCaseFolded());
  for (int n = 1;; ++n) {
    const QString stem = n == 1 ? base : base + "-" + QString::number(n);
    const QString rel = QStringLiteral("entries/") + stem + ".json";
    const QString folded = rel.toCaseFolded();
    if (!used.contains(folded) && !blocked.contains(folded))
      return rel;
  }
}
inline QString allocateEntryRelPath(const QString &base,
                                    const QSet<QString> &used) {
  static const QSet<QString> none;
  return allocateEntryRelPath(base, used, none);
}

struct RecoveryAttempt {
  bool recovered = false;
  bool preserved = false;
};

// Recovery must succeed before the corrupt index is moved aside, so a failed
// backup load or rebuild leaves the original diary.json in place.
inline RecoveryAttempt recoverThenPreserve(
    const std::function<bool()> &recover,
    const std::function<bool()> &preserve) {
  if (!recover())
    return {};
  return {true, preserve()};
}

// Move an unreadable index file to diary.corrupt-<timestamp>.json. A missing
// index is treated as already preserved. Returns false with `error` when the
// rename fails so callers can abort instead of overwriting the original.
inline bool moveCorruptIndexAside(const QString &dir, const QString &indexPath,
                                  QString *preservedPath = nullptr,
                                  QString *error = nullptr) {
  if (preservedPath)
    preservedPath->clear();
  if (!QFile::exists(indexPath))
    return true;
  const QString stamp =
      QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-zzz");
  const QString dest = uniqueStampedPath(dir, QStringLiteral("diary.corrupt-"),
                                         stamp, QStringLiteral(".json"));
  QFile file(indexPath);
  if (!file.rename(dest)) {
    if (error)
      *error = file.errorString();
    return false;
  }
  if (preservedPath)
    *preservedPath = dest;
  return true;
}

class Formatting {
  QTextEdit *page;
  static QSpinBox *number(int low, int high, int value, QString suffix = {}) {
    auto *box = new QSpinBox;
    box->setRange(low, high);
    box->setValue(value);
    box->setSuffix(suffix);
    return box;
  }
  static QDialogButtonBox *buttons(QDialog &dialog, QFormLayout *form) {
    auto *box =
        new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    QObject::connect(box, &QDialogButtonBox::accepted, &dialog,
                     &QDialog::accept);
    QObject::connect(box, &QDialogButtonBox::rejected, &dialog,
                     &QDialog::reject);
    form->addRow(box);
    return box;
  }
  static QString storeImage(const QImage &image) {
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
    if (!dir.mkpath("assets"))
      return {};
    if (!dir.exists(name)) {
      QSaveFile file(dir.filePath(name));
      if (!file.open(QIODevice::WriteOnly) ||
          !file.setPermissions(QFileDevice::ReadOwner |
                               QFileDevice::WriteOwner) ||
          file.write(bytes) != bytes.size() || !file.commit())
        return {};
    }
    return name;
  }

public:
  static QString saveAsset(const QImage &image) { return storeImage(image); }
  explicit Formatting(QTextEdit *view) : page(view) {}

  void changeSelection(std::function<void(QTextCharFormat &)> update) {
    auto c = page->textCursor();
    if (!c.hasSelection())
      return;
    const int start = c.selectionStart(), end = c.selectionEnd();
    struct Run {
      int a, b;
      QTextCharFormat format;
    };
    QList<Run> runs;
    for (auto b = page->document()->findBlock(start);
         b.isValid() && b.position() < end; b = b.next()) {
      if (Markdown::code(b))
        continue;
      for (auto i = b.begin(); !i.atEnd(); ++i) {
        auto frag = i.fragment();
        auto f = frag.charFormat();
        const bool inlineCode = f.fontFixedPitch();
        if (Markdown::special(f) && !inlineCode)
          continue;
        int from = qMax(start, frag.position()),
            to = qMin(end, frag.position() + frag.length());
        if (from >= to)
          continue;
        const auto before = f;
        update(f);
        if (inlineCode) {
          f.setFontFamilies(before.fontFamilies().toStringList());
          f.setFontFixedPitch(true);
        }
        runs.append({from, to, f});
      }
    }
    c.beginEditBlock();
    for (const auto &run : runs) {
      c.setPosition(run.a);
      c.setPosition(run.b, QTextCursor::KeepAnchor);
      c.setCharFormat(run.format);
    }
    c.endEditBlock();
  }

  static bool isWesternCharacter(QChar ch) {
    const ushort u = ch.unicode();
    if (u < 0x0250)
      return true;
    return u >= 0x1E00 && u <= 0x1EFF;
  }
  void applyFontConfig(const QStringList &primary, const QString &english,
                       double points) {
    auto original = page->textCursor();
    if (!original.hasSelection())
      return;
    struct Change {
      int from, to;
      QTextCharFormat format;
    };
    QList<Change> changes;
    auto *doc = page->document();
    const int start = original.selectionStart(), end = original.selectionEnd();
    for (auto b = doc->findBlock(start); b.isValid() && b.position() < end;
         b = b.next()) {
      if (Markdown::code(b))
        continue;
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        auto frag = it.fragment();
        const bool inlineCode = frag.charFormat().fontFixedPitch();
        if (Markdown::special(frag.charFormat()) && !inlineCode)
          continue;
        const int from = qMax(start, frag.position());
        const int to = qMin(end, frag.position() + frag.length());
        if (from >= to)
          continue;
        const QString text = frag.text();
        const int base = frag.position();
        int i = from - base;
        const int stop = to - base;
        while (i < stop) {
          const bool western = isWesternCharacter(text.at(i));
          int j = i + 1;
          while (j < stop && isWesternCharacter(text.at(j)) == western)
            ++j;
          auto f = frag.charFormat();
          if (!inlineCode) {
            if (western && !english.isEmpty())
              f.setFontFamilies({english});
            else if (!primary.isEmpty())
              f.setFontFamilies(primary);
            else
              f.clearProperty(QTextFormat::FontFamilies);
          }
          if (points > 0) {
            f.setFontPointSize(points);
            f.clearProperty(QTextFormat::FontSizeAdjustment);
          }
          f.clearProperty(FontMeta::AutoFamily);
          if (!primary.isEmpty() || !english.isEmpty()) {
            f.setProperty(FontMeta::Queue, primary);
            f.setProperty(FontMeta::English, english);
          } else {
            f.clearProperty(FontMeta::Queue);
            f.clearProperty(FontMeta::English);
          }
          changes.append({base + i, base + j, f});
          i = j;
        }
      }
    }
    QTextCursor edit(doc);
    edit.beginEditBlock();
    for (const auto &change : changes) {
      edit.setPosition(change.from);
      edit.setPosition(change.to, QTextCursor::KeepAnchor);
      edit.setCharFormat(change.format);
    }
    edit.endEditBlock();
    QTextCursor restored = page->textCursor();
    restored.setPosition(original.anchor());
    restored.setPosition(original.position(), QTextCursor::KeepAnchor);
    page->setTextCursor(restored);
  }

  void fonts(std::function<void()> applyGlobal) {
    auto all = QFontDatabase::families();
    if (!all.contains(QApplication::font().family()))
      all.prepend(QApplication::font().family());
    auto cursor = page->textCursor();
    const bool selected = cursor.hasSelection();
    const auto currentFormat = cursor.charFormat();
    QStringList queue;
    QString english;
    if (currentFormat.hasProperty(FontMeta::Queue) ||
        currentFormat.hasProperty(FontMeta::English)) {
      queue = currentFormat.property(FontMeta::Queue).toStringList();
      english = currentFormat.property(FontMeta::English).toString();
    } else {
      queue = preferences().value("fontQueue").toStringList();
      english = preferences().value("englishFontOverride").toString();
    }
    if (queue.isEmpty()) {
      const auto families = currentFormat.fontFamilies().toStringList();
      if (!families.isEmpty() && !Markdown::special(currentFormat))
        queue = families;
      else if (preferences().contains("font"))
        queue << preferences().value("font").toString();
      else {
        const auto defaults = page->document()->defaultFont().families();
        if (!defaults.isEmpty())
          queue = defaults;
        else
          queue << QApplication::font().family();
      }
    }
    queue.removeIf([&](const QString &s) { return !all.contains(s); });
    if (queue.isEmpty())
      queue << QApplication::font().family();
    double initialSize =
        preferences()
            .value("fontSize", QFontInfo(QApplication::font()).pointSizeF())
            .toDouble();
    if (selected && currentFormat.fontPointSize() > 0)
      initialSize = currentFormat.fontPointSize();

    QDialog dialog(page);
    dialog.setWindowTitle("字体选项");
    dialog.resize(500, 420);
    auto *layout = new QVBoxLayout(&dialog);
    auto *form = new QFormLayout;
    layout->addLayout(form);

    auto *fontField = new QWidget;
    auto *fontFieldLayout = new QVBoxLayout(fontField);
    fontFieldLayout->setContentsMargins(0, 0, 0, 0);
    auto *useDefaultFont = new QCheckBox("使用默认字体");
    fontFieldLayout->addWidget(useDefaultFont);
    auto *useQueue = new QCheckBox("使用字体队列");
    fontFieldLayout->addWidget(useQueue);

    auto *singleFont = new QComboBox;
    singleFont->setEditable(true);
    singleFont->setInsertPolicy(QComboBox::NoInsert);
    singleFont->addItems(all);
    singleFont->completer()->setFilterMode(Qt::MatchContains);
    singleFont->setCurrentText(queue.value(0));
    fontFieldLayout->addWidget(singleFont);

    auto *queueContainer = new QWidget;
    auto *queueLayout = new QVBoxLayout(queueContainer);
    queueLayout->setContentsMargins(0, 0, 0, 0);
    auto *queueList = new QListWidget;
    queueList->setMinimumHeight(110);
    queueList->setSelectionMode(QAbstractItemView::SingleSelection);
    queueLayout->addWidget(queueList);
    for (const auto &name : queue)
      queueList->addItem(name);

    auto *row = new QHBoxLayout;
    auto *addCombo = new QComboBox;
    addCombo->setEditable(true);
    addCombo->addItems(all);
    addCombo->completer()->setFilterMode(Qt::MatchContains);
    addCombo->setInsertPolicy(QComboBox::NoInsert);
    auto *addButton = new QPushButton("添加");
    auto *removeButton = new QPushButton("移除");
    auto *upButton = new QPushButton("上移");
    auto *downButton = new QPushButton("下移");
    row->addWidget(addCombo, 1);
    row->addWidget(addButton);
    row->addWidget(removeButton);
    row->addWidget(upButton);
    row->addWidget(downButton);
    queueLayout->addLayout(row);
    fontFieldLayout->addWidget(queueContainer);
    form->addRow("字体", fontField);

    const bool savedQueueMode =
        preferences().contains("useFontQueue")
            ? preferences().value("useFontQueue").toBool()
            : queue.size() > 1;
    useQueue->setChecked(savedQueueMode);

    auto *englishCombo = new QComboBox;
    englishCombo->addItem("<不设置>");
    englishCombo->addItems(all);
    if (!english.isEmpty()) {
      const int index = englishCombo->findText(english);
      if (index >= 0)
        englishCombo->setCurrentIndex(index);
    }
    form->addRow("英文字体覆盖", englishCombo);
    englishCombo->setEnabled(!useDefaultFont->isChecked());
    QObject::connect(useDefaultFont, &QCheckBox::toggled, &dialog,
                     [&](bool checked) { englishCombo->setEnabled(!checked); });
    auto *points = new QDoubleSpinBox;
    points->setRange(5.0, 200.0);
    points->setDecimals(1);
    points->setSingleStep(1.0);
    points->setSuffix(" pt");
    points->setValue(initialSize);
    form->addRow("字号", points);

    auto *preview = new QLabel("关于 今天...... Aa 123");
    preview->setMinimumHeight(46);
    layout->addWidget(preview);
    auto currentQueue = [&] {
      QStringList result;
      for (int i = 0; i < queueList->count(); ++i)
        result << queueList->item(i)->text();
      return result;
    };
    const bool usingDefault =
        !currentFormat.hasProperty(FontMeta::Queue) &&
        !currentFormat.hasProperty(FontMeta::English) &&
        !preferences().contains("fontQueue") &&
        !preferences().contains("font") &&
        !preferences().contains("englishFontOverride") &&
        currentFormat.fontFamilies().toStringList().isEmpty();
    useDefaultFont->setChecked(usingDefault);
    auto refreshPreview = [&] {
      QFont font = QApplication::font();
      if (!useDefaultFont->isChecked()) {
        QStringList q;
        if (useQueue->isChecked()) {
          q = currentQueue();
        } else {
          const QString name = singleFont->currentText().trimmed();
          if (!name.isEmpty())
            q << name;
        }
        if (!q.isEmpty())
          font.setFamilies(q);
      }
      font.setPointSizeF(points->value());
      preview->setFont(font);
    };
    auto refreshModes = [&] {
      const bool defaultMode = useDefaultFont->isChecked();
      const bool queueMode = useQueue->isChecked() && !defaultMode;
      useQueue->setEnabled(!defaultMode);
      singleFont->setEnabled(!defaultMode);
      queueContainer->setEnabled(!defaultMode);
      queueContainer->setVisible(queueMode);
      singleFont->setVisible(!defaultMode && !queueMode);
      if (queueMode && queueList->count() == 0) {
        const QString name = singleFont->currentText().trimmed();
        if (!name.isEmpty())
          queueList->addItem(name);
      }
      refreshPreview();
    };
    QObject::connect(useDefaultFont, &QCheckBox::toggled, &dialog,
                     [&](bool) { refreshModes(); });
    QObject::connect(useQueue, &QCheckBox::toggled, &dialog,
                     [&](bool) { refreshModes(); });
    QObject::connect(singleFont, &QComboBox::currentTextChanged, &dialog,
                     [&](const QString &) {
                       if (!useQueue->isChecked())
                         refreshPreview();
                     });
    refreshModes();
    QObject::connect(queueList, &QListWidget::currentRowChanged, &dialog,
                     [&] { refreshPreview(); });
    QObject::connect(points, &QDoubleSpinBox::valueChanged, &dialog,
                     [&](double) { refreshPreview(); });
    QObject::connect(addButton, &QPushButton::clicked, &dialog, [&] {
      const QString name = addCombo->currentText().trimmed();
      if (name.isEmpty())
        return;
      if (!all.contains(name)) {
        QMessageBox::warning(&dialog, "字体", "请选择已安装的字体。");
        return;
      }
      if (queueList->findItems(name, Qt::MatchExactly).isEmpty())
        queueList->addItem(name);
      refreshPreview();
    });
    QObject::connect(addCombo->lineEdit(), &QLineEdit::returnPressed, addButton,
                     &QPushButton::click);
    QObject::connect(removeButton, &QPushButton::clicked, &dialog, [&] {
      delete queueList->takeItem(queueList->currentRow());
      refreshPreview();
    });
    QObject::connect(upButton, &QPushButton::clicked, &dialog, [&] {
      const int rowIndex = queueList->currentRow();
      if (rowIndex <= 0)
        return;
      auto *item = queueList->takeItem(rowIndex);
      queueList->insertItem(rowIndex - 1, item);
      queueList->setCurrentRow(rowIndex - 1);
      refreshPreview();
    });
    QObject::connect(downButton, &QPushButton::clicked, &dialog, [&] {
      const int rowIndex = queueList->currentRow();
      if (rowIndex < 0 || rowIndex >= queueList->count() - 1)
        return;
      auto *item = queueList->takeItem(rowIndex);
      queueList->insertItem(rowIndex + 1, item);
      queueList->setCurrentRow(rowIndex + 1);
      refreshPreview();
    });
    auto *actions = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto *saveButton = actions->addButton("保存", QDialogButtonBox::ActionRole);
    auto *globalButton =
        actions->addButton("设置为默认", QDialogButtonBox::ActionRole);
    layout->addWidget(actions);
    QObject::connect(actions, &QDialogButtonBox::rejected, &dialog,
                     &QDialog::reject);
    QObject::connect(saveButton, &QPushButton::clicked, &dialog,
                     [&] { dialog.done(selected ? 2 : 1); });
    QObject::connect(globalButton, &QPushButton::clicked, &dialog,
                     [&] { dialog.done(1); });
    refreshPreview();
    const int result = dialog.exec();
    if (!result)
      return;
    const bool defaultFontMode = useDefaultFont->isChecked();
    QStringList finalQueue;
    QString finalEnglish;
    if (!defaultFontMode) {
      if (useQueue->isChecked()) {
        finalQueue = currentQueue();
        if (finalQueue.isEmpty()) {
          QMessageBox::warning(page, "字体", "请至少保留一个字体。");
          return;
        }
      } else {
        const QString name = singleFont->currentText().trimmed();
        if (!all.contains(name)) {
          QMessageBox::warning(page, "字体", "请选择已安装的字体。");
          return;
        }
        finalQueue << name;
      }
      finalEnglish = englishCombo->currentIndex() <= 0
                         ? QString()
                         : englishCombo->currentText();
    }
    const double finalSize = points->value();
    if (!defaultFontMode) {
      preferences().setValue("useFontQueue", useQueue->isChecked());
      QStringList recent = preferences().value("recentFonts").toStringList();
      for (auto it = finalQueue.crbegin(); it != finalQueue.crend(); ++it) {
        recent.removeAll(*it);
        recent.prepend(*it);
      }
      preferences().setValue("recentFonts", recent.mid(0, 10));
    }
    if (result == 1) {
      if (defaultFontMode) {
        preferences().remove("fontQueue");
        preferences().remove("englishFontOverride");
        preferences().remove("font");
        preferences().setValue("useFontQueue", false);
      } else {
        preferences().setValue("fontQueue", finalQueue);
        preferences().setValue("englishFontOverride", finalEnglish);
        preferences().remove("font");
      }
      preferences().setValue("fontSize", finalSize);
      preferences().sync();
      if (applyGlobal)
        applyGlobal();
    } else {
      if (defaultFontMode)
        applyFontConfig(QStringList(), QString(), finalSize);
      else
        applyFontConfig(finalQueue, finalEnglish, finalSize);
    }
    page->setFocus();
  }

  void picture(QImage image = {}, QTextCursor target = {}) {
    bool editing = !target.isNull();
    if (!editing)
      target = page->textCursor();
    if (Markdown::code(target.block()))
      return;
    QTextImageFormat format =
        editing ? target.charFormat().toImageFormat() : QTextImageFormat();
    QString name = format.name();
    QString originalName = format.property(ImageMeta::Original).toString();
    if (originalName.isEmpty())
      originalName = name;
    double initialAngle = format.property(ImageMeta::Rotation).toDouble();
    QImage originalImage;
    auto choose = [&] {
      auto path = QFileDialog::getOpenFileName(
          page, "选择图片", {},
          "图片 (*.png *.jpg *.jpeg *.webp *.bmp *.gif *.svg);;所有文件 (*)");
      if (path.isEmpty())
        return false;
      QImageReader reader(path);
      QImage next;
      if (!decodeBoundedImage(reader, true, next)) {
        QMessageBox::warning(page, "图片", reader.errorString());
        return false;
      }
      image = next;
      originalImage = next;
      originalName.clear();
      name.clear();
      return true;
    };
    if (editing) {
      QString assetPath = resolveAssetFile(originalName);
      if (assetPath.isEmpty())
        assetPath = resolveAssetFile(name);
      if (!assetPath.isEmpty())
        decodeBoundedImageFile(assetPath, true, originalImage);
      if (originalImage.isNull()) {
        QMessageBox::warning(page, "图片", "图片文件不在素材目录中，无法编辑。");
        return;
      }
      image = originalImage;
    } else {
      if (image.isNull() && !choose())
        return;
      if (qint64(image.width()) * image.height() > kMaxImagePixels) {
        QMessageBox::warning(page, "图片", "图片像素尺寸过大。");
        return;
      }
      originalImage = image;
    }
    QDialog dialog(page);
    dialog.setWindowTitle(editing ? "编辑图片" : "插入图片");
    auto *form = new QFormLayout(&dialog);
    auto *alt = new QLineEdit(format.stringProperty(QTextFormat::ImageAltText));
    auto *angle = new QDoubleSpinBox;
    angle->setRange(0.0, 359.9);
    angle->setDecimals(1);
    angle->setSingleStep(15.0);
    angle->setSuffix(" °");
    angle->setValue(std::fmod(std::fmod(initialAngle, 360.0) + 360.0, 360.0));
    auto rotatedAspect = [&](double degrees) {
      QImage rotated =
          originalImage.transformed(QTransform().rotate(degrees),
                                    Qt::SmoothTransformation);
      if (rotated.isNull())
        return double(originalImage.width()) /
               qMax(1, originalImage.height());
      return double(rotated.width()) / qMax(1, rotated.height());
    };
    double aspect = rotatedAspect(angle->value());
    int initial =
        format.width() > 0
            ? qRound(format.width())
            : qMin(originalImage.width(),
                   qMax(100, page->viewport()->width() - 12));
    auto *w = number(1, 8192, initial, " px");
    auto *h = number(1, 8192,
                     format.height() > 0
                         ? qRound(format.height())
                         : qRound(initial / aspect),
                     " px");
    auto *ratio = new QCheckBox("保持宽高比");
    ratio->setChecked(true);
    auto *restoreAspect = new QPushButton("恢复长宽比");
    auto *restoreSize = new QPushButton("恢复默认尺寸");
    auto *replace = new QPushButton("更换图片");
    form->addRow("替代文字", alt);
    form->addRow("宽度", w);
    form->addRow("高度", h);
    form->addRow("旋转", angle);
    auto *optionsRow = new QWidget;
    auto *optionsLayout = new QHBoxLayout(optionsRow);
    optionsLayout->setContentsMargins(0, 0, 0, 0);
    optionsLayout->addWidget(ratio);
    optionsLayout->addStretch();
    optionsLayout->addWidget(restoreAspect);
    optionsLayout->addWidget(restoreSize);
    optionsLayout->addWidget(replace);
    form->addRow(optionsRow);
    QObject::connect(restoreAspect, &QPushButton::clicked, &dialog, [&] {
      ratio->setChecked(true);
      aspect = rotatedAspect(angle->value());
      QSignalBlocker block(h);
      h->setValue(qRound(w->value() / aspect));
    });
    QObject::connect(restoreSize, &QPushButton::clicked, &dialog, [&] {
      QImage rotatedImage =
          originalImage.transformed(QTransform().rotate(angle->value()),
                                    Qt::SmoothTransformation);
      if (rotatedImage.isNull())
        rotatedImage = originalImage;
      ratio->setChecked(true);
      aspect = rotatedAspect(angle->value());
      QSignalBlocker blockW(w);
      QSignalBlocker blockH(h);
      w->setValue(qMax(1, rotatedImage.width()));
      h->setValue(qMax(1, rotatedImage.height()));
    });
    QObject::connect(w, &QSpinBox::valueChanged, &dialog, [&](int x) {
      if (ratio->isChecked()) {
        QSignalBlocker block(h);
        h->setValue(qRound(x / aspect));
      }
    });
    QObject::connect(h, &QSpinBox::valueChanged, &dialog, [&](int y) {
      if (ratio->isChecked()) {
        QSignalBlocker block(w);
        w->setValue(qRound(y * aspect));
      }
    });
    QObject::connect(angle, &QDoubleSpinBox::valueChanged, &dialog,
                     [&](double degrees) {
                       aspect = rotatedAspect(degrees);
                       if (ratio->isChecked()) {
                         QSignalBlocker block(h);
                         h->setValue(qRound(w->value() / aspect));
                       }
                     });
    QObject::connect(replace, &QPushButton::clicked, &dialog, [&] {
      if (choose()) {
        QSignalBlocker block(angle);
        angle->setValue(0.0);
        aspect = rotatedAspect(0.0);
        h->setValue(qRound(w->value() / aspect));
      }
    });
    buttons(dialog, form);
    if (!dialog.exec())
      return;
    double finalAngle = std::fmod(angle->value(), 360.0);
    if (finalAngle < 0)
      finalAngle += 360.0;
    if (finalAngle > 359.95 || finalAngle < 0.05)
      finalAngle = 0.0;
    QImage finalImage = originalImage;
    bool rotated = finalAngle > 0.0;
    if (rotated)
      finalImage = originalImage.transformed(QTransform().rotate(finalAngle),
                                             Qt::SmoothTransformation);
    if (originalName.isEmpty())
      originalName = storeImage(originalImage);
    if (originalName.isEmpty()) {
      QMessageBox::warning(page, "图片", "无法保存图片。");
      return;
    }
    QString finalName = rotated ? storeImage(finalImage) : originalName;
    if (finalName.isEmpty()) {
      QMessageBox::warning(page, "图片", "无法保存图片。");
      return;
    }
    format.setName(finalName);
    if (rotated) {
      format.setProperty(ImageMeta::Original, originalName);
      format.setProperty(ImageMeta::Rotation, finalAngle);
    } else {
      format.clearProperty(ImageMeta::Original);
      format.clearProperty(ImageMeta::Rotation);
    }
    format.setProperty(QTextFormat::ImageAltText, alt->text());
    format.setWidth(w->value());
    format.setHeight(h->value());
    format.clearProperty(ImageMeta::WantedWidth);
    format.clearProperty(ImageMeta::WantedHeight);
    target.insertImage(format);
    page->setTextCursor(target);
  }

  void table() {
    auto cursor = page->textCursor();
    if (Markdown::code(cursor.block()))
      return;
    auto *table = cursor.currentTable();
    QDialog dialog(page);
    dialog.setWindowTitle(table ? "编辑表格" : "插入表格");
    auto *form = new QFormLayout(&dialog);
    auto *rows = number(1, 500, table ? table->rows() : 3);
    auto *columns = number(1, 50, table ? table->columns() : 3);
    auto *padding =
        number(0, 60, table ? qRound(table->format().cellPadding()) : 5, " px");
    auto widths = table ? Markdown::widths(table) : QList<int>();
    auto *width = number(0, 4000, widths.value(0), " px");
    width->setSpecialValueText("自适应");
    form->addRow("行数（含表头）", rows);
    form->addRow("列数", columns);
    form->addRow("每列宽度", width);
    form->addRow("单元格边距", padding);
    QSpinBox *single = nullptr;
    int current = 0;
    if (table) {
      current = table->cellAt(cursor).column();
      single = number(0, 4000, widths.value(current), " px");
      single->setSpecialValueText("同其他列");
      form->addRow("当前列宽", single);
    }
    buttons(dialog, form);
    if (!dialog.exec())
      return;
    if (table &&
        (rows->value() < table->rows() ||
         columns->value() < table->columns()) &&
        QMessageBox::question(page, "缩小表格",
                              "将删除末尾超出范围的单元格，继续？",
                              QMessageBox::Yes | QMessageBox::No,
                              QMessageBox::No) != QMessageBox::Yes)
      return;
    cursor.beginEditBlock();
    if (!table)
      table = cursor.insertTable(rows->value(), columns->value());
    else
      table->resize(rows->value(), columns->value());
    bool uniform = width->value() != widths.value(0) || widths.isEmpty();
    if (uniform)
      widths.fill(width->value(), columns->value());
    while (widths.size() < columns->value())
      widths << width->value();
    if (single && current < columns->value() &&
        (!uniform ||
         single->value() != Markdown::widths(table).value(current))) {
      if (single->value() > 0 && single->value() != width->value()) {
        for (int &w : widths)
          if (!w)
            w = qMax(30, page->viewport()->width() / columns->value());
        widths[current] = single->value();
      } else
        widths[current] = width->value();
    }
    // Dialog widths are user edits, so they become the stored
    // originals before the table is laid out with them.
    Markdown::setOriginalConstraints(
        table, Markdown::constraintsFromWidths(widths, table->columns()));
    Markdown::layoutTable(table, widths, padding->value());
    cursor.endEditBlock();
    page->setTextCursor(table->cellAt(0, 0).firstCursorPosition());
    page->setFocus();
  }
};

// Clipboard image sources are untrusted and must never trigger a
// network request or a local-file read. Only an existing assets/
// file or a strictly validated data:image/*;base64 URI (byte,
// pixel and decode limits, no SVG) is stored; every other source
// (http/https, protocol-relative, file://, relative paths ...) is
// rejected here and left for stripInvalidImages() to remove.
inline QString saveEmbeddedImageSource(const QString &source) {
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
  return Formatting::saveAsset(image);
}

// Rewrite acceptable data: <img> sources in clipboard HTML to
// stored assets/ files. Other <img> tags are left untouched for
// stripInvalidImages() after insertion. At most
// kMaxEmbeddedDataImagesPerPaste data: images are decoded; any excess
// images are stripped after insertion to bound decoding work.
inline QString localizeEmbeddedImagesInHtml(const QString &html) {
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
