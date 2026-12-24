#pragma once
#include "external_preview.h"
#include "formatting.h"
#include "guidance_highlighter.h"
#include "markdown_edit.h"
#include "writing_page.h"
#include <QFontInfo>
#include <QFrame>
#include <QHash>
#include <QIcon>
#include <QKeySequence>
#include <QList>
#include <QListWidget>
#include <QPair>
#include <QStackedWidget>
#include <QStringList>
#include <QTextCursor>
#include <QTextFormat>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVector>
#include <functional>
#include <qmarkdowntextedit.h>

class QMenuBar;
class QListWidgetItem;
class QTextDocument;
class QAction;
class Office;
class FormulaProgressOverlay;
class QShortcut;

class Editor : public QFrame {
  WritingPage *page = new WritingPage;
  Formatting formatting{page};
  Office *office = nullptr;
  QMarkdownTextEdit *source = new GuidanceSourceEdit;
  QStackedWidget *pages = new QStackedWidget;
  QToolBar *tools = new QToolBar;
  QToolBar *tableTools = new QToolBar;
  QToolBar *codeTools = new QToolBar;
  QToolBar *inlineTools = new QToolBar;
  QToolBar *sourceExtraTools = nullptr;
  QToolButton *modeButton = nullptr;
  QAction *language = nullptr;
  // Debounce intervals for the outline rebuild and for
  // rich/source serialization (see flushPendingEdits).
  static constexpr int kOutlineDebounceMs = 120;
  static constexpr int kSerializeDebounceMs = 120;
  QTimer outlineTimer;
  // Rich/source serialization is debounced: textChanged only marks
  // the visible document dirty, and a single 120ms timer coalesces
  // a burst of keystrokes into one Markdown+rich serialization.
  // flushPendingEdits() forces the pending serialization out at
  // every point where the content is about to be consumed
  // elsewhere (save, entry switch, mode switch, load); without it
  // the last keystrokes would be lost when the pending timer is
  // stopped by a page switch or the window closes.
  QTimer serializeTimer;
  bool serializePending = false;
  QAction *bold, *italic, *strike, *underline = nullptr;
  QAction *undoAction = nullptr, *redoAction = nullptr;
  QAction *linkAction = nullptr;
  QAction *editFormulaAction = nullptr, *editTableAction = nullptr;
  // Existing toolbar actions whose handlers branch into the source editor
  // when source mode is active, plus source-only actions shown there.
  QList<QAction *> sourceModeActions;
  QList<QAction *> sourceOnlyActions;
  bool loading = false;
  // External mounted documents are source-authoritative: the rich page is a
  // read-only preview rendered from the source text and never serialized back.
  bool externalMode = false;
  QString externalRootDir;
  QString externalPreviewNotice;
  // Formula previews render asynchronously. The generation invalidates any
  // already-queued result after leaving the preview or switching documents.
  // Results are coalesced until a render batch settles (or this bounded wait
  // expires for a slow formula) before patching the document, so one
  // viewport does not trigger a layout/scrollbar update for every formula.
  // Layout changes are deferred while the user is actively scrolling.
  static constexpr int kFormulaApplyMaxWaitMs = 400;
  static constexpr int kFormulaViewportDebounceMs = 100;
  static constexpr int kFormulaScrollSettleMs = 120;
  static constexpr int kFormulaViewportBlockMargin = 12;
  static constexpr int kFormulaBatchRequestLimit = 24;
  static constexpr int kFormulaMaxWorkers = 2;
  static constexpr int kFormulaWorkerIdleReleaseMs = 3000;
  struct FormulaTableGroup {
    int tableIndex = -1;
    QSet<int> requests;
    QSet<int> blocks;
  };
  QTimer formulaApplyTimer;
  QTimer formulaViewportTimer;
  QTimer formulaScrollIdleTimer;
  QTimer formulaProgressShowTimer;
  QTimer formulaWorkerIdleTimer;
  QHash<int, QString> pendingFormulaResults;
  QHash<int, QString> formulaTableResults;
  QVector<FormulaTableGroup> formulaTableGroups;
  QVector<int> formulaRequestTable;
  QVector<QSet<int>> formulaRequestBlocks;
  QSet<int> formulaRequestsDone;
  QSet<int> formulaBatchRequests;
  int formulaBatchTotal = 0;
  int formulaActiveTable = -1;
  bool formulaBatchActive = false;
  bool externalSourceMapDirty = false;
  quint64 formulaRenderGeneration = 0;
  quint64 formulaRenderBatchId = 0;
  bool formulaRenderPending = false;
  bool formulaRasterRefreshPending = false;
  int formulaCompletedRequests = 0;
  QList<QPair<QString, bool>> pendingFormulaRequests;
  ExternalPreviewStats externalPreviewStats;
  ExternalPreviewFormulaState externalFormulaState;
  struct PreviewSourceAnchor {
    int sourceStart = 0;
    int sourceEnd = 0;
    int blockNumber = 0;
  };
  QVector<PreviewSourceAnchor> previewSourceAnchors;
  FormulaProgressOverlay *formulaProgress = nullptr;
  QString markdown, html;
  // View-switch caches: keep each view's own undo stack when the
  // underlying text did not change. renderedMarkdown is the rich
  // document's serialized Markdown at the last render/flush.
  bool sourceLoaded = false;
  bool richReady = false;
  QString renderedMarkdown;
  // Ctrl+click pairing: a link opens only when the matching press was
  // also made with Ctrl on the same target. Late Ctrl during an
  // ordinary drag therefore cannot trigger a link.
  QString pressedLinkHref;
  QPointF pressedLinkPoint;
  bool pressedLinkInSource = false;
  void followLink(const QString &href);
  QToolButton *scale = new QToolButton;
  QStringList appliedDefaultQueue;
  QString appliedEnglishOverride;
  bool applyingScriptFonts = false;
  // True when the preview document currently carries a Markdown-only font
  // override; leaving external mode must restore the normal document font.
  bool externalPreviewFontApplied = false;
  qreal baseSize = QFontInfo(page->font()).pointSizeF();
  int zoomSteps = 0;
  int wheelDelta = 0;
  quint64 zoomRevision = 0;
  QWidget *navPane = new QWidget;
  QListWidget *outline = new QListWidget;

  static int &cursorFlashDefault();
  void refreshSourceHighlightFormats();
  void applyCursorBlink(bool on);
  void applyCursorOptions();
  void refreshDerivedHeadingSizes();
  void setCursorBlink(bool on);
  void trimUndoStacks();
  void configureUndoLimit();
  void applyMarginPreset();
  void customizeMarginPresets();
  void zoom(int steps);
  // Re-apply the zoom factor (logical -> display) across the rich
  // document as derived state: default font, explicit fragment/block
  // point sizes and image sizes, recording their logical bases in
  // ZoomMeta properties. factor 1.0 restores logical display sizes.
  void applyDocumentZoom(double factor);
  std::pair<QStringList, QString> defaultScriptFonts(
      bool preview = false) const;
  bool hasMarkdownPreviewFontOverride() const;
  QFont externalPreviewBaseFont(double logicalBase,
                                bool *applied = nullptr) const;
  QFont mainDefaultFont(double pointSize) const;
  QStringList sourceCodeFontFamilies() const;
  QFont sourceStandardFont(double pointSize) const;
  QFont sourceCodeFont(double pointSize) const;
  void sourceFontChanged();
  void applyOutputScriptFonts(QTextDocument *doc, const QStringList &primary,
                              const QString &english);
  void applyDefaultScriptFonts(bool preview = false);
  void applyListMarkerFonts(const QTextBlock &onlyBlock = QTextBlock(),
                            bool preview = false);
  void resetAppliedScriptFontState();
  void previewFontChanged();
  void applyGlobal();

public:
  QIcon icon(const QString &path) const;

private:
  void spaceParagraphs();
  // Logical (unzoomed) point size of a heading at the current base size.
  double headingSize(int level) const;
  void normalizeHeadings();
  void updateOutline();
  void goToHeading(QListWidgetItem *item);
  void render();
  void renderExternalPreview();
  void layoutExternalPreview(double logicalBase);
  void refreshPreviewFormulaRasters();
  void rebuildExternalSourceMap();
  int previewFormulaPosition(int sourceStart, int sourceEnd) const;
  void scrollPreviewToPosition(int position);
  void syncPreviewToSourceCursor(int sourcePosition);
  bool previewSourceRangeAt(const QPoint &viewportPos, int *sourceStart,
                            int *sourceEnd, bool *exact);
  void navigatePreviewToSource(const QPoint &viewportPos);
  void cancelExternalFormulaRender();
  void scheduleExternalPreviewFormulaRender(quint64 generation);
  void queueExternalFormulaResult(quint64 generation, int requestIndex,
                                  const QString &svg);
  void flushExternalFormulaResults(quint64 generation);
  void flushExternalTableGroupResults(quint64 generation, int groupIndex);
  void applyExternalFormulaResults(quint64 generation,
                                   QHash<int, QString> &renderedSvgs,
                                   int tableGroupIndex);
  void finishExternalPreviewFormulaRendering();
  void closeExternalPreviewProgress();
  void updateExternalPreviewProgress(int completed, int total);
  void scheduleFormulaViewportRefresh();
  void scheduleFormulaWorkerRelease();
  void syncModeAvailability(bool raw);
  void showSource(bool raw);
  void codeAppearance(QTextBlockFormat &format) const;
  QList<QPair<int, QTextBlockFormat>> normalizedCodeBlockChanges() const;
  void normalizeCodeBlocks();
  bool hasInlineCode() const;
  void updateContext();
  QTextCursor codeRange();
  void exitCode();
  void blockStyle(bool code, QString lang = {});
  void codeActions();
  void task();
  static void rememberInlineBase(QTextCharFormat &f);
  static bool restoreInlineBase(QTextCharFormat &f, double zoomFactor);
  void setInlineCode(bool enable);
  void toggleInlineCode();
  void extraTools(QToolBar *bar);
  void syncTools();
  void heading(int level);
  void list(QTextListFormat::Style type);
  using StyleChange = void (*)(QTextCharFormat &, bool);
  using StyleActive = bool (*)(const QTextCharFormat &);
  void applyCharStyle(StyleChange change, StyleActive active, bool on);
  bool selectionStyleActive(StyleActive active) const;
  QAction *toggle(const QString &name, QKeySequence key,
                  StyleChange change, StyleActive active,
                  const QString &open, const QString &close);
  void applySourceInline(const QString &open, const QString &close);
  void applySourceLine(MarkdownEdit::LineStyle style);
  void applySourceHeading(int level);
  void wrapSourceCodeFence();
  void toggleSourceInlineCode();
  void insertSourceLink();
  void insertSourceBlock(const QString &block, int cursorOffsetInBlock);
  void insertSourceTable();
  void insertSourceImage();
  void insertLink();
  void openFormulaEditorAtCursor();
  bool openTableEditorAtCursor();
  void sourceTableInserted();
  QString sourceImageMarkdown();
  bool eventFilter(QObject *object, QEvent *event) override;

public:
  std::function<void(const QString &, const QString &)> edited;
  // Source-authoritative edit notifications for mounted external documents:
  // emits the raw Markdown text only; the rich preview never writes back.
  std::function<void(const QString &)> externalEdited;
  // Test/integration hook for opening a link; default opens through the
  // external-URL allowlist.
  std::function<void(const QString &)> linkOpened;
  void setupFileActions(std::function<void()> create,
                        std::function<void()> save);
  QMenuBar *takeMenuBar();
  void setupResetLayout(std::function<void()> reset);
  void setupDataLocation(std::function<bool(const QString &)> choose);
  void resetLayoutState();
  QList<QToolBar *> toolbars() const;
  QList<QToolBar *> contextToolbars() const;
  void syncToolbarChecks();
  void matchMenuBarStyle();
  void refreshContext();
  explicit Editor();
  ~Editor() override;
  bool isSourceMode() const;
  void setSourceMode(bool raw);
  // The currently visible editor's document and cursor. Office uses
  // these for find/replace so search never touches the hidden page.
  QTextDocument *activeDocument() const;
  QTextCursor activeCursor() const;
  void setActiveCursor(const QTextCursor &cursor);
  void focusActiveEditor();
  Office *officeWidget() const;
  // Serialize pending edits now and deliver them through edited().
  // Returns true when a pending serialization was flushed. No-op
  // while loading (load-time text changes never mark pending, and
  // every flush point flushes before loading is set).
  bool flushPendingEdits();
  void load(const QString &body, const QString &rich);
  // Load a mounted external Markdown document in source mode. The rootDir is
  // the document directory used by the read-only rich preview for bounded
  // relative image resolution.
  void loadExternal(const QString &text, const QString &rootDir);
  // Build a clean PDF/print document for the mounted Markdown source using
  // the current source text and Markdown preview font. All images/formulas
  // are embedded resources validated by the preview pipeline. Returns false
  // on invalid arguments; *notice receives non-fatal formula/image warnings.
  bool prepareExternalOutputDocument(
      QTextDocument *out, QString *notice = nullptr,
      const ExternalMarkdownExportStyle *style = nullptr);
  bool isExternalMode() const { return externalMode; }
};
