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
class QTextTable;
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

  // Apply one table-dialog choice to an existing table, as a
  // single undoable edit block. The choice is compared against
  // the table's STORED (original) widths, never its possibly
  // display-fitted widths: when nothing effectively changed
  // (same rows/columns/padding and the same resulting widths)
  // the table is left completely untouched -- no edit block, no
  // setOriginalConstraints, no layout -- and false is returned.
  // Otherwise the table is resized, the resulting widths become
  // the stored originals, and the table is laid out with them;
  // true is returned. uniformWidth is the "every column" spinbox
  // (0 = auto), currentWidth the "current column" spinbox
  // (0 = same as uniform, ignored when negative), currentColumn
  // its column index, and autoColumnWidth the concrete width an
  // auto column takes when a concrete current-column width
  // forces the mixed layout the dialog has always produced.
  static bool applyTableChoice(QTextCursor &cursor, QTextTable *table,
                               int rows, int columns, int uniformWidth,
                               int padding, int currentColumn,
                               int currentWidth, int autoColumnWidth);

  void table();
};

