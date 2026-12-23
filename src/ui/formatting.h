#pragma once
#include <QColor>
#include <QImage>
#include <QString>
#include <QStringList>
#include <QTextCharFormat>
#include <QTextCursor>
#include <functional>

class WritingPage;
class QTextTable;
class QSpinBox;
class QDialog;
class QDialogButtonBox;
class QFormLayout;


class Formatting {
  WritingPage *page;
  static QSpinBox *number(int low, int high, int value, QString suffix = {});
  static QDialogButtonBox *buttons(QDialog &dialog, QFormLayout *form);
public:
  explicit Formatting(WritingPage *view);

  void changeSelection(std::function<void(QTextCharFormat &)> update);

  // Preferred color for highlight (background) or text color
  // (foreground), from the independent highlightColor / fontColor
  // preferences, with valid fallbacks (#ffff00 / #ff0000).
  static QColor textColor(bool highlight);

  // Apply one color independently of the other: highlight uses
  // BackgroundBrush, text color uses ForegroundBrush. With a
  // selection, only non-code fragments and inline-code runs are
  // touched (inline-code families/fixed-pitch are preserved); without
  // one, the word under the cursor is selected and formatted, and if
  // there is no word the current insertion format is changed. Code
  // blocks and other special formats (images, links, objects) are
  // left alone. An invalid color always clears the target property;
  // with toggle=true a selection/current format that already has
  // exactly this color loses it, while mixed or differently colored
  // targets receive it. The edit is one undo step and the selection
  // is collapsed to its end so the result is immediately visible.
  void applyColor(bool highlight, const QColor &color, bool toggle = false);

  static bool isWesternCharacter(QChar ch);
  void applyFontConfig(const QStringList &primary, const QString &english,
                       double points);

  void fonts(std::function<void()> applyGlobal);
  // Configure the font family/queue used only by the read-only Markdown
  // preview. Does not require an editable page and never changes document
  // selection formatting; applyPreviewFont() is invoked after saving.
  void previewFonts(std::function<void()> applyPreviewFont);
  // Configure the standard and monospace font queues used by the Markdown
  // source editor. Does not require an editable page; applySourceFont() is
  // invoked after saving.
  void sourceFonts(std::function<void()> applySourceFont);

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

