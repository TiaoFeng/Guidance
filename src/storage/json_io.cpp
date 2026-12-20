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
  const QByteArray data = file.read(limit + 1);
  if (file.error() != QFileDevice::NoError || data.size() > limit)
    return false;
  *out = data;
  return true;
}
