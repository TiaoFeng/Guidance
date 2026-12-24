#pragma once
#include <QFrame>
#include <QPointer>

class QAbstractScrollArea;
class QLabel;
class QProgressBar;
class QToolButton;

// Non-modal, in-window progress chip anchored to the bottom-right of the
// area's viewport rectangle. It is parented to the scroll area (not the
// viewport), so viewport scrolling never moves the chip with document content.
// Only its cancel button takes focus/input; it never opens a separate
// top-level window or blocks scrolling.
class FormulaProgressOverlay : public QFrame {
  Q_OBJECT
public:
  explicit FormulaProgressOverlay(QAbstractScrollArea *area);
  void setProgress(int completed, int total, bool tableGroup = false);

signals:
  void canceled();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;
  void showEvent(QShowEvent *event) override;

private:
  void reposition();
  QPointer<QWidget> anchorViewport;
  QLabel *label = nullptr;
  QProgressBar *progress = nullptr;
  QToolButton *cancel = nullptr;
};
