#pragma once
#include <QCursor>
#include <QHash>
#include <QList>
#include <QPair>
#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QSet>
#include <QSizeF>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextEdit>
#include <QTextImageFormat>

class WritingPage : public QTextEdit {
  enum DragMode { None, ImageResize, ImageMove, TableResize };
  DragMode dragMode = None;
  int selectedImage = -1;
  int dragImagePos = -1;
  int dragHandle = 0;
  QPoint dragStartPos;
  // Image drag state:
  // - imageMoveCandidate is armed by a left press on an image body and
  //   only becomes ImageMove after the drag threshold is crossed, so a
  //   plain click still just selects the image.
  // - imageDropPos is the insertion position after the source image is
  //   removed; imageDropIndicator is the viewport-space caret line drawn
  //   while dragging.
  // - resize works from the display size captured at press (already
  //   fitted and zoomed) and commits every mouse move immediately;
  //   imageResizeEditStarted only records that this gesture already
  //   produced an edit, so later moves join it into one undo step.
  //   Never keep an edit block open across events: Qt defers layout
  //   updates while one is open, which freezes the painted geometry.
  bool imageMoveCandidate = false;
  int imageDropPos = -1;
  QRect imageDropIndicator;
  QTextImageFormat dragStartImageFormat;
  // Display size and zoom captured when a resize starts: mouse
  // deltas are display pixels applied to this base, then divided by
  // the zoom factor for the logical size actually stored.
  QSizeF dragStartDisplaySize;
  qreal dragStartZoom = 1.0;
  bool imageResizeEditStarted = false;
  QTextTable *dragTable = nullptr;
  int dragColumn = 0;
  // Original-scale column widths at drag start, plus the
  // original/display total ratio used to map the mouse delta
  // (display pixels) onto original pixels while fitted.
  QList<int> dragStartWidths;
  double dragWidthScale = 1.0;
  int maxContentWidth = 0;
  int minSideMargin = 16;
  bool fittingImages = false;
  bool adjustingScrollMargin = false;
  QCursor marginArrow;
  bool marginDragging = false;
  int marginAnchorBlock = -1;
  bool marginCursorActive = false;
  // Derived formatting (runtime CJK monospace spacing, display-only
  // table fitting): while applying, document signals must not
  // re-enter, and the Editor must not treat the derived change as a
  // user edit. Signatures remember which blocks were already brought
  // up to date so a keystroke in one code block does not rescan the
  // whole document.
  bool applyingDerivedState = false;
  // RAII derived-state scope: entering sets the flag, leaving
  // restores the previous value, so nested derived passes (mono
  // spacing, table/image fitting, scroll margin) compose without
  // leaking the flag or stomping an outer scope's state.
  struct DerivedStateGuard {
    explicit DerivedStateGuard(WritingPage *owner)
        : owner(owner), was(owner->applyingDerivedState) {
      owner->applyingDerivedState = true;
    }
    ~DerivedStateGuard() { owner->applyingDerivedState = was; }
    DerivedStateGuard(const DerivedStateGuard &) = delete;
    DerivedStateGuard &operator=(const DerivedStateGuard &) = delete;
    WritingPage *owner;
    bool was;
  };
  bool monoApplyPending = false;
  QHash<int, quint64> monoBlockSignatures;
  // Range invalidation on top of the signature cache: a
  // contentsChange marks only the affected block numbers dirty
  // (shifting cached signatures when blocks were inserted or
  // removed), so a keystroke pass need not re-hash every block in
  // a long document -- it hashes only dirty blocks. Tracking is
  // valid only between completed passes; anything the range logic
  // cannot account for (a contentsChanged with no preceding
  // contentsChange, e.g. a block-format-only change, or a range
  // that does not line up) falls back to a full signature scan.
  int monoKnownBlockCount = 0;
  bool monoTrackingValid = false;
  bool monoFullScanNeeded = true;
  bool monoSawContentsChange = false;
  QSet<int> monoDirtyBlocks;

  static QCursor mirroredArrowCursor();
  bool inLeftMargin(const QPoint &pagePos) const;
  QTextBlock blockAtPageY(int pageY) const;
  void selectMarginLines(int pageY);
  void updateSideMargins();

  bool imageRectFor(int imagePos, QRect *rect) const;
  bool imageAt(const QPoint &pos, int *imagePos, QRect *rect) const;
  // Actual displayed size of an image: the format's current width/
  // height (already fitted and zoomed), then the document image
  // resource's device-independent size, preserving the natural
  // aspect when only one dimension is set. Empty when nothing is
  // known; the caller can still fall back to cursor geometry.
  QSizeF imageDisplaySize(const QTextImageFormat &format) const;
  static bool nearImageHandle(const QRect &r, const QPoint &p, int &handle);
  int imageAvailableWidth(const QTextBlock &block) const;
  bool selectedImageCursor(QTextCursor *cursor = nullptr) const;
  // Selects an image cursor without moving the viewport. A press on an
  // image body must keep the scroll position: drag deltas use the
  // coordinates captured at press, and setTextCursor() would scroll a
  // tall image back to its top. Resize-handle presses do not touch the
  // widget cursor at all (the drag works on its own cursor).
  void setImageCursorKeepingScroll(const QTextCursor &cursor);
  void updateImageMoveTarget(const QPoint &pos);
  void moveImageTo(int fromPos, int toPos);
  bool placeCaretBelowTrailingImage(const QPoint &pos);
  void finishImageResize();
  void cancelImageDrag();
  bool tableBoundaryAt(const QPoint &pos, QTextTable **tableOut,
                       int *columnOut) const;
  QList<int> tableColumnWidths(QTextTable *table) const;
  // Pixel widths a constraint list resolves to: fixed columns at
  // their raw value, percentage columns against the fixed total
  // when there is one (the layoutTable rule for mixed tables),
  // otherwise against the table's own percentage width.
  QList<int> resolvedWidths(QTextTable *table,
                            const QList<QTextLength> &constraints) const;
  void resizeTableTo(const QPoint &pos);
  void resizeImageTo(const QPoint &pos);

  static QTextCharFormat clearedMonoFormat(QTextCharFormat format);
  // Everything applyMonoSpacingBlocks reads for one block, hashed:
  // text, code/inline status per fragment, and the formatting that
  // influences measurement. The document default point size is part
  // of the hash because zoom changes it without touching fragments.
  quint64 monoBlockSignature(const QTextBlock &block) const;
  struct MonoChange {
    int from, to;
    QTextCharFormat format;
  };
  // Desired derived formatting for one block, as format changes
  // only. Wide clusters in code (block or inline) get absolute
  // letter spacing when MonoMetrics can measure them; everything
  // else keeps its format except that a stale derived spacing
  // (MonoMeta::CjkSpacing) is cleared. Non-derived letter spacing
  // from other sources is never touched.
  QList<MonoChange> monoChangesForBlock(const QTextBlock &block) const;
  // Record the block range a contentsChange just affected, in
  // current-document block numbers. Signatures of blocks after
  // the affected range shift by the block-count delta; affected
  // entries are dropped and their numbers marked dirty. Ranges
  // that do not line up with the tracked block count invalidate
  // tracking instead of guessing.
  void noteMonoContentsChange(int position, int charsRemoved,
                              int charsAdded);
  // Queue a cached pass for the next event-loop turn. Used where
  // running now would nest inside Qt's own layout/edit handling
  // (contentsChanged, resize).
  void scheduleMonoApply();
  // Recompute derived spacing for code ranges. The format changes
  // are collected first; if there are none, nothing is touched.
  // Otherwise they are applied in one edit block through
  // applyWithoutUndo(): derived formatting leaves no undo step, no
  // dirty mark, and no truncated redo tail (a custom undo item in
  // the tail included), whether the trigger was load, zoom or a
  // keystroke. Text, cursor and selection never move (format-only
  // edits on a side cursor). Re-entrant calls return immediately.
  // With force=false and valid range tracking, only blocks marked
  // dirty by contentsChange are reworked (the rest keep their
  // cached signatures unhashed); otherwise a full pass skips
  // blocks whose signature is unchanged since the last pass.
  void applyMonoSpacingBlocks(bool force);
  // Block-format changes the image-paragraph normalization would
  // make right now: line height 100% plus the marker for blocks
  // holding an image, and the standard body/heading height restored
  // for blocks this pass normalized before whose image is gone.
  QList<QPair<int, QTextBlockFormat>> imageParagraphChanges() const;

public:
  std::function<void(QImage)> insertPicture;
  // Reports how many images a paste dropped (over the per-paste
  // localization cap, with localization turned off, or otherwise
  // not storable under assets/); the Editor wires this to a status
  // line notice, standalone pages leave it unset.
  std::function<void(int)> droppedPasteImages;
  // Reports a paste rejected wholesale for exceeding the size cap.
  std::function<void()> pasteTooLarge;
  // Editor installs this hook so list marker block char formats follow the
  // configured script font queue / English override (and list creation or
  // Enter on a new item can refresh the new block). WritingPage itself has
  // no preference/Editor dependency.
  std::function<void(const QTextBlock &)> enforceListMarkerFonts;
  WritingPage();
  // Force a full recompute of the runtime CJK spacing (load, font,
  // size, zoom and view switches call this from Editor).
  void applyMonoSpacing();
  // Configure the document for read-only external Markdown preview: resource
  // loading is limited to relative images inside the canonical root subtree.
  // Passing an empty string restores the normal dataDirectory()/assets mode.
  void setExternalImageRoot(const QString &rootDir);
  // Normalize the line height of every image paragraph (and restore
  // blocks normalized before whose image was removed) as derived
  // state: no undo step, no dirty mark, no edited() callback. Runs on
  // load from Editor::render and on every runtime edit through the
  // queued derived pass; idempotent.
  void normalizeImageParagraphs();
  // Recompute the derived list gutter (QTextDocument::indentWidth) from the
  // current list items, marker fonts and numbering. Derived view state: no
  // undo step, no dirty mark, no edited() callback. Called by the runtime
  // derived pass (applyMonoSpacingBlocks) so load, zoom and font changes
  // that go through applyMonoSpacing() pick it up automatically; Editor::zoom
  // and formatting paths also call it explicitly.
  void applyListLayout();
  // Refresh marker fonts (through the Editor hook when installed) and the
  // derived gutter for one list block or the whole document.
  void refreshListFormatting(const QTextBlock &onlyBlock = QTextBlock());
  // Apply derived marker block char formats without touching the undo stack,
  // dirty flag or edited() callbacks.
  void applyDerivedBlockCharFormats(
      const QList<QPair<int, QTextCharFormat>> &changes);
  bool isApplyingDerivedState() const;
  void setSideLayout(int maxWidth, int minMargin);
  void setFitLargeImages(bool on);
  void fitLargeImages();
  // Image sizing helpers shared by resize and fitting.
  //
  // A format carries two sizes:
  // - logical (stored) size: ImageMeta::WantedWidth/WantedHeight when
  //   display fitting is active, otherwise its width/height. This is
  //   what resize edits and what serializers write back.
  // - display size: format.width()/height(), the pixels Qt lays out
  //   (capped by fitLargeImages and multiplied by the document zoom
  //   factor from ZoomMeta).
  //
  // imageZoomFactor() returns the document display-per-logical zoom
  // factor; logical*zoom is compared against the display width, and
  // mouse/display deltas are divided by the factor. imageFormatForLogicalSize()
  // takes the factor explicitly so both fit and resize share the same rule.
  static QTextImageFormat imageFormatForLogicalSize(
      const QTextImageFormat &base, const QSizeF &logicalSize,
      int availableDisplayWidth, bool fitEnabled, qreal zoomFactor = 1.0);
  qreal imageZoomFactor() const;
  // Display-only fitting against the stored original widths: a
  // table whose original widths fit is shown at its original
  // widths (restoring them after a narrower stay), a table that
  // does not fit is compressed proportionally with the minimum
  // readable column width for display only. The percentage-
  // resolution rounding overshoot of a pixel per column is
  // tolerated, as before. The whole round runs through
  // applyWithoutUndo as derived state: no undo step, no dirty
  // mark, and no edited() callback (the derived-state flag keeps
  // the Editor's textChanged handler out). Tables without
  // recorded originals adopt their current constraints as the
  // originals first.
  void fitTablesToWidth();
  void clearImageSelection();
  // Inserts a new empty paragraph after the block containing the image
  // at imagePos and puts the caret at its start (one undo step).
  bool insertParagraphAfterImage(int imagePos);
  void copyPlain();
  void copyRich();
  // Unified HTML insertion entry point for paste, drag-and-drop
  // and Shift+Insert: size limit, font-size normalization, bounded
  // data: image localization and invalid-image stripping all happen
  // here so no caller can bypass cleanup with a crafted fragment.
  bool pasteHtml(const QString &html);
  // Display scale explicit formats/images in a freshly inserted
  // range while the document is zoomed: inserted content is logical
  // (clipboard/file/Markdown) and must store its logical base while
  // displaying scaled. No-op at 100% zoom.
  void normalizeInsertedZoom(int from, int to);
  bool insertGuidanceRich(const QMimeData *mime);
  void pasteRich();
  void pastePlain();
  QString normalizeClipboardHtml(QString html) const;
  void keyPressEvent(QKeyEvent *event) override;
  void contextMenuEvent(QContextMenuEvent *event) override;
  bool canInsertFromMimeData(const QMimeData *data) const override;
  void insertFromMimeData(const QMimeData *data) override;
  void paintEvent(QPaintEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void updateScrollPastEnd();
  void resizeEvent(QResizeEvent *event) override;
};

