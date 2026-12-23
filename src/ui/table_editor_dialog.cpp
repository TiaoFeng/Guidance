#include "table_editor_dialog.h"
#include "formula_editor_dialog.h"
#include "formula_renderer.h"
#include "markdown_math.h"
#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTimer>
#include <QVBoxLayout>
#include <functional>

namespace {

class LiveCellDelegate : public QStyledItemDelegate {
public:
  using Edited = std::function<void(const QModelIndex &, const QString &)>;
  LiveCellDelegate(QObject *parent, Edited edited)
      : QStyledItemDelegate(parent), edited(std::move(edited)) {}

  QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &option,
                        const QModelIndex &index) const override {
    QWidget *editor = QStyledItemDelegate::createEditor(parent, option, index);
    if (auto *line = qobject_cast<QLineEdit *>(editor)) {
      const QPersistentModelIndex persistent(index);
      connect(line, &QLineEdit::textEdited, line,
              [this, persistent](const QString &text) {
                if (persistent.isValid() && edited)
                  edited(QModelIndex(persistent), text);
              });
    }
    return editor;
  }

private:
  Edited edited;
};

// Matches Editor's preview formula hit test: image and literal fallback
// fragments both carry the runtime SourceStart/SourceEnd range.
bool previewFormulaRangeAt(QTextDocument *doc, int position, int *sourceStart,
                           int *sourceEnd) {
  if (!doc)
    return false;
  for (int delta : {0, -1, 1}) {
    const int pos = position + delta;
    if (pos < 0 || pos >= doc->characterCount())
      continue;
    const QTextBlock block = doc->findBlock(pos);
    if (!block.isValid())
      continue;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const QTextFragment fragment = it.fragment();
      if (pos < fragment.position() ||
          pos >= fragment.position() + fragment.length())
        continue;
      const QTextCharFormat format = fragment.charFormat();
      if (!format.hasProperty(PreviewMeta::SourceStart) ||
          !format.hasProperty(PreviewMeta::SourceEnd))
        continue;
      *sourceStart = format.property(PreviewMeta::SourceStart).toInt();
      *sourceEnd = format.property(PreviewMeta::SourceEnd).toInt();
      return *sourceStart <= *sourceEnd;
    }
  }
  return false;
}

} // namespace

TableEditorDialog::TableEditorDialog(QWidget *parent, const MarkdownTable &table,
                                     const QFont &pviewFont,
                                     const QString &imageRoot)
    : QDialog(parent), previewFont(pviewFont), imageRoot(imageRoot) {
  setWindowTitle(QStringLiteral("编辑表格"));
  resize(780, 640);
  auto *layout = new QVBoxLayout(this);
  auto *hint = new QLabel(
      QStringLiteral("单元格内容使用行内 Markdown（支持加粗、链接、公式等）；"
                     "表头为第一行。"),
      this);
  hint->setWordWrap(true);
  layout->addWidget(hint);

  grid = new QTableWidget(this);
  grid->setObjectName(QStringLiteral("tableEditorGrid"));
  grid->setMinimumHeight(200);
  grid->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  layout->addWidget(grid, 1);

  auto *buttonsRow = new QHBoxLayout;
  auto addButton = [this, buttonsRow](const QString &text,
                                      std::function<void()> action) {
    auto *button = new QPushButton(text, this);
    buttonsRow->addWidget(button);
    connect(button, &QPushButton::clicked, this, std::move(action));
  };
  addButton(QStringLiteral("添加行"), [this] {
    if (grid->rowCount() >= 500)
      return;
    populating = true;
    grid->insertRow(grid->rowCount());
    for (int c = 0; c < grid->columnCount(); ++c)
      grid->setItem(grid->rowCount() - 1, c, new QTableWidgetItem);
    populating = false;
    refreshPreview();
  });
  addButton(QStringLiteral("删除行"), [this] {
    int row = grid->currentRow();
    if (row == 0)
      return; // The header row cannot be deleted.
    if (row < 0) {
      if (grid->rowCount() <= 1)
        return;
      row = grid->rowCount() - 1;
    }
    if (row < 1 || grid->rowCount() <= 1)
      return;
    populating = true;
    grid->removeRow(row);
    populating = false;
    refreshPreview();
  });
  addButton(QStringLiteral("添加列"), [this] {
    if (grid->columnCount() >= 50)
      return;
    populating = true;
    const int column = grid->columnCount();
    grid->insertColumn(column);
    grid->setHorizontalHeaderItem(
        column, new QTableWidgetItem(QStringLiteral("列 %1").arg(column + 1)));
    for (int r = 0; r < grid->rowCount(); ++r)
      grid->setItem(r, column, new QTableWidgetItem);
    alignments << 0;
    originColumns << -1;
    populating = false;
    refreshPreview();
  });
  addButton(QStringLiteral("删除列"), [this] {
    int column = grid->currentColumn();
    if (column < 0)
      column = grid->columnCount() - 1;
    if (column < 0 || grid->columnCount() <= 1)
      return;
    populating = true;
    grid->removeColumn(column);
    if (column < alignments.size())
      alignments.removeAt(column);
    if (column < originColumns.size())
      originColumns.removeAt(column);
    populating = false;
    refreshPreview();
  });
  buttonsRow->addSpacing(12);
  buttonsRow->addWidget(new QLabel(QStringLiteral("当前列对齐"), this));
  alignment = new QComboBox(this);
  alignment->addItems({QStringLiteral("默认"), QStringLiteral("左对齐"),
                       QStringLiteral("居中"), QStringLiteral("右对齐")});
  buttonsRow->addWidget(alignment);
  buttonsRow->addStretch();
  layout->addLayout(buttonsRow);

  layout->addWidget(new QLabel(QStringLiteral("预览"), this));
  preview = new QTextBrowser(this);
  preview->setObjectName(QStringLiteral("tableEditorPreview"));
  preview->setMinimumHeight(140);
  preview->setOpenLinks(false);
  preview->viewport()->installEventFilter(this);
  preview->installEventFilter(this);
  layout->addWidget(preview, 1);

  auto *box =
      new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  layout->addWidget(box);
  connect(box, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);

  debounce = new QTimer(this);
  debounce->setSingleShot(true);
  debounce->setInterval(220);
  connect(debounce, &QTimer::timeout, this, [this] { refreshPreview(); });
  auto *delegate = new LiveCellDelegate(
      grid, [this](const QModelIndex &index, const QString &text) {
        if (!index.isValid() || populating)
          return;
        liveRow = index.row();
        liveColumn = index.column();
        liveText = text;
        if (debounce)
          debounce->start();
      });
  grid->setItemDelegate(delegate);
  connect(delegate, &QAbstractItemDelegate::closeEditor, this,
          [this](QWidget *, QAbstractItemDelegate::EndEditHint) {
            liveRow = liveColumn = -1;
            liveText.clear();
            if (debounce && !populating)
              debounce->start();
          });
  connect(grid, &QTableWidget::itemChanged, this,
          [this](QTableWidgetItem *) {
            if (!populating)
              debounce->start();
          });
  connect(grid, &QTableWidget::currentCellChanged, this,
          [this](int row, int column) {
            if (!populating)
              syncAlignmentFromCell(row, column);
          });
  connect(alignment, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (populating)
      return;
    const int column = grid->currentColumn();
    if (column < 0 || column >= alignments.size())
      return;
    alignments[column] = index;
    debounce->start();
  });

  const int rows = qMax(1, int(table.rows.size()));
  const int columns = qMax(1, int(table.rows.isEmpty()
                                      ? table.alignments.size()
                                      : table.rows.first().size()));
  populating = true;
  alignments = table.alignments;
  while (alignments.size() < columns)
    alignments << 0;
  while (alignments.size() > columns)
    alignments.removeLast();
  originColumns.clear();
  for (int c = 0; c < columns; ++c)
    originColumns << c;
  grid->setRowCount(rows);
  grid->setColumnCount(columns);
  for (int c = 0; c < columns; ++c)
    grid->setHorizontalHeaderItem(
        c, new QTableWidgetItem(QStringLiteral("列 %1").arg(c + 1)));
  for (int r = 0; r < rows; ++r) {
    const QStringList row = table.rows.value(r);
    for (int c = 0; c < columns; ++c)
      grid->setItem(r, c, new QTableWidgetItem(row.value(c)));
  }
  populating = false;
  // Start on the first body row when one exists so "delete row" does not
  // target the protected header row.
  grid->setCurrentCell(rows > 1 ? 1 : 0, 0);
  syncAlignmentFromCell(rows > 1 ? 1 : 0, 0);
  refreshPreview();
}

TableEditorDialog::~TableEditorDialog() {
  if (previewBatchId != 0) {
    FormulaRenderer::cancelBatch(previewBatchId);
    previewBatchId = 0;
  }
}

void TableEditorDialog::syncAlignmentFromCell(int, int column) {
  if (!alignment || column < 0 || column >= alignments.size())
    return;
  QSignalBlocker block(alignment);
  alignment->setCurrentIndex(qBound(0, alignments.at(column), 3));
}

MarkdownTable TableEditorDialog::currentTable() const {
  MarkdownTable table;
  table.rows.clear();
  const int rows = grid->rowCount();
  const int columns = grid->columnCount();
  for (int r = 0; r < rows; ++r) {
    QStringList row;
    for (int c = 0; c < columns; ++c) {
      const QTableWidgetItem *item = grid->item(r, c);
      QString text = item ? item->text() : QString();
      if (r == liveRow && c == liveColumn)
        text = liveText;
      row << text;
    }
    table.rows << row;
  }
  table.alignments = alignments;
  while (table.alignments.size() < columns)
    table.alignments << 0;
  while (table.alignments.size() > columns)
    table.alignments.removeLast();
  return table;
}

QString TableEditorDialog::markdownTable() const {
  return MarkdownTableEdit::writeTable(currentTable());
}

void TableEditorDialog::refreshPreview() {
  if (!preview)
    return;
  if (previewBatchId != 0) {
    FormulaRenderer::cancelBatch(previewBatchId);
    previewBatchId = 0;
  }
  const quint64 generation = ++previewGeneration;
  const MarkdownTable table = currentTable();
  const QString markdown = MarkdownTableEdit::writeTable(table);
  previewTable = table;
  previewMarkdown = markdown;
  previewCellRanges = MarkdownTableEdit::writeTableCellRanges(table);

  const int previousScroll =
      preview->verticalScrollBar() ? preview->verticalScrollBar()->value() : 0;
  auto *doc = new QTextDocument(this);
  doc->setDocumentMargin(8.0);
  doc->setDefaultFont(previewFont);
  const QColor textColor = palette().color(QPalette::Text);
  previewStats = ExternalPreviewStats{};
  pendingFormulaRequests.clear();
  formulaState = ExternalPreviewFormulaState{};
  buildExternalMarkdownPreviewDeferred(
      doc, markdown, imageRoot, previewFont, textColor, palette().mid(),
      &previewStats, &pendingFormulaRequests);
  QTextDocument *oldDocument = previewDocument;
  previewDocument = doc;
  preview->setDocument(doc);
  if (oldDocument)
    oldDocument->deleteLater();
  if (preview->verticalScrollBar())
    preview->verticalScrollBar()->setValue(previousScroll);
  if (pendingFormulaRequests.isEmpty())
    return;

  const QList<QPair<QString, bool>> requests = pendingFormulaRequests;
  previewBatchId = FormulaRenderer::renderBatchAsync(
      requests, this,
      [this, generation, requests, doc](const QVector<QString> &results) {
        if (generation != previewGeneration || doc != previewDocument)
          return;
        previewBatchId = 0;
        QHash<int, QString> rendered;
        for (int i = 0; i < results.size(); ++i)
          if (!results.at(i).isEmpty())
            rendered.insert(i, results.at(i));
        if (rendered.isEmpty())
          return;
        bool touchedTable = false;
        applyExternalPreviewFormulaResults(
            doc, previewFont, palette().color(QPalette::Text), 1.0,
            preview ? preview->devicePixelRatioF() : 1.0, requests, rendered,
            &formulaState, &previewStats, &touchedTable);
        if (preview && preview->viewport())
          preview->viewport()->update();
      });
}

bool TableEditorDialog::eventFilter(QObject *watched, QEvent *event) {
  if ((watched == preview || watched == preview->viewport()) &&
      event->type() == QEvent::DevicePixelRatioChange) {
    QTimer::singleShot(0, this, [this] {
      if (!preview || !previewDocument)
        return;
      refreshExternalPreviewFormulaImages(
          previewDocument, palette().color(QPalette::Text),
          preview ? preview->devicePixelRatioF() : 1.0, &formulaState,
          &previewStats);
      if (preview && preview->viewport())
        preview->viewport()->update();
    });
  }
  if (watched == preview->viewport() &&
      event->type() == QEvent::MouseButtonDblClick) {
    auto *mouse = static_cast<QMouseEvent *>(event);
    if (mouse->button() == Qt::LeftButton &&
        openFormulaAtPreviewPosition(mouse->position().toPoint())) {
      event->accept();
      return true;
    }
  }
  return QDialog::eventFilter(watched, event);
}

bool TableEditorDialog::openFormulaAtPreviewPosition(const QPoint &position) {
  if (!preview || !previewDocument || previewMarkdown.isEmpty())
    return false;
  const QTextCursor hit = preview->cursorForPosition(position);
  int sourceStart = -1;
  int sourceEnd = -1;
  if (!previewFormulaRangeAt(previewDocument, hit.position(), &sourceStart,
                             &sourceEnd))
    return false;
  if (sourceStart < 0 || sourceEnd > previewMarkdown.size() ||
      sourceStart >= sourceEnd)
    return false;

  int row = -1;
  int column = -1;
  MarkdownTableEdit::TableCellRange matched;
  for (int r = 0; r < previewCellRanges.size() && row < 0; ++r) {
    const auto &cellRanges = previewCellRanges.at(r);
    for (int c = 0; c < cellRanges.size(); ++c) {
      const auto range = cellRanges.at(c);
      if (sourceStart >= range.start && sourceEnd <= range.end) {
        row = r;
        column = c;
        matched = range;
        break;
      }
    }
  }
  if (row < 0 || column < 0)
    return false;
  if (QTextTable *table = hit.currentTable()) {
    const QTextTableCell cell = table->cellAt(hit);
    if (cell.isValid() &&
        (cell.row() != row || cell.column() != column))
      return false;
  }
  if (row >= grid->rowCount() || column >= grid->columnCount())
    return false;

  const QString cellText = previewTable.rows.value(row).value(column);
  const int writtenStart = sourceStart - matched.start;
  const int writtenEnd = sourceEnd - matched.start;
  const int localStart =
      MarkdownTableEdit::writtenCellOffsetToOriginal(cellText, writtenStart);
  const int localEnd =
      MarkdownTableEdit::writtenCellOffsetToOriginal(cellText, writtenEnd);
  if (localStart < 0 || localEnd < localStart || localEnd > cellText.size())
    return false;
  MathSpan span;
  if (!MarkdownMath::spanAt(cellText, localStart, localStart, &span) ||
      span.start != localStart || span.end != localEnd)
    return false;

  FormulaEditorDialog dialog(this, span.source, span.display, previewFont);
  if (dialog.exec() != QDialog::Accepted)
    return true;
  const QString body = dialog.formulaSource();
  if (body == span.source)
    return true;
  if (body.contains(QLatin1Char('\n')) || body.contains(QLatin1Char('\r'))) {
    QMessageBox::warning(
        this, QStringLiteral("编辑公式"),
        QStringLiteral("表格单元格中的公式不能包含换行。"));
    return true;
  }
  // The preview can be newer than the snapshot used to open the formula
  // dialog when a pending cell edit refreshes it inside the modal event loop.
  // Re-read the live grid cell and only replace the formula that is still
  // present there so concurrent edits are never overwritten.
  QTableWidgetItem *item = grid->item(row, column);
  const QString currentText = item ? item->text() : cellText;
  int replaceStart = span.sourceStart;
  int replaceEnd = span.sourceEnd;
  const QString originalDelimiters = cellText.mid(span.start, span.end - span.start);
  if (currentText.mid(span.start, span.end - span.start) !=
      originalDelimiters) {
    QString ignored;
    QList<MathSpan> candidates;
    bool limited = false;
    MarkdownMath::extractMathSpans(currentText, &ignored, &candidates,
                                   &limited);
    int matches = 0;
    MathSpan replacement;
    for (const MathSpan &candidate : candidates) {
      if (candidate.source == span.source && candidate.display == span.display &&
          currentText.mid(candidate.start, candidate.end - candidate.start) ==
              originalDelimiters) {
        replacement = candidate;
        ++matches;
      }
    }
    if (matches != 1) {
      if (debounce)
        debounce->stop();
      refreshPreview();
      return true;
    }
    replaceStart = replacement.sourceStart;
    replaceEnd = replacement.sourceEnd;
  }
  const QString updated =
      currentText.left(replaceStart) + body + currentText.mid(replaceEnd);
  if (liveRow == row && liveColumn == column) {
    liveRow = liveColumn = -1;
    liveText.clear();
  }
  if (item) {
    QSignalBlocker block(grid);
    item->setText(updated);
  }
  grid->setCurrentCell(row, column);
  if (debounce)
    debounce->stop();
  refreshPreview();
  return true;
}
