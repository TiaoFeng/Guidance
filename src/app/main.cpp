#include "diary_window.h"
#include "office.h"
#include "preferences.h"
#include "app_language.h"
#include <QApplication>
#include <QDir>
#include <QImageReader>
#include <QMessageBox>

static QString resolveDataDirectory() {
  const QString key = preferences().value(PreferenceKey::kDataLocation, PreferenceDefault::kDataLocation).toString();
  const QString dir = dataDirForLocationKey(key);
  QDir().mkpath(dir);
  return dir;
}

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  installChineseStandardButtons(&app);
  QImageReader::setAllocationLimit(128);
  systemStyleName() = QApplication::style()->objectName();
  app.setApplicationName("Guidance");
  applyInterfaceStyle(preferences().value(PreferenceKey::kStyle, PreferenceDefault::kStyle).toString());
  dataDirectory() = resolveDataDirectory();
  const QString dir = dataDirectory();
  if (!QDir().mkpath(dir)) {
    QMessageBox::critical(nullptr, "无法创建数据目录", dir);
    return 1;
  }
  Diary diary(dir);
  if (!diary.start())
    return 1;
  diary.show();
  return app.exec();
}
