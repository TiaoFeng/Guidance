#include "formula_progress_overlay.h"
#include <QAbstractScrollArea>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QShowEvent>
#include <QToolButton>

FormulaProgressOverlay::FormulaProgressOverlay(QAbstractScrollArea *area)
    : QFrame(area), anchorViewport(area ? area->viewport() : nullptr) {
  setObjectName(QStringLiteral("formulaProgressOverlay"));
  setFrameShape(QFrame::StyledPanel);
  setFrameShadow(QFrame::Raised);
  setFocusPolicy(Qt::NoFocus);
  setAttribute(Qt::WA_ShowWithoutActivating);
  setAutoFillBackground(true);
  QPalette colors = palette();
  colors.setColor(QPalette::Window, colors.color(QPalette::Base));
  setPalette(colors);
  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(10, 6, 8, 6);
  layout->setSpacing(8);
  label = new QLabel(QStringLiteral("正在渲染当前区域公式…"), this);
  label->setObjectName(QStringLiteral("formulaProgressLabel"));
  label->setFocusPolicy(Qt::NoFocus);
  progress = new QProgressBar(this);
  progress->setObjectName(QStringLiteral("formulaProgressBar"));
  progress->setTextVisible(false);
  progress->setFixedWidth(140);
  progress->setFixedHeight(8);
  progress->setRange(0, 1);
  progress->setValue(0);
  progress->setFocusPolicy(Qt::NoFocus);
  cancel = new QToolButton(this);
  cancel->setObjectName(QStringLiteral("formulaProgressCancel"));
  cancel->setText(QStringLiteral("取消"));
  cancel->setAutoRaise(true);
  cancel->setFocusPolicy(Qt::NoFocus);
  cancel->setToolTip(QStringLiteral("取消公式渲染"));
  layout->addWidget(label);
  layout->addWidget(progress);
  layout->addWidget(cancel);
  connect(cancel, &QToolButton::clicked, this,
          &FormulaProgressOverlay::canceled);
  if (area)
    area->installEventFilter(this);
  if (anchorViewport)
    anchorViewport->installEventFilter(this);
}

void FormulaProgressOverlay::setProgress(int completed, int total,
                                         bool tableGroup) {
  const int boundedTotal = qMax(1, total);
  progress->setRange(0, boundedTotal);
  progress->setValue(qBound(0, completed, boundedTotal));
  label->setText((tableGroup ? QStringLiteral("正在渲染当前表格公式 %1 / %2")
                             : QStringLiteral("正在渲染当前区域公式 %1 / %2"))
                     .arg(qBound(0, completed, boundedTotal))
                     .arg(boundedTotal));
  adjustSize();
  reposition();
}

bool FormulaProgressOverlay::eventFilter(QObject *watched, QEvent *event) {
  const bool geometryChange =
      event->type() == QEvent::Resize || event->type() == QEvent::Move ||
      event->type() == QEvent::Show;
  if (geometryChange &&
      (watched == parentWidget() || watched == anchorViewport))
    reposition();
  return QFrame::eventFilter(watched, event);
}

void FormulaProgressOverlay::showEvent(QShowEvent *event) {
  QFrame::showEvent(event);
  reposition();
}

void FormulaProgressOverlay::reposition() {
  QWidget *area = parentWidget();
  if (!area || !anchorViewport)
    return;
  // The overlay is a sibling of the viewport, so anchor to the viewport's
  // rectangle mapped into the scroll area (excluding frame margins and
  // scrollbars) rather than to the area's full size.
  const QRect viewportRect(anchorViewport->mapTo(area, QPoint(0, 0)),
                           anchorViewport->size());
  const int margin = 8;
  const int maxWidth = qMax(80, viewportRect.width() - 2 * margin);
  const int chrome = 10 + 8 + 8 * 2 + progress->width() +
                     cancel->sizeHint().width();
  label->setMaximumWidth(qMax(24, maxWidth - chrome));
  adjustSize();
  if (width() > maxWidth)
    resize(maxWidth, height());
  const int x = viewportRect.x() +
                qMax(margin, viewportRect.width() - width() - 18);
  const int y = viewportRect.y() +
                qMax(margin, viewportRect.height() - height() - 16);
  move(x, y);
}
