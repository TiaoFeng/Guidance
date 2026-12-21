#include "linked_document.h"
#include "path_utils.h"
#include "preferences.h"
#include "size_limits.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStringConverter>

namespace {

bool sameCleanPath(const QString &a, const QString &b) {
  const QString ca = QDir::cleanPath(a);
  const QString cb = QDir::cleanPath(b);
#if defined(Q_OS_WIN)
  return ca.compare(cb, Qt::CaseInsensitive) == 0;
#else
  return ca == cb;
#endif
}

bool setError(QString *error, const QString &message) {
  if (error)
    *error = message;
  return false;
}

bool pathInsideDataDirectory(const QString &canonicalOrAbsolutePath) {
  const QString dataDir = dataDirectory();
  if (dataDir.isEmpty())
    return false;
  return pathInsideCanonicalDirectory(dataDir, canonicalOrAbsolutePath) ||
         pathInsideDirectory(dataDir, canonicalOrAbsolutePath);
}

bool hasDisallowedCharacters(const QString &path) {
  return path.isEmpty() || path.contains(QChar('\0'));
}

struct EncodingInfo {
  const char *name;
  QStringConverter::Encoding converter;
};

constexpr EncodingInfo kUtf8{"UTF-8", QStringConverter::Utf8};
constexpr EncodingInfo kUtf16Le{"UTF-16LE", QStringConverter::Utf16LE};
constexpr EncodingInfo kUtf16Be{"UTF-16BE", QStringConverter::Utf16BE};
constexpr EncodingInfo kUtf32Le{"UTF-32LE", QStringConverter::Utf32LE};
constexpr EncodingInfo kUtf32Be{"UTF-32BE", QStringConverter::Utf32BE};

bool encodingInfoForName(const QString &name, EncodingInfo *info) {
  if (name == QLatin1String(kUtf8.name)) {
    *info = kUtf8;
    return true;
  }
  if (name == QLatin1String(kUtf16Le.name)) {
    *info = kUtf16Le;
    return true;
  }
  if (name == QLatin1String(kUtf16Be.name)) {
    *info = kUtf16Be;
    return true;
  }
  if (name == QLatin1String(kUtf32Le.name)) {
    *info = kUtf32Le;
    return true;
  }
  if (name == QLatin1String(kUtf32Be.name)) {
    *info = kUtf32Be;
    return true;
  }
  return false;
}

QByteArray bomBytesFor(const QString &encoding) {
  if (encoding == QLatin1String(kUtf8.name))
    return QByteArray::fromHex("efbbbf");
  if (encoding == QLatin1String(kUtf16Le.name))
    return QByteArray::fromHex("fffe");
  if (encoding == QLatin1String(kUtf16Be.name))
    return QByteArray::fromHex("feff");
  if (encoding == QLatin1String(kUtf32Le.name))
    return QByteArray::fromHex("fffe0000");
  if (encoding == QLatin1String(kUtf32Be.name))
    return QByteArray::fromHex("0000feff");
  return {};
}

bool readRawFile(const QString &path, QByteArray *bytes, bool *missing,
                 QString *error) {
  if (missing)
    *missing = false;
  if (!bytes)
    return setError(error, QStringLiteral("无读取缓冲区。"));
  const QFileInfo info(path);
  if (!info.exists()) {
    if (missing)
      *missing = true;
    return setError(error, QStringLiteral("文件不存在或已被移动：\n%1").arg(path));
  }
  if (info.isSymLink())
    return setError(error,
                    QStringLiteral("文件已被替换为符号链接，请重新定位：\n%1")
                        .arg(path));
  if (!info.isFile())
    return setError(error, QStringLiteral("不是普通文件：\n%1").arg(path));
  const QString canonical = info.canonicalFilePath();
  if (canonical.isEmpty() || !sameCleanPath(canonical, path))
    return setError(error,
                    QStringLiteral("文件位置已发生变化，请重新定位：\n%1")
                        .arg(path));
  if (pathInsideDataDirectory(canonical))
    return setError(error,
                    QStringLiteral("不能读写 Guidance 数据目录内的文件：\n%1")
                        .arg(path));
  if (info.size() > kMaxOpenedDocumentBytes)
    return setError(error,
                    QStringLiteral("文件过大（超过 16 MiB）：\n%1").arg(path));
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    return setError(error, QStringLiteral("无法读取文件：\n%1\n%2")
                               .arg(path, file.errorString()));
  bytes->clear();
  bytes->reserve(int(qMin<qint64>(info.size(), kMaxOpenedDocumentBytes)));
  constexpr qint64 kChunkSize = 64 * 1024;
  while (true) {
    const qint64 remaining =
        kMaxOpenedDocumentBytes - static_cast<qint64>(bytes->size());
    if (remaining < 0)
      return setError(error,
                      QStringLiteral("文件过大（超过 16 MiB）：\n%1").arg(path));
    const QByteArray chunk =
        file.read(qMin<qint64>(kChunkSize, remaining + 1));
    if (file.error() != QFileDevice::NoError)
      return setError(error, QStringLiteral("无法读取文件：\n%1\n%2")
                                 .arg(path, file.errorString()));
    bytes->append(chunk);
    if (bytes->size() > kMaxOpenedDocumentBytes)
      return setError(error,
                      QStringLiteral("文件过大（超过 16 MiB）：\n%1").arg(path));
    if (chunk.isEmpty())
      break;
  }
  return true;
}

QString dominantLineEnding(const QString &text) {
  int crlf = 0, lf = 0, cr = 0;
  for (int i = 0; i < text.size(); ++i) {
    const QChar ch = text.at(i);
    if (ch == QLatin1Char('\r')) {
      if (i + 1 < text.size() && text.at(i + 1) == QLatin1Char('\n')) {
        ++crlf;
        ++i;
      } else {
        ++cr;
      }
    } else if (ch == QLatin1Char('\n')) {
      ++lf;
    }
  }
  if (crlf > 0 && crlf >= lf && crlf >= cr)
    return QStringLiteral("\r\n");
  if (cr > 0 && cr > lf && cr > crlf)
    return QStringLiteral("\r");
  return QStringLiteral("\n");
}

QString normalizedLineEndings(const QString &text) {
  QString normalized = text;
  normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  normalized.replace(QLatin1Char('\r'), QLatin1Char('\n'));
  return normalized;
}

QString withLineEnding(const QString &normalizedText, const QString &eol) {
  if (eol == QLatin1String("\n"))
    return normalizedText;
  QString out = normalizedText;
  if (eol == QLatin1String("\r\n"))
    out.replace(QLatin1Char('\n'), QLatin1String("\r\n"));
  else if (eol == QLatin1String("\r"))
    out.replace(QLatin1Char('\n'), QLatin1Char('\r'));
  return out;
}

bool decodeRawBytes(const QByteArray &raw, QString *text, QString *encoding,
                    bool *bom, QString *error) {
  EncodingInfo info = kUtf8;
  qsizetype offset = 0;
  bool hasBom = false;
  if (raw.startsWith(QByteArray::fromHex("0000feff"))) {
    info = kUtf32Be;
    offset = 4;
    hasBom = true;
  } else if (raw.startsWith(QByteArray::fromHex("fffe0000"))) {
    info = kUtf32Le;
    offset = 4;
    hasBom = true;
  } else if (raw.startsWith(QByteArray::fromHex("feff"))) {
    info = kUtf16Be;
    offset = 2;
    hasBom = true;
  } else if (raw.startsWith(QByteArray::fromHex("fffe"))) {
    info = kUtf16Le;
    offset = 2;
    hasBom = true;
  } else if (raw.startsWith(QByteArray::fromHex("efbbbf"))) {
    info = kUtf8;
    offset = 3;
    hasBom = true;
  }
  QStringDecoder decoder(info.converter, QStringConverter::Flag::Stateless);
  const QString decoded = decoder.decode(QByteArrayView(raw.constData() + offset,
                                                        raw.size() - offset));
  // A BOM-less UTF-16/UTF-32 ASCII file is also structurally valid UTF-8
  // (with interleaved NUL code units). Refuse any decoded NUL that was not
  // explicitly declared by a UTF-16/UTF-32 BOM instead of silently treating
  // it as UTF-8 and later rewriting the file in UTF-8.
  if (decoder.hasError() || (!hasBom && decoded.contains(QChar('\0'))))
    return setError(error,
                    QStringLiteral("文件编码无法识别（仅支持 UTF-8 及带 BOM 的 "
                                   "UTF-16/UTF-32）"));
  if (text)
    *text = decoded;
  if (encoding)
    *encoding = QString::fromLatin1(info.name);
  if (bom)
    *bom = hasBom;
  return true;
}

bool validateStoredPathShape(const QString &path, QString *error) {
  if (hasDisallowedCharacters(path))
    return setError(error, QStringLiteral("路径为空或包含非法字符。"));
  if (!QDir::isAbsolutePath(path))
    return setError(error, QStringLiteral("外部文档必须使用绝对路径：\n%1").arg(path));
  if (!isAllowedExternalMarkdownSuffix(path))
    return setError(error, QStringLiteral("只支持挂载 .md / .markdown 文件：\n%1")
                               .arg(path));
  return true;
}

} // namespace

bool isAllowedExternalMarkdownSuffix(const QString &path) {
  const QString lower = path.toLower();
  return lower.endsWith(QLatin1String(".md")) ||
         lower.endsWith(QLatin1String(".markdown"));
}

QString normalizedExternalMarkdownPath(const QString &path, QString *error) {
  if (error)
    error->clear();
  if (!validateStoredPathShape(path, error))
    return {};
  const QFileInfo info(path);
  if (!info.exists()) {
    setError(error, QStringLiteral("文件不存在：\n%1").arg(path));
    return {};
  }
  if (!info.isFile()) {
    setError(error, QStringLiteral("不是普通文件：\n%1").arg(path));
    return {};
  }
  const QString canonical = info.canonicalFilePath();
  if (canonical.isEmpty()) {
    setError(error, QStringLiteral("无法解析文件路径：\n%1").arg(path));
    return {};
  }
  if (!isAllowedExternalMarkdownSuffix(canonical)) {
    setError(error, QStringLiteral("只支持挂载 .md / .markdown 文件：\n%1")
                        .arg(canonical));
    return {};
  }
  if (pathInsideDataDirectory(canonical)) {
    setError(error,
             QStringLiteral("不能挂载 Guidance 数据目录内的文件：\n%1")
                 .arg(canonical));
    return {};
  }
  return QDir::cleanPath(canonical);
}

bool validateExternalMarkdownPath(const QString &storedPath, QString *error) {
  if (error)
    error->clear();
  if (!validateStoredPathShape(storedPath, error))
    return false;
  if (pathInsideDataDirectory(storedPath)) {
    return setError(error,
                    QStringLiteral("不能挂载 Guidance 数据目录内的文件：\n%1")
                        .arg(storedPath));
  }
  const QFileInfo info(storedPath);
  if (!info.exists()) {
    return setError(error,
                    QStringLiteral("文件不存在或已被移动：\n%1").arg(storedPath));
  }
  if (info.isSymLink())
    return setError(error,
                    QStringLiteral("文件是符号链接，请重新定位：\n%1")
                        .arg(storedPath));
  if (!info.isFile())
    return setError(error, QStringLiteral("不是普通文件：\n%1").arg(storedPath));
  const QString canonical = info.canonicalFilePath();
  if (canonical.isEmpty() || !sameCleanPath(canonical, storedPath))
    return setError(error,
                    QStringLiteral("文件位置已发生变化，请重新定位：\n%1")
                        .arg(storedPath));
  if (pathInsideDataDirectory(canonical))
    return setError(error,
                    QStringLiteral("不能挂载 Guidance 数据目录内的文件：\n%1")
                        .arg(canonical));
  return true;
}

bool readLinkedDocument(const QString &path, LinkedDocument *document,
                        QString *error) {
  if (error)
    error->clear();
  if (!document)
    return setError(error, QStringLiteral("无文档对象。"));
  if (!validateExternalMarkdownPath(path, error))
    return false;
  const QString canonical = QDir::cleanPath(QFileInfo(path).canonicalFilePath());
  QByteArray raw;
  if (!readRawFile(canonical, &raw, nullptr, error))
    return false;
  QString text;
  QString encoding;
  bool bom = false;
  if (!decodeRawBytes(raw, &text, &encoding, &bom, error))
    return false;
  document->path = canonical;
  document->encoding = encoding;
  document->bom = bom;
  document->lineEnding = dominantLineEnding(text);
  document->text = normalizedLineEndings(text);
  document->hash =
      QCryptographicHash::hash(raw, QCryptographicHash::Sha256);
  return true;
}

bool linkedDocumentMatchesDisk(const LinkedDocument &document, bool *missing,
                               QString *error) {
  if (missing)
    *missing = false;
  if (error)
    error->clear();
  if (!validateStoredPathShape(document.path, error))
    return false;
  if (pathInsideDataDirectory(document.path)) {
    setError(error, QStringLiteral("不能读写 Guidance 数据目录内的文件：\n%1")
                        .arg(document.path));
    return false;
  }
  QByteArray raw;
  bool fileMissing = false;
  QString readError;
  if (!readRawFile(document.path, &raw, &fileMissing, &readError)) {
    if (fileMissing && missing) {
      *missing = true;
      return false;
    }
    if (error)
      *error = readError;
    return false;
  }
  const QByteArray currentHash =
      QCryptographicHash::hash(raw, QCryptographicHash::Sha256);
  return currentHash == document.hash;
}

bool writeLinkedDocument(LinkedDocument *document, const QString &text,
                         const QByteArray &expectedHash, QString *error,
                         LinkedWritePolicy policy) {
  if (error)
    error->clear();
  if (!document)
    return setError(error, QStringLiteral("无文档对象。"));
  if (!validateStoredPathShape(document->path, error))
    return false;
  const QString targetPath = QDir::cleanPath(document->path);
  if (pathInsideDataDirectory(targetPath))
    return setError(error,
                    QStringLiteral("不能写入 Guidance 数据目录内的文件：\n%1")
                        .arg(targetPath));
  EncodingInfo encoding = kUtf8;
  if (!encodingInfoForName(document->encoding, &encoding))
    return setError(error, QStringLiteral("不支持的文档编码：%1")
                               .arg(document->encoding));
  const QFileInfo targetInfo(targetPath);
  QFileDevice::Permissions permissions = QFileDevice::Permissions();
  const bool existed = targetInfo.exists();
  if (existed) {
    if (targetInfo.isSymLink())
      return setError(error,
                      QStringLiteral("文件已被替换为符号链接，已拒绝写入：\n%1")
                          .arg(targetPath));
    if (!targetInfo.isFile())
      return setError(error, QStringLiteral("不是普通文件：\n%1").arg(targetPath));
    const QString canonical = targetInfo.canonicalFilePath();
    if (canonical.isEmpty() || !sameCleanPath(canonical, targetPath))
      return setError(error,
                      QStringLiteral("文件位置已发生变化，已拒绝写入：\n%1")
                          .arg(targetPath));
    if (pathInsideDataDirectory(canonical))
      return setError(error,
                      QStringLiteral("不能写入 Guidance 数据目录内的文件：\n%1")
                          .arg(targetPath));
    if (!targetInfo.isWritable())
      return setError(error, QStringLiteral("文件为只读，无法写入：\n%1")
                                 .arg(targetPath));
    if (policy != LinkedWritePolicy::Overwrite) {
      QByteArray currentBytes;
      QString readError;
      if (!readRawFile(targetPath, &currentBytes, nullptr, &readError))
        return setError(error, readError);
      const QByteArray currentHash =
          QCryptographicHash::hash(currentBytes, QCryptographicHash::Sha256);
      if (expectedHash.isEmpty() || currentHash != expectedHash)
        return setError(
            error,
            QStringLiteral("外部文件已被其他程序修改，已拒绝写入：\n%1")
                .arg(targetPath));
    }
    permissions = targetInfo.permissions();
  } else {
    if (policy != LinkedWritePolicy::AllowCreate)
      return setError(error, QStringLiteral("外部文件不存在，已拒绝写入：\n%1")
                                 .arg(targetPath));
    const QFileInfo parentInfo(targetInfo.absolutePath());
    if (!parentInfo.exists() || !parentInfo.isDir())
      return setError(error, QStringLiteral("文件所在目录不存在：\n%1")
                                 .arg(targetInfo.absolutePath()));
    const QString canonicalParent = parentInfo.canonicalFilePath();
    if (canonicalParent.isEmpty() ||
        !sameCleanPath(canonicalParent, targetInfo.absolutePath()))
      return setError(error,
                      QStringLiteral("文件所在目录路径已变化，已拒绝写入：\n%1")
                          .arg(targetInfo.absolutePath()));
  }
  const QString normalizedText = normalizedLineEndings(text);
  const QString eol =
      document->lineEnding == QLatin1String("\r\n") ||
              document->lineEnding == QLatin1String("\r")
          ? document->lineEnding
          : QStringLiteral("\n");
  const QString encodedText = withLineEnding(normalizedText, eol);
  const auto flags = QStringConverter::Flags(QStringConverter::Flag::Stateless);
  QStringEncoder encoder(encoding.converter, flags);
  QByteArray payload = encoder.encode(QStringView(encodedText));
  if (encoder.hasError())
    return setError(error, QStringLiteral("文本编码失败。"));
  QByteArray bytes;
  if (document->bom)
    bytes = bomBytesFor(document->encoding);
  bytes.append(payload);
  if (bytes.size() > kMaxOpenedDocumentBytes)
    return setError(error,
                    QStringLiteral("文档过大（超过 16 MiB），已拒绝保存：\n%1")
                        .arg(targetPath));
  QSaveFile file(targetPath);
  if (!file.open(QIODevice::WriteOnly))
    return setError(error, QStringLiteral("无法写入文件：\n%1\n%2")
                               .arg(targetPath, file.errorString()));
  if (existed && permissions != QFileDevice::Permissions() &&
      !file.setPermissions(permissions))
    qWarning("Could not preserve permissions on %s", qPrintable(targetPath));
  if (file.write(bytes) != bytes.size() || !file.commit())
    return setError(error, QStringLiteral("无法写入文件：\n%1\n%2")
                               .arg(targetPath, file.errorString()));
  document->path = targetPath;
  document->text = normalizedText;
  document->hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
  return true;
}
