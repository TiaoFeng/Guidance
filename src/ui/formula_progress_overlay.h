#pragma once
#include <QFrame>

class QLabel;
class QProgressBar;
class QToolButton;

// Non-modal, in-window progress chip anchored to the bottom-right of the
// preview viewport. Only its cancel button takes focus/input; it never opens
// a separate top-level window or blocks scrolling.
class FormulaProgressOverlay : public QFrame {
  Q_OBJECT
public:
  explicit FormulaProgressOverlay(QWidget *parent);
  void setProgress(int completed, int total, bool tableGroup = false);

signals:
  void canceled();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;
  void showEvent(QShowEvent *event) override;

private:
  void reposition();
  QLabel *label = nullptr;
  QProgressBar *progress = nullptr;
  QToolButton *cancel = nullptr;
};
