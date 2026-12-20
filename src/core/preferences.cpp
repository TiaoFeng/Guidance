#include "preferences.h"
#include <QDir>
#include <QStandardPaths>

QSettings &preferences() {
  static QSettings prefs(QSettings::IniFormat, QSettings::UserScope, "Guidance",
                         "preferences");
  return prefs;
}

QString &dataDirectory() {
  static QString dir =
      QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
  return dir;
}

QString dataDirForLocationKey(const QString &key) {
  if (key == "portable")
    return QDir::current().filePath(".Guidance");
  if (key == "custom") {
    const QString custom = preferences().value(PreferenceKey::kCustomDataLocation).toString();
    if (!custom.isEmpty())
      return custom;
  }
  return QDir(QDir::homePath()).filePath(".Guidance");
}
