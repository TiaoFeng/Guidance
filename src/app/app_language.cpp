#include "app_language.h"
#include <QCoreApplication>
#include <QTranslator>

namespace {

// QPlatformTheme::defaultStandardButtonText() translates its English source
// strings through the "QPlatformTheme" context. Mapping that context covers
// QMessageBox, QDialogButtonBox, QInputDialog, QColorDialog and non-native
// QFileDialog without touching each call site. Native platform dialogs follow
// the operating system language and do not use this translator.
class ChineseStandardButtonTranslator final : public QTranslator {
public:
  using QTranslator::QTranslator;

  QString translate(const char *context, const char *sourceText,
                    const char *disambiguation = nullptr,
                    int n = -1) const override {
    Q_UNUSED(disambiguation);
    Q_UNUSED(n);
    if (!context || !sourceText ||
        qstrcmp(context, "QPlatformTheme") != 0)
      return {};

    // Source strings contain mnemonics (for example "&Yes" and "N&o to All").
    // Strip them before matching so the mapping stays stable across Qt
    // versions that change where the ampersand is placed.
    QString key = QString::fromLatin1(sourceText);
    key.remove(QLatin1Char('&'));
    if (key == QLatin1String("OK"))
      return QStringLiteral("确定");
    if (key == QLatin1String("Cancel"))
      return QStringLiteral("取消");
    if (key == QLatin1String("Yes"))
      return QStringLiteral("是");
    if (key == QLatin1String("Yes to All"))
      return QStringLiteral("全部是");
    if (key == QLatin1String("No"))
      return QStringLiteral("否");
    if (key == QLatin1String("No to All"))
      return QStringLiteral("全部否");
    if (key == QLatin1String("Save"))
      return QStringLiteral("保存");
    if (key == QLatin1String("Save All"))
      return QStringLiteral("全部保存");
    if (key == QLatin1String("Open"))
      return QStringLiteral("打开");
    if (key == QLatin1String("Abort"))
      return QStringLiteral("中止");
    if (key == QLatin1String("Retry"))
      return QStringLiteral("重试");
    if (key == QLatin1String("Ignore"))
      return QStringLiteral("忽略");
    if (key == QLatin1String("Close"))
      return QStringLiteral("关闭");
    if (key == QLatin1String("Discard"))
      return QStringLiteral("放弃");
    if (key == QLatin1String("Help"))
      return QStringLiteral("帮助");
    if (key == QLatin1String("Apply"))
      return QStringLiteral("应用");
    if (key == QLatin1String("Reset"))
      return QStringLiteral("重置");
    if (key == QLatin1String("Restore Defaults"))
      return QStringLiteral("恢复默认");
    if (key == QLatin1String("Next"))
      return QStringLiteral("下一步");
    if (key == QLatin1String("Back"))
      return QStringLiteral("返回");
    if (key == QLatin1String("Previous"))
      return QStringLiteral("上一步");
    if (key == QLatin1String("Finish"))
      return QStringLiteral("完成");
    return {};
  }

  // No .qm file is loaded; without this override Qt may treat the translator
  // as empty and skip it.
  bool isEmpty() const override { return false; }
};

} // namespace

void installChineseStandardButtons(QCoreApplication *app) {
  if (!app)
    return;
  for (QTranslator *existing : app->findChildren<QTranslator *>(
           QStringLiteral("guidanceChineseStandardButtons")))
    if (existing)
      return;
  auto *translator = new ChineseStandardButtonTranslator(app);
  translator->setObjectName(
      QStringLiteral("guidanceChineseStandardButtons"));
  app->installTranslator(translator);
}
