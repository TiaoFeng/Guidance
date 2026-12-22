#pragma once
#include "markdown_table.h"
#include <QDialog>
#include <QFont>
#include <QList>

class QTableWidget;
class QComboBox;
class QTextBrowser;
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

private:
  QTableWidget *grid = nullptr;
  QComboBox *alignment = nullptr;
  QTextBrowser *preview = nullptr;
  QTimer *debounce = nullptr;
  QFont previewFont;
  QString imageRoot;
  QList<int> alignments;
  QList<int> originColumns;
  bool populating = false;
  MarkdownTable currentTable() const;
  void setGridDimensions(int rows, int columns);
  void refreshPreview();
  void syncAlignmentFromCell(int row, int column);
};
