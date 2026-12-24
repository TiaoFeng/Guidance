#include "editor.h"
#include "document.h"
#include "entry_files.h"
#include "external_preview.h"
#include "formula_editor_dialog.h"
#include "formula_progress_overlay.h"
#include "formula_renderer.h"
#include "image_utils.h"
#include "markdown.h"
#include "markdown_edit.h"
#include "markdown_math.h"
#include "markdown_table.h"
#include "monometrics.h"
#include "office.h"
#include "path_utils.h"
#include "preferences.h"
#include "table_editor_dialog.h"
#include "undohistory.h"
#include "writing_page.h"
#include <QSvgRenderer>
#include <QShortcut>
#include <QtWidgets>
#include <qmarkdowntextedit.h>
#include <algorithm>
#include <climits>
#include <cmath>

namespace {
void replaceSourceText(QPlainTextEdit *editor, const QString &oldText,
                       const QString &newText, int selectionStart,
                       int selectionEnd) {
  if (!editor || oldText == newText)
    return;
  int prefix = 0;
  const int common = qMin(int(oldText.size()), int(newText.size()));
  while (prefix < common && oldText.at(prefix) == newText.at(prefix))
    ++prefix;
  int suffix = 0;
  while (suffix < common - prefix &&
         oldText.at(int(oldText.size()) - 1 - suffix) ==
             newText.at(int(newText.size()) - 1 - suffix))
    ++suffix;
  QTextCursor edit(editor->document());
  edit.beginEditBlock();
  edit.setPosition(prefix);
  edit.setPosition(int(oldText.size()) - suffix, QTextCursor::KeepAnchor);
  edit.insertText(newText.mid(prefix, int(newText.size()) - prefix - suffix));
  edit.endEditBlock();
  QTextCursor result(editor->document());
  result.setPosition(qBound(0, selectionStart, int(newText.size())));
  result.setPosition(qBound(0, selectionEnd, int(newText.size())),
                     QTextCursor::KeepAnchor);
  editor->setTextCursor(result);
  editor->ensureCursorVisible();
  editor->setFocus();
}

QColor screenCodeBackground(const QPalette &palette) {
  return palette.base().color().lightness() > 128 ? QColor("#edf1f6")
                                                  : QColor("#353943");
}

// Suspend document layout while derived block/fragment passes run. The caller
// re-enables it before operations that need measured document geometry.
struct LayoutSuspension {
  QTextDocument *doc = nullptr;
  bool previous = true;
  explicit LayoutSuspension(QTextDocument *document)
      : doc(document), previous(document && document->isLayoutEnabled()) {
    if (doc)
      doc->setLayoutEnabled(false);
  }
  ~LayoutSuspension() {
    if (doc)
      doc->setLayoutEnabled(previous);
  }
  LayoutSuspension(const LayoutSuspension &) = delete;
  LayoutSuspension &operator=(const LayoutSuspension &) = delete;
};

struct ViewAnchor {
  bool valid = false;
  int position = 0;
  int top = 0;
};

template <typename View>
ViewAnchor captureViewAnchor(View *view) {
  ViewAnchor anchor;
  if (!view || !view->viewport() || !view->viewport()->isVisible())
    return anchor;
  const QTextCursor cursor = view->cursorForPosition(QPoint(2, 2));
  anchor.valid = true;
  anchor.position = cursor.position();
  anchor.top = view->cursorRect(cursor).top();
  return anchor;
}

template <typename View>
void restoreViewAnchor(View *view, const ViewAnchor &anchor) {
  if (!anchor.valid || !view || !view->document())
    return;
  auto *bar = view->verticalScrollBar();
  if (!bar)
    return;
  const int maxPosition = qMax(0, view->document()->characterCount() - 1);
  QTextCursor cursor(view->document());
  cursor.setPosition(qBound(0, anchor.position, maxPosition));
  const int top = view->cursorRect(cursor).top();
  if (top != anchor.top)
    bar->setValue(bar->value() + (top - anchor.top));
}

// Viewport anchor for preview formula patches. The cursor tracks its
// position through the edits, so height changes inside the top visible
// paragraph are compensated as well as changes in earlier blocks.
struct PreviewViewAnchor {
  bool valid = false;
  QTextCursor cursor;
  int blockNumber = -1;
  double blockTop = 0;
  int viewportTop = 0;
  int vertical = 0;
  int horizontal = 0;
};

PreviewViewAnchor capturePreviewViewAnchor(WritingPage *page) {
  PreviewViewAnchor anchor;
  if (!page || !page->document() || !page->verticalScrollBar())
    return anchor;
  QTextDocument *doc = page->document();
  anchor.vertical = page->verticalScrollBar()->value();
  anchor.horizontal = page->horizontalScrollBar()
                          ? page->horizontalScrollBar()->value()
                          : 0;
  const QTextCursor top = page->cursorForPosition(QPoint(0, 0));
  if (!top.block().isValid())
    return anchor;
  anchor.blockNumber = top.block().blockNumber();
  const QTextBlock block = doc->findBlockByNumber(anchor.blockNumber);
  if (block.isValid())
    anchor.blockTop = doc->documentLayout()->blockBoundingRect(block).top();
  anchor.cursor = QTextCursor(doc);
  anchor.cursor.setPosition(top.position());
  anchor.viewportTop = page->cursorRect(anchor.cursor).top();
  anchor.valid = true;
  return anchor;
}

void restorePreviewViewAnchor(WritingPage *page,
                              const PreviewViewAnchor &anchor) {
  if (!page || !page->verticalScrollBar())
    return;
  auto *bar = page->verticalScrollBar();
  auto *horizontal = page->horizontalScrollBar();
  if (anchor.valid && anchor.cursor.document() == page->document()) {
    const QRect rect = page->cursorRect(anchor.cursor);
    if (rect.isValid()) {
      // Recompute from the anchor's document position instead of trusting an
      // earlier scrollbar value: Qt may have clamped it while the document
      // height/range was changing.
      const int documentTop = bar->value() + rect.top();
      const int target = documentTop - anchor.viewportTop;
      bar->setValue(qBound(bar->minimum(), target, bar->maximum()));
      if (horizontal)
        horizontal->setValue(anchor.horizontal);
      return;
    }
  }
  if (anchor.blockNumber >= 0 && page->document()) {
    const QTextBlock block =
        page->document()->findBlockByNumber(anchor.blockNumber);
    if (block.isValid()) {
      const double after =
          page->document()->documentLayout()->blockBoundingRect(block).top();
      bar->setValue(anchor.vertical + qRound(after - anchor.blockTop));
      if (horizontal)
        horizontal->setValue(anchor.horizontal);
      return;
    }
  }
  bar->setValue(anchor.vertical);
  if (horizontal)
    horizontal->setValue(anchor.horizontal);
}

bool resolveNaturalImageSize(const QTextImageFormat &img, double &width,
                             double &height) {
  const QString file = resolveAssetFile(img.name());
  if (file.isEmpty())
    return false;
  const QSize size = QImageReader(file).size();
  if (!size.isValid() ||
      !Markdown::storedImageSizeWithinBounds(size.width(), size.height()))
    return false;
  width = size.width();
  height = size.height();
  return true;
}

bool validZoomDim(double value) {
  return std::isfinite(value) && value > 0 &&
         value <= Markdown::kMaxStoredImageDimension;
}

void setBoldStyle(QTextCharFormat &f, bool on) {
  f.setFontWeight(on ? QFont::Bold : QFont::Normal);
}
bool isBoldStyle(const QTextCharFormat &f) {
  return f.fontWeight() >= QFont::Bold;
}
void setItalicStyle(QTextCharFormat &f, bool on) { f.setFontItalic(on); }
bool isItalicStyle(const QTextCharFormat &f) { return f.fontItalic(); }
void setUnderlineStyle(QTextCharFormat &f, bool on) { f.setFontUnderline(on); }
bool isUnderlineStyle(const QTextCharFormat &f) { return f.fontUnderline(); }
void setStrikeStyle(QTextCharFormat &f, bool on) { f.setFontStrikeOut(on); }
bool isStrikeStyle(const QTextCharFormat &f) { return f.fontStrikeOut(); }
} // namespace

int &Editor::cursorFlashDefault() {
    static int value = [] {
      const int current = QApplication::cursorFlashTime();
      return current > 0 ? current : 1000;
    }();
    return value;
  }

void Editor::refreshSourceHighlightFormats() {
    if (!source || !source->highlighter())
      return;
    // Source view uses the configured standard font for all Markdown text
    // and the configured monospace queue for code ranges. Both share the
    // synced display size (zoom lives in the base size + zoom step).
    double size = baseSize > 0.1 ? baseSize + zoomSteps : 0.0;
    if (size <= 0)
      size = page->document()->defaultFont().pointSizeF();
    if (size <= 0)
      size = baseSize;
    if (size <= 0)
      size = source->font().pointSizeF();
    if (size <= 0)
      size = source->document()->defaultFont().pointSizeF();
    if (size <= 0)
      return;
    const QFont bodyFont = sourceStandardFont(size);
    const QFont codeFont = sourceCodeFont(size);
    source->setFont(bodyFont);
    source->document()->setDefaultFont(bodyFont);
    const qreal codeSpace =
        QFontMetricsF(codeFont).horizontalAdvance(QLatin1Char(' '));
    if (codeSpace > 0)
      source->setTabStopDistance(4.0 * codeSpace);
    GuidanceMarkdownHighlighter::refreshTextFormats(
        size, sourceCodeFontFamilies());
    source->highlighter()->rehighlight();
    auto *guidanceSource = static_cast<GuidanceSourceEdit *>(source);
    if (guidanceSource)
      guidanceSource->refreshLineNumberArea();
    applyCursorOptions();
  }

void Editor::applyCursorOptions() {
    const bool block = preferences().value(PreferenceKey::kBlockCursor, PreferenceDefault::kBlockCursor).toBool();
    int pageWidth = 1, sourceWidth = 1;
    if (block) {
      pageWidth = qMax(
          2, QFontMetrics(page->document()->defaultFont()).horizontalAdvance('M'));
      const QFont sourceBodyFont = source->document()->defaultFont();
      const QFont sourceCode = sourceCodeFont(sourceBodyFont.pointSizeF());
      sourceWidth = qMax(
          2, qMax(QFontMetrics(sourceBodyFont).horizontalAdvance('M'),
                  QFontMetrics(sourceCode).horizontalAdvance('M')));
    }
    page->setCursorWidth(pageWidth);
    source->setCursorWidth(sourceWidth);
  }

void Editor::applyCursorBlink(bool on) {
    const int normal = cursorFlashDefault();
    const int interval = on ? normal : 0;
    if (QApplication::cursorFlashTime() != interval)
      QApplication::setCursorFlashTime(interval);
  }

void Editor::setCursorBlink(bool on) {
    preferences().setValue(PreferenceKey::kCursorBlink, on);
    applyCursorBlink(on);
  }

void Editor::trimUndoStacks() {
    // Derived edits run with undo recording off, so they should
    // never reach here; guard anyway -- trimming the live stack
    // mid-apply would shift it under applyWithoutUndo's saved
    // state and corrupt the history.
    if (page->isApplyingDerivedState())
      return;
    const int limit =
        qBound(1, preferences().value(PreferenceKey::kUndoLimit, PreferenceDefault::kUndoLimit).toInt(), 2000);
    trimUndoHistory(page->document(), limit);
    trimUndoHistory(source->document(), limit);
  }

void Editor::configureUndoLimit() {
    bool ok = false;
    const int current =
        qBound(1, preferences().value(PreferenceKey::kUndoLimit, PreferenceDefault::kUndoLimit).toInt(), 2000);
    const int value = QInputDialog::getInt(this, "撤销历史次数", "保留的撤销步数：",
                                           current, 1, 2000, 1, &ok);
    if (!ok)
      return;
    preferences().setValue(PreferenceKey::kUndoLimit, value);
    preferences().sync();
    trimUndoStacks();
  }

void Editor::applyMarginPreset() {
    const int index =
        qBound(0, preferences().value(PreferenceKey::kEditorMarginPreset, PreferenceDefault::kEditorMarginPreset).toInt(), 2);
    static const int defaultWidths[3] = {0, 860, 680};
    static const int defaultMargins[3] = {16, 30, 40};
    const int width =
        qBound(0, preferences()
                      .value(QString("marginPreset%1Width").arg(index),
                             defaultWidths[index])
                      .toInt(),
               4000);
    const int margin =
        qBound(0, preferences()
                      .value(QString("marginPreset%1Margin").arg(index),
                             defaultMargins[index])
                      .toInt(),
               400);
    page->setSideLayout(width, margin);
  }

void Editor::customizeMarginPresets() {
    QDialog dialog(this);
    dialog.setWindowTitle("左右留白档位");
    auto *grid = new QGridLayout(&dialog);
    grid->addWidget(new QLabel("档位"), 0, 0);
    grid->addWidget(new QLabel("最大内容宽度"), 0, 1);
    grid->addWidget(new QLabel("最小左右边距"), 0, 2);
    const QStringList labels = {"紧凑（铺满）", "适中", "宽松"};
    static const int defaultWidths[3] = {0, 860, 680};
    static const int defaultMargins[3] = {16, 30, 40};
    QList<QSpinBox *> widths, margins;
    for (int i = 0; i < 3; ++i) {
      grid->addWidget(new QLabel(labels[i]), i + 1, 0);
      auto *width = new QSpinBox;
      width->setRange(0, 4000);
      width->setSpecialValueText("铺满");
      width->setSuffix(" px");
      width->setValue(preferences()
                          .value(QString("marginPreset%1Width").arg(i),
                                 defaultWidths[i])
                          .toInt());
      widths << width;
      grid->addWidget(width, i + 1, 1);
      auto *margin = new QSpinBox;
      margin->setRange(0, 400);
      margin->setSuffix(" px");
      margin->setValue(preferences()
                           .value(QString("marginPreset%1Margin").arg(i),
                                  defaultMargins[i])
                           .toInt());
      margins << margin;
      grid->addWidget(margin, i + 1, 2);
    }
    auto *buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel |
        QDialogButtonBox::RestoreDefaults);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::clicked, &dialog,
            [&](QAbstractButton *button) {
              if (buttons->buttonRole(button) != QDialogButtonBox::ResetRole)
                return;
              for (int i = 0; i < 3; ++i) {
                widths[i]->setValue(defaultWidths[i]);
                margins[i]->setValue(defaultMargins[i]);
              }
            });
    grid->addWidget(buttons, 4, 0, 1, 3);
    if (dialog.exec() != QDialog::Accepted)
      return;
    for (int i = 0; i < 3; ++i) {
      preferences().setValue(QString("marginPreset%1Width").arg(i),
                             widths[i]->value());
      preferences().setValue(QString("marginPreset%1Margin").arg(i),
                             margins[i]->value());
    }
    preferences().sync();
    applyMarginPreset();
  }

void Editor::applyDocumentZoom(double factor) {
    auto *doc = page->document();
    if (!doc)
      return;
    if (!std::isfinite(factor) || factor <= 0.01)
      factor = 1.0;
    const double oldFactor = ZoomMeta::factor(doc);
    const bool targetUnzoomed = qAbs(factor - 1.0) <= 1e-6;
    const bool sourceUnzoomed = qAbs(oldFactor - 1.0) <= 1e-6;
    if (targetUnzoomed && sourceUnzoomed && !ZoomMeta::hasZoomState(doc))
      return;
    QScopedValueRollback<bool> loadingGuard(loading, true);
    applyWithoutUndo(doc, [&] {
      QFont font = doc->defaultFont();
      const double displaySize = font.pointSizeF();
      const double logicalBase =
          displaySize > 0 ? displaySize / oldFactor : baseSize;
      if (logicalBase > 0)
        font.setPointSizeF(logicalBase * factor);
      doc->setDefaultFont(font);
      ZoomMeta::setDocumentZoomFactor(doc, factor);

      struct FragmentChange {
        int from, to;
        QTextCharFormat format;
      };
      struct BlockChange {
        int position;
        QTextCharFormat format;
      };
      QList<FragmentChange> fragments;
      QList<BlockChange> blocks;
      const auto scaleTextFormat = [&](QTextCharFormat &f) {
        if (f.fontPointSize() <= 0 && !f.hasProperty(ZoomMeta::PointSize))
          return;
        const double logical = ZoomMeta::basePointSize(f);
        if (logical > 0)
          ZoomMeta::setDisplayPointSize(f, logical, factor);
        else {
          f.clearProperty(QTextFormat::FontPointSize);
          f.clearProperty(ZoomMeta::PointSize);
        }
      };
      const auto scaleImageFormat = [&](QTextCharFormat &nf) {
        auto img = nf.toImageFormat();
        if (PreviewMeta::hasFormulaBase(img)) {
          const double baseW =
              img.property(PreviewMeta::FormulaBaseWidth).toDouble();
          const double baseH =
              img.property(PreviewMeta::FormulaBaseHeight).toDouble();
          if (std::isfinite(baseW) && baseW > 0 && std::isfinite(baseH) &&
              baseH > 0) {
            img.setWidth(baseW * factor);
            img.setHeight(baseH * factor);
            img.clearProperty(ImageMeta::WantedWidth);
            img.clearProperty(ImageMeta::WantedHeight);
            img.clearProperty(ZoomMeta::ImageWidth);
            img.clearProperty(ZoomMeta::ImageHeight);
            img.clearProperty(ZoomMeta::NaturalImage);
            nf = img;
            return;
          }
        }
        const bool hasZoomMeta =
            img.hasProperty(ZoomMeta::ImageWidth) ||
            img.hasProperty(ZoomMeta::ImageHeight) ||
            img.property(ZoomMeta::NaturalImage).toBool();
        const bool natural = img.property(ZoomMeta::NaturalImage).toBool();
        double wantedW = 0, wantedH = 0;
        const bool hasWanted =
            ZoomMeta::validWantedSize(img, wantedW, wantedH);
        if (targetUnzoomed) {
          if (!hasZoomMeta && sourceUnzoomed)
            return;
          double logicalW = 0, logicalH = 0;
          bool restore = false;
          if (hasWanted) {
            logicalW = wantedW;
            logicalH = wantedH;
            restore = true;
          } else if (natural) {
            logicalW = 0;
            logicalH = 0;
            restore = true;
          } else if (img.hasProperty(ZoomMeta::ImageWidth) ||
                     img.hasProperty(ZoomMeta::ImageHeight)) {
            logicalW = img.property(ZoomMeta::ImageWidth).toDouble();
            logicalH = img.property(ZoomMeta::ImageHeight).toDouble();
            if (!validZoomDim(logicalW))
              logicalW = 0;
            if (!validZoomDim(logicalH))
              logicalH = 0;
            if (logicalW > 0 && logicalH > 0 &&
                !Markdown::storedImageSizeWithinBounds(logicalW, logicalH)) {
              logicalW = 0;
              logicalH = 0;
            }
            restore = logicalW > 0 || logicalH > 0;
          } else if (!sourceUnzoomed) {
            // Unmarked display dimensions from before the zoom
            // metadata existed: divide the old factor back out.
            const double dw = img.width(), dh = img.height();
            logicalW = validZoomDim(dw) ? dw / oldFactor : 0;
            logicalH = validZoomDim(dh) ? dh / oldFactor : 0;
            restore = logicalW > 0 || logicalH > 0;
          }
          if (restore) {
            if (logicalW > 0)
              img.setWidth(logicalW);
            else
              img.clearProperty(QTextFormat::ImageWidth);
            if (logicalH > 0)
              img.setHeight(logicalH);
            else
              img.clearProperty(QTextFormat::ImageHeight);
          }
          img.clearProperty(ImageMeta::WantedWidth);
          img.clearProperty(ImageMeta::WantedHeight);
          img.clearProperty(ZoomMeta::ImageWidth);
          img.clearProperty(ZoomMeta::ImageHeight);
          img.clearProperty(ZoomMeta::NaturalImage);
          nf = img;
          return;
        }

        double logicalW = 0, logicalH = 0;
        if (hasWanted) {
          logicalW = wantedW;
          logicalH = wantedH;
        } else if (img.hasProperty(ZoomMeta::ImageWidth) ||
                   img.hasProperty(ZoomMeta::ImageHeight)) {
          logicalW = img.property(ZoomMeta::ImageWidth).toDouble();
          logicalH = img.property(ZoomMeta::ImageHeight).toDouble();
        } else {
          logicalW = img.width();
          logicalH = img.height();
        }
        if (!validZoomDim(logicalW))
          logicalW = 0;
        if (!validZoomDim(logicalH))
          logicalH = 0;
        if (logicalW > 0 && logicalH > 0 &&
            !Markdown::storedImageSizeWithinBounds(logicalW, logicalH)) {
          logicalW = 0;
          logicalH = 0;
        }
        bool makeNatural = natural;
        if (logicalW <= 0 && logicalH <= 0 && !makeNatural) {
          double intrinsicW = 0, intrinsicH = 0;
          if (resolveNaturalImageSize(img, intrinsicW, intrinsicH)) {
            logicalW = intrinsicW;
            logicalH = intrinsicH;
            makeNatural = true;
          }
        }
        if (logicalW <= 0 && logicalH <= 0) {
          // Cannot derive an intrinsic size (missing file): leave
          // the format untouched but drop stale derived markers.
          if (hasZoomMeta) {
            img.clearProperty(ZoomMeta::ImageWidth);
            img.clearProperty(ZoomMeta::ImageHeight);
            img.clearProperty(ZoomMeta::NaturalImage);
            nf = img;
          }
          return;
        }
        if (makeNatural) {
          img.setWidth(logicalW * factor);
          img.setHeight(logicalH * factor);
          img.setProperty(ZoomMeta::ImageWidth, logicalW);
          img.setProperty(ZoomMeta::ImageHeight, logicalH);
          img.setProperty(ZoomMeta::NaturalImage, true);
        } else {
          ZoomMeta::setDisplayImageSize(img, logicalW, logicalH, factor);
          img.clearProperty(ZoomMeta::NaturalImage);
        }
        nf = img;
      };

      for (auto b = doc->begin(); b.isValid(); b = b.next()) {
        auto bcf = b.charFormat();
        if (!bcf.isImageFormat()) {
          auto nf = bcf;
          scaleTextFormat(nf);
          if (nf != bcf)
            blocks.append({b.position(), nf});
        }
        for (auto it = b.begin(); !it.atEnd(); ++it) {
          const auto frag = it.fragment();
          auto cf = frag.charFormat();
          auto nf = cf;
          if (cf.isImageFormat())
            scaleImageFormat(nf);
          else
            scaleTextFormat(nf);
          if (nf != cf)
            fragments.append({frag.position(), frag.position() + frag.length(),
                              nf});
        }
      }
      if (!fragments.isEmpty() || !blocks.isEmpty()) {
        QTextCursor edit(doc);
        edit.beginEditBlock();
        for (const auto &change : fragments) {
          edit.setPosition(change.from);
          edit.setPosition(change.to, QTextCursor::KeepAnchor);
          edit.setCharFormat(change.format);
        }
        for (const auto &change : blocks) {
          edit.setPosition(change.position);
          edit.setBlockCharFormat(change.format);
        }
        edit.endEditBlock();
      }
    });
  }

void Editor::zoom(int steps) {
    int next = qBound(qMin(0, 6 - qRound(baseSize)), steps, 32);
    const quint64 revision = ++zoomRevision;
    const bool richVisible = pages->currentWidget() == page;
    const bool sourceVisible = pages->currentWidget() == source;
    const ViewAnchor richAnchor =
        richVisible ? captureViewAnchor(page) : ViewAnchor{};
    const ViewAnchor sourceAnchor =
        sourceVisible ? captureViewAnchor(source) : ViewAnchor{};
    QScopedValueRollback<bool> guard(loading, true);
    const double base = qMax(0.1, baseSize);
    const double factor = (base + next) / base;
    applyDocumentZoom(factor);
    zoomSteps = next;
    preferences().setValue(PreferenceKey::kZoom, next);
    refreshSourceHighlightFormats();
    applyCursorOptions();
    page->fitLargeImages();
    // Preview formula tables depend on the zoom factor as well as the page
    // width; their layout is idempotent for ordinary editable tables.
    page->fitTablesToWidth();
    page->applyMonoSpacing();
    // Recompute the derived list gutter for the new default font size too;
    // applyMonoSpacing already includes it, this is the explicit hook for
    // zoom implementations that replace that pass.
    page->applyListLayout();
    refreshPreviewFormulaRasters();
    if (externalMode && !isSourceMode() && formulaRenderPending &&
        pages->currentWidget() == page)
      formulaViewportTimer.start(kFormulaViewportDebounceMs);
    scale->setText(QString::number(qRound(100 * (baseSize + next) / baseSize)) +
                   "%");
    restoreViewAnchor(page, richAnchor);
    restoreViewAnchor(source, sourceAnchor);
    QTimer::singleShot(0, this, [this, revision, richVisible, sourceVisible,
                                 richAnchor, sourceAnchor] {
      if (revision != zoomRevision)
        return;
      if (richVisible && pages->currentWidget() == page)
        restoreViewAnchor(page, richAnchor);
      if (sourceVisible && pages->currentWidget() == source)
        restoreViewAnchor(source, sourceAnchor);
    });
  }

bool Editor::hasMarkdownPreviewFontOverride() const {
  if (!preferences()
           .value(PreferenceKey::kMarkdownPreviewFontOverride, false)
           .toBool())
    return false;
  const QStringList primary =
      preferences()
          .value(PreferenceKey::kMarkdownPreviewFontQueue)
          .toStringList();
  const QString english =
      preferences()
          .value(PreferenceKey::kMarkdownPreviewEnglishFontOverride)
          .toString();
  return !primary.isEmpty() || !english.isEmpty();
}

std::pair<QStringList, QString> Editor::defaultScriptFonts(
    bool preview) const {
  if (preview && hasMarkdownPreviewFontOverride()) {
    return {preferences()
                .value(PreferenceKey::kMarkdownPreviewFontQueue)
                .toStringList(),
            preferences()
                .value(PreferenceKey::kMarkdownPreviewEnglishFontOverride)
                .toString()};
  }
  QStringList primary = preferences().value(PreferenceKey::kFontQueue).toStringList();
  if (primary.isEmpty() && preferences().contains(PreferenceKey::kFont))
    primary << preferences().value(PreferenceKey::kFont).toString();
  if (primary.isEmpty()) {
    auto *doc = page->document();
    if (doc)
      primary = doc->defaultFont().families();
  }
  const QString english =
      preferences().value(PreferenceKey::kEnglishFontOverride).toString();
  return {primary, english};
}

QFont Editor::mainDefaultFont(double pointSize) const {
  QFont font = QApplication::font();
  QStringList queue =
      preferences().value(PreferenceKey::kFontQueue).toStringList();
  if (queue.isEmpty() && preferences().contains(PreferenceKey::kFont))
    queue << preferences().value(PreferenceKey::kFont).toString();
  if (!queue.isEmpty())
    font.setFamilies(queue);
  if (pointSize > 0)
    font.setPointSizeF(pointSize);
  return font;
}

QStringList Editor::sourceCodeFontFamilies() const {
  if (preferences()
          .value(PreferenceKey::kSourceCodeFontOverride, false)
          .toBool()) {
    QStringList families =
        preferences().value(PreferenceKey::kSourceCodeFontQueue).toStringList();
    families.removeAll(QString());
    if (!families.isEmpty())
      return families;
  }
  const QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
  QStringList families = fixed.families();
  if (families.isEmpty() && !fixed.family().isEmpty())
    families << fixed.family();
  return families;
}

QFont Editor::sourceStandardFont(double pointSize) const {
  QFont font = mainDefaultFont(pointSize);
  if (preferences().value(PreferenceKey::kSourceFontOverride, false).toBool()) {
    QStringList families =
        preferences().value(PreferenceKey::kSourceFontQueue).toStringList();
    families.removeAll(QString());
    if (!families.isEmpty()) {
      font = QApplication::font();
      font.setFamilies(families);
      if (pointSize > 0)
        font.setPointSizeF(pointSize);
    }
  }
  return font;
}

QFont Editor::sourceCodeFont(double pointSize) const {
  QFont font;
  if (preferences()
          .value(PreferenceKey::kSourceCodeFontOverride, false)
          .toBool()) {
    QStringList families =
        preferences().value(PreferenceKey::kSourceCodeFontQueue).toStringList();
    families.removeAll(QString());
    if (!families.isEmpty()) {
      font = QApplication::font();
      font.setFamilies(families);
    }
  }
  if (font.families().isEmpty())
    font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
  font.setFixedPitch(true);
  font.setStyleHint(QFont::Monospace);
  if (pointSize > 0)
    font.setPointSizeF(pointSize);
  return font;
}

void Editor::sourceFontChanged() {
  if (!source)
    return;
  const ViewAnchor anchor = captureViewAnchor(source);
  const int vertical = source->verticalScrollBar()->value();
  const int horizontal = source->horizontalScrollBar()->value();
  refreshSourceHighlightFormats();
  source->verticalScrollBar()->setValue(vertical);
  source->horizontalScrollBar()->setValue(horizontal);
  if (pages->currentWidget() == source) {
    restoreViewAnchor(source, anchor);
    source->viewport()->update();
  }
  if (externalMode) {
    if (pages->currentWidget() == page) {
      // The configured code font is shared by the source editor and the
      // read-only Markdown preview, so refresh the preview's code blocks too.
      const int previewVertical = page->verticalScrollBar()->value();
      const int previewHorizontal = page->horizontalScrollBar()->value();
      applyExternalPreviewCodeFont(page->document(), sourceCodeFontFamilies());
      layoutExternalPreview(baseSize > 0.1 ? baseSize : 11.0);
      page->verticalScrollBar()->setValue(previewVertical);
      page->horizontalScrollBar()->setValue(previewHorizontal);
      page->viewport()->update();
    } else {
      // The hidden preview still carries the previous code font; force a
      // rebuild from source the next time the preview is shown.
      richReady = false;
    }
  }
}

QFont Editor::externalPreviewBaseFont(double logicalBase,
                                      bool *applied) const {
  // Always start from the normal document font so removing the Markdown-only
  // override (or following the normal font) cannot retain a stale preview
  // family from the previous render. This helper has no side effects: callers
  // decide whether the returned font was applied to the live preview.
  QFont baseFont = mainDefaultFont(logicalBase);
  bool overrideApplied = false;
  if (hasMarkdownPreviewFontOverride()) {
    const auto [primary, english] = defaultScriptFonts(true);
    const QStringList families =
        !primary.isEmpty() ? primary : QStringList{english};
    if (!families.isEmpty()) {
      baseFont.setFamilies(families);
      overrideApplied = true;
    }
  }
  if (applied)
    *applied = overrideApplied;
  return baseFont;
}

void Editor::resetAppliedScriptFontState() {
  appliedDefaultQueue.clear();
  appliedEnglishOverride.clear();
}

void Editor::applyListMarkerFonts(const QTextBlock &onlyBlock, bool preview) {
    auto *doc = page->document();
    if (!doc)
      return;
    const auto [globalPrimary, globalEnglish] = defaultScriptFonts(preview);
    if (globalPrimary.isEmpty() && globalEnglish.isEmpty())
      return;
    const auto changes = Markdown::listMarkerFontChanges(
        doc, globalPrimary, globalEnglish, onlyBlock);
    if (!changes.isEmpty())
      page->applyDerivedBlockCharFormats(changes);
    page->applyListLayout();
  }

void Editor::applyDefaultScriptFonts(bool preview) {
    if (applyingScriptFonts)
      return;
    auto *doc = page->document();
    const auto [primary, english] = defaultScriptFonts(preview);
    if (primary.isEmpty() && english.isEmpty())
      return;
    auto matchesAuto = [&](const QTextCharFormat &f) {
      if (Markdown::special(f))
        return false;
      if (f.hasProperty(FontMeta::Queue) || f.hasProperty(FontMeta::English))
        return false;
      if (!f.hasProperty(QTextFormat::FontFamilies) ||
          f.property(FontMeta::AutoFamily).toBool())
        return true;
      const QStringList families = f.fontFamilies().toStringList();
      if (!primary.isEmpty() && families == primary)
        return true;
      if (!english.isEmpty() && families == QStringList{english})
        return true;
      if (!appliedDefaultQueue.isEmpty() && families == appliedDefaultQueue)
        return true;
      if (!appliedEnglishOverride.isEmpty() &&
          families == QStringList{appliedEnglishOverride})
        return true;
      return false;
    };
    struct Change {
      int from, to;
      QTextCharFormat format;
    };
    QList<Change> changes;
    for (auto b = doc->begin(); b.isValid(); b = b.next()) {
      if (Markdown::code(b))
        continue;
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        auto frag = it.fragment();
        auto f = frag.charFormat();
        if (f.hasProperty(PreviewMeta::FormulaSpan))
          continue;
        if (!matchesAuto(f))
          continue;
        const QString text = frag.text();
        int i = 0;
        while (i < text.size()) {
          const bool western = Formatting::isWesternCharacter(text.at(i));
          int j = i + 1;
          while (j < text.size() &&
                 Formatting::isWesternCharacter(text.at(j)) == western)
            ++j;
          QTextCharFormat nf = f;
          if (western && !english.isEmpty())
            nf.setFontFamilies({english});
          else if (!primary.isEmpty())
            nf.setFontFamilies(primary);
          else
            nf.clearProperty(QTextFormat::FontFamilies);
          nf.clearProperty(FontMeta::Queue);
          nf.clearProperty(FontMeta::English);
          nf.setProperty(FontMeta::AutoFamily, true);
          if (nf != f)
            changes.append({frag.position() + i, frag.position() + j, nf});
          i = j;
        }
      }
    }
    if (changes.isEmpty()) {
      appliedDefaultQueue = primary;
      appliedEnglishOverride = english;
      applyListMarkerFonts(QTextBlock(), preview);
      return;
    }
    applyingScriptFonts = true;
    // Script-font assignment is derived from preferences: do not record
    // undo commands or clear the user's existing history when fonts are
    // refreshed from the font options dialog.
    applyWithoutUndo(doc, [&] {
      QTextCursor edit(doc);
      edit.beginEditBlock();
      for (const auto &change : changes) {
        edit.setPosition(change.from);
        edit.setPosition(change.to, QTextCursor::KeepAnchor);
        edit.setCharFormat(change.format);
      }
      edit.endEditBlock();
    });
    appliedDefaultQueue = primary;
    appliedEnglishOverride = english;
    applyingScriptFonts = false;
    applyListMarkerFonts(QTextBlock(), preview);
  }

void Editor::previewFontChanged() {
    if (!externalMode)
      return;
    resetAppliedScriptFontState();
    richReady = false;
    if (pages->currentWidget() == page)
      renderExternalPreview();
  }

void Editor::applyGlobal() {
    QScopedValueRollback<bool> guard(loading, true);
    QFont font = QApplication::font();
    QStringList queue = preferences().value(PreferenceKey::kFontQueue).toStringList();
    if (queue.isEmpty() && preferences().contains(PreferenceKey::kFont))
      queue << preferences().value(PreferenceKey::kFont).toString();
    if (!queue.isEmpty())
      font.setFamilies(queue);
    const double configuredBase =
        qBound(5.0, preferences()
                        .value(PreferenceKey::kFontSize, QFontInfo(font).pointSizeF())
                        .toDouble(),
               200.0);
    if (externalMode) {
      // The read-only preview owns its document font. Updating the normal
      // editor default must not leak into it; the preview is rebuilt so its
      // inherited size and any follow-main family take effect.
      baseSize = configuredBase;
      resetAppliedScriptFontState();
      richReady = false;
      if (pages->currentWidget() == page)
        renderExternalPreview();
      refreshSourceHighlightFormats();
      return;
    }
    // Put the live document back at logical sizes before replacing the
    // default font, so explicit fragment/block sizes and zoom metadata
    // stay at their logical bases and the new zoom is applied once.
    applyDocumentZoom(1.0);
    baseSize = configuredBase;
    font.setPointSizeF(baseSize);
    page->document()->setDefaultFont(font);
    externalPreviewFontApplied = false;
    resetAppliedScriptFontState();
    applyDefaultScriptFonts();
    refreshDerivedHeadingSizes();
    zoom(preferences().value(PreferenceKey::kZoom, PreferenceDefault::kZoom).toInt());
  }

void Editor::refreshDerivedHeadingSizes() {
    auto *doc = page->document();
    if (!doc)
      return;
    const double factor = ZoomMeta::factor(doc);
    struct Change {
      int from, to;
      QTextCharFormat format;
    };
    QList<Change> changes;
    for (auto b = doc->begin(); b.isValid(); b = b.next()) {
      const int level = b.blockFormat().headingLevel();
      if (level <= 0)
        continue;
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const auto frag = it.fragment();
        auto f = frag.charFormat();
        if (!f.property(InlineMeta::HeadingSize).toBool())
          continue;
        ZoomMeta::setDisplayPointSize(f, headingSize(level), factor);
        f.setProperty(InlineMeta::HeadingSize, true);
        if (f != frag.charFormat())
          changes.append({frag.position(),
                          frag.position() + frag.length(), f});
      }
    }
    if (changes.isEmpty())
      return;
    applyWithoutUndo(doc, [&] {
      QTextCursor edit(doc);
      edit.beginEditBlock();
      for (const auto &change : changes) {
        edit.setPosition(change.from);
        edit.setPosition(change.to, QTextCursor::KeepAnchor);
        edit.setCharFormat(change.format);
      }
      edit.endEditBlock();
    });
  }

QIcon Editor::icon(const QString &path) const {
    QString svg =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><path fill="none" stroke="%1" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" d="%2"/></svg>)";
    QSvgRenderer renderer(
        svg.arg(palette().windowText().color().name(), path).toUtf8());
    QPixmap pixmap(48, 48);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    renderer.render(&p);
    p.end();
    pixmap.setDevicePixelRatio(2);
    return QIcon(pixmap);
  }

void Editor::spaceParagraphs() {
  Markdown::normalizeParagraphFormatting(page->document(),
                                         screenCodeBackground(palette()));
}

double Editor::headingSize(int level) const {
  const double fallback =
      baseSize > 0 ? baseSize : QFontInfo(page->font()).pointSizeF();
  return Markdown::headingPointSize(page->document(), level, fallback);
}

void Editor::normalizeHeadings() {
  const double fallback =
      baseSize > 0 ? baseSize : QFontInfo(page->font()).pointSizeF();
  Markdown::normalizeHeadingSizes(page->document(), fallback);
}

void Editor::updateOutline() {
    QSignalBlocker block(outline);
    outline->clear();
    auto *doc = page->document();
    for (auto b = doc->begin(); b.isValid(); b = b.next()) {
      int level = b.blockFormat().headingLevel();
      if (level <= 0)
        continue;
      // Defensive: the indent below allocates (level - 1) * 2
      // ideographs, so an out-of-range level must never reach it.
      level = qBound(1, level, RichDocument::kMaxHeadingLevel);
      QString title = b.text().trimmed();
      if (title.isEmpty())
        title = "（空标题）";
      auto *item = new QListWidgetItem(
          QString((level - 1) * 2, QChar(0x3000)) + title);
      item->setData(Qt::UserRole, b.position());
      item->setData(Qt::UserRole + 1, level);
      item->setToolTip(title);
      outline->addItem(item);
    }
    if (outline->count() == 0) {
      auto *item = new QListWidgetItem("无标题书签");
      item->setFlags(Qt::NoItemFlags);
      outline->addItem(item);
    }
  }

void Editor::goToHeading(QListWidgetItem *item) {
    if (!item || !(item->flags() & Qt::ItemIsEnabled))
      return;
    auto b = page->document()->findBlock(item->data(Qt::UserRole).toInt());
    if (!b.isValid())
      return;
    QTextCursor c(b);
    c.setPosition(b.position());
    c.setPosition(b.position() + b.length() - 1, QTextCursor::KeepAnchor);
    page->setTextCursor(c);
    // Select the heading and move its first line to the viewport top;
    // ensureCursorVisible() alone only scrolls just enough to show it.
    const int top = page->cursorRect(QTextCursor(b)).top();
    if (top != 0) {
      auto *bar = page->verticalScrollBar();
      bar->setValue(bar->value() + top);
    }
    page->setFocus();
  }

void Editor::render() {
    cancelExternalFormulaRender();
    externalMode = false;
    externalRootDir.clear();
    externalPreviewNotice.clear();
    page->setReadOnly(false);
    page->setExternalImageRoot(QString());
    auto *doc = page->document();
    ++zoomRevision;
    wheelDelta = 0;
    QScopedValueRollback<bool> loadingGuard(loading, true);
    resetAppliedScriptFontState();
    // Parse/import at the logical base size, then re-apply the current
    // document zoom once below. This keeps stored explicit sizes (and
    // Markdown-imported code sizes) logical on disk and prevents a
    // zoomed default font from being baked into them as a second zoom.
    const double logicalBase = baseSize > 0.1 ? baseSize : 11.0;
    QFont baseFont = externalPreviewFontApplied
                         ? mainDefaultFont(logicalBase)
                         : doc->defaultFont();
    externalPreviewFontApplied = false;
    baseFont.setPointSizeF(logicalBase);
    doc->setDefaultFont(baseFont);
    // Parsing below replaces the document content (and any format
    // mirror), so only the document property needs resetting here.
    doc->setProperty("guidanceZoomFactor", 1.0);
    if (RichDocument::read(doc, html)) {
      normalizeHeadings();
      normalizeCodeBlocks();
      // Old Rich documents may still carry the 155% body line height
      // on image paragraphs; normalize it like the Markdown path.
      page->normalizeImageParagraphs();
      applyDefaultScriptFonts();
    } else {
      if (html.isEmpty() || markdown.contains("```") || markdown.contains('`') ||
          markdown.contains("<!--guidance-tables:") ||
          markdown.contains("<span ") || markdown.contains("![") ||
          markdown.contains("- [") || markdown.contains("> "))
        Markdown::read(doc, markdown, page->palette().mid());
      else {
        // Qt exports a previous view's zoom as a body font size.
        // Inherit the logical base size instead, leaving explicit
        // inline formatting intact to be scaled by the zoom pass.
        static const QRegularExpression bodySize("<body\\b[^>]*>");
        QString content = html;
        page->setHtml(content.replace(bodySize, "<body>"));
        // Same boundary as Markdown::read/RichDocument::read: HTML stored by
        // older versions may reference images outside assets/.
        Markdown::stripInvalidImages(doc);
      }
      spaceParagraphs();
      normalizeHeadings();
      normalizeCodeBlocks();
      page->normalizeImageParagraphs();
      applyDefaultScriptFonts();
    }
    const double zoomFactor = (logicalBase + zoomSteps) / logicalBase;
    applyDocumentZoom(zoomFactor);
    page->fitLargeImages();
    page->fitTablesToWidth();
    page->applyMonoSpacing();
    page->applyListLayout();
    page->updateScrollPastEnd();
    updateContext();
    updateOutline();
    richReady = true;
    renderedMarkdown = markdown;
  }

void Editor::layoutExternalPreview(double logicalBase) {
    // Mirror the rich editor's layout normalization so code blocks, headings,
    // paragraph spacing and configured font fallbacks match internal entries.
    // Layout stays suspended for the derived passes; updateScrollPastEnd()
    // below needs measured geometry and runs after it is restored.
    {
      LayoutSuspension layout(page->document());
      spaceParagraphs();
      normalizeHeadings();
      normalizeCodeBlocks();
      page->normalizeImageParagraphs();
      applyDefaultScriptFonts(true);
      const double zoomFactor = (logicalBase + zoomSteps) / logicalBase;
      if (qAbs(zoomFactor - 1.0) > 1e-9)
        applyDocumentZoom(zoomFactor);
      page->fitLargeImages();
      // applyMonoSpacing() already ends with fitTablesToWidth(), so the
      // standalone table pass here would measure every table twice.
      page->applyMonoSpacing();
      page->applyListLayout();
    }
    page->updateScrollPastEnd();
    // Mirror the long-document stability of the initial preview: finish the
    // lazy layout before callers restore the scroll position, otherwise Qt's
    // extrapolated scrollbar range can clamp the old value first.
    if (QAbstractTextDocumentLayout *layout =
            page->document() ? page->document()->documentLayout() : nullptr)
      layout->documentSize();
    updateContext();
    updateOutline();
  }

void Editor::refreshPreviewFormulaRasters() {
    if (!externalMode)
      return;
    auto *doc = page->document();
    if (!doc)
      return;
    QStringList families = doc->defaultFont().families();
    families.removeAll(QString());
    if (families.isEmpty() && !doc->defaultFont().family().isEmpty())
      families << doc->defaultFont().family();
    if (refreshExternalPreviewFormulaImages(
            doc, page->palette().color(QPalette::Text),
            page->devicePixelRatioF(), &externalFormulaState, nullptr, nullptr,
            families)) {
      page->viewport()->update();
    }
  }

void Editor::closeExternalPreviewProgress() {
    formulaProgressShowTimer.stop();
    if (!formulaProgress)
      return;
    FormulaProgressOverlay *overlay = formulaProgress;
    formulaProgress = nullptr;
    overlay->disconnect(this);
    overlay->hide();
    overlay->deleteLater();
}

void Editor::updateExternalPreviewProgress(int completed, int total) {
    if (!formulaProgress || total <= 0)
      return;
    formulaProgress->setProgress(completed, total, formulaActiveTable >= 0);
    if (!formulaProgress->isVisible() && formulaBatchActive &&
        !formulaProgressShowTimer.isActive()) {
      formulaProgressShowTimer.start(250);
    }
}

void Editor::scheduleFormulaViewportRefresh() {
    if (!externalMode || loading || !formulaRenderPending || isSourceMode() ||
        pages->currentWidget() != page)
      return;
    formulaViewportTimer.start(kFormulaViewportDebounceMs);
}

void Editor::scheduleFormulaWorkerRelease() {
    // Keep warm workers across quick document switches and scrolling; release
    // their MathJax engines only after the preview has been idle for a while.
    formulaWorkerIdleTimer.start(kFormulaWorkerIdleReleaseMs);
}

void Editor::cancelExternalFormulaRender() {
    ++formulaRenderGeneration;
    if (formulaRenderBatchId != 0) {
      FormulaRenderer::cancelBatch(formulaRenderBatchId);
      formulaRenderBatchId = 0;
    }
    formulaBatchActive = false;
    formulaApplyTimer.stop();
    formulaViewportTimer.stop();
    formulaScrollIdleTimer.stop();
    formulaRenderPending = false;
    formulaCompletedRequests = 0;
    pendingFormulaRequests.clear();
    pendingFormulaResults.clear();
    formulaRequestBlocks.clear();
    formulaRequestsDone.clear();
    formulaBatchRequests.clear();
    formulaTableGroups.clear();
    formulaRequestTable.clear();
    formulaTableResults.clear();
    formulaBatchTotal = 0;
    formulaActiveTable = -1;
    closeExternalPreviewProgress();
    // Keep the worker warm for rapid switching; the idle timer releases it.
    scheduleFormulaWorkerRelease();
  }

void Editor::queueExternalFormulaResult(quint64 generation, int requestIndex,
                                        const QString &svg) {
    if (generation != formulaRenderGeneration || !formulaRenderPending ||
        formulaRequestsDone.contains(requestIndex))
      return;
    if (formulaActiveTable >= 0 &&
        formulaRequestTable.value(requestIndex, -1) == formulaActiveTable) {
      formulaTableResults.insert(requestIndex, svg);
      updateExternalPreviewProgress(formulaTableResults.size(),
                                    formulaBatchTotal);
      return;
    }
    pendingFormulaResults.insert(requestIndex, svg);
    if (!formulaApplyTimer.isActive())
      formulaApplyTimer.start(kFormulaApplyMaxWaitMs);
  }

void Editor::scheduleExternalPreviewFormulaRender(quint64 generation) {
    if (generation != formulaRenderGeneration || !formulaRenderPending)
      return;
    if (formulaBatchActive) {
      // A formula table is a layout group: let it finish even if the user
      // scrolls, otherwise its cells would be committed piecemeal. Ordinary
      // formula batches are cheap to reprioritize for the new viewport.
      if (formulaActiveTable >= 0)
        return;
      if (formulaRenderBatchId != 0) {
        FormulaRenderer::cancelBatch(formulaRenderBatchId);
        formulaRenderBatchId = 0;
      }
      formulaBatchActive = false;
    }
    if (formulaRequestsDone.size() >= pendingFormulaRequests.size()) {
      finishExternalPreviewFormulaRendering();
      return;
    }
    auto *doc = page->document();
    if (!doc || !externalMode)
      return;

    int firstBlock = 0;
    int lastBlock = qMax(0, doc->blockCount() - 1);
    if (page->viewport()->height() > 0) {
      const QTextCursor top = page->cursorForPosition(QPoint(0, 0));
      const QTextCursor bottom = page->cursorForPosition(
          QPoint(0, qMax(0, page->viewport()->height() - 1)));
      firstBlock = qMax(0, top.blockNumber() - kFormulaViewportBlockMargin);
      lastBlock = qMin(lastBlock,
                       bottom.blockNumber() + kFormulaViewportBlockMargin);
    }

    // Prefer the nearest formula table intersecting the viewport. Its whole
    // request set is scheduled atomically so column measurement never sees a
    // mix of formula images and literal TeX source.
    int selectedTable = -1;
    int tableFirstBlock = INT_MAX;
    for (int groupIndex = 0; groupIndex < formulaTableGroups.size();
         ++groupIndex) {
      const FormulaTableGroup &group = formulaTableGroups.at(groupIndex);
      if (group.requests.isEmpty())
        continue;
      bool complete = true;
      for (int request : group.requests) {
        if (!formulaRequestsDone.contains(request)) {
          complete = false;
          break;
        }
      }
      if (complete)
        continue;
      int nearest = INT_MAX;
      if (group.blocks.isEmpty()) {
        nearest = 0;
      } else {
        for (int block : group.blocks) {
          if (block >= firstBlock && block <= lastBlock)
            nearest = qMin(nearest, block);
        }
      }
      if (nearest == INT_MAX)
        continue;
      if (selectedTable < 0 || nearest < tableFirstBlock) {
        selectedTable = groupIndex;
        tableFirstBlock = nearest;
      }
    }

    QVector<int> requestIndices;
    if (selectedTable >= 0) {
      const QSet<int> requests = formulaTableGroups.at(selectedTable).requests;
      requestIndices.reserve(requests.size());
      for (int request : requests) {
        if (!formulaRequestsDone.contains(request))
          requestIndices.append(request);
      }
      std::sort(requestIndices.begin(), requestIndices.end());
    } else {
      struct Candidate {
        int block = 0;
        int request = 0;
      };
      QVector<Candidate> candidates;
      for (int request = 0; request < pendingFormulaRequests.size();
           ++request) {
        if (formulaRequestsDone.contains(request) ||
            formulaRequestTable.value(request, -1) >= 0)
          continue;
        const QSet<int> &blocks = formulaRequestBlocks.at(request);
        int bestBlock = INT_MAX;
        if (blocks.isEmpty()) {
          bestBlock = 0;
        } else {
          for (int block : blocks) {
            if (block >= firstBlock && block <= lastBlock)
              bestBlock = qMin(bestBlock, block);
          }
        }
        if (bestBlock != INT_MAX)
          candidates.append({bestBlock, request});
      }
      std::sort(candidates.begin(), candidates.end(),
                [](const Candidate &a, const Candidate &b) {
                  if (a.block != b.block)
                    return a.block < b.block;
                  return a.request < b.request;
                });
      if (candidates.size() > kFormulaBatchRequestLimit)
        candidates.resize(kFormulaBatchRequestLimit);
      requestIndices.reserve(candidates.size());
      for (const Candidate &candidate : candidates)
        requestIndices.append(candidate.request);
    }
    if (requestIndices.isEmpty()) {
      // Current viewport is complete. Offscreen formulas stay pending and are
      // scheduled when scrolling brings them near the viewport. Release the
      // idle MathJax heaps while the user reads instead of keeping them hot
      // for formulas that may never be scrolled to.
      formulaProgressShowTimer.stop();
      if (formulaProgress)
        formulaProgress->hide();
      QTimer::singleShot(0, this, [this] {
        if (externalMode && !isSourceMode()) {
          externalPreviewNotice = QStringLiteral(
              "当前区域的公式已渲染。");
          if (office)
            office->flashStatus(externalPreviewNotice);
        }
        scheduleFormulaWorkerRelease();
      });
      return;
    }

    QList<QPair<QString, bool>> batchRequests;
    batchRequests.reserve(requestIndices.size());
    for (int request : requestIndices)
      batchRequests.append(pendingFormulaRequests.at(request));
    formulaBatchRequests =
        QSet<int>(requestIndices.begin(), requestIndices.end());
    formulaBatchTotal = requestIndices.size();
    formulaBatchActive = true;
    formulaWorkerIdleTimer.stop();
    formulaActiveTable = selectedTable;
    if (formulaActiveTable >= 0)
      formulaTableResults.clear();
    updateExternalPreviewProgress(0, formulaBatchTotal);
    formulaRenderBatchId = FormulaRenderer::renderBatchAsync(
        batchRequests, this,
        [this, generation, requestIndices,
         selectedTable](const QVector<QString> &results) {
          if (generation != formulaRenderGeneration)
            return;
          formulaRenderBatchId = 0;
          formulaBatchActive = false;
          if (selectedTable >= 0) {
            for (int i = 0; i < requestIndices.size(); ++i) {
              const int request = requestIndices.at(i);
              if (!formulaRequestsDone.contains(request))
                formulaTableResults.insert(request, results.value(i));
            }
            formulaActiveTable = -1;
            flushExternalTableGroupResults(generation, selectedTable);
            return;
          }
          // Progress callbacks normally delivered every entry already; the
          // final callback also covers immediate/cached entries.
          for (int i = 0; i < requestIndices.size(); ++i) {
            const int request = requestIndices.at(i);
            if (!formulaRequestsDone.contains(request))
              pendingFormulaResults.insert(request, results.value(i));
          }
          formulaApplyTimer.stop();
          flushExternalFormulaResults(generation);
        },
        [this, generation, requestIndices](int localIndex,
                                           const QString &svg) {
          const int request = requestIndices.value(localIndex, -1);
          if (request >= 0)
            queueExternalFormulaResult(generation, request, svg);
        },
        kFormulaMaxWorkers);
    if (formulaRenderBatchId == 0) {
      formulaBatchActive = false;
      formulaActiveTable = -1;
      formulaTableResults.clear();
      pendingFormulaResults.clear();
      closeExternalPreviewProgress();
      externalPreviewNotice =
          QStringLiteral("公式渲染任务未能启动，已保留源码显示。");
      office->flashStatus(externalPreviewNotice);
    }
  }

void Editor::flushExternalFormulaResults(quint64 generation) {
    if (generation != formulaRenderGeneration)
      return;
    formulaApplyTimer.stop();
    if (pendingFormulaResults.isEmpty()) {
      if (formulaBatchActive == false && formulaRenderPending &&
          formulaRequestsDone.size() < pendingFormulaRequests.size())
        scheduleExternalPreviewFormulaRender(generation);
      return;
    }
    if (!externalMode || pages->currentWidget() != page)
      return;
    if (formulaScrollIdleTimer.isActive() ||
        (page->verticalScrollBar() &&
         page->verticalScrollBar()->isSliderDown())) {
      // Keep the remaining height changes out of an active scroll gesture;
      // retry shortly so pending results settle once scrolling stops.
      formulaApplyTimer.start(30);
      return;
    }
    QHash<int, QString> renderedSvgs;
    renderedSvgs.swap(pendingFormulaResults);
    applyExternalFormulaResults(generation, renderedSvgs, -1);
  }

void Editor::flushExternalTableGroupResults(quint64 generation,
                                            int groupIndex) {
    if (generation != formulaRenderGeneration || !externalMode ||
        pages->currentWidget() != page)
      return;
    if (groupIndex < 0 || groupIndex >= formulaTableGroups.size())
      return;
    QHash<int, QString> renderedSvgs;
    renderedSvgs.swap(formulaTableResults);
    // Every request of the table group settles together, including failures:
    // an empty SVG keeps the literal source but still completes the group.
    for (int request : formulaTableGroups.at(groupIndex).requests) {
      if (!renderedSvgs.contains(request))
        renderedSvgs.insert(request, QString());
    }
    if (renderedSvgs.isEmpty())
      return;
    applyExternalFormulaResults(generation, renderedSvgs, groupIndex);
  }

void Editor::applyExternalFormulaResults(quint64 generation,
                                         QHash<int, QString> &renderedSvgs,
                                         int tableGroupIndex) {
    if (generation != formulaRenderGeneration)
      return;
    if (!externalMode || pages->currentWidget() != page)
      return;
    auto *doc = page->document();
    if (!doc)
      return;

    const PreviewViewAnchor anchor = capturePreviewViewAnchor(page);

    ++zoomRevision;
    wheelDelta = 0;
    QScopedValueRollback<bool> loadingGuard(loading, true);
    const double logicalBase = baseSize > 0.1 ? baseSize : 11.0;
    QFont baseFont = doc->defaultFont();
    baseFont.setPointSizeF(logicalBase);
    const double zoomFactor = (logicalBase + zoomSteps) / logicalBase;
    bool touchedTable = false;
    applyExternalPreviewFormulaResults(
        doc, baseFont, page->palette().color(QPalette::Text), zoomFactor,
        page->devicePixelRatioF(), pendingFormulaRequests, renderedSvgs,
        &externalFormulaState, &externalPreviewStats, &touchedTable);
    for (auto it = renderedSvgs.constBegin(); it != renderedSvgs.constEnd();
         ++it) {
      if (it.key() >= 0 && it.key() < pendingFormulaRequests.size())
        formulaRequestsDone.insert(it.key());
    }
    if (tableGroupIndex >= 0) {
      // The whole table has settled: allow fitting once, so its column widths
      // are computed from a complete formula-image set rather than a mix of
      // images and literal source.
      const QList<QTextTable *> tables = Markdown::tables(doc);
      const int tableIndex =
          formulaTableGroups.at(tableGroupIndex).tableIndex;
      QTextTable *table = tables.value(tableIndex);
      if (table &&
          table->format()
              .property(PreviewMeta::FormulaTablePending)
              .toBool()) {
        QTextTableFormat format = table->format();
        format.setProperty(PreviewMeta::FormulaTablePending, false);
        table->setFormat(format);
      }
      for (int request : formulaTableGroups.at(tableGroupIndex).requests) {
        if (request >= 0 && request < pendingFormulaRequests.size())
          formulaRequestsDone.insert(request);
      }
      touchedTable = true;
    }
    formulaCompletedRequests = formulaRequestsDone.size();
    if (touchedTable) {
      page->fitTablesToWidth();
      // A table fit scales formula images before the document-wide finish
      // pass may run (offscreen formulas keep formulaRenderPending true), so
      // refresh already-rendered rasters at their fitted logical sizes here.
      refreshPreviewFormulaRasters();
    }
    page->updateScrollPastEnd();
    externalSourceMapDirty = true;

    restorePreviewViewAnchor(page, anchor);
    page->viewport()->update();

    int batchCompleted = 0;
    for (int request : formulaBatchRequests) {
      if (formulaRequestsDone.contains(request))
        ++batchCompleted;
    }
    if (formulaBatchTotal > 0 &&
        (tableGroupIndex >= 0 || formulaActiveTable < 0))
      updateExternalPreviewProgress(batchCompleted, formulaBatchTotal);
    if (formulaRequestsDone.size() >= pendingFormulaRequests.size()) {
      finishExternalPreviewFormulaRendering();
    } else if (!formulaBatchActive) {
      scheduleExternalPreviewFormulaRender(generation);
    }
  }

void Editor::finishExternalPreviewFormulaRendering() {
    formulaRenderPending = false;
    formulaBatchActive = false;
    formulaActiveTable = -1;
    formulaRenderBatchId = 0;
    formulaApplyTimer.stop();
    formulaScrollIdleTimer.stop();
    formulaCompletedRequests = formulaRequestsDone.size();
    // No pending requests remain: clear any table pending marker that was not
    // reached by its own batch (for example a completed group skipped after a
    // shared request settled) and fit those tables once while preserving the
    // viewport. The table fit can change heights above the visible area.
    PreviewViewAnchor finishAnchor = capturePreviewViewAnchor(page);
    bool clearedPendingTable = false;
    if (auto *doc = page->document()) {
      for (QTextTable *table : Markdown::tables(doc)) {
        QTextTableFormat format = table->format();
        if (!format.property(PreviewMeta::FormulaTablePending).toBool())
          continue;
        format.setProperty(PreviewMeta::FormulaTablePending, false);
        table->setFormat(format);
        clearedPendingTable = true;
      }
      if (clearedPendingTable) {
        page->fitTablesToWidth();
        page->updateScrollPastEnd();
        restorePreviewViewAnchor(page, finishAnchor);
      }
    }
    pendingFormulaRequests.clear();
    pendingFormulaResults.clear();
    formulaTableResults.clear();
    formulaTableGroups.clear();
    formulaRequestTable.clear();
    formulaRequestBlocks.clear();
    formulaRequestsDone.clear();
    formulaBatchRequests.clear();
    formulaBatchTotal = 0;
    closeExternalPreviewProgress();
    externalPreviewNotice.clear();
    if (externalPreviewStats.formulaLimitReached) {
      externalPreviewNotice = QStringLiteral(
          "公式解析超过预览上限，其余公式已保留源码显示。");
    } else if (externalPreviewStats.formulaCount >
               externalPreviewStats.renderedFormulaCount) {
      externalPreviewNotice =
          QStringLiteral("有 %1 个公式未能渲染（超时或出错），已保留源码显示。")
              .arg(externalPreviewStats.formulaCount -
                   externalPreviewStats.renderedFormulaCount);
    }
    richReady = true;
    renderedMarkdown = markdown;
    // Tables are fitted after formula batches; re-rasterize once at the final
    // displayed logical sizes so fitted table formulas stay sharp too.
    refreshPreviewFormulaRasters();
    rebuildExternalSourceMap();
    office->sync();
    if (!externalPreviewNotice.isEmpty())
      office->flashStatus(externalPreviewNotice);
    scheduleFormulaWorkerRelease();
  }

void Editor::rebuildExternalSourceMap() {
  previewSourceAnchors.clear();
  externalSourceMapDirty = false;
  if (!externalMode)
    return;
  auto *doc = page->document();
  if (!doc)
    return;
  const QString sourceText = source->toPlainText();
  int searchFrom = 0;
  for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
    QString text;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      if (it.fragment().charFormat().isImageFormat())
        continue;
      for (const QChar ch : it.fragment().text()) {
        if (ch == QChar::ObjectReplacementCharacter)
          continue;
        text += ch;
      }
    }
    text = text.trimmed();
    if (text.size() < 2)
      continue;
    int found = -1;
    int matchedLength = 0;
    for (int take : {8, 5, 3, 2}) {
      const int length = qMin(int(text.size()), take);
      const QString needle = text.left(length).trimmed();
      if (needle.size() < 1)
        continue;
      const int position = sourceText.indexOf(needle, searchFrom);
      if (position >= 0) {
        found = position;
        matchedLength = int(needle.size());
        break;
      }
    }
    if (found < 0)
      continue;
    int lineStart = sourceText.lastIndexOf(QLatin1Char('\n'), found - 1);
    lineStart = lineStart < 0 ? 0 : lineStart + 1;
    int lineEnd = sourceText.indexOf(QLatin1Char('\n'), found);
    if (lineEnd < 0)
      lineEnd = int(sourceText.size());
    previewSourceAnchors.append(
        {lineStart, lineEnd, block.blockNumber()});
    searchFrom = found + qMax(1, matchedLength);
  }
}

int Editor::previewFormulaPosition(int sourceStart, int sourceEnd) const {
  auto *doc = page->document();
  if (!doc)
    return -1;
  for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const QTextFragment fragment = it.fragment();
      const QTextCharFormat format = fragment.charFormat();
      if (format.hasProperty(PreviewMeta::SourceStart) &&
          format.hasProperty(PreviewMeta::SourceEnd) &&
          format.property(PreviewMeta::SourceStart).toInt() == sourceStart &&
          format.property(PreviewMeta::SourceEnd).toInt() == sourceEnd)
        return fragment.position();
    }
  }
  return -1;
}

void Editor::scrollPreviewToPosition(int position) {
  auto *doc = page->document();
  if (!doc || !page)
    return;
  const int bounded = qBound(0, position, qMax(0, doc->characterCount() - 1));
  QTextCursor cursor(doc);
  cursor.setPosition(bounded);
  page->setTextCursor(cursor);
  page->ensureCursorVisible();
  page->horizontalScrollBar()->setValue(0);
  const QRect rect = page->cursorRect(cursor);
  const int delta = rect.top() - page->viewport()->height() / 3;
  page->verticalScrollBar()->setValue(
      qMax(0, page->verticalScrollBar()->value() + delta));
  QTimer::singleShot(0, this, [this, bounded] {
    if (!externalMode || isSourceMode())
      return;
    auto *current = page->document();
    if (!current)
      return;
    const int safe = qBound(0, bounded, qMax(0, current->characterCount() - 1));
    QTextCursor c(current);
    c.setPosition(safe);
    page->setTextCursor(c);
    page->ensureCursorVisible();
    const QRect r = page->cursorRect(c);
    const int adjust = r.top() - page->viewport()->height() / 3;
    page->verticalScrollBar()->setValue(
        qMax(0, page->verticalScrollBar()->value() + adjust));
  });
}

void Editor::syncPreviewToSourceCursor(int sourcePosition) {
  if (!externalMode || isSourceMode())
    return;
  auto *doc = page->document();
  if (!doc)
    return;
  const QString sourceText = source->toPlainText();
  MathSpan span;
  int target = -1;
  if (MarkdownMath::spanAt(sourceText, sourcePosition, sourcePosition, &span))
    target = previewFormulaPosition(span.start, span.end);
  if (target < 0) {
    const PreviewSourceAnchor *best = nullptr;
    for (const PreviewSourceAnchor &anchor : previewSourceAnchors)
      if (anchor.sourceStart <= sourcePosition &&
          sourcePosition <= anchor.sourceEnd)
        best = &anchor;
    if (!best)
      for (const PreviewSourceAnchor &anchor : previewSourceAnchors)
        if (anchor.sourceStart <= sourcePosition)
          best = &anchor;
    if (!best && !previewSourceAnchors.isEmpty())
      best = &previewSourceAnchors.first();
    if (best) {
      const QTextBlock block = doc->findBlockByNumber(best->blockNumber);
      if (block.isValid())
        target = block.position();
    }
  }
  if (target >= 0)
    scrollPreviewToPosition(target);
}

bool Editor::previewSourceRangeAt(const QPoint &viewportPos, int *sourceStart,
                                  int *sourceEnd, bool *exact) {
  if (externalSourceMapDirty)
    rebuildExternalSourceMap();
  auto *doc = page->document();
  if (!doc)
    return false;
  if (previewFormulaRangeAtPosition(page, viewportPos, sourceStart,
                                    sourceEnd)) {
    *exact = true;
    return true;
  }
  const QTextCursor cursor = page->cursorForPosition(viewportPos);
  const int blockNumber = cursor.block().blockNumber();
  const PreviewSourceAnchor *best = nullptr;
  for (const PreviewSourceAnchor &anchor : previewSourceAnchors) {
    if (anchor.blockNumber == blockNumber) {
      best = &anchor;
      break;
    }
    if (anchor.blockNumber <= blockNumber)
      best = &anchor;
  }
  if (!best && !previewSourceAnchors.isEmpty())
    best = &previewSourceAnchors.first();
  if (!best)
    return false;
  *sourceStart = best->sourceStart;
  *sourceEnd = best->sourceEnd;
  *exact = false;
  return true;
}

void Editor::navigatePreviewToSource(const QPoint &viewportPos) {
  int start = 0, end = 0;
  bool exact = false;
  if (!previewSourceRangeAt(viewportPos, &start, &end, &exact))
    return;
  setSourceMode(true);
  if (!source || !source->document())
    return;
  const int length = source->document()->characterCount() - 1;
  QTextCursor cursor(source->document());
  cursor.setPosition(qBound(0, start, length));
  if (exact)
    cursor.setPosition(qBound(start, end, length), QTextCursor::KeepAnchor);
  source->setTextCursor(cursor);
  source->ensureCursorVisible();
  source->setFocus();
}

void Editor::renderExternalPreview() {
    cancelExternalFormulaRender();
    previewSourceAnchors.clear();
    auto *doc = page->document();
    ++zoomRevision;
    wheelDelta = 0;
    QScopedValueRollback<bool> loadingGuard(loading, true);
    const double logicalBase = baseSize > 0.1 ? baseSize : 11.0;
    bool previewFontApplied = false;
    QFont baseFont =
        externalPreviewBaseFont(logicalBase, &previewFontApplied);
    externalPreviewFontApplied = previewFontApplied;
    resetAppliedScriptFontState();
    doc->setDefaultFont(baseFont);
    doc->setProperty("guidanceZoomFactor", 1.0);
    page->setReadOnly(true);
    page->setExternalImageRoot(externalRootDir);
    const QColor textColor = page->palette().color(QPalette::Text);
    ExternalPreviewStats stats;
    QList<QPair<QString, bool>> requests;
    buildExternalMarkdownPreviewDeferred(
        doc, markdown, externalRootDir, baseFont, textColor,
        page->palette().mid(), &stats, &requests);
    applyExternalPreviewCodeFont(doc, sourceCodeFontFamilies());
    externalPreviewStats = stats;
    externalFormulaState = ExternalPreviewFormulaState{};
    pendingFormulaRequests = requests;
    pendingFormulaResults.clear();
    formulaTableResults.clear();
    formulaRequestsDone.clear();
    formulaRequestBlocks.clear();
    formulaRequestBlocks.resize(pendingFormulaRequests.size());
    for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat format = it.fragment().charFormat();
        if (!format.hasProperty(PreviewMeta::FormulaSpan))
          continue;
        const int request = format.property(PreviewMeta::FormulaRequest).toInt();
        if (request >= 0 && request < formulaRequestBlocks.size())
          formulaRequestBlocks[request].insert(block.blockNumber());
      }
    }
    formulaRequestTable.fill(-1, pendingFormulaRequests.size());
    formulaTableGroups.clear();
    const QList<QTextTable *> tables = Markdown::tables(doc);
    for (int tableIndex = 0; tableIndex < tables.size(); ++tableIndex) {
      QTextTable *table = tables.at(tableIndex);
      QSet<int> tableRequests;
      for (int row = 0; row < table->rows(); ++row) {
        for (int col = 0; col < table->columns(); ++col) {
          const QTextTableCell cell = table->cellAt(row, col);
          if (!cell.isValid() || cell.row() != row || cell.column() != col)
            continue;
          QTextBlock block = cell.firstCursorPosition().block();
          const QTextBlock last = cell.lastCursorPosition().block();
          for (; block.isValid(); block = block.next()) {
            for (auto it = block.begin(); !it.atEnd(); ++it) {
              const QTextCharFormat format = it.fragment().charFormat();
              if (!format.hasProperty(PreviewMeta::FormulaSpan))
                continue;
              const int request =
                  format.property(PreviewMeta::FormulaRequest).toInt();
              if (request >= 0 && request < pendingFormulaRequests.size())
                tableRequests.insert(request);
            }
            if (block == last)
              break;
          }
        }
      }
      if (tableRequests.isEmpty())
        continue;
      FormulaTableGroup group;
      group.tableIndex = tableIndex;
      group.requests = tableRequests;
      for (int request : tableRequests)
        group.blocks.unite(formulaRequestBlocks.at(request));
      const int groupIndex = formulaTableGroups.size();
      formulaTableGroups.append(group);
      for (int request : tableRequests)
        formulaRequestTable[request] = groupIndex;
    }
    formulaBatchActive = false;
    formulaActiveTable = -1;
    formulaApplyTimer.stop();
    formulaViewportTimer.stop();
    formulaScrollIdleTimer.stop();
    formulaRenderPending = !requests.isEmpty();
    externalPreviewNotice.clear();
    if (stats.formulaLimitReached) {
      externalPreviewNotice = QStringLiteral(
          "公式解析超过预览上限，其余公式已保留源码显示。");
    } else if (formulaRenderPending) {
      externalPreviewNotice =
          QStringLiteral("正在渲染 %1 个公式…").arg(stats.formulaCount);
    } else if (stats.formulaCount > stats.renderedFormulaCount) {
      externalPreviewNotice =
          QStringLiteral("有 %1 个公式未能渲染，已保留源码显示。")
              .arg(stats.formulaCount - stats.renderedFormulaCount);
    }
    layoutExternalPreview(logicalBase);
    rebuildExternalSourceMap();
    richReady = true;
    renderedMarkdown = markdown;
    if (formulaRenderPending) {
      if (requests.size() > 4) {
        formulaProgress =
            new FormulaProgressOverlay(page->viewport());
        connect(formulaProgress, &FormulaProgressOverlay::canceled, this,
                [this] {
                  cancelExternalFormulaRender();
                  externalPreviewNotice = QStringLiteral(
                      "已取消公式渲染，剩余公式保留源码显示。");
                  richReady = false;
                  if (office)
                    office->flashStatus(externalPreviewNotice);
                });
      }
      const quint64 generation = formulaRenderGeneration;
      scheduleExternalPreviewFormulaRender(generation);
    }
  }

void Editor::syncModeAvailability(bool raw) {
    const bool richEditable = !raw && !externalMode;
    const bool readOnlyPreview = externalMode && !raw;
    const bool sourceEditable = raw;
    const bool externalSource = externalMode && raw;
    office->updateSourceModeActions(raw || externalMode, readOnlyPreview,
                                    externalSource);
    office->updateModeControls(sourceEditable, richEditable);
    tools->setEnabled(richEditable || sourceEditable);
    if (sourceExtraTools)
      sourceExtraTools->setEnabled(richEditable || sourceEditable);
    if (sourceEditable) {
      for (QAction *action : sourceModeActions)
        if (action)
          action->setEnabled(true);
      for (QAction *action : sourceOnlyActions)
        if (action) {
          // Formula editing only applies to mounted Markdown documents: the
          // internal rich-text page does not render $...$ math.
          const bool available =
              action != editFormulaAction || externalSource;
          action->setVisible(available);
          action->setEnabled(available);
        }
    } else {
      for (QAction *action : sourceOnlyActions)
        if (action) {
          action->setVisible(false);
          action->setEnabled(false);
        }
    }
    if (richEditable) {
      if (undoAction)
        undoAction->setEnabled(page->document()->isUndoAvailable());
      if (redoAction)
        redoAction->setEnabled(page->document()->isRedoAvailable());
    }
    if (externalMode) {
      for (QToolBar *bar : office->contextToolbars()) {
        bar->setEnabled(false);
        for (QAction *action : bar->actions())
          if (action && !action->isSeparator())
            action->setEnabled(false);
      }
    } else {
      for (QToolBar *bar : office->contextToolbars())
        bar->setEnabled(true);
    }
}

void Editor::showSource(bool raw) {
    // Serialize the outgoing view first: rich -> markdown/html for
    // the source widget, or source text -> markdown (rich cleared)
    // for rendering. Flushing here also stops the debounce timer,
    // so it can never fire against the newly shown page.
    flushPendingEdits();
    if (raw && formulaRenderPending) {
      // Leaving the preview while formulas are still rendering: stop the
      // background work and mark the preview stale so returning starts over.
      cancelExternalFormulaRender();
      richReady = false;
    }
    ++zoomRevision;
    wheelDelta = 0;
    QScopedValueRollback<bool> guard(loading, true);
    if (modeButton)
      modeButton->setToolTip(raw ? (externalMode ? QStringLiteral("预览")
                                                 : QStringLiteral("返回排版"))
                                 : QStringLiteral("源码"));
    if (raw) {
      // Reloading identical text would clear the source undo stack;
      // only replace the source document when its text is actually stale.
      if (!sourceLoaded || source->toPlainText() != markdown) {
        source->setPlainText(markdown);
        sourceLoaded = true;
      }
    } else {
      // Re-rendering re-imports the rich document and clears its undo
      // history. Skip it when source mode did not change the text.
      const QString sourceText = source->toPlainText();
      if (externalMode) {
        page->setReadOnly(true);
        if (!richReady || sourceText != renderedMarkdown)
          renderExternalPreview();
      } else if (!richReady || sourceText != renderedMarkdown) {
        render();
      }
    }
    syncModeAvailability(raw);
    pages->setCurrentWidget(raw ? static_cast<QWidget *>(source) : page);
    syncTools();
    updateContext();
    setFocusProxy(pages->currentWidget());
    pages->currentWidget()->setFocus();
    if (!raw && externalMode) {
      const int sourcePosition = source->textCursor().position();
      QTimer::singleShot(0, this, [this, sourcePosition] {
        if (externalMode && !isSourceMode())
          syncPreviewToSourceCursor(sourcePosition);
      });
    }
    // The text swap above ran against the old page, so refresh the
    // status line for the newly visible document immediately
    // instead of waiting for its next cursor movement.
    office->sync();
    if (externalMode && !externalPreviewNotice.isEmpty())
      office->flashStatus(externalPreviewNotice);
  }

void Editor::codeAppearance(QTextBlockFormat &format) const {
    format = Markdown::codeBlockAppearance(format,
                                           screenCodeBackground(palette()));
  }

QList<QPair<int, QTextBlockFormat>>
Editor::normalizedCodeBlockChanges() const {
    return Markdown::normalizedCodeBlockChanges(
        page->document(), screenCodeBackground(palette()));
  }

void Editor::normalizeCodeBlocks() {
    Markdown::normalizeCodeBlockFormatting(page->document(),
                                           screenCodeBackground(palette()));
  }

bool Editor::hasInlineCode() const {
    auto c = page->textCursor();
    if (Markdown::code(c.block()))
      return false;
    auto *doc = page->document();
    if (!c.hasSelection()) {
      if (c.charFormat().fontFixedPitch())
        return true;
      const int pos = c.position();
      for (auto it = c.block().begin(); !it.atEnd(); ++it) {
        const auto frag = it.fragment();
        if (pos >= frag.position() &&
            pos < frag.position() + frag.length())
          return frag.charFormat().fontFixedPitch();
      }
      return false;
    }
    const int start = c.selectionStart(), end = c.selectionEnd();
    for (auto b = doc->findBlock(start); b.isValid() && b.position() < end;
         b = b.next()) {
      if (Markdown::code(b))
        continue;
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        auto frag = it.fragment();
        int from = qMax(start, frag.position());
        int to = qMin(end, frag.position() + frag.length());
        if (from < to && frag.charFormat().fontFixedPitch())
          return true;
      }
    }
    return false;
  }

void Editor::updateContext() {
    auto c = page->textCursor();
    const bool visual = pages->currentWidget() == page && !externalMode &&
                        !page->isReadOnly();
    bool inCode = visual && Markdown::code(c.block());
    bool inlineActive = visual && hasInlineCode();
    for (auto *a : codeTools->actions())
      a->setEnabled(inCode);
    for (auto *a : tableTools->actions())
      a->setEnabled(visual && c.currentTable());
    for (auto *a : inlineTools->actions())
      a->setEnabled(inlineActive);
    codeTools->setVisible(inCode);
    tableTools->setVisible(visual && c.currentTable());
    inlineTools->setVisible(inlineActive);
    if (inCode && language) {
      auto name =
          c.blockFormat().stringProperty(QTextFormat::BlockCodeLanguage);
      language->setText("语言：" + (name.isEmpty() ? QString("纯文本") : name));
    }
  }

QTextCursor Editor::codeRange() {
    auto c = page->textCursor();
    auto a = c.block(), b = a;
    while (Markdown::sameCodeBlock(a, a.previous()))
      a = a.previous();
    while (Markdown::sameCodeBlock(b, b.next()))
      b = b.next();
    c.setPosition(a.position());
    c.setPosition(b.position() + b.length() - 1, QTextCursor::KeepAnchor);
    return c;
  }

void Editor::exitCode() {
    if (page->isReadOnly())
      return;
    auto c = page->textCursor();
    if (!Markdown::code(c.block()))
      return;
    auto first = c.block(), last = first;
    while (Markdown::code(first.previous()))
      first = first.previous();
    while (Markdown::code(last.next()))
      last = last.next();
    if (last.next().isValid()) {
      page->setTextCursor(QTextCursor(last.next()));
    } else {
      QTextCursor append(page->document());
      append.movePosition(QTextCursor::End);
      append.insertBlock(Markdown::standardParagraphFormat(),
                         QTextCharFormat());
      page->setTextCursor(append);
    }
    page->setFocus();
    updateContext();
  }

void Editor::blockStyle(bool code, QString lang) {
    if (isSourceMode() || page->isReadOnly())
      return;
    auto c = page->textCursor();
    if (code && c.currentTable())
      return;
    if (code && Markdown::code(c.block()))
      c = codeRange();
    c.beginEditBlock();
    if (code && !c.hasSelection() && !Markdown::code(c.block()) &&
        !c.block().text().isEmpty()) {
      c.movePosition(QTextCursor::EndOfBlock);
      c.insertBlock(Markdown::standardParagraphFormat(),
                    QTextCharFormat());
    }
    int start = c.selectionStart(), end = c.selectionEnd();
    auto first = page->document()->findBlock(start);
    bool turnOn =
        code ? !Markdown::code(first)
             : !first.blockFormat().intProperty(QTextFormat::BlockQuoteLevel);
    for (auto b = first; b.isValid() && b.position() <= end; b = b.next()) {
      QTextCursor line(b);
      auto f = b.blockFormat();
      if (code) {
        if (turnOn) {
          const Qt::Alignment alignment = f.hasProperty(QTextFormat::BlockAlignment)
                                               ? f.alignment()
                                               : Qt::Alignment();
          f = QTextBlockFormat();
          if (alignment != Qt::Alignment())
            f.setAlignment(alignment);
          codeAppearance(f);
          f.setProperty(QTextFormat::BlockCodeLanguage, lang);
          f.setProperty(QTextFormat::BlockCodeFence, QString("`"));
        } else {
          // Turning a code block back into body text restores the standard
          // paragraph spacing/line height, keeping its alignment.
          const bool hadAlignment = f.hasProperty(QTextFormat::BlockAlignment);
          const Qt::Alignment alignment = f.alignment();
          f = Markdown::standardParagraphFormat();
          if (hadAlignment)
            f.setAlignment(alignment);
        }
        QTextCharFormat cf;
        if (turnOn) {
          cf.setFontFamilies(
              {QFontDatabase::systemFont(QFontDatabase::FixedFont).family()});
          cf.setFontFixedPitch(true);
        }
        line.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        line.setCharFormat(cf);
        line.setBlockCharFormat(cf);
      } else {
        f.setProperty(QTextFormat::BlockQuoteLevel, turnOn ? 1 : 0);
        f.setLeftMargin(turnOn ? 30 : 0);
      }
      line.setBlockFormat(f);
    }
    // Recompute code group boundary spacing inside the same undo step so
    // toggling/splitting/merging adjacent code blocks never leaves stale
    // inner gaps or loses the standard outer spacing.
    for (const auto &change : normalizedCodeBlockChanges()) {
      QTextCursor fix(page->document());
      fix.setPosition(change.first);
      fix.setBlockFormat(change.second);
    }
    c.endEditBlock();
    if (code) {
      c.clearSelection();
      page->setTextCursor(c);
      if (c.block().text().isEmpty())
        page->setCurrentCharFormat(c.blockCharFormat());
      page->applyMonoSpacing();
    }
    updateContext();
    page->setFocus();
  }

void Editor::codeActions() {
    language = codeTools->addAction("语言：纯文本", this, [this] {
      auto c = codeRange();
      bool ok = false;
      QStringList list = {"纯文本",     "cpp",        "c",    "python", "java",
                          "javascript", "typescript", "rust", "go",     "sql",
                          "bash",       "json",       "html", "css"};
      auto old = c.blockFormat().stringProperty(QTextFormat::BlockCodeLanguage);
      if (!old.isEmpty() && !list.contains(old))
        list.prepend(old);
      auto lang =
          QInputDialog::getItem(this, "代码块", "语言", list,
                                qMax(0, int(list.indexOf(old))), true, &ok)
              .trimmed();
      if (!ok)
        return;
      QTextBlockFormat f;
      f.setProperty(QTextFormat::BlockCodeLanguage,
                    lang == "纯文本" ? QString("") : lang);
      c.beginEditBlock();
      c.mergeBlockFormat(f);
      for (const auto &change : normalizedCodeBlockChanges()) {
        QTextCursor fix(page->document());
        fix.setPosition(change.first);
        fix.setBlockFormat(change.second);
      }
      c.endEditBlock();
      updateContext();
    });
    codeTools->addAction("复制代码", this, [this] {
      QApplication::clipboard()->setText(
          codeRange().selectedText().replace(QChar::ParagraphSeparator, '\n'));
    });
    codeTools->addAction("退出代码块", this, &Editor::exitCode);
    codeTools->addAction("转为正文", this, [this] {
      if (QMessageBox::question(
              this, "转为正文",
              "将代码块内容变成普通正文？文字会保留，代码块格式会被取消。",
              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) !=
          QMessageBox::Yes)
        return;
      blockStyle(true);
    });
    codeTools->addAction("删除代码块", this, [this] {
      auto c = codeRange();
      const bool hadAlignment =
          c.blockFormat().hasProperty(QTextFormat::BlockAlignment);
      const Qt::Alignment alignment = c.blockFormat().alignment();
      c.beginEditBlock();
      c.removeSelectedText();
      auto paragraph = Markdown::standardParagraphFormat();
      if (hadAlignment)
        paragraph.setAlignment(alignment);
      c.setBlockFormat(paragraph);
      c.setBlockCharFormat(QTextCharFormat());
      if (c.block().next().isValid() &&
          !Markdown::code(c.block().next())) {
        auto next = c.block().next().blockFormat();
        c.deleteChar();
        c.setBlockFormat(next);
      }
      for (const auto &change : normalizedCodeBlockChanges()) {
        QTextCursor fix(page->document());
        fix.setPosition(change.first);
        fix.setBlockFormat(change.second);
      }
      c.endEditBlock();
      page->setTextCursor(c);
      page->setFocus();
      updateContext();
    });
  }

void Editor::task() {
    if (isSourceMode() || page->isReadOnly())
      return;
    auto c = page->textCursor();
    if (Markdown::code(c.block()))
      return;
    c.beginEditBlock();
    if (!c.currentList())
      c.createList(QTextListFormat::ListDisc);
    auto f = c.blockFormat();
    using Mark = QTextBlockFormat::MarkerType;
    f.setMarker(f.marker() == Mark::Unchecked ? Mark::Checked
                : f.marker() == Mark::Checked ? Mark::NoMarker
                                              : Mark::Unchecked);
    c.setBlockFormat(f);
    c.endEditBlock();
    applyListMarkerFonts();
    page->setFocus();
  }

void Editor::rememberInlineBase(QTextCharFormat &f) {
    if (f.hasProperty(InlineMeta::FamilySet))
      return;
    const bool hasFamily = f.hasProperty(QTextFormat::FontFamilies);
    f.setProperty(InlineMeta::FamilySet, hasFamily);
    f.setProperty(InlineMeta::Family,
                  hasFamily ? f.fontFamilies().toStringList().value(0) : QString());
    f.setProperty(InlineMeta::PointSize, ZoomMeta::basePointSize(f));
  }

bool Editor::restoreInlineBase(QTextCharFormat &f, double zoomFactor) {
    if (!f.hasProperty(InlineMeta::FamilySet))
      return false;
    if (f.property(InlineMeta::FamilySet).toBool()) {
      const QString family = f.property(InlineMeta::Family).toString();
      if (!family.isEmpty())
        f.setFontFamilies({family});
      else
        f.clearProperty(QTextFormat::FontFamilies);
    } else {
      f.clearProperty(QTextFormat::FontFamilies);
    }
    const double size = f.property(InlineMeta::PointSize).toDouble();
    ZoomMeta::setDisplayPointSize(f, size, zoomFactor);
    f.clearProperty(InlineMeta::FamilySet);
    f.clearProperty(InlineMeta::Family);
    f.clearProperty(InlineMeta::PointSize);
    return true;
  }

void Editor::setInlineCode(bool enable) {
    if (isSourceMode() || page->isReadOnly())
      return;
    auto original = page->textCursor();
    if (Markdown::code(original.block()))
      return;
    auto *doc = page->document();
    const double zoomFactor = ZoomMeta::factor(doc);
    int start = original.selectionStart(), end = original.selectionEnd();
    const QString fixedFamily =
        QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
    auto nearestNeighbor = [](const QTextBlock &b, int from, int to,
                              QTextCharFormat &neighbor) {
      bool found = false;
      int best = INT_MAX;
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        auto frag = it.fragment();
        auto cf = frag.charFormat();
        if (cf.fontFixedPitch() || Markdown::special(cf) ||
            frag.text().trimmed().isEmpty())
          continue;
        const int fragFrom = frag.position();
        const int fragTo = frag.position() + frag.length();
        const int dist = fragFrom >= to ? fragFrom - to
                         : fragTo <= from ? from - fragTo
                                          : 0;
        if (!found || dist < best) {
          found = true;
          best = dist;
          neighbor = cf;
        }
      }
      return found;
    };
    if (!original.hasSelection()) {
      if (enable) {
        auto f = original.charFormat();
        rememberInlineBase(f);
        f.setFontFixedPitch(true);
        f.setFontFamilies({fixedFamily});
        page->mergeCurrentCharFormat(f);
        updateContext();
        page->setFocus();
        return;
      }
      auto b = original.block();
      bool found = false;
      auto tryPos = [&](int pos) {
        if (pos < b.position() || pos >= b.position() + b.length() - 1)
          return;
        for (auto it = b.begin(); !it.atEnd(); ++it) {
          auto frag = it.fragment();
          if (frag.charFormat().fontFixedPitch() && pos >= frag.position() &&
              pos < frag.position() + frag.length()) {
            start = frag.position();
            end = frag.position() + frag.length();
            found = true;
            return;
          }
        }
      };
      tryPos(original.position());
      if (!found)
        tryPos(original.position() - 1);
      if (found) {
        // Derived CJK spacing splits one inline-code span into several
        // fragments. Expand to the whole contiguous fixed-pitch run so
        // exiting anywhere converts the complete span.
        bool grew = true;
        while (grew) {
          grew = false;
          for (auto it = b.begin(); !it.atEnd(); ++it) {
            const auto frag = it.fragment();
            if (!frag.charFormat().fontFixedPitch())
              continue;
            const int from = frag.position();
            const int to = from + frag.length();
            if (from <= end && to >= start &&
                (from < start || to > end)) {
              start = qMin(start, from);
              end = qMax(end, to);
              grew = true;
            }
          }
        }
      }
      if (!found) {
        // Empty inline code carries formatting only; clear the insertion
        // format so typing no longer stays in code style.
        if (!original.charFormat().fontFixedPitch())
          return;
        auto f = original.charFormat();
        f.clearProperty(QTextFormat::FontFixedPitch);
        if (!restoreInlineBase(f, zoomFactor)) {
          QTextCharFormat neighbor;
          if (nearestNeighbor(b, original.position(), original.position(),
                              neighbor)) {
            f = neighbor;
            f.clearProperty(QTextFormat::FontFixedPitch);
          } else {
            f.clearProperty(QTextFormat::FontFamilies);
            f.clearProperty(QTextFormat::FontPointSize);
            f.clearProperty(ZoomMeta::PointSize);
          }
        }
        QTextCursor c = original;
        c.setCharFormat(f);
        c.setBlockCharFormat(f);
        page->setTextCursor(c);
        page->setCurrentCharFormat(f);
        updateContext();
        page->setFocus();
        return;
      }
    }
    struct Change {
      int from, to;
      QTextCharFormat format;
    };
    QList<Change> changes;
    for (auto b = doc->findBlock(start); b.isValid() && b.position() < end;
         b = b.next()) {
      if (Markdown::code(b))
        continue;
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        auto frag = it.fragment();
        int from = qMax(start, frag.position());
        int to = qMin(end, frag.position() + frag.length());
        if (from >= to)
          continue;
        auto f = frag.charFormat();
        if (enable) {
          if (f.fontFixedPitch())
            continue;
          rememberInlineBase(f);
          f.setFontFixedPitch(true);
          f.setFontFamilies({fixedFamily});
        } else {
          if (!f.fontFixedPitch())
            continue;
          f.clearProperty(QTextFormat::FontFixedPitch);
          if (!restoreInlineBase(f, zoomFactor)) {
            QTextCharFormat neighbor;
            if (nearestNeighbor(b, from, to, neighbor)) {
              f = neighbor;
              f.clearProperty(QTextFormat::FontFixedPitch);
            } else {
              f.clearProperty(QTextFormat::FontFamilies);
              int level = b.blockFormat().headingLevel();
              if (level > 0) {
                f.clearProperty(QTextFormat::FontSizeAdjustment);
                ZoomMeta::setDisplayPointSize(f, headingSize(level),
                                              zoomFactor);
                f.setFontWeight(QFont::Bold);
              } else {
                f.clearProperty(QTextFormat::FontPointSize);
                f.clearProperty(ZoomMeta::PointSize);
              }
            }
          }
        }
        changes.append({from, to, f});
      }
    }
    QTextCursor edit(doc);
    edit.beginEditBlock();
    for (const auto &change : changes) {
      edit.setPosition(change.from);
      edit.setPosition(change.to, QTextCursor::KeepAnchor);
      edit.setCharFormat(change.format);
    }
    edit.endEditBlock();
    QTextCursor restored = page->textCursor();
    restored.setPosition(original.anchor());
    restored.setPosition(original.position(), QTextCursor::KeepAnchor);
    page->setTextCursor(restored);
    updateContext();
    page->setFocus();
  }

void Editor::toggleInlineCode() {
    if (isSourceMode() || page->isReadOnly() ||
        Markdown::code(page->textCursor().block()))
      return;
    setInlineCode(!hasInlineCode());
    page->applyMonoSpacing();
  }

void Editor::extraTools(QToolBar *bar) {
    bar->addAction(icon("M3 20L10 4h2l7 16M6 14h10M16 5h6M19 5v5"),
                   "字体和字号", this, [this] {
                     if (isSourceMode())
                       return;
                     formatting.fonts([this] { applyGlobal(); });
                     page->applyMonoSpacing();
                   });
    underline = new QAction(
        icon("M5 4v7a7 7 0 0 0 14 0V4M4 22h16"), "下划线", this);
    underline->setShortcut(QKeySequence::Underline);
    underline->setCheckable(true);
    bar->addAction(underline);
    connect(underline, &QAction::triggered, this, [this](bool on) {
      applyCharStyle(setUnderlineStyle, isUnderlineStyle, on);
    });
    for (bool highlight : {true, false})
      bar->addAction(
          icon(highlight ? "M5 15L17 3l4 4L9 19zM3 21h10"
                         : "M4 19l6-15h2l6 15M6 14h10M3 22h18"),
          highlight ? "高亮" : "文字颜色", this, [this, highlight] {
            if (isSourceMode())
              return;
            formatting.applyColor(highlight, Formatting::textColor(highlight),
                                  true);
          });
    bar->addAction(icon("M3 4h14M10 4v14M4 19L20 3M16 17l5 5M21 17l-5 5"),
                   "清除选中格式", this, [this] {
                     if (isSourceMode())
                       return;
                     formatting.changeSelection(
                         [](auto &f) { f = QTextCharFormat(); });
                   });
    bar->addSeparator();
    auto *quoteAction =
        bar->addAction(icon("M4 6h6v8l-5 5m-1-7h6M14 6h6v8l-5 5m-1-7h6"), "引用",
                       this, [this] {
                         if (isSourceMode())
                           applySourceLine(MarkdownEdit::LineStyle::Quote);
                         else
                           blockStyle(false);
                       });
    auto *taskAction = bar->addAction(
        icon("M4 4h16v16H4zM7 12l3 3 7-7"),
        "任务列表：待办 / 完成 / 普通列表", this, [this] {
          if (isSourceMode())
            applySourceLine(MarkdownEdit::LineStyle::TaskList);
          else
            task();
        });
    auto *inlineCode = bar->addAction(
        icon("M8 7l-5 5 5 5M16 7l5 5-5 5"), "行内代码", this, [this] {
          if (isSourceMode())
            toggleSourceInlineCode();
          else
            toggleInlineCode();
        });
    inlineCode->setToolTip("行内代码（再次点击或使用“退出行内代码”取消）");
    auto *code = bar->addAction(icon("M2 4h20v16H2zM6 8l4 4-4 4M13 16h5"),
                                "代码块", QKeySequence("Ctrl+Alt+C"), this,
                                [this] {
                                  if (isSourceMode())
                                    wrapSourceCodeFence();
                                  else
                                    blockStyle(true);
                                });
    auto *horizontalRule =
        bar->addAction(icon("M3 12h18"), "分隔线", this, [this] {
          if (isSourceMode()) {
            insertSourceBlock(QStringLiteral("---"), 3);
            return;
          }
          auto c = page->textCursor();
          c.insertHtml("<hr>");
          c.insertBlock(QTextBlockFormat(), QTextCharFormat());
          page->setTextCursor(c);
        });
    bar->addSeparator();
    auto *image =
        bar->addAction(icon("M3 4h18v16H3zM3 17l5-5 4 4 4-6 5 6M8 8h1"), "图片",
                       this, [this] {
                         if (isSourceMode()) {
                           insertSourceImage();
                           return;
                         }
                         formatting.picture();
                         page->fitLargeImages();
                       });
    image->setToolTip("插入图片（双击图片编辑尺寸）");
    auto *table =
        bar->addAction(icon("M3 4h18v16H3zM3 10h18M3 15h18M9 4v16M15 4v16"),
                       "表格", this, [this] {
                         if (isSourceMode()) {
                           insertSourceTable();
                           return;
                         }
                         formatting.table();
                       });
    editFormulaAction = bar->addAction(
        icon("M5 6h14M5 12h8M5 18h11M16 15l4 4M20 15l-4 4"), "编辑公式…", this,
        [this] { openFormulaEditorAtCursor(); });
    editFormulaAction->setToolTip("编辑光标所在公式 (Ctrl+Shift+E)");
    editFormulaAction->setShortcut(QKeySequence("Ctrl+Shift+E"));
    editTableAction = bar->addAction(
        icon("M3 4h18v16H3zM3 10h18M3 15h18M9 4v16M15 4v16M17 17l3 3"),
        "编辑表格…", this, [this] { openTableEditorAtCursor(); });
    editTableAction->setToolTip("编辑光标所在表格 (Ctrl+Shift+T)");
    editTableAction->setShortcut(QKeySequence("Ctrl+Shift+T"));
    sourceOnlyActions << editFormulaAction << editTableAction;
    for (auto *action :
         {quoteAction, taskAction, inlineCode, code, horizontalRule, image,
          table})
      sourceModeActions << action;
    for (auto *action :
         {code, image, table, editFormulaAction, editTableAction})
      if (auto *button =
              qobject_cast<QToolButton *>(bar->widgetForAction(action)))
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    for (QAction *action : sourceOnlyActions) {
      action->setVisible(false);
      action->setEnabled(false);
    }
    QStringList actions = {"上方插行", "下方插行", "左侧插列", "右侧插列",
                           "删行",     "删列",     "删除表格"};
    for (int i = 0; i < actions.size(); ++i)
      tableTools->addAction(actions[i], this, [this, i] {
        auto c = page->textCursor();
        auto *t = c.currentTable();
        if (!t)
          return;
        auto cell = t->cellAt(c);
        c.beginEditBlock();
        // Base the edit on the stored original widths, not the
        // possibly fitted display widths, so inserting or deleting
        // a column while fitted keeps the original scale.
        auto widths = Markdown::storedWidths(t);
        auto padding = qRound(t->format().cellPadding());
        bool erased = i == 6 || (i == 4 && t->rows() == 1) ||
                      (i == 5 && t->columns() == 1);
        if (widths.size() == t->columns()) {
          if (i == 2 || i == 3)
            widths.insert(cell.column() + i - 2, widths.value(cell.column()));
          if (i == 5)
            widths.removeAt(cell.column());
        }
        if (i < 2)
          t->insertRows(cell.row() + i, 1);
        else if (i < 4)
          t->insertColumns(cell.column() + i - 2, 1);
        else if (i == 4)
          t->removeRows(cell.row(), 1);
        else if (i == 5)
          t->removeColumns(cell.column(), 1);
        else
          t->removeRows(0, t->rows());
        if (!erased) {
          // The edited (pre-fit) widths become the new originals;
          // the table is then laid out at fitted display widths.
          Markdown::setOriginalConstraints(
              t, Markdown::constraintsFromWidths(widths, t->columns()));
          if (page->document()->textWidth() > 1)
            widths = Markdown::fitTableWidths(
                widths, qRound(page->document()->textWidth()));
          Markdown::layoutTable(t, widths, padding, page->palette().mid());
        }
        c.endEditBlock();
        page->setFocus();
        updateContext();
      });
    tableTools->addAction("尺寸", this, [this] { formatting.table(); });
    inlineTools->addAction("退出行内代码", this, [this] {
      setInlineCode(false);
      page->applyMonoSpacing();
    });
    codeActions();
    connect(page, &QTextEdit::cursorPositionChanged, this,
            &Editor::updateContext);
    connect(page, &QTextEdit::selectionChanged, this, &Editor::updateContext);
  }

void Editor::syncTools() {
    if (isSourceMode()) {
      const QString text = source->toPlainText();
      const QTextCursor cursor = source->textCursor();
      bold->setChecked(MarkdownEdit::inlineStyleActive(
          text, cursor.selectionStart(), cursor.selectionEnd(),
          QStringLiteral("**"), QStringLiteral("**")));
      italic->setChecked(MarkdownEdit::inlineStyleActive(
          text, cursor.selectionStart(), cursor.selectionEnd(),
          QStringLiteral("*"), QStringLiteral("*")));
      strike->setChecked(MarkdownEdit::inlineStyleActive(
          text, cursor.selectionStart(), cursor.selectionEnd(),
          QStringLiteral("~~"), QStringLiteral("~~")));
      if (underline)
        underline->setChecked(false);
      return;
    }
    bold->setChecked(selectionStyleActive(isBoldStyle));
    italic->setChecked(selectionStyleActive(isItalicStyle));
    strike->setChecked(selectionStyleActive(isStrikeStyle));
    if (underline)
      underline->setChecked(selectionStyleActive(isUnderlineStyle));
  }

void Editor::heading(int level) {
    if (isSourceMode() || page->isReadOnly())
      return;
    auto original = page->textCursor();
    auto c = original;
    const double zoomFactor = ZoomMeta::factor(page->document());
    c.beginEditBlock();
    QTextBlockFormat block;
    block.setHeadingLevel(level);
    c.mergeBlockFormat(block);
    if (!c.hasSelection())
      c.select(QTextCursor::BlockUnderCursor);
    const int start = c.selectionStart(), end = c.selectionEnd();
    const double preset = headingSize(level);
    auto presetFormat = [&] {
      QTextCharFormat f;
      ZoomMeta::setDisplayPointSize(f, preset, zoomFactor);
      f.setFontWeight(level ? QFont::Bold : QFont::Normal);
      if (level > 0)
        f.setProperty(InlineMeta::HeadingSize, true);
      else
        f.clearProperty(InlineMeta::HeadingSize);
      return f;
    };
    bool touched = false;
    auto *doc = page->document();
    for (auto b = doc->findBlock(start); b.isValid() && b.position() <= end;
         b = b.next()) {
      if (Markdown::code(b))
        continue;
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        auto frag = it.fragment();
        const int from = qMax(start, frag.position());
        const int to = qMin(end, frag.position() + frag.length());
        if (from >= to)
          continue;
        auto f = frag.charFormat();
        f.clearProperty(QTextFormat::FontSizeAdjustment);
        ZoomMeta::setDisplayPointSize(f, preset, zoomFactor);
        f.setFontWeight(level ? QFont::Bold : QFont::Normal);
        if (level > 0)
          f.setProperty(InlineMeta::HeadingSize, true);
        else
          f.clearProperty(InlineMeta::HeadingSize);
        QTextCursor fc(doc);
        fc.setPosition(from);
        fc.setPosition(to, QTextCursor::KeepAnchor);
        fc.setCharFormat(f);
        touched = true;
      }
      if (b.text().isEmpty()) {
        QTextCursor fc(b);
        fc.setBlockCharFormat(presetFormat());
        touched = true;
      }
    }
    if (!touched) {
      QTextCursor fc(doc);
      fc.setPosition(original.position());
      fc.mergeCharFormat(presetFormat());
    }
    c.endEditBlock();
    QTextCursor restored = page->textCursor();
    restored.setPosition(original.anchor());
    restored.setPosition(original.position(), QTextCursor::KeepAnchor);
    page->setTextCursor(restored);
    updateOutline();
    page->setFocus();
  }

void Editor::list(QTextListFormat::Style type) {
    if (isSourceMode() || page->isReadOnly())
      return;
    auto c = page->textCursor();
    c.beginEditBlock();
    if (auto *old = c.currentList(); old && old->format().style() == type) {
      const int end = c.selectionEnd();
      for (auto b = page->document()->findBlock(c.selectionStart());
           b.isValid() && b.position() <= end; b = b.next()) {
        QTextCursor line(b);
        auto f = line.blockFormat();
        f.setObjectIndex(-1);
        f.setIndent(0);
        line.setBlockFormat(f);
      }
    } else
      c.createList(type);
    c.endEditBlock();
    applyListMarkerFonts();
    page->applyListLayout();
    page->setFocus();
  }

QAction *Editor::toggle(const QString &name, QKeySequence key,
                  StyleChange change, StyleActive active,
                  const QString &open, const QString &close) {
    auto *action = tools->addAction(name);
    action->setShortcut(key);
    action->setCheckable(true);
    connect(action, &QAction::triggered, this,
            [this, change, active, open, close](bool on) {
              if (isSourceMode()) {
                applySourceInline(open, close);
                syncTools();
                return;
              }
              applyCharStyle(change, active, on);
            });
    return action;
  }

bool Editor::selectionStyleActive(StyleActive active) const {
    const QTextCursor cursor = page->textCursor();
    if (!cursor.hasSelection())
      return active(page->currentCharFormat());
    auto *doc = page->document();
    int firstRow = 0, rows = 0, firstColumn = 0, columns = 0;
    cursor.selectedTableCells(&firstRow, &rows, &firstColumn, &columns);
    const bool cells = rows > 0 && columns > 0 && cursor.currentTable();
    QTextTable *cellTable = cells ? cursor.currentTable() : nullptr;
    const int start = cursor.selectionStart(), end = cursor.selectionEnd();
    bool any = false, all = true;
    for (auto b = doc->begin(); b.isValid(); b = b.next()) {
      if (Markdown::code(b))
        continue;
      int clipFrom = b.position(), clipTo = b.position() + b.length();
      if (cells && cellTable) {
        if (QTextCursor(b).currentTable() != cellTable)
          continue;
        const QTextTableCell cell = cellTable->cellAt(b.position());
        if (!cell.isValid() || cell.row() < firstRow ||
            cell.row() >= firstRow + rows || cell.column() < firstColumn ||
            cell.column() >= firstColumn + columns)
          continue;
      } else {
        clipFrom = qMax(clipFrom, start);
        clipTo = qMin(clipTo, end);
        if (clipFrom >= clipTo)
          continue;
      }
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const auto frag = it.fragment();
        // Links/anchors, inline code and inline objects are protected
        // formatting targets, matching Formatting::changeSelection().
        if (Markdown::special(frag.charFormat()))
          continue;
        if (frag.position() + frag.length() <= clipFrom ||
            frag.position() >= clipTo)
          continue;
        any = true;
        if (!active(frag.charFormat()))
          all = false;
      }
    }
    return any && all;
  }

void Editor::applyCharStyle(StyleChange change, StyleActive active, bool on) {
    QTextCursor cursor = page->textCursor();
    if (isSourceMode() || page->isReadOnly())
      return;
    if (!cursor.hasSelection()) {
      QTextCharFormat format;
      change(format, on);
      page->mergeCurrentCharFormat(format);
      syncTools();
      page->setFocus();
      return;
    }
    auto *doc = page->document();
    int firstRow = 0, rows = 0, firstColumn = 0, columns = 0;
    cursor.selectedTableCells(&firstRow, &rows, &firstColumn, &columns);
    const bool cells = rows > 0 && columns > 0 && cursor.currentTable();
    QTextTable *cellTable = cells ? cursor.currentTable() : nullptr;
    const int start = cursor.selectionStart(), end = cursor.selectionEnd();
    struct Run {
      int from, to;
      QTextCharFormat format;
    };
    QList<Run> candidates;
    bool any = false, all = true;
    for (auto b = doc->begin(); b.isValid(); b = b.next()) {
      if (Markdown::code(b))
        continue;
      int clipFrom = b.position(), clipTo = b.position() + b.length();
      if (cells && cellTable) {
        if (QTextCursor(b).currentTable() != cellTable)
          continue;
        const QTextTableCell cell = cellTable->cellAt(b.position());
        if (!cell.isValid() || cell.row() < firstRow ||
            cell.row() >= firstRow + rows || cell.column() < firstColumn ||
            cell.column() >= firstColumn + columns)
          continue;
      } else {
        clipFrom = qMax(clipFrom, start);
        clipTo = qMin(clipTo, end);
        if (clipFrom >= clipTo)
          continue;
      }
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const auto frag = it.fragment();
        const auto format = frag.charFormat();
        // Links/anchors, inline code and inline objects are protected
        // formatting targets, matching Formatting::changeSelection().
        if (Markdown::special(format))
          continue;
        const int from = qMax(frag.position(), clipFrom);
        const int to = qMin(frag.position() + frag.length(), clipTo);
        if (from >= to)
          continue;
        any = true;
        if (!active(format))
          all = false;
        candidates.append({from, to, format});
      }
    }
    if (!any) {
      syncTools();
      return;
    }
    const bool target = !(any && all);
    QList<Run> runs;
    for (const auto &candidate : candidates) {
      QTextCharFormat updated = candidate.format;
      change(updated, target);
      if (updated != candidate.format)
        runs.append({candidate.from, candidate.to, updated});
    }
    if (!runs.isEmpty()) {
      QTextCursor edit(doc);
      edit.beginEditBlock();
      for (const auto &run : runs) {
        edit.setPosition(run.from);
        edit.setPosition(run.to, QTextCursor::KeepAnchor);
        edit.setCharFormat(run.format);
      }
      edit.endEditBlock();
    }
    syncTools();
    page->viewport()->update();
    page->setFocus();
  }

void Editor::openFormulaEditorAtCursor() {
  if (!source || source->isReadOnly() || !isSourceMode() || !externalMode)
    return;
  const QString oldText = source->toPlainText();
  const QTextCursor cursor = source->textCursor();
  MathSpan span;
  bool limited = false;
  if (!MarkdownMath::spanAt(oldText, cursor.selectionStart(),
                            cursor.selectionEnd(), &span, &limited)) {
    if (office)
      office->flashStatus(limited
                              ? QStringLiteral("公式数量超过扫描上限。")
                              : QStringLiteral("请将光标放在 $…$ 或 $$…$$ 公式内。"));
    return;
  }
  const double logicalBase = baseSize > 0.1 ? baseSize : 11.0;
  FormulaEditorDialog dialog(this, span.source, span.display,
                             externalPreviewBaseFont(logicalBase));
  if (dialog.exec() != QDialog::Accepted)
    return;
  const QString body = dialog.formulaSource();
  if (body == span.source)
    return;
  QTextCursor edit(source->document());
  edit.beginEditBlock();
  edit.setPosition(span.sourceStart);
  edit.setPosition(span.sourceEnd, QTextCursor::KeepAnchor);
  edit.insertText(body);
  edit.endEditBlock();
  QTextCursor result(source->document());
  result.setPosition(span.sourceStart);
  result.setPosition(span.sourceStart + int(body.size()),
                     QTextCursor::KeepAnchor);
  source->setTextCursor(result);
  source->ensureCursorVisible();
  source->setFocus();
}

bool Editor::openTableEditorAtCursor() {
  if (!source || source->isReadOnly() || !isSourceMode())
    return false;
  const QString oldText = source->toPlainText();
  const QTextCursor cursor = source->textCursor();
  MarkdownTable table;
  if (!MarkdownTableEdit::findTableAt(oldText, cursor.selectionStart(),
                                      cursor.selectionEnd(), &table))
    return false;
  if (table.hasExtraCells) {
    QMessageBox::information(
        this, QStringLiteral("编辑表格"),
        QStringLiteral("该表格的数据行包含多于表头的单元格，请先在源码中整理后再使用表格编辑器。"));
    return true;
  }
  const double logicalBase = baseSize > 0.1 ? baseSize : 11.0;
  TableEditorDialog dialog(this, table,
                           externalPreviewBaseFont(logicalBase),
                           externalMode ? externalRootDir : QString());
  if (dialog.exec() != QDialog::Accepted)
    return true;
  const QString newTable = dialog.markdownTable();
  const QString oldTable = oldText.mid(table.start, table.end - table.start);
  if (newTable == oldTable)
    return true;
  QString updated = oldText.left(table.start) + newTable + oldText.mid(table.end);
  const auto parsed = MarkdownTableEdit::parseTables(newTable);
  const int columns = parsed.isEmpty() || parsed.first().rows.isEmpty()
                          ? 0
                          : int(parsed.first().rows.first().size());
  if (columns > 0)
    updated = MarkdownTableEdit::updateMetadata(updated, table.ordinal, columns,
                                                dialog.columnOrigins());
  replaceSourceText(source, oldText, updated, table.start,
                    table.start + int(newTable.size()));
  return true;
}

void Editor::sourceTableInserted() {
  if (!isSourceMode() || !source)
    return;
  const QString text = source->toPlainText();
  const int cursorPosition = source->textCursor().position();
  if (!text.contains(QStringLiteral("<!--guidance-tables:")))
    return;
  MarkdownTable table;
  if (!MarkdownTableEdit::findTableAt(text, cursorPosition, cursorPosition,
                                      &table))
    return;
  const QString updated =
      MarkdownTableEdit::insertMetadataEntry(text, table.ordinal);
  if (updated == text)
    return;
  int prefix = 0;
  const int common = qMin(int(text.size()), int(updated.size()));
  while (prefix < common && text.at(prefix) == updated.at(prefix))
    ++prefix;
  int suffix = 0;
  while (suffix < common - prefix &&
         text.at(int(text.size()) - 1 - suffix) ==
             updated.at(int(updated.size()) - 1 - suffix))
    ++suffix;
  QTextCursor edit(source->document());
  edit.joinPreviousEditBlock();
  edit.setPosition(prefix);
  edit.setPosition(int(text.size()) - suffix, QTextCursor::KeepAnchor);
  edit.insertText(updated.mid(prefix, int(updated.size()) - prefix - suffix));
  edit.endEditBlock();
  QTextCursor result(source->document());
  result.setPosition(qBound(0, cursorPosition, int(updated.size())));
  source->setTextCursor(result);
  source->ensureCursorVisible();
  source->setFocus();
}

QString Editor::sourceImageMarkdown() {
  if (!isSourceMode() || !source)
    return {};
  const QString startDir = externalMode ? externalRootDir : dataDirectory();
  const QString file = QFileDialog::getOpenFileName(
      this, QStringLiteral("插入图片"), startDir,
      QStringLiteral("图片 (*.png *.jpg *.jpeg *.bmp *.gif *.webp)"));
  if (file.isEmpty())
    return {};
  QString alt = QFileInfo(file).completeBaseName().trimmed();
  alt.replace(QLatin1Char(']'), QStringLiteral("&#93;"));
  alt.replace(QLatin1Char('\n'), QLatin1Char(' '));
  if (!externalMode) {
    QImage image;
    if (!decodeBoundedImageFile(file, false, image) || image.isNull()) {
      QMessageBox::warning(this, QStringLiteral("插入图片"),
                           QStringLiteral("图片无法读取、尺寸超限或格式不受支持。"));
      return {};
    }
    const QString stored = storeImageAsset(image);
    if (stored.isEmpty()) {
      QMessageBox::warning(this, QStringLiteral("插入图片"),
                           QStringLiteral("无法保存图片到素材目录。"));
      return {};
    }
    return QStringLiteral("![%1](%2)")
        .arg(alt, Markdown::encodeMarkdownImageDestination(stored));
  }
  const QString root = QFileInfo(externalRootDir).canonicalFilePath();
  const QString target = QFileInfo(file).canonicalFilePath();
  const QString relative =
      root.isEmpty() || target.isEmpty()
          ? QString()
          : QDir(root).relativeFilePath(target);
  if (relative.isEmpty() || relative == QLatin1String(".") ||
      relative == QLatin1String("..") ||
      relative.startsWith(QStringLiteral("../")) ||
      QDir::isAbsolutePath(relative)) {
    QMessageBox::warning(
        this, QStringLiteral("插入图片"),
        QStringLiteral("外部 Markdown 只能引用该文档所在目录内的已有图片；"
                       "不会复制或写入其他文件。"));
    return {};
  }
  return QStringLiteral("![%1](%2)")
      .arg(alt, Markdown::encodeMarkdownImageDestination(relative));
}

void Editor::insertLink() {
    if (isSourceMode() || page->isReadOnly())
      return;
    auto c = page->textCursor();
    auto url = QInputDialog::getText(this, "插入链接", "网址").trimmed();
    if (url.isEmpty())
      return;
    auto old = page->currentCharFormat();
    QTextCharFormat f = old;
    f.setAnchor(true);
    f.setAnchorHref(url);
    f.setFontUnderline(true);
    f.setForeground(palette().link());
    c.insertText(c.hasSelection() ? c.selectedText() : url, f);
    page->setTextCursor(c);
    page->setCurrentCharFormat(old);
    page->setFocus();
  }

void Editor::applySourceInline(const QString &open, const QString &close) {
    if (!isSourceMode() || !source)
      return;
    const QString oldText = source->toPlainText();
    const QTextCursor cursor = source->textCursor();
    const auto result =
        MarkdownEdit::toggleInline(oldText, cursor.selectionStart(),
                                   cursor.selectionEnd(), open, close);
    replaceSourceText(source, oldText, result.text, result.selectionStart,
                      result.selectionEnd);
}

void Editor::applySourceLine(MarkdownEdit::LineStyle style) {
    if (!isSourceMode() || !source)
      return;
    const QString oldText = source->toPlainText();
    const QTextCursor cursor = source->textCursor();
    const auto result =
        MarkdownEdit::toggleLineStyle(oldText, cursor.selectionStart(),
                                      cursor.selectionEnd(), style);
    replaceSourceText(source, oldText, result.text, result.selectionStart,
                      result.selectionEnd);
}

void Editor::applySourceHeading(int level) {
    if (!isSourceMode()) {
      heading(level);
      return;
    }
    MarkdownEdit::LineStyle style = MarkdownEdit::LineStyle::Body;
    switch (level) {
    case 1:
      style = MarkdownEdit::LineStyle::Heading1;
      break;
    case 2:
      style = MarkdownEdit::LineStyle::Heading2;
      break;
    case 3:
      style = MarkdownEdit::LineStyle::Heading3;
      break;
    case 4:
      style = MarkdownEdit::LineStyle::Heading4;
      break;
    case 5:
      style = MarkdownEdit::LineStyle::Heading5;
      break;
    case 6:
      style = MarkdownEdit::LineStyle::Heading6;
      break;
    default:
      break;
    }
    applySourceLine(style);
}

void Editor::wrapSourceCodeFence() {
    if (!isSourceMode() || !source)
      return;
    const QString oldText = source->toPlainText();
    const QTextCursor cursor = source->textCursor();
    const auto result =
        MarkdownEdit::wrapCodeFence(oldText, cursor.selectionStart(),
                                    cursor.selectionEnd());
    replaceSourceText(source, oldText, result.text, result.selectionStart,
                      result.selectionEnd);
}

void Editor::toggleSourceInlineCode() {
    if (!isSourceMode() || !source)
      return;
    const QTextCursor cursor = source->textCursor();
    const QString selected =
        source->toPlainText().mid(cursor.selectionStart(),
                                  cursor.selectionEnd() -
                                      cursor.selectionStart());
    int longest = 0;
    int run = 0;
    for (const QChar ch : selected) {
      if (ch == QLatin1Char('`')) {
        ++run;
        longest = qMax(longest, run);
      } else {
        run = 0;
      }
    }
    const QString marker(qMax(1, longest + 1), QLatin1Char('`'));
    applySourceInline(marker, marker);
}

void Editor::insertSourceLink() {
    if (!isSourceMode() || !source)
      return;
    const QTextCursor cursor = source->textCursor();
    const bool hadSelection = cursor.hasSelection();
    QString url = QInputDialog::getText(source, QStringLiteral("插入链接"),
                                        QStringLiteral("网址"))
                      .trimmed();
    if (url.isEmpty())
      return;
    url.replace(QLatin1Char('\r'), QLatin1Char(' '));
    url.replace(QLatin1Char('\n'), QLatin1Char(' '));
    url.replace(QLatin1Char(' '), QStringLiteral("%20"));
    url.replace(QLatin1Char('('), QStringLiteral("%28"));
    url.replace(QLatin1Char(')'), QStringLiteral("%29"));
    url.replace(QLatin1Char('<'), QStringLiteral("%3C"));
    url.replace(QLatin1Char('>'), QStringLiteral("%3E"));
    url.replace(QLatin1Char('\\'), QStringLiteral("%5C"));
    const QString oldText = source->toPlainText();
    const int start = cursor.selectionStart();
    const int end = cursor.selectionEnd();
    if (hadSelection) {
      QString selected = oldText.mid(start, end - start);
      selected.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
      selected.replace(QLatin1Char('['), QStringLiteral("\\["));
      selected.replace(QLatin1Char(']'), QStringLiteral("\\]"));
      const QString newText = oldText.left(start) + QLatin1Char('[') +
                              selected + QStringLiteral("](") + url +
                              QLatin1Char(')') + oldText.mid(end);
      const int linkStart = start + 1;
      replaceSourceText(source, oldText, newText, linkStart,
                        linkStart + int(selected.size()));
      return;
    }
    const QString placeholder = QStringLiteral("链接文本");
    const QString insertion = QLatin1Char('[') + placeholder +
                              QStringLiteral("](") + url + QLatin1Char(')');
    const QString newText = oldText.left(start) + insertion + oldText.mid(start);
    replaceSourceText(source, oldText, newText, start + 1,
                      start + 1 + int(placeholder.size()));
}

void Editor::insertSourceBlock(const QString &block, int cursorOffsetInBlock) {
    if (!isSourceMode() || !source)
      return;
    const QString oldText = source->toPlainText();
    QTextCursor cursor = source->textCursor();
    int position = cursor.selectionStart();
    const int metadataStart =
        MarkdownTableEdit::trailingMetadataStart(oldText);
    if (metadataStart >= 0 && position > metadataStart)
      position = metadataStart;
    const QString before = oldText.left(position);
    const QString after = oldText.mid(position);
    const QString prefix =
        before.isEmpty() ? QString()
        : before.endsWith(QStringLiteral("\n\n"))
            ? QString()
        : before.endsWith(QLatin1Char('\n')) ? QStringLiteral("\n")
                                             : QStringLiteral("\n\n");
    const QString suffix =
        after.isEmpty() ? QString()
        : after.startsWith(QStringLiteral("\n\n"))
            ? QString()
        : after.startsWith(QLatin1Char('\n')) ? QStringLiteral("\n")
                                              : QStringLiteral("\n\n");
    const QString newText = before + prefix + block + suffix + after;
    const int cursorPosition =
        int(before.size() + prefix.size()) +
        qBound(0, cursorOffsetInBlock, int(block.size()));
    replaceSourceText(source, oldText, newText, cursorPosition, cursorPosition);
}

void Editor::insertSourceTable() {
    if (!isSourceMode() || !source)
      return;
    if (openTableEditorAtCursor())
      return;
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("插入表格"));
    auto *form = new QFormLayout(&dialog);
    auto *rows = new QSpinBox(&dialog);
    rows->setRange(1, 500);
    rows->setValue(3);
    auto *columns = new QSpinBox(&dialog);
    columns->setRange(1, 50);
    columns->setValue(3);
    form->addRow(QStringLiteral("行数（含表头）"), rows);
    form->addRow(QStringLiteral("列数"), columns);
    auto *buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog,
                     &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog,
                     &QDialog::reject);
    form->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted)
      return;
    const QString table =
        MarkdownEdit::markdownTable(rows->value(), columns->value());
    const int firstCellOffset = 2; // after "| "
    insertSourceBlock(table, firstCellOffset);
    sourceTableInserted();
  }

void Editor::insertSourceImage() {
    if (!isSourceMode() || !source)
      return;
    const QString imageMarkdown = sourceImageMarkdown();
    if (!imageMarkdown.isEmpty())
      insertSourceBlock(imageMarkdown, int(imageMarkdown.size()));
  }

void Editor::followLink(const QString &href) {
    if (linkOpened)
      linkOpened(href);
    else
      openExternalUrl(href);
  }

bool Editor::eventFilter(QObject *object, QEvent *event) {
    if (object == page->viewport() && event->type() == QEvent::Resize)
      scheduleFormulaViewportRefresh();
    if (object == page && externalMode &&
        (event->type() == QEvent::DevicePixelRatioChange ||
         event->type() == QEvent::ScreenChangeInternal) &&
        !formulaRasterRefreshPending) {
      formulaRasterRefreshPending = true;
      QTimer::singleShot(0, this, [this] {
        formulaRasterRefreshPending = false;
        refreshPreviewFormulaRasters();
      });
    }
    if (object == source->viewport() &&
        event->type() == QEvent::MouseButtonDblClick && isSourceMode() &&
        externalMode && !source->isReadOnly()) {
      const QPoint pos =
          static_cast<QMouseEvent *>(event)->position().toPoint();
      const QTextCursor clicked = source->cursorForPosition(pos);
      MathSpan span;
      if (MarkdownMath::spanAt(source->toPlainText(), clicked.position(),
                               clicked.position(), &span)) {
        QTextCursor at = clicked;
        at.setPosition(qBound(span.start, clicked.position(), span.end));
        source->setTextCursor(at);
        openFormulaEditorAtCursor();
        return true;
      }
    }
    if (object == page->viewport() &&
        event->type() == QEvent::MouseButtonDblClick && externalMode &&
        !isSourceMode()) {
      auto *mouse = static_cast<QMouseEvent *>(event);
      if (mouse->button() == Qt::LeftButton &&
          !mouse->modifiers().testFlag(Qt::ControlModifier)) {
        navigatePreviewToSource(mouse->position().toPoint());
        return true;
      }
    }
    if (object == page->viewport() &&
        event->type() == QEvent::MouseButtonDblClick &&
        !externalMode && !page->isReadOnly()) {
      auto c = page->cursorForPosition(
          static_cast<QMouseEvent *>(event)->position().toPoint());
      if (c.charFormat().isImageFormat() && !c.atBlockStart())
        c.movePosition(QTextCursor::PreviousCharacter, QTextCursor::KeepAnchor);
      else
        c.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
      if (c.hasSelection() && c.charFormat().isImageFormat()) {
        formatting.picture({}, c);
        page->fitLargeImages();
        return true;
      }
    }
    if ((object == page || object == page->viewport() ||
         object == source->viewport()) &&
        event->type() == QEvent::Wheel) {
      auto *wheel = static_cast<QWheelEvent *>(event);
      if (wheel->modifiers().testFlag(Qt::ControlModifier)) {
        int delta = wheel->angleDelta().y();
        if (delta == 0)
          delta = wheel->pixelDelta().y();
        wheelDelta += delta;
        const int count = wheelDelta / 120;
        wheelDelta %= 120;
        if (count != 0)
          zoom(zoomSteps + count);
        wheel->accept();
        return true;
      }
      // An ordinary wheel cancels any partial Ctrl+wheel notch.
      wheelDelta = 0;
    }
    const bool pageViewport = object == page->viewport();
    const bool sourceViewport = object == source->viewport();
    if ((pageViewport || sourceViewport) &&
        (event->type() == QEvent::MouseButtonPress ||
         event->type() == QEvent::MouseButtonRelease)) {
      auto *mouse = static_cast<QMouseEvent *>(event);
      if (mouse->button() == Qt::LeftButton) {
        const QPoint pos = mouse->position().toPoint();
        QString href;
        if (pageViewport)
          href = page->anchorAt(pos);
        else {
          const QTextCursor c = source->cursorForPosition(pos);
          href = source->getMarkdownUrlAtPosition(c.block().text(),
                                                  c.positionInBlock());
        }
        const bool ctrl = mouse->modifiers().testFlag(Qt::ControlModifier);
        if (event->type() == QEvent::MouseButtonPress) {
          pressedLinkHref =
              ctrl && !href.isEmpty() ? href : QString();
          pressedLinkInSource = sourceViewport;
          if (!pressedLinkHref.isEmpty()) {
            pressedLinkPoint = mouse->globalPosition();
            return true;
          }
        } else if (!pressedLinkHref.isEmpty() &&
                   pressedLinkInSource == sourceViewport) {
          const QString pressed = pressedLinkHref;
          const QPointF pressedAt = pressedLinkPoint;
          pressedLinkHref.clear();
          pressedLinkInSource = false;
          const bool dragged =
              (mouse->globalPosition() - pressedAt).manhattanLength() >= 3.0;
          if (ctrl && !dragged && href == pressed)
            followLink(pressed);
          return true;
        }
      }
    }
    // Read-only previews must not run the rich editor's markdown auto-format
    // shortcuts (space after #, -, etc.) or edit commands.
    if (object == page && (externalMode || page->isReadOnly()))
      return false;
    if (object != page || event->type() != QEvent::KeyPress)
      return false;
    auto *key = static_cast<QKeyEvent *>(event);
    if (Markdown::code(page->textCursor().block())) {
      if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) &&
          key->modifiers().testFlag(Qt::ControlModifier)) {
        exitCode();
        return true;
      }
      return false;
    }
    if (key->key() != Qt::Key_Space || key->modifiers() != Qt::NoModifier)
      return false;
    auto c = page->textCursor();
    if (c.hasSelection() || !c.atBlockEnd() || c.currentList())
      return false;
    QString prefix = c.block().text();
    static const QRegularExpression fence("^```([\\w+#.-]*)$");
    auto m = fence.match(prefix);
    if (m.hasMatch()) {
      c.movePosition(QTextCursor::StartOfBlock, QTextCursor::KeepAnchor);
      c.removeSelectedText();
      page->setTextCursor(c);
      blockStyle(true, m.captured(1));
      return true;
    }
    if (prefix == "-" || prefix == "*" || prefix == "1." || prefix == "#" ||
        prefix == "##" || prefix == "###") {
      c.beginEditBlock();
      c.movePosition(QTextCursor::StartOfBlock, QTextCursor::KeepAnchor);
      c.removeSelectedText();
      page->setTextCursor(c);
      if (prefix.startsWith('#'))
        heading(prefix.size());
      else
        list(prefix == "1." ? QTextListFormat::ListDecimal
                            : QTextListFormat::ListDisc);
      c.endEditBlock();
      return true;
    }
    return false;
  }

void Editor::setupFileActions(std::function<void()> create,
                        std::function<void()> save) {
    office->newEntry = create;
    office->save = save;
  }

QMenuBar *Editor::takeMenuBar() {
    QMenuBar *bar = office->menuWidget();
    office->setParent(this);
    office->hide();
    return bar;
  }

void Editor::setupResetLayout(std::function<void()> reset) {
    office->resetLayout = std::move(reset);
  }

void Editor::setupDataLocation(std::function<bool(const QString &)> choose) {
    office->chooseDataLocation = std::move(choose);
  }

void Editor::resetLayoutState() {
    if (office->navAction)
      office->navAction->setChecked(false);
    navPane->setVisible(false);
  }

QList<QToolBar *> Editor::toolbars() const { return office->toolbars(); }

QList<QToolBar *> Editor::contextToolbars() const {
    return office->contextToolbars();
  }

void Editor::syncToolbarChecks() { office->syncToolbarChecks(); }

void Editor::matchMenuBarStyle() { office->matchMenuBarStyle(); }

void Editor::refreshContext() { updateContext(); }

Editor::Editor() {
    office = new Office(page, &formatting);
    setFrameShape(QFrame::StyledPanel);
    setFrameShadow(QFrame::Sunken);
    QFont codeFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    codeFont.setFixedPitch(true);
    codeFont.setStyleHint(QFont::Monospace);
    source->setFont(codeFont);
    source->document()->setDefaultFont(codeFont);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    tools->setIconSize({17, 17});
    tools->setToolButtonStyle(Qt::ToolButtonIconOnly);
    auto *bar = new QToolBar;
    auto *smaller = new QToolButton;
    auto *larger = new QToolButton;
    smaller->setIcon(icon("M5 12h14"));
    larger->setIcon(icon("M5 12h14M12 5v14"));
    smaller->setToolTip("缩小 (Ctrl+-)");
    larger->setToolTip("放大 (Ctrl++)");
    scale->setToolTip("恢复默认大小 (Ctrl+0)");
    scale->setText("100%");
    for (auto *button : {smaller, scale, larger}) {
      button->setAutoRaise(true);
      button->setFocusPolicy(Qt::NoFocus);
      button->setFixedHeight(22);
      bar->addWidget(button);
    }
    connect(smaller, &QToolButton::clicked, this,
            [this] { zoom(zoomSteps - 1); });
    connect(larger, &QToolButton::clicked, this,
            [this] { zoom(zoomSteps + 1); });
    connect(scale, &QToolButton::clicked, this, [this] { zoom(0); });
    addAction("放大", QKeySequence("Ctrl++"), larger, &QToolButton::click)
        ->setShortcuts({QKeySequence("Ctrl++"), QKeySequence("Ctrl+=")});
    addAction("缩小", QKeySequence("Ctrl+-"), smaller, &QToolButton::click);
    addAction("恢复默认大小", QKeySequence("Ctrl+0"), scale,
              &QToolButton::click);
    auto *mode = new QToolButton;
    modeButton = mode;
    mode->setAutoRaise(true);
    mode->setIcon(icon("M7 6l-6 6 6 6M17 6l6 6-6 6M14 3l-4 18"));
    mode->setToolTip("源码");
    mode->setCheckable(true);
    bar->addWidget(mode);
    auto *extra = new QToolBar;
    sourceExtraTools = extra;
    extra->setIconSize(tools->iconSize());
    extraTools(extra);
    for (auto *context : {tableTools, codeTools, inlineTools}) {
      context->setToolButtonStyle(Qt::ToolButtonTextOnly);
      context->hide();
    }
    page->insertPicture = [this](QImage image) {
      formatting.picture(image);
      page->fitLargeImages();
    };
    // Paste notices go to the status line, never a modal dialog:
    // pasting must not interrupt the input flow.
    page->droppedPasteImages = [this](int count) {
      office->flashStatus(
          QStringLiteral("粘贴：有 %1 张图片未保存到素材目录，已丢弃%2")
              .arg(count)
              .arg(preferences().value(PreferenceKey::kCopyPastedImages, PreferenceDefault::kCopyPastedImages).toBool()
                       ? QString()
                       : QStringLiteral("（可在「视图」开启粘贴保存内嵌图"
                                        "片后重试）")));
    };
    page->pasteTooLarge = [this] {
      office->flashStatus(
          QStringLiteral("粘贴内容过大，已取消粘贴。"));
    };
    page->enforceListMarkerFonts = [this](const QTextBlock &onlyBlock) {
      applyListMarkerFonts(onlyBlock);
    };
    applyGlobal();
    auto *line = new QFrame;
    line->setFrameShape(QFrame::HLine);
    line->setFrameShadow(QFrame::Sunken);
    layout->addWidget(line);
    auto addSourceShortcut = [this](const QKeySequence &key,
                                    std::function<void()> fn) {
      auto *shortcut = new QShortcut(key, source);
      shortcut->setContext(Qt::WidgetWithChildrenShortcut);
      connect(shortcut, &QShortcut::activated, this, std::move(fn));
    };
    addSourceShortcut(QKeySequence("Ctrl+Shift+8"), [this] {
      applySourceLine(MarkdownEdit::LineStyle::UnorderedList);
    });
    addSourceShortcut(QKeySequence("Ctrl+Shift+7"), [this] {
      applySourceLine(MarkdownEdit::LineStyle::OrderedList);
    });
    addSourceShortcut(QKeySequence("Ctrl+Shift+Q"), [this] {
      applySourceLine(MarkdownEdit::LineStyle::Quote);
    });
    addSourceShortcut(QKeySequence("Ctrl+`"),
                      [this] { toggleSourceInlineCode(); });
    auto *navLayout = new QVBoxLayout(navPane);
    navLayout->setContentsMargins(4, 4, 4, 4);
    auto *navTitle = new QLabel("导航");
    QFont navFont = navTitle->font();
    navFont.setBold(true);
    navTitle->setFont(navFont);
    navLayout->addWidget(navTitle);
    navLayout->addWidget(outline, 1);
    navPane->setMinimumWidth(160);
    navPane->setMaximumWidth(210);
    auto *body = new QHBoxLayout;
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);
    body->addWidget(navPane);
    body->addWidget(pages, 1);
    layout->addLayout(body, 1);
    pages->addWidget(page);
    pages->addWidget(source);
    setFocusProxy(page);
    page->installEventFilter(this);
    page->viewport()->installEventFilter(this);
    source->viewport()->installEventFilter(this);
    tools->addSeparator();
    bold = toggle("加粗", QKeySequence::Bold, setBoldStyle, isBoldStyle,
                  QStringLiteral("**"), QStringLiteral("**"));
    italic = toggle("斜体", QKeySequence::Italic, setItalicStyle, isItalicStyle,
                    QStringLiteral("*"), QStringLiteral("*"));
    strike = toggle("删除线", QKeySequence("Ctrl+Shift+X"), setStrikeStyle,
                    isStrikeStyle, QStringLiteral("~~"), QStringLiteral("~~"));
    sourceModeActions << bold << italic << strike;
    bold->setIcon(icon("M6 4h7a4 4 0 010 8H6zM6 12h8a4 4 0 010 8H6zM7 4v16"));
    italic->setIcon(icon("M11 4h9M4 20h9M15 4L9 20"));
    strike->setIcon(
        icon("M18 7c0-5-12-5-12 0 0 2 2 3 5 4M17 15c3 6-10 8-12 2M3 12h18"));
    linkAction = tools->addAction(
        icon("M9 5H7a5 5 0 000 10h3M15 5h2a5 5 0 010 10h-3M7 10h10"), "链接",
        QKeySequence("Ctrl+K"), this, [this] {
          if (isSourceMode())
            insertSourceLink();
          else
            insertLink();
        });
    sourceModeActions << linkAction;
    tools->addSeparator();
    auto *unordered = tools->addAction(
        icon("M9 5h12M9 12h12M9 19h12M3 5h1M3 12h1M3 19h1"), "无序列表", this,
        [this] {
          if (isSourceMode())
            applySourceLine(MarkdownEdit::LineStyle::UnorderedList);
          else
            list(QTextListFormat::ListDisc);
        });
    auto *ordered = tools->addAction(
        icon("M10 6h11M10 17h11M3 4l2-1v6M3 15c1-3 6-1 3 2l-3 3h4"), "有序列表",
        this, [this] {
          if (isSourceMode())
            applySourceLine(MarkdownEdit::LineStyle::OrderedList);
          else
            list(QTextListFormat::ListDecimal);
        });
    sourceModeActions << unordered << ordered;
    tools->addSeparator();
    auto *undo = tools->addAction(icon("M4 11l5-5M4 11l5 5M4 11h11q6 0 6 7"),
                                  "撤销", page, &QTextEdit::undo);
    auto *redo =
        tools->addAction(icon("M20 11l-5-5M20 11l-5 5M20 11H9q-6 0-6 7"),
                         "重做", page, &QTextEdit::redo);
    undoAction = undo;
    redoAction = redo;
    undo->setEnabled(false);
    redo->setEnabled(false);
    connect(page, &QTextEdit::undoAvailable, this, [this](bool available) {
      if (undoAction && pages->currentWidget() == page && !externalMode)
        undoAction->setEnabled(available);
    });
    connect(page, &QTextEdit::redoAvailable, this, [this](bool available) {
      if (redoAction && pages->currentWidget() == page && !externalMode)
        redoAction->setEnabled(available);
    });
    connect(page, &QTextEdit::currentCharFormatChanged, this,
            &Editor::syncTools);
    connect(page, &QTextEdit::cursorPositionChanged, this, &Editor::syncTools);
    connect(source, &QPlainTextEdit::cursorPositionChanged, this,
            &Editor::syncTools);
    connect(source, &QPlainTextEdit::selectionChanged, this, &Editor::syncTools);
    connect(source, &QPlainTextEdit::textChanged, this, &Editor::syncTools);
    serializeTimer.setSingleShot(true);
    serializeTimer.setInterval(kSerializeDebounceMs);
    connect(&serializeTimer, &QTimer::timeout, this,
            [this] { flushPendingEdits(); });
    formulaApplyTimer.setSingleShot(true);
    connect(&formulaApplyTimer, &QTimer::timeout, this,
            [this] { flushExternalFormulaResults(formulaRenderGeneration); });
    formulaViewportTimer.setSingleShot(true);
    connect(&formulaViewportTimer, &QTimer::timeout, this,
            [this] {
              scheduleExternalPreviewFormulaRender(formulaRenderGeneration);
            });
    formulaScrollIdleTimer.setSingleShot(true);
    connect(&formulaScrollIdleTimer, &QTimer::timeout, this, [this] {
      if (externalMode && !isSourceMode() && formulaRenderPending &&
          !pendingFormulaResults.isEmpty() && !formulaApplyTimer.isActive() &&
          pages->currentWidget() == page)
        formulaApplyTimer.start(0);
    });
    formulaProgressShowTimer.setSingleShot(true);
    connect(&formulaProgressShowTimer, &QTimer::timeout, this, [this] {
      if (!formulaProgress || !externalMode || isSourceMode() ||
          !formulaRenderPending || !formulaBatchActive)
        return;
      formulaProgress->show();
      formulaProgress->raise();
    });
    formulaWorkerIdleTimer.setSingleShot(true);
    connect(&formulaWorkerIdleTimer, &QTimer::timeout, this,
            [] { FormulaRenderer::releaseIdleWorkers(); });
    connect(page->verticalScrollBar(), &QScrollBar::valueChanged, this,
            [this](int) {
              if (externalMode && !loading && !isSourceMode() &&
                  pages->currentWidget() == page)
                formulaScrollIdleTimer.start(kFormulaScrollSettleMs);
              scheduleFormulaViewportRefresh();
            });
    connect(page, &QTextEdit::textChanged, this, [this] {
      if (loading || externalMode || page->isApplyingDerivedState() ||
          pages->currentWidget() != page)
        return;
      serializePending = true;
      serializeTimer.start();
    });
    connect(source, &QMarkdownTextEdit::textChanged, this, [this] {
      if (loading || pages->currentWidget() != source)
        return;
      serializePending = true;
      serializeTimer.start();
    });
    // Route source-mode link clicks through the same scheme allowlist;
    // paired Ctrl-click handling above opens them. This receiver stays
    // connected so the vendored fallback never calls openUrl directly.
    connect(source, &QMarkdownTextEdit::urlClicked, this,
            [](const QString &) {});
    connect(mode, &QToolButton::toggled, this,
            [this](bool raw) { showSource(raw); });
    outlineTimer.setSingleShot(true);
    connect(&outlineTimer, &QTimer::timeout, this, &Editor::updateOutline);
    connect(page->document(), &QTextDocument::contentsChanged, this, [this] {
      if (!loading)
        outlineTimer.start(kOutlineDebounceMs);
    });
    connect(outline, &QListWidget::itemClicked, this,
            [this](QListWidgetItem *item) { goToHeading(item); });
    connect(outline, &QListWidget::itemActivated, this,
            [this](QListWidgetItem *item) { goToHeading(item); });
    office->activeDocument = [this] { return activeDocument(); };
    office->activeCursor = [this] { return activeCursor(); };
    office->setActiveCursor = [this](const QTextCursor &cursor) {
      setActiveCursor(cursor);
    };
    office->focusActiveEditor = [this] { focusActiveEditor(); };
    office->activeReadOnly = [this] {
      return externalMode && !isSourceMode();
    };
    office->navigation = [this](bool on) { navPane->setVisible(on); };
    office->openFontOptions = [this] {
      formatting.fonts([this] { applyGlobal(); });
      page->applyMonoSpacing();
    };
    office->openPreviewFontOptions = [this] {
      formatting.previewFonts([this] { previewFontChanged(); });
    };
    office->openSourceFontOptions = [this] {
      formatting.sourceFonts([this] { sourceFontChanged(); });
    };
    office->activeScriptFonts = [this] {
      return defaultScriptFonts(externalMode && !isSourceMode());
    };
    office->externalMarkdown = [this] { return externalMode; };
    office->externalOutputDocument = [this](
        QTextDocument *out, QString *notice,
        const ExternalMarkdownExportStyle *style) {
      return prepareExternalOutputDocument(out, notice, style);
    };
    office->setMarginPreset = [this](int index) {
      preferences().setValue(PreferenceKey::kEditorMarginPreset, index);
      preferences().sync();
      applyMarginPreset();
    };
    office->editMarginPresets = [this] { customizeMarginPresets(); };
    office->setFitLargeImages = [this](bool on) { page->setFitLargeImages(on); };
    office->configureUndoLimit = [this] { configureUndoLimit(); };
    office->copyRich = [this] { page->copyRich(); };
    office->copyPlain = [this] { page->copyPlain(); };
    office->pasteRich = [this] { page->pasteRich(); };
    office->pastePlain = [this] { page->pastePlain(); };
    office->cursorBlink = [this](bool on) { setCursorBlink(on); };
    office->blockCursor = [this](bool on) {
      preferences().setValue(PreferenceKey::kBlockCursor, on);
      applyCursorOptions();
    };
    office->build(layout, tools, extra, tableTools, codeTools, inlineTools,
                  mode, bar, [this](int level) { applySourceHeading(level); });
    // The source editor drives the same status-line sync as the
    // rich page (Office::sync follows the visible document).
    connect(source, &QPlainTextEdit::cursorPositionChanged, office,
            &Office::sync);
    connect(source, &QPlainTextEdit::selectionChanged, office, &Office::sync);
    connect(source, &QPlainTextEdit::textChanged, office, &Office::sync);
    navPane->setVisible(office->navAction && office->navAction->isChecked());
    applyCursorBlink(preferences().value(PreferenceKey::kCursorBlink, PreferenceDefault::kCursorBlink).toBool());
    applyCursorOptions();
    applyMarginPreset();
    connect(page->document(), &QTextDocument::undoCommandAdded, this,
            [this] { trimUndoStacks(); });
    connect(source->document(), &QTextDocument::undoCommandAdded, this,
            [this] { trimUndoStacks(); });
    trimUndoStacks();
    updateOutline();
  }

Editor::~Editor() {
    cancelExternalFormulaRender();
    formulaWorkerIdleTimer.stop();
    // Destruction is the one point where the preview's warm worker heaps
    // should be released immediately rather than after the idle delay.
    FormulaRenderer::releaseIdleWorkers();
    if (!office || office->parent())
      return;
    // A standalone Editor (tests/embedding) never hands its toolbars to
    // a MainWindow, so delete the toolbars and controller it still owns.
    QList<QToolBar *> orphanBars;
    for (auto *bar : office->toolbars())
      if (bar && !bar->parent())
        orphanBars << bar;
    delete office;
    office = nullptr;
    qDeleteAll(orphanBars);
  }

bool Editor::isSourceMode() const {
    return pages && pages->currentWidget() == source;
  }

void Editor::setSourceMode(bool raw) {
    if (modeButton && modeButton->isChecked() != raw) {
      QSignalBlocker block(modeButton);
      modeButton->setChecked(raw);
    }
    if (isSourceMode() == raw)
      return;
    showSource(raw);
  }

QTextDocument *Editor::activeDocument() const {
    return isSourceMode() ? source->document() : page->document();
  }

QTextCursor Editor::activeCursor() const {
    return isSourceMode() ? source->textCursor() : page->textCursor();
  }

void Editor::setActiveCursor(const QTextCursor &cursor) {
    if (cursor.isNull() || cursor.document() != activeDocument())
      return;
    if (isSourceMode()) {
      source->setTextCursor(cursor);
      source->centerCursor();
    } else {
      page->setTextCursor(cursor);
      page->ensureCursorVisible();
    }
  }

void Editor::focusActiveEditor() {
    if (auto *widget = pages->currentWidget())
      widget->setFocus();
  }

Office *Editor::officeWidget() const { return office; }

bool Editor::flushPendingEdits() {
    if (!serializePending || loading)
      return false;
    serializePending = false;
    serializeTimer.stop();
    if (externalMode) {
      markdown = source->toPlainText();
      html.clear();
      richReady = false;
      if (externalEdited)
        externalEdited(markdown);
      return true;
    }
    if (pages->currentWidget() == source) {
      markdown = source->toPlainText();
      html.clear();
    } else {
      markdown = Markdown::write(page->document());
      html = RichDocument::write(page->document());
      renderedMarkdown = markdown;
      richReady = true;
    }
    if (edited)
      edited(markdown, html);
    return true;
  }

void Editor::applyOutputScriptFonts(QTextDocument *doc,
                                    const QStringList &primary,
                                    const QString &english) {
  if (!doc || (primary.isEmpty() && english.isEmpty()))
    return;
  struct Change {
    int from = 0, to = 0;
    QTextCharFormat format;
  };
  QList<Change> changes;
  for (auto b = doc->begin(); b.isValid(); b = b.next()) {
    if (Markdown::code(b))
      continue;
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      const auto frag = it.fragment();
      const auto f = frag.charFormat();
      if (f.isImageFormat() || Markdown::special(f) ||
          f.hasProperty(PreviewMeta::FormulaSpan))
        continue;
      if (f.hasProperty(FontMeta::Queue) || f.hasProperty(FontMeta::English))
        continue;
      if (f.hasProperty(QTextFormat::FontFamilies) &&
          !f.property(FontMeta::AutoFamily).toBool())
        continue;
      const QString text = frag.text();
      int i = 0;
      while (i < text.size()) {
        const bool western = Formatting::isWesternCharacter(text.at(i));
        int j = i + 1;
        while (j < text.size() &&
               Formatting::isWesternCharacter(text.at(j)) == western)
          ++j;
        QTextCharFormat nf = f;
        if (western && !english.isEmpty())
          nf.setFontFamilies({english});
        else if (!primary.isEmpty())
          nf.setFontFamilies(primary);
        else
          nf.clearProperty(QTextFormat::FontFamilies);
        nf.clearProperty(FontMeta::Queue);
        nf.clearProperty(FontMeta::English);
        nf.setProperty(FontMeta::AutoFamily, true);
        if (nf != f)
          changes.append({frag.position() + i, frag.position() + j, nf});
        i = j;
      }
    }
  }
  const auto markers =
      Markdown::listMarkerFontChanges(doc, primary, english);
  if (changes.isEmpty() && markers.isEmpty())
    return;
  QTextCursor edit(doc);
  edit.beginEditBlock();
  for (const auto &change : changes) {
    edit.setPosition(change.from);
    edit.setPosition(change.to, QTextCursor::KeepAnchor);
    edit.setCharFormat(change.format);
  }
  for (const auto &marker : markers) {
    edit.setPosition(marker.first);
    edit.setBlockCharFormat(marker.second);
  }
  edit.endEditBlock();
}

bool Editor::prepareExternalOutputDocument(QTextDocument *out,
                                           QString *notice,
                                           const ExternalMarkdownExportStyle *style) {
  if (!out || !externalMode)
    return false;
  if (notice)
    notice->clear();
  const QString sourceText = source->toPlainText();
  double logicalBase = baseSize > 0.1 ? baseSize : 11.0;
  const auto [previewPrimary, previewEnglish] = defaultScriptFonts(true);
  QStringList primary = previewPrimary;
  QString english = previewEnglish;
  QStringList codeFamilies = sourceCodeFontFamilies();
  int bodyLineHeightPercent = Markdown::kBodyLineHeightPercent;
  if (style) {
    if (style->overrideBaseSize && std::isfinite(style->baseSizePx) &&
        style->baseSizePx > 0.0) {
      // UI sizes are CSS pixels at 96 dpi; QFont/document units are points.
      logicalBase =
          qBound(6.0, style->baseSizePx, 96.0) * 72.0 / 96.0;
    }
    if (style->overrideFonts) {
      QStringList body;
      for (const QString &family : style->bodyFamilies)
        if (!family.trimmed().isEmpty())
          body << family.trimmed();
      if (!body.isEmpty())
        primary = body;
      english = style->englishFamily.trimmed();
      QStringList code;
      for (const QString &family : style->codeFamilies)
        if (!family.trimmed().isEmpty())
          code << family.trimmed();
      if (!code.isEmpty())
        codeFamilies = code;
    }
    if (style->overrideLineHeight && std::isfinite(style->lineHeight) &&
        style->lineHeight > 0.0) {
      bodyLineHeightPercent =
          qRound(qBound(0.8, style->lineHeight, 3.0) * 100.0);
    }
  }
  QFont baseFont = externalPreviewBaseFont(logicalBase);
  if (style && style->overrideFonts) {
    if (!primary.isEmpty())
      baseFont.setFamilies(primary);
    else if (!english.isEmpty())
      baseFont.setFamilies({english});
  }
  baseFont.setPointSizeF(logicalBase);
  ExternalPreviewStats stats;
  out->clear();
  out->setBaseUrl(QUrl());
  // Qt prints document text with a black paint palette regardless of the
  // application theme. Formula images are baked with the supplied color and
  // cannot be recolored by the printer, so export must also use print colors
  // instead of the live editor palette (which may be light in a dark theme).
  const bool built = buildExternalMarkdownOutputDocument(
      out, sourceText, externalRootDir, baseFont, QColor(Qt::black),
      QBrush(Qt::gray), &stats, bodyLineHeightPercent);
  if (!built)
    return false;
  applyExternalPreviewCodeFont(out, codeFamilies);
  applyOutputScriptFonts(out, primary, english);
  out->setIndentWidth(Markdown::listIndentWidth(out));
  stabilizeVariableFontWeights(out);
  QStringList warnings;
  if (stats.formulaLimitReached) {
    warnings << QStringLiteral("公式解析超过上限，其余公式已保留源码。");
  } else if (stats.formulaCount > stats.renderedFormulaCount) {
    warnings << QStringLiteral("有 %1 个公式未能渲染，已保留源码。")
                    .arg(stats.formulaCount - stats.renderedFormulaCount);
  }
  if (stats.removedImageCount > 0) {
    warnings << QStringLiteral("有 %1 张图片无法导出，已省略。")
                    .arg(stats.removedImageCount);
  }
  if (notice)
    *notice = warnings.join(QLatin1Char('\n'));
  return true;
}

void Editor::loadExternal(const QString &text, const QString &rootDir) {
    cancelExternalFormulaRender();
    previewSourceAnchors.clear();
    flushPendingEdits();
    if (externalPreviewFontApplied) {
      page->document()->setDefaultFont(mainDefaultFont(baseSize));
      externalPreviewFontApplied = false;
    }
    resetAppliedScriptFontState();
    ++zoomRevision;
    wheelDelta = 0;
    page->clearImageSelection();
    loading = true;
    externalMode = true;
    externalRootDir = rootDir;
    externalPreviewNotice.clear();
    markdown = text;
    html.clear();
    sourceLoaded = false;
    richReady = false;
    renderedMarkdown.clear();
    page->setReadOnly(true);
    page->setExternalImageRoot(rootDir);
    page->clear();
    source->setPlainText(text);
    sourceLoaded = true;
    outline->clear();
    outline->addItem("无标题书签");
    if (modeButton) {
      QSignalBlocker block(modeButton);
      modeButton->setChecked(true);
      modeButton->setToolTip(QStringLiteral("预览"));
    }
    pages->setCurrentWidget(source);
    syncModeAvailability(true);
    syncTools();
    updateContext();
    loading = false;
    office->sync();
  }

void Editor::load(const QString &body, const QString &rich) {
    // The outgoing entry's last keystrokes must reach its edited()
    // consumer before its documents are overwritten.
    cancelExternalFormulaRender();
    flushPendingEdits();
    const bool wasExternal = externalMode;
    externalMode = false;
    externalRootDir.clear();
    externalPreviewNotice.clear();
    page->setReadOnly(false);
    page->setExternalImageRoot(QString());
    resetAppliedScriptFontState();
    if (wasExternal) {
      page->document()->setDefaultFont(mainDefaultFont(baseSize));
      externalPreviewFontApplied = false;
    }
    ++zoomRevision;
    wheelDelta = 0;
    page->clearImageSelection();
    loading = true;
    sourceLoaded = false;
    richReady = false;
    markdown = body;
    html = rich;
    if (pages->currentWidget() == page)
      render();
    else {
      source->setPlainText(body);
      sourceLoaded = true;
      outline->clear();
      outline->addItem("无标题书签");
    }
    syncModeAvailability(pages->currentWidget() == source);
    if (modeButton && pages->currentWidget() != page)
      modeButton->setToolTip(QStringLiteral("返回排版"));
    syncTools();
    loading = false;
  }
