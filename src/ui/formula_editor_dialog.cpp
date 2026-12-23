#include "formula_editor_dialog.h"
#include "formula_renderer.h"
#include <QDialogButtonBox>
#include <QEvent>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSvgRenderer>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>

namespace {
QString replaceCurrentColor(QString svg, const QColor &color) {
  svg.replace(QLatin1String("currentColor"), color.name());
  return svg;
}

bool svgSize(const QString &svg, double *width, double *height) {
  static const QRegularExpression viewBox(
      QStringLiteral("viewBox=\"([^\"]+)\""));
  const auto match = viewBox.match(svg);
  if (!match.hasMatch())
    return false;
  const QStringList parts =
      match.captured(1).split(QLatin1Char(' '), Qt::SkipEmptyParts);
  if (parts.size() != 4)
    return false;
  bool okW = false, okH = false;
  const double w = parts.at(2).toDouble(&okW);
  const double h = parts.at(3).toDouble(&okH);
  if (!okW || !okH || !(w > 0) || !(h > 0))
    return false;
  *width = w;
  *height = h;
  return true;
}

bool hasUnescapedSequence(const QString &text, const QString &sequence) {
  int slashes = 0;
  for (int i = 0; i < text.size(); ++i) {
    if (text.at(i) == QLatin1Char('\\')) {
      ++slashes;
      continue;
    }
    if (slashes % 2 == 0 && text.mid(i, sequence.size()) == sequence)
      return true;
    slashes = 0;
  }
  return false;
}

int trailingBackslashes(const QString &text) {
  int count = 0;
  for (int i = int(text.size()) - 1; i >= 0 && text.at(i) == QLatin1Char('\\');
       --i)
    ++count;
  return count;
}

} // namespace

FormulaEditorDialog::FormulaEditorDialog(QWidget *parent, const QString &source,
                                         bool isDisplay,
                                         const QFont &pviewFont)
    : QDialog(parent), display(isDisplay), previewFont(pviewFont) {
  setWindowTitle(QStringLiteral("编辑公式"));
  resize(640, 440);
  auto *layout = new QVBoxLayout(this);
  auto *hint = new QLabel(
      display ? QStringLiteral("块级公式（$$ … $$）")
              : QStringLiteral("行内公式（$ … $）"),
      this);
  layout->addWidget(hint);

  code = new QPlainTextEdit(this);
  code->setObjectName(QStringLiteral("formulaSourceEditor"));
  QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
  mono.setPointSizeF(11.0);
  code->setFont(mono);
  code->setTabStopDistance(QFontMetricsF(mono).horizontalAdvance(QLatin1Char(' ')) * 2);
  code->setPlainText(source);
  code->selectAll();
  layout->addWidget(code, 1);

  auto *previewTitle = new QLabel(QStringLiteral("预览"), this);
  layout->addWidget(previewTitle);
  preview = new QLabel(this);
  preview->setObjectName(QStringLiteral("formulaPreview"));
  preview->setAlignment(Qt::AlignCenter);
  preview->setMinimumHeight(120);
  preview->setFrameShape(QFrame::StyledPanel);
  preview->setTextInteractionFlags(Qt::NoTextInteraction);
  preview->setWordWrap(true);
  layout->addWidget(preview);

  status = new QLabel(this);
  status->setWordWrap(true);
  layout->addWidget(status);

  auto *buttons =
      new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  layout->addWidget(buttons);
  debounce = new QTimer(this);
  debounce->setSingleShot(true);
  debounce->setInterval(200);
  connect(debounce, &QTimer::timeout, this, [this] { renderPreview(); });
  connect(code, &QPlainTextEdit::textChanged, this,
          [this] { schedulePreview(); });
  connect(buttons, &QDialogButtonBox::accepted, this, [this] {
    const QString text = code->toPlainText();
    if (text.trimmed().isEmpty()) {
      QMessageBox::warning(this, QStringLiteral("公式"),
                           QStringLiteral("公式不能为空。"));
      return;
    }
    if (trailingBackslashes(text) % 2 == 1) {
      QMessageBox::warning(
          this, QStringLiteral("公式"),
          QStringLiteral("公式末尾不能是未转义的反斜杠，否则会转义闭合分隔符。"));
      return;
    }
    if (!display && (text.contains(QLatin1Char('\n')) ||
                     text.contains(QLatin1Char('\r')))) {
      QMessageBox::warning(this, QStringLiteral("公式"),
                           QStringLiteral("行内公式不能包含换行。"));
      return;
    }
    if (!display && text != text.trimmed()) {
      QMessageBox::warning(
          this, QStringLiteral("公式"),
          QStringLiteral("行内公式首尾不能有空白字符。"));
      return;
    }
    if (display && hasUnescapedSequence(text, QStringLiteral("$$"))) {
      QMessageBox::warning(this, QStringLiteral("公式"),
                           QStringLiteral("块级公式内容不能包含未转义的 $$。"));
      return;
    }
    if (display && text.endsWith(QLatin1Char('$')) &&
        trailingBackslashes(text.left(text.size() - 1)) % 2 == 0) {
      QMessageBox::warning(
          this, QStringLiteral("公式"),
          QStringLiteral("块级公式末尾不能是未转义的 $，否则会提前闭合公式。"));
      return;
    }
    if (!display && hasUnescapedSequence(text, QStringLiteral("$"))) {
      QMessageBox::warning(this, QStringLiteral("公式"),
                           QStringLiteral("行内公式内容不能包含未转义的 $。"));
      return;
    }
    accept();
  });
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  code->setFocus();
  QTimer::singleShot(0, this, [this] { schedulePreview(); });
}

FormulaEditorDialog::~FormulaEditorDialog() {
  if (batchId != 0)
    FormulaRenderer::cancelBatch(batchId);
}

QString FormulaEditorDialog::formulaSource() const {
  return code ? code->toPlainText() : QString();
}

void FormulaEditorDialog::schedulePreview() {
  // Invalidate and cancel an in-flight render immediately: waiting for the
  // debounce timer would let a stale result repaint the preview for ~200ms.
  ++generation;
  if (batchId != 0) {
    FormulaRenderer::cancelBatch(batchId);
    batchId = 0;
  }
  if (!debounce)
    return;
  debounce->start();
}

void FormulaEditorDialog::renderPreview() {
  if (!code || !preview || !status)
    return;
  const QString source = code->toPlainText();
  ++generation;
  if (batchId != 0) {
    FormulaRenderer::cancelBatch(batchId);
    batchId = 0;
  }
  if (source.trimmed().isEmpty()) {
    renderedSvg.clear();
    preview->setPixmap(QPixmap());
    preview->setText(QStringLiteral("输入 TeX 公式后在此预览"));
    status->clear();
    return;
  }
  preview->setPixmap(QPixmap());
  preview->setText(QStringLiteral("正在渲染…"));
  status->clear();
  const quint64 requestGeneration = generation;
  batchId = FormulaRenderer::renderBatchAsync(
      {qMakePair(source, display)}, this,
      [this, requestGeneration](const QVector<QString> &results) {
        if (requestGeneration != generation)
          return;
        batchId = 0;
        if (!results.isEmpty() && !results.first().isEmpty()) {
          showSvg(results.first());
        } else {
          renderedSvg.clear();
          preview->setPixmap(QPixmap());
          preview->setText(QStringLiteral("无法渲染，请检查 TeX 语法"));
          status->setText(
              QStringLiteral("仍可点击“确定”写入源码；预览中会保留源码或显示渲染错误。"));
        }
      });
}

void FormulaEditorDialog::showSvg(const QString &svg) {
  double viewW = 0.0, viewH = 0.0;
  if (!svgSize(svg, &viewW, &viewH)) {
    renderedSvg.clear();
    preview->setPixmap(QPixmap());
    preview->setText(QStringLiteral("无法渲染，请检查 TeX 语法"));
    return;
  }
  const double basePx = previewFont.pointSizeF() > 0
                            ? previewFont.pointSizeF() * 96.0 / 72.0
                            : 14.0;
  const double scale = basePx / 1000.0 * (display ? 1.2 : 1.0);
  double width = qMin(600.0, viewW * scale);
  const double ratio = viewH / viewW;
  double height = width * ratio;
  if (height > 300.0) {
    height = 300.0;
    width = height / ratio;
  }
  const double pixelRatio =
      preview->devicePixelRatioF() > 0.0 ? preview->devicePixelRatioF() : 1.0;
  const int pixelW = qMax(1, int(std::lround(width * pixelRatio)));
  const int pixelH = qMax(1, int(std::lround(height * pixelRatio)));
  QImage image(pixelW, pixelH, QImage::Format_ARGB32_Premultiplied);
  image.fill(Qt::transparent);
  QStringList families = previewFont.families();
  families.removeAll(QString());
  if (families.isEmpty() && !previewFont.family().isEmpty())
    families << previewFont.family();
  const QString prepared =
      FormulaRenderer::textFontSubstitutedSvg(svg, families);
  QSvgRenderer renderer(
      replaceCurrentColor(prepared, palette().color(QPalette::Text)).toUtf8());
  if (!renderer.isValid()) {
    renderedSvg.clear();
    preview->setPixmap(QPixmap());
    preview->setText(QStringLiteral("无法渲染，请检查 TeX 语法"));
    return;
  }
  QPainter painter(&image);
  painter.setRenderHint(QPainter::Antialiasing, true);
  renderer.render(&painter, QRectF(0, 0, pixelW, pixelH));
  painter.end();
  QPixmap pixmap = QPixmap::fromImage(image);
  pixmap.setDevicePixelRatio(pixelRatio);
  renderedSvg = svg;
  preview->setText(QString());
  preview->setPixmap(pixmap);
  status->clear();
}

bool FormulaEditorDialog::event(QEvent *event) {
  if (event->type() == QEvent::DevicePixelRatioChange && !renderedSvg.isEmpty()) {
    QTimer::singleShot(0, this, [this] {
      if (!renderedSvg.isEmpty())
        showSvg(renderedSvg);
    });
  }
  return QDialog::event(event);
}
