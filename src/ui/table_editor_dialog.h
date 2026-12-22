#pragma once
#include "external_preview.h"
#include "markdown_table.h"
#include <QDialog>
#include <QFont>
#include <QList>
#include <QPair>
#include <QPoint>
#include <QString>

class QEvent;
class QObject;
class QTableWidget;
class QComboBox;
class QTextBrowser;
class QTextDocument;
class QTimer;

// Grid editor for a top-level GFM pipe table with column alignment controls
// and a debounced live Markdown/formula preview.
class TableEditorDialog : public QDialog {
public:
  TableEditorDialog(QWidget *parent, const MarkdownTable &table,
                    const QFont &previewFont, const QString &imageRoot);
  ~TableEditorDialog() override;
  QString markdownTable() const;
  // Maps each current column to its original index, -1 for a newly added one.
  QList<int> columnOrigins() const { return originColumns; }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  QTableWidget *grid = nullptr;
  QComboBox *alignment = nullptr;
  QTextBrowser *preview = nullptr;
  QTextDocument *previewDocument = nullptr;
  QTimer *debounce = nullptr;
  QFont previewFont;
  QString imageRoot;
  QList<int> alignments;
  QList<int> originColumns;
  bool populating = false;
  int liveRow = -1;
  int liveColumn = -1;
  QString liveText;
  QString previewMarkdown;
  MarkdownTable previewTable;
  QList<QList<MarkdownTableEdit::TableCellRange>> previewCellRanges;
  QList<QPair<QString, bool>> pendingFormulaRequests;
  ExternalPreviewFormulaState formulaState;
  ExternalPreviewStats previewStats;
  quint64 previewGeneration = 0;
  quint64 previewBatchId = 0;
  MarkdownTable currentTable() const;
  void setGridDimensions(int rows, int columns);
  void refreshPreview();
  void syncAlignmentFromCell(int row, int column);
  bool openFormulaAtPreviewPosition(const QPoint &position);
};
