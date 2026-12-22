#pragma once
#include <QDialog>
#include <QFont>
#include <QString>

class QPlainTextEdit;
class QLabel;
class QTimer;

// Modal formula editor for a single inline ($...$) or display ($$...$$)
// formula. The TeX body is editable with a debounced offline MathJax preview;
// delimiter style and surrounding Markdown are handled by the caller.
class FormulaEditorDialog : public QDialog {
public:
  FormulaEditorDialog(QWidget *parent, const QString &source, bool display,
                      const QFont &previewFont);
  ~FormulaEditorDialog() override;
  QString formulaSource() const;
  bool event(QEvent *event) override;

private:
  bool display = false;
  QFont previewFont;
  QPlainTextEdit *code = nullptr;
  QLabel *preview = nullptr;
  QLabel *status = nullptr;
  QTimer *debounce = nullptr;
  quint64 generation = 0;
  quint64 batchId = 0;
  QString renderedSvg;
  void schedulePreview();
  void renderPreview();
  void showSvg(const QString &svg);
};
