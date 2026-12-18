#include "preferences.h"
#include <QApplication>
#include <QFontDatabase>
#include <QFontInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStyleFactory>


namespace MonoMetrics {
QFont codeFontFor(const QTextCharFormat &format,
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

QSettings &preferences() {
  static QSettings prefs(QSettings::IniFormat, QSettings::UserScope, "Guidance",
                         "preferences");
  return prefs;
}

QString &systemStyleName() {
  static QString name;
  return name;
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
    const QString custom = preferences().value("customDataLocation").toString();
    if (!custom.isEmpty())
      return custom;
  }
  return QDir(QDir::homePath()).filePath(".Guidance");
}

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

void applyInterfaceStyle(const QString &key) {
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
