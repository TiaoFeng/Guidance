#include "json_io.h"
#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>

bool writeJson(const QString &filePath, const QJsonObject &object,
               QString *error) {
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

bool readAllWithinLimit(QFile &file, qint64 limit, QByteArray *out) {
  if (!out || limit < 0)
    return false;
  // Read in small chunks: QIODevice::read(maxSize) preallocates a
  // buffer of maxSize bytes first, which is wasteful for the 64 MiB
  // per-file caps used by callers.
  constexpr qint64 kChunkSize = 64 * 1024;
  QByteArray data;
  while (true) {
    const qint64 remaining = limit - static_cast<qint64>(data.size());
    if (remaining < 0)
      return false;
    const qint64 request =
        remaining >= kChunkSize ? kChunkSize : remaining + 1;
    const QByteArray chunk = file.read(request);
    if (file.error() != QFileDevice::NoError)
      return false;
    data.append(chunk);
    if (data.size() > limit)
      return false;
    if (chunk.size() < request)
      break;
  }
  *out = data;
  return true;
}
