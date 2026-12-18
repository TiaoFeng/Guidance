#pragma once
#include <QImage>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTextCharFormat>
#include <QTextCursor>
#include <functional>

class QTextEdit;
class QTextDocument;
class QSpinBox;
class QDialog;
class QDialogButtonBox;
class QFormLayout;


class Formatting {
  QTextEdit *page;
  static QSpinBox *number(int low, int high, int value, QString suffix = {});
  static QDialogButtonBox *buttons(QDialog &dialog, QFormLayout *form);
public:
  static QString saveAsset(const QImage &image);
  explicit Formatting(QTextEdit *view);

  void changeSelection(std::function<void(QTextCharFormat &)> update);

  static bool isWesternCharacter(QChar ch);
  void applyFontConfig(const QStringList &primary, const QString &english,
                       double points);

  void fonts(std::function<void()> applyGlobal);

  void picture(QImage image = {}, QTextCursor target = {});

  void table();
};

