#include "path_utils.h"
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>

QString normalizedPathSeparators(QString path) {
  return path.replace(QChar('\\'), QChar('/'));
}

QString containmentPath(const QString &path) {
  const QFileInfo info(path);
  QString result = info.canonicalFilePath();
  if (result.isEmpty())
    result = QDir::cleanPath(info.absoluteFilePath());
  return normalizedPathSeparators(result);
}

QString canonicalPath(const QString &path) {
  return normalizedPathSeparators(QFileInfo(path).canonicalFilePath());
}

bool pathInsideCanonicalDirectory(const QString &dir, const QString &path) {
  const QString root = canonicalPath(dir);
  const QString target = canonicalPath(path);
  if (root.isEmpty() || target.isEmpty())
    return false;
  QString prefix = root;
  while (prefix.size() > 1 && prefix.endsWith(QChar('/')))
    prefix.chop(1);
  if (!prefix.endsWith(QChar('/')))
    prefix += QChar('/');
  return target.startsWith(prefix);
}

bool pathInsideDirectory(const QString &dir, const QString &path) {
  const QString root = containmentPath(dir);
  const QString target = containmentPath(path);
  return target == root || target.startsWith(root + QChar('/'));
}

bool isAllowedExternalUrl(const QUrl &url) {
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

QUrl allowedExternalUrlFromHref(const QString &href) {
  const QUrl url(href.trimmed());
  if (!isAllowedExternalUrl(url))
    return {};
  return url;
}

bool openExternalUrl(const QString &href) {
  const QUrl url = allowedExternalUrlFromHref(href);
  if (url.isEmpty()) {
    qWarning("Refusing to open disallowed URL in link");
    return false;
  }
  return QDesktopServices::openUrl(url);
}
