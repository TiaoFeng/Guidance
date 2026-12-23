#include "test_support.h"
#include "app_language.h"
#include <QApplication>
#include <QFile>
#include <cstdio>
#include <QMetaMethod>
#include <QStandardPaths>
#include <QTest>

int main(int argc, char **argv) {
  // Test-mode standard locations from the start (this must be
  // set before the application object exists to take effect):
  // nothing in the suites may resolve paths into the real
  // user's AppData/home locations.
  QStandardPaths::setTestModeEnabled(true);
  // Keep preferences() inside a throwaway profile: widget
  // constructors read and write settings, and tests must never
  // depend on, or mutate, the real user's configuration.
  static QTemporaryDir settingsDir;
  if (!settingsDir.isValid())
    return 1;
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                     settingsDir.path());
  // Tests automate Qt dialogs directly; never use platform-native file
  // dialogs. Set before QApplication so every platform/theme honors it.
  QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
  // Platform is chosen by the environment (offscreen on headless CI,
  // native elsewhere); forcing offscreen here breaks when the plugin
  // is not deployed next to the test binary.
  QApplication app(argc, argv);
  installChineseStandardButtons(&app);
  app.setOrganizationName(QStringLiteral("Guidance"));
  app.setApplicationName(QStringLiteral("Guidance"));

  // Qt resources are linked via the guidance_res OBJECT library;
  // fail loudly if the linker ever drops them.
  if (!QFile::exists(QStringLiteral(":/icons/oxygen/edit-undo.png")) ||
      !QFile::exists(QStringLiteral(":/media/window-close.svg"))) {
    qWarning("guidance_tests: Qt resources missing (:/icons, :/media)");
    return 1;
  }

  struct Suite {
    const char *name;
    QObject *(*create)();
  };
  const Suite suites[] = {
      {"CoreTests", createCoreTests},
      {"MarkdownDocumentTests", createMarkdownDocumentTests},
      {"MonoUndoTests", createMonoUndoTests},
      {"AssetsExportTests", createAssetsExportTests},
      {"EditorTests", createEditorTests},
      {"ExternalDocumentTests", createExternalDocumentTests},
      {"SearchTablesTests", createSearchTablesTests},
      {"StorageRecoveryTests", createStorageRecoveryTests},
      {"NamingTests", createNamingTests},
      {"TreeOrderTests", createTreeOrderTests},
  };

  // QTest::qExec exits the process when asked to list functions, so
  // with several suites it would only ever print the first suite.
  // Enumerate the meta-objects ourselves for `-functions`.
  const QStringList arguments(argv, argv + argc);
  if (arguments.contains(QStringLiteral("-functions"))) {
    for (const Suite &suite : suites) {
      QObject *object = suite.create();
      const QMetaObject *meta = object->metaObject();
      for (int i = 0; i < meta->methodCount(); ++i) {
        const QMetaMethod method = meta->method(i);
        if (method.methodType() == QMetaMethod::Slot &&
            method.enclosingMetaObject() == meta)
          printf("%s\n", method.methodSignature().constData());
      }
      delete object;
    }
    return 0;
  }

  int status = 0;
  for (const Suite &suite : suites) {
    QObject *object = suite.create();
    // Default data directory inside a throwaway temp dir for
    // this suite, restored afterwards: fixtures that point
    // dataDirectory() at their own temp dir (RestoreDir) layer
    // on top of this, and suites that do not opt in still never
    // touch the real ~/.Guidance or AppData directory.
    QTemporaryDir suiteDataDir;
    if (!suiteDataDir.isValid()) {
      delete object;
      return 1;
    }
    const QString savedDataDir = dataDirectory();
    dataDirectory() = suiteDataDir.path();
    // Give each suite its own -o log file; sharing one would leave
    // only the last suite's results on disk.
    QVector<QByteArray> storage;
    QVector<char *> args;
    for (int i = 0; i < argc; ++i) {
      QByteArray value(argv[i]);
      if (value == "-o" && i + 1 < argc) {
        storage.append(value);
        args.append(storage.last().data());
        QByteArray target(argv[i + 1]);
        const int comma = target.lastIndexOf(',');
        const QString suffix = QStringLiteral(".") +
                               QLatin1String(suite.name);
        if (comma > 0)
          target = target.left(comma) + suffix.toLatin1() +
                   target.mid(comma);
        else
          target += suffix.toLatin1();
        storage.append(target);
        args.append(storage.last().data());
        ++i;
        continue;
      }
      storage.append(value);
      args.append(storage.last().data());
    }
    status |= QTest::qExec(object, args.size(), args.data()) != 0;
    dataDirectory() = savedDataDir;
    delete object;
  }
  return status;
}
