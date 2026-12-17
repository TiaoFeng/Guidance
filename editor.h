#pragma once
#include "document.h"
#include "monometrics.h"
#include "office.h"
#include "undohistory.h"
#include <QSvgRenderer>
#include <climits>
#include <QtWidgets>
#include <qmarkdowntextedit.h>

class WritingPage : public QTextEdit {
  enum DragMode { None, ImageResize, TableResize };
  DragMode dragMode = None;
  int selectedImage = -1;
  int dragImagePos = -1;
  int dragHandle = 0;
  QPoint dragStartPos;
  QRect dragStartRect;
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

  static QCursor mirroredArrowCursor() {
    QCursor base(Qt::ArrowCursor);
    const QPixmap pixmap = base.pixmap();
    if (!pixmap.isNull()) {
      QImage image = pixmap.toImage()
                         .convertToFormat(QImage::Format_ARGB32)
                         .flipped(Qt::Horizontal);
      QPoint hotspot = base.hotSpot();
      hotspot.setX(qMax(0, image.width() - 1 - hotspot.x()));
      return QCursor(QPixmap::fromImage(image), hotspot.x(), hotspot.y());
    }
    QPixmap arrow(24, 24);
    arrow.fill(Qt::transparent);
    QPainter painter(&arrow);
    painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath path;
    const QList<QPointF> points = {
        {22, 1}, {22, 18}, {18, 14}, {14, 22},
        {11, 20}, {15, 13}, {9, 13}};
    path.moveTo(points.first());
    for (int i = 1; i < points.size(); ++i)
      path.lineTo(points.at(i));
    path.closeSubpath();
    painter.setPen(QPen(QColor("#202020"), 1.2));
    painter.setBrush(Qt::white);
    painter.drawPath(path);
    painter.end();
    return QCursor(arrow, 22, 1);
  }
  bool inLeftMargin(const QPoint &pagePos) const {
    const QRect area = viewport()->geometry();
    return pagePos.x() >= 0 && pagePos.x() < area.left() &&
           pagePos.y() >= area.top() && pagePos.y() <= area.bottom();
  }
  QTextBlock blockAtPageY(int pageY) const {
    int viewportY = pageY - viewport()->geometry().top();
    viewportY = qBound(0, viewportY, qMax(0, viewport()->height() - 1));
    auto *self = const_cast<WritingPage *>(this);
    return self->cursorForPosition(QPoint(0, viewportY)).block();
  }
  void selectMarginLines(int pageY) {
    const QTextBlock current = blockAtPageY(pageY);
    if (!current.isValid() || marginAnchorBlock < 0 ||
        marginAnchorBlock >= document()->blockCount())
      return;
    const int first = qMin(marginAnchorBlock, current.blockNumber());
    const int last = qMax(marginAnchorBlock, current.blockNumber());
    const QTextBlock firstBlock = document()->findBlockByNumber(first);
    const QTextBlock lastBlock = document()->findBlockByNumber(last);
    if (!firstBlock.isValid() || !lastBlock.isValid())
      return;
    QTextCursor selection(document());
    selection.setPosition(firstBlock.position());
    selection.setPosition(lastBlock.position() + lastBlock.length() - 1,
                          QTextCursor::KeepAnchor);
    setTextCursor(selection);
  }
  void updateSideMargins() {
    const int side =
        maxContentWidth > 0
            ? qMax(minSideMargin, (width() - maxContentWidth) / 2)
            : minSideMargin;
    setViewportMargins(side, 20, side, 16);
  }

  bool imageRectFor(int imagePos, QRect *rect) const {
    if (imagePos < 0 || imagePos + 1 >= document()->characterCount())
      return false;
    if (document()->characterAt(imagePos) != QChar::ObjectReplacementCharacter)
      return false;
    QTextCursor a(document()), b(document());
    a.setPosition(imagePos);
    b.setPosition(imagePos + 1);
    QTextCursor test = a;
    test.setPosition(imagePos + 1, QTextCursor::KeepAnchor);
    if (!test.charFormat().isImageFormat())
      return false;
    const QRect r1 = cursorRect(a);
    const QRect r2 = cursorRect(b);
    const int width = qMax(1, r2.left() - r1.left());
    const int height = qMax(1, qMax(r1.height(), r2.height()));
    if (rect)
      *rect = QRect(r1.left(), r1.top(), width, height);
    return true;
  }
  bool imageAt(const QPoint &pos, int *imagePos, QRect *rect) const {
    const QTextCursor c = cursorForPosition(pos);
    for (int p : {c.position(), c.position() - 1}) {
      QRect candidate;
      if (!imageRectFor(p, &candidate))
        continue;
      if (candidate.adjusted(-9, -9, 9, 9).contains(pos)) {
        if (imagePos)
          *imagePos = p;
        if (rect)
          *rect = candidate;
        return true;
      }
    }
    return false;
  }
  static bool nearImageHandle(const QRect &r, const QPoint &p, int &handle) {
    const int t = 8;
    if (!r.adjusted(-t, -t, t, t).contains(p))
      return false;
    const bool left = qAbs(p.x() - r.left()) <= t;
    const bool right = qAbs(p.x() - r.right()) <= t;
    const bool top = qAbs(p.y() - r.top()) <= t;
    const bool bottom = qAbs(p.y() - r.bottom()) <= t;
    handle = 0;
    if (left && (top || bottom))
      handle |= 1;
    if (right && (top || bottom))
      handle |= 2;
    if ((left || right) && top)
      handle |= 4;
    if ((left || right) && bottom)
      handle |= 8;
    if (handle)
      return true;
    // Edge handles (not corners) resize one dimension.
    if (right || left) {
      if (p.y() >= r.top() && p.y() <= r.bottom()) {
        handle = left ? 1 : 2;
        return true;
      }
    }
    if (top || bottom) {
      if (p.x() >= r.left() && p.x() <= r.right()) {
        handle = top ? 4 : 8;
        return true;
      }
    }
    return false;
  }
  bool tableBoundaryAt(const QPoint &pos, QTextTable **tableOut,
                       int *columnOut) const {
    auto c = cursorForPosition(pos);
    auto *table = c.currentTable();
    if (!table || table->columns() < 2)
      return false;
    const auto cell = table->cellAt(c);
    if (!cell.isValid())
      return false;
    const int pad = qRound(table->format().cellPadding());
    for (int col = 1; col < table->columns(); ++col) {
      const int x =
          cursorRect(table->cellAt(0, col).firstCursorPosition()).left() - pad;
      if (qAbs(pos.x() - x) <= 8) {
        if (tableOut)
          *tableOut = table;
        if (columnOut)
          *columnOut = col;
        return true;
      }
    }
    return false;
  }
  QList<int> tableColumnWidths(QTextTable *table) const {
    QList<int> result;
    const auto constraints = table->format().columnWidthConstraints();
    const auto width = table->format().width();
    qreal total = width.type() == QTextLength::FixedLength
                      ? width.rawValue()
                      : document()->textWidth() * width.rawValue() / 100.0;
    if (total <= 0)
      total = qMax(1, viewport()->width());
    if (constraints.size() != table->columns()) {
      for (int i = 0; i < table->columns(); ++i)
        result << qMax(30, qRound(total / table->columns()));
      return result;
    }
    for (const auto &length : constraints) {
      result << (length.type() == QTextLength::FixedLength
                     ? qRound(length.rawValue())
                     : qRound(total * length.rawValue() / 100.0));
    }
    return result;
  }
  // Pixel widths a constraint list resolves to: fixed columns at
  // their raw value, percentage columns against the fixed total
  // when there is one (the layoutTable rule for mixed tables),
  // otherwise against the table's own percentage width.
  QList<int> resolvedWidths(QTextTable *table,
                            const QList<QTextLength> &constraints) const {
    if (constraints.size() != table->columns())
      return tableColumnWidths(table);
    qreal fixedSum = 0;
    for (const auto &length : constraints)
      if (length.type() == QTextLength::FixedLength)
        fixedSum += length.rawValue();
    qreal total = fixedSum;
    if (total <= 0) {
      const auto width = table->format().width();
      total = width.type() == QTextLength::FixedLength
                  ? width.rawValue()
                  : document()->textWidth() * width.rawValue() / 100.0;
      if (total <= 0)
        total = qMax(1, viewport()->width());
    }
    QList<int> result;
    for (const auto &length : constraints) {
      result << (length.type() == QTextLength::FixedLength
                     ? qRound(length.rawValue())
                     : qRound(total * length.rawValue() / 100.0));
    }
    return result;
  }
  void resizeTableTo(const QPoint &pos) {
    if (!dragTable || dragStartWidths.size() < dragTable->columns())
      return;
    if (dragColumn <= 0 || dragColumn >= dragTable->columns())
      return;
    const int total =
        dragStartWidths[dragColumn - 1] + dragStartWidths[dragColumn];
    // dragStartWidths are original-scale widths; map the display
    // pixel delta onto that scale so dragging while fitted does
    // not shrink the stored originals to display size.
    const int delta =
        qRound((pos.x() - dragStartPos.x()) * dragWidthScale);
    const int left = qBound(30, dragStartWidths[dragColumn - 1] + delta,
                            qMax(30, total - 30));
    QList<int> widths = dragStartWidths;
    widths[dragColumn - 1] = left;
    widths[dragColumn] = qMax(30, total - left);
    if (left + widths[dragColumn] != total)
      widths[dragColumn - 1] = total - widths[dragColumn];
    QTextCursor edit(dragTable->firstCursorPosition());
    edit.beginEditBlock();
    // The dragged widths become the stored originals; only the
    // laid-out display widths are fitted to the window.
    Markdown::setOriginalConstraints(
        dragTable,
        Markdown::constraintsFromWidths(widths, dragTable->columns()));
    if (document()->textWidth() > 1)
      widths = Markdown::fitTableWidths(
          widths, qRound(document()->textWidth()));
    Markdown::layoutTable(dragTable, widths,
                          qRound(dragTable->format().cellPadding()));
    edit.endEditBlock();
    viewport()->update();
  }
  void resizeImageTo(const QPoint &pos) {
    if (dragImagePos < 0 || dragStartRect.width() < 1)
      return;
    QTextCursor selected(document());
    selected.setPosition(dragImagePos);
    selected.setPosition(dragImagePos + 1, QTextCursor::KeepAnchor);
    if (!selected.charFormat().isImageFormat())
      return;
    const int dx = pos.x() - dragStartPos.x();
    const int dy = pos.y() - dragStartPos.y();
    const double baseW = qMax(16, dragStartRect.width());
    const double baseH = qMax(16, dragStartRect.height());
    double newW = baseW, newH = baseH;
    const bool left = dragHandle & 1, right = dragHandle & 2;
    const bool top = dragHandle & 4, bottom = dragHandle & 8;
    if ((left || right) && (top || bottom)) {
      newW = qMax(16.0, baseW + (right ? dx : -dx));
      newH = qMax(16.0, newW * baseH / baseW);
    } else if (left || right) {
      newW = qMax(16.0, baseW + (right ? dx : -dx));
    } else if (top || bottom) {
      newH = qMax(16.0, baseH + (bottom ? dy : -dy));
    } else {
      return;
    }
    auto format = selected.charFormat().toImageFormat();
    format.setWidth(newW);
    format.setHeight(newH);
    format.clearProperty(ImageMeta::WantedWidth);
    format.clearProperty(ImageMeta::WantedHeight);
    selected.setCharFormat(format);
    selectedImage = dragImagePos;
    viewport()->update();
  }

  static QTextCharFormat clearedMonoFormat(QTextCharFormat format) {
    format.clearProperty(QTextFormat::FontLetterSpacing);
    format.clearProperty(QTextFormat::FontLetterSpacingType);
    format.clearProperty(MonoMeta::CjkSpacing);
    return format;
  }
  // Everything applyMonoSpacingBlocks reads for one block, hashed:
  // text, code/inline status per fragment, and the formatting that
  // influences measurement. The document default point size is part
  // of the hash because zoom changes it without touching fragments.
  quint64 monoBlockSignature(const QTextBlock &block) const {
    quint64 hash = 1469598103934665603ULL;
    auto mix = [&hash](quint64 value) {
      hash ^= value;
      hash *= 1099511628211ULL;
    };
    mix(quint64(qHash(block.text())));
    mix(Markdown::code(block) ? 1 : 0);
    mix(quint64(qHash(document()->defaultFont().pointSizeF())));
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const auto frag = it.fragment();
      const auto cf = frag.charFormat();
      mix(quint64(frag.length()));
      mix(quint64(qHash(frag.text())));
      mix(cf.fontFixedPitch() ? 1 : 0);
      mix(cf.hasProperty(MonoMeta::CjkSpacing) ? 1 : 0);
      mix(quint64(qHash(cf.fontPointSize())));
      mix(quint64(qHash(cf.property(QTextFormat::FontFamilies)
                            .toStringList()
                            .join(QChar(0x1f)))));
      mix(quint64(qHash(cf.fontLetterSpacing())));
      mix(quint64(cf.fontLetterSpacingType()));
      mix(quint64(cf.fontWeight()));
      mix(cf.fontItalic() ? 1 : 0);
    }
    return hash;
  }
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
  QList<MonoChange> monoChangesForBlock(const QTextBlock &block) const {
    QList<MonoChange> changes;
    const bool blockCode = Markdown::code(block);
    QHash<QString, MonoMetrics::Adjustment> adjustmentCache;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const auto frag = it.fragment();
      const auto cf = frag.charFormat();
      if (cf.isImageFormat())
        continue;
      const bool hasDerived = cf.hasProperty(MonoMeta::CjkSpacing);
      const bool codeFragment = blockCode || cf.fontFixedPitch();
      if (!codeFragment) {
        if (hasDerived)
          changes.append({frag.position(),
                          frag.position() + frag.length(),
                          clearedMonoFormat(cf)});
        continue;
      }
      const QFont font =
          MonoMetrics::codeFontFor(cf, document()->defaultFont());
      const QString fontKey =
          font.families().join(QChar(0x1f)) +
          QLatin1Char('|') + QString::number(font.pointSizeF()) +
          QLatin1Char('|') + QString::number(int(font.weight())) +
          QLatin1Char('|') + (font.italic() ? QLatin1Char('i')
                                             : QLatin1Char('n'));
      int runStart = -1;
      int runLength = 0;
      int runKind = 0; // 0 = clear derived, 1 = apply spacing
      double runSpacing = 0.0;
      const auto flushRun = [&]() {
        if (runLength <= 0) {
          runStart = -1;
          return;
        }
        QTextCharFormat nf = cf;
        if (runKind == 1) {
          nf.setFontLetterSpacingType(QFont::AbsoluteSpacing);
          nf.setFontLetterSpacing(runSpacing);
          nf.setProperty(MonoMeta::CjkSpacing, true);
        } else {
          nf = clearedMonoFormat(cf);
        }
        changes.append({frag.position() + runStart,
                        frag.position() + runStart + runLength, nf});
        runStart = -1;
        runLength = 0;
      };
      for (const auto &cluster : MonoMetrics::clusters(frag.text())) {
        int kind = 0;
        double spacing = 0.0;
        if (cluster.wide) {
          const QString key =
              fontKey + QLatin1Char('|') +
              frag.text().mid(cluster.start, cluster.length);
          auto cached = adjustmentCache.find(key);
          if (cached == adjustmentCache.end()) {
            cached = adjustmentCache.insert(
                key, MonoMetrics::adjustmentForFont(
                         font, frag.text().mid(cluster.start,
                                                cluster.length)));
          }
          if (cached->valid && cached->needsAdjustment) {
            kind = 1;
            spacing = cached->letterSpacingPoints;
          }
        }
        const bool already =
            kind == 1 ? (hasDerived &&
                         cf.fontLetterSpacingType() ==
                             QFont::AbsoluteSpacing &&
                         qFuzzyCompare(cf.fontLetterSpacing(), spacing))
                      : !hasDerived;
        if (already) {
          flushRun();
          continue;
        }
        if (runLength > 0 && runKind == kind &&
            (kind == 0 || qFuzzyCompare(spacing, runSpacing))) {
          runLength += cluster.length;
        } else {
          flushRun();
          runStart = cluster.start;
          runLength = cluster.length;
          runKind = kind;
          runSpacing = spacing;
        }
      }
      flushRun();
    }
    return changes;
  }
  // Record the block range a contentsChange just affected, in
  // current-document block numbers. Signatures of blocks after
  // the affected range shift by the block-count delta; affected
  // entries are dropped and their numbers marked dirty. Ranges
  // that do not line up with the tracked block count invalidate
  // tracking instead of guessing.
  void noteMonoContentsChange(int position, int charsRemoved,
                              int charsAdded) {
    Q_UNUSED(charsRemoved);
    monoSawContentsChange = true;
    if (applyingDerivedState)
      return;
    auto *doc = document();
    if (!doc || !monoTrackingValid || monoKnownBlockCount <= 0) {
      monoFullScanNeeded = true;
      return;
    }
    const int count = doc->blockCount();
    const int charCount = doc->characterCount();
    if (count <= 0 || charCount <= 0) {
      monoFullScanNeeded = true;
      monoTrackingValid = false;
      return;
    }
    const int pos = qBound(0, position, charCount - 1);
    const int first = doc->findBlock(pos).blockNumber();
    int lastNew = first;
    if (charsAdded > 0) {
      const int endPos = qMin(position + charsAdded, charCount - 1);
      lastNew = doc->findBlock(qMax(pos, endPos)).blockNumber();
    }
    const int delta = count - monoKnownBlockCount;
    const int oldAffectedLast = lastNew - delta;
    if (first < 0 || lastNew < first || lastNew >= count ||
        oldAffectedLast < first || oldAffectedLast >= monoKnownBlockCount) {
      monoFullScanNeeded = true;
      monoTrackingValid = false;
      monoDirtyBlocks.clear();
      return;
    }
    QHash<int, quint64> shifted;
    shifted.reserve(monoBlockSignatures.size());
    for (auto it = monoBlockSignatures.begin();
         it != monoBlockSignatures.end(); ++it) {
      if (it.key() < first)
        shifted.insert(it.key(), it.value());
      else if (it.key() > oldAffectedLast)
        shifted.insert(it.key() + delta, it.value());
    }
    monoBlockSignatures = shifted;
    QSet<int> shiftedDirty;
    for (const int number : monoDirtyBlocks) {
      if (number < first)
        shiftedDirty.insert(number);
      else if (number > oldAffectedLast)
        shiftedDirty.insert(number + delta);
    }
    monoDirtyBlocks = shiftedDirty;
    for (int number = first; number <= lastNew; ++number)
      monoDirtyBlocks.insert(number);
    monoKnownBlockCount = count;
  }
  // Queue a cached pass for the next event-loop turn. Used where
  // running now would nest inside Qt's own layout/edit handling
  // (contentsChanged, resize).
  void scheduleMonoApply() {
    if (applyingDerivedState || monoApplyPending)
      return;
    monoApplyPending = true;
    QTimer::singleShot(0, this, [this] {
      monoApplyPending = false;
      applyMonoSpacingBlocks(false);
    });
  }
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
  void applyMonoSpacingBlocks(bool force) {
    auto *doc = document();
    if (applyingDerivedState || !doc)
      return;
    applyingDerivedState = true;
    QList<int> processed;
    QList<MonoChange> changes;
    const bool full =
        force || monoFullScanNeeded || !monoTrackingValid;
    for (auto b = doc->begin(); b.isValid(); b = b.next()) {
      const int number = b.blockNumber();
      if (!full) {
        // Trusted range: blocks outside the dirty set keep their
        // cached signature and are not even re-hashed.
        if (!monoDirtyBlocks.contains(number) &&
            monoBlockSignatures.contains(number))
          continue;
        processed.append(number);
        changes.append(monoChangesForBlock(b));
        continue;
      }
      if (!force) {
        const quint64 signature = monoBlockSignature(b);
        const auto known = monoBlockSignatures.find(number);
        if (known != monoBlockSignatures.end() &&
            known.value() == signature)
          continue;
      }
      processed.append(number);
      changes.append(monoChangesForBlock(b));
    }
    if (!changes.isEmpty()) {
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
    for (int number : processed) {
      const auto block = doc->findBlockByNumber(number);
      if (block.isValid())
        monoBlockSignatures[number] = monoBlockSignature(block);
    }
    for (auto it = monoBlockSignatures.begin();
         it != monoBlockSignatures.end();) {
      if (it.key() >= doc->blockCount())
        it = monoBlockSignatures.erase(it);
      else
        ++it;
    }
    // The pass brought every block up to date: signatures and the
    // tracked block count are the new baseline.
    monoDirtyBlocks.clear();
    monoFullScanNeeded = false;
    monoTrackingValid = true;
    monoKnownBlockCount = doc->blockCount();
    monoSawContentsChange = false;
    applyingDerivedState = false;
    viewport()->update();
  }

public:
  std::function<void(QImage)> insertPicture;
  // Reports how many images a paste dropped (over the per-paste
  // localization cap, with localization turned off, or otherwise
  // not storable under assets/); the Editor wires this to a status
  // line notice, standalone pages leave it unset.
  std::function<void(int)> droppedPasteImages;
  // Reports a paste rejected wholesale for exceeding the size cap.
  std::function<void()> pasteTooLarge;
  WritingPage() {
    // GuidanceDocument confines image loading to bounded assets/
    // files; QTextEdit's own loadResource() override was fail-open
    // because an empty QVariant fell back to the document loader.
    setDocument(new GuidanceDocument(this));
    setFrameShape(QFrame::NoFrame);
    setBackgroundRole(QPalette::Base);
    setAutoFillBackground(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setMouseTracking(true);
    viewport()->setMouseTracking(true);
    viewport()->installEventFilter(this);
    installEventFilter(this);
    marginArrow = mirroredArrowCursor();
    document()->setBaseUrl(QUrl::fromLocalFile(dataDirectory() + "/"));
    document()->setDocumentMargin(0);
    connect(document(), &QTextDocument::contentsChanged, this, [this] {
      if (selectedImage < 0)
        return;
      if (selectedImage + 1 >= document()->characterCount()) {
        selectedImage = -1;
        return;
      }
      QTextCursor c(document());
      c.setPosition(selectedImage);
      c.setPosition(selectedImage + 1, QTextCursor::KeepAnchor);
      if (!c.charFormat().isImageFormat()) {
        selectedImage = -1;
        viewport()->update();
      }
    });
    // Typing, paste and format toggles all land here; the cached
    // pass only reworks blocks whose signature changed (the edited
    // code block, a block that gained/lost inline code, ...). The
    // pass is queued, never run inside contentsChanged: that signal
    // fires while Qt is still executing the originating edit
    // command (its edit block open, its undo command not yet
    // pushed), and nesting another edit there corrupts that command.
    connect(document(), &QTextDocument::contentsChange, this,
            [this](int position, int charsRemoved, int charsAdded) {
              noteMonoContentsChange(position, charsRemoved, charsAdded);
            });
    connect(document(), &QTextDocument::contentsChanged, this, [this] {
      // A change with no preceding contentsChange (e.g. a
      // block-format-only change) is not covered by the dirty
      // range: fall back to a full signature scan for it.
      if (!applyingDerivedState && monoTrackingValid &&
          !monoSawContentsChange)
        monoFullScanNeeded = true;
      monoSawContentsChange = false;
      scheduleMonoApply();
    });
  }
  // Force a full recompute of the runtime CJK spacing (load, font,
  // size, zoom and view switches call this from Editor).
  void applyMonoSpacing() { applyMonoSpacingBlocks(true); }
  bool isApplyingDerivedState() const { return applyingDerivedState; }
  void setSideLayout(int maxWidth, int minMargin) {
    maxContentWidth = qMax(0, maxWidth);
    minSideMargin = qMax(0, minMargin);
    updateSideMargins();
    // Viewport-width sync is derived state, like in resizeEvent:
    // it must not leave an undo step or a dirty mark behind.
    const bool wasApplyingDerivedState = applyingDerivedState;
    applyingDerivedState = true;
    applyWithoutUndo(document(), [&] {
      document()->setTextWidth(viewport()->width());
    });
    applyingDerivedState = wasApplyingDerivedState;
    fitLargeImages();
    fitTablesToWidth();
    scheduleMonoApply();
    viewport()->update();
  }
  void setFitLargeImages(bool on) {
    preferences().setValue("fitLargeImages", on);
    preferences().sync();
    fitLargeImages();
  }
  void fitLargeImages() {
    if (fittingImages)
      return;
    auto *doc = document();
    if (!doc || doc->textWidth() <= 1)
      return;
    const bool fit = preferences().value("fitLargeImages", true).toBool();
    struct Change {
      int from, to;
      QTextCharFormat format;
    };
    QList<Change> changes;
    for (auto b = doc->begin(); b.isValid(); b = b.next()) {
      const int available = qMax(
          40, qRound(doc->textWidth() - b.blockFormat().leftMargin() -
                     b.blockFormat().rightMargin() -
                     qMax(0.0, b.blockFormat().textIndent())));
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        auto frag = it.fragment();
        auto cf = frag.charFormat();
        if (!cf.isImageFormat())
          continue;
        auto img = cf.toImageFormat();
        const bool hasWanted =
            img.hasProperty(ImageMeta::WantedWidth) &&
            img.hasProperty(ImageMeta::WantedHeight) &&
            img.property(ImageMeta::WantedWidth).toDouble() > 0 &&
            img.property(ImageMeta::WantedHeight).toDouble() > 0;
        double wantedW = hasWanted
                             ? img.property(ImageMeta::WantedWidth).toDouble()
                             : (img.width() > 0 ? img.width() : 0);
        double wantedH = hasWanted
                             ? img.property(ImageMeta::WantedHeight).toDouble()
                             : (img.height() > 0 ? img.height() : 0);
        if (wantedW <= 0 || wantedH <= 0) {
          const QString file = resolveAssetFile(img.name());
          if (!file.isEmpty()) {
            const QSize size = QImageReader(file).size();
            if (size.isValid()) {
              if (wantedW <= 0)
                wantedW = size.width();
              if (wantedH <= 0)
                wantedH = size.height();
            }
          }
        }
        if (wantedW <= 0 || wantedH <= 0)
          continue;
        double targetW = wantedW, targetH = wantedH;
        const bool needStore = fit && wantedW > available;
        if (!needStore) {
          if (!hasWanted)
            continue;
          img.clearProperty(ImageMeta::WantedWidth);
          img.clearProperty(ImageMeta::WantedHeight);
        } else {
          const double scale = double(available) / wantedW;
          targetW = available;
          targetH = qMax(1.0, std::round(wantedH * scale));
          img.setProperty(ImageMeta::WantedWidth, wantedW);
          img.setProperty(ImageMeta::WantedHeight, wantedH);
        }
        const bool geometryChanged =
            std::abs(img.width() - targetW) > 0.01 ||
            std::abs(img.height() - targetH) > 0.01;
        const bool propsChanged = needStore != hasWanted;
        if (!geometryChanged && !propsChanged)
          continue;
        img.setWidth(targetW);
        img.setHeight(targetH);
        changes.append({frag.position(), frag.position() + frag.length(), img});
      }
    }
    if (changes.isEmpty())
      return;
    fittingImages = true;
    QTextCursor edit(doc);
    edit.beginEditBlock();
    for (const auto &change : changes) {
      edit.setPosition(change.from);
      edit.setPosition(change.to, QTextCursor::KeepAnchor);
      edit.setCharFormat(change.format);
    }
    edit.endEditBlock();
    fittingImages = false;
    viewport()->update();
  }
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
  void fitTablesToWidth() {
    if (applyingDerivedState)
      return;
    auto *doc = document();
    if (!doc || doc->textWidth() <= 1)
      return;
    const int available = qRound(doc->textWidth());
    if (available <= 0)
      return;
    applyingDerivedState = true;
    applyWithoutUndo(doc, [&] {
      for (auto *table : Markdown::tables(doc)) {
        QList<QTextLength> original = Markdown::originalConstraints(table);
        if (original.size() != table->columns()) {
          original = table->format().columnWidthConstraints();
          if (original.size() != table->columns())
            continue;
          Markdown::setOriginalConstraints(table, original);
        }
        const QList<int> px = resolvedWidths(table, original);
        int sum = 0;
        for (int w : px)
          sum += w;
        const QList<QTextLength> desired =
            sum <= available + table->columns()
                ? original
                : Markdown::constraintsFromWidths(
                      Markdown::fitTableWidths(px, available),
                      table->columns());
        if (desired != table->format().columnWidthConstraints() ||
            Markdown::tableWidthForConstraints(desired) !=
                table->format().width())
          Markdown::applyConstraints(table, desired);
      }
    });
    applyingDerivedState = false;
    viewport()->update();
  }
  void clearImageSelection() {
    if (selectedImage >= 0) {
      selectedImage = -1;
      viewport()->update();
    }
  }
  void copyPlain() {
    auto c = textCursor();
    if (!c.hasSelection())
      return;
    QApplication::clipboard()->setText(
        c.selectedText().replace(QChar::ParagraphSeparator, '\n'));
  }
  void copyRich() {
    auto c = textCursor();
    if (!c.hasSelection())
      return;
    auto *mime = new QMimeData;
    mime->setText(c.selectedText().replace(QChar::ParagraphSeparator, '\n'));
    std::unique_ptr<QTextDocument> copy(document()->clone());
    QTextCursor trim(copy.get());
    const int start = c.selectionStart(), end = c.selectionEnd(),
              len = end - start;
    if (start > 0) {
      trim.setPosition(0);
      trim.setPosition(start, QTextCursor::KeepAnchor);
      trim.removeSelectedText();
    }
    const int total = qMax(0, copy->characterCount() - 1);
    if (len < total) {
      trim.setPosition(len);
      trim.setPosition(total, QTextCursor::KeepAnchor);
      trim.removeSelectedText();
    }
    // Both clipboard flavors come from the trimmed clone without
    // runtime CJK spacing: the Guidance payload is recomputed on
    // load, and the plain HTML flavor must not leak our derived
    // letter-spacing either. Table widths are restored to the
    // stored originals for the same reason (RichDocument::write
    // does it again for its own clone).
    Markdown::stripMonoSpacing(copy.get());
    Markdown::restoreTableWidths(copy.get());
    {
      QTextCursor whole(copy.get());
      whole.setPosition(0);
      whole.setPosition(len, QTextCursor::KeepAnchor);
      mime->setHtml(QTextDocumentFragment(whole).toHtml());
    }
    mime->setData("application/x-guidance-rich",
                  RichDocument::write(copy.get()).toUtf8());
    QApplication::clipboard()->setMimeData(mime);
  }
  // Unified HTML insertion entry point for paste, drag-and-drop
  // and Shift+Insert: size limit, font-size normalization, bounded
  // data: image localization and invalid-image stripping all happen
  // here so no caller can bypass cleanup with a crafted fragment.
  bool pasteHtml(const QString &html) {
    if (html.size() > 16 * 1024 * 1024) {
      if (pasteTooLarge)
        pasteTooLarge();
      return false;
    }
    auto c = textCursor();
    const int startPos = c.hasSelection() ? c.selectionStart() : c.position();
    QString normalized = normalizeClipboardHtml(html);
    if (preferences().value("copyPastedImages", true).toBool())
      normalized = localizeEmbeddedImagesInHtml(normalized);
    c.insertHtml(normalized);
    const int endPos = c.position();
    const auto removed = Markdown::stripInvalidImages(document());
    int shift = 0;
    for (int pos : removed)
      if (pos >= startPos && pos < endPos)
        ++shift;
    c.setPosition(qMax(startPos, endPos - shift));
    setTextCursor(c);
    if (shift > 0 && droppedPasteImages)
      droppedPasteImages(shift);
    return true;
  }
  bool insertGuidanceRich(const QMimeData *mime) {
    if (!mime->hasFormat("application/x-guidance-rich") ||
        mime->data("application/x-guidance-rich").size() > 64 * 1024 * 1024)
      return false;
    // GuidanceDocument confines loading during parsing; RichDocument
    // additionally strips any invalid image fragments.
    GuidanceDocument temp;
    temp.setBaseUrl(document()->baseUrl());
    if (!RichDocument::read(
            &temp, QString::fromUtf8(
                       mime->data("application/x-guidance-rich"))))
      return false;
    QTextCursor c = textCursor();
    c.insertFragment(QTextDocumentFragment(&temp));
    setTextCursor(c);
    return true;
  }
  void pasteRich() {
    auto *mime = QApplication::clipboard()->mimeData();
    if (!mime)
      return;
    if (mime->hasFormat("application/x-guidance-rich") &&
        mime->data("application/x-guidance-rich").size() > 64 * 1024 * 1024)
      return;
    if (insertGuidanceRich(mime))
      return;
    if (mime->hasHtml()) {
      pasteHtml(mime->html());
      return;
    }
    if (mime->hasImage() || mime->hasUrls()) {
      insertFromMimeData(mime);
      return;
    }
    if (mime->hasText()) {
      auto c = textCursor();
      c.insertText(mime->text());
      setTextCursor(c);
    }
  }
  void pastePlain() {
    auto *mime = QApplication::clipboard()->mimeData();
    if (!mime)
      return;
    auto c = textCursor();
    c.insertText(mime->text());
    setTextCursor(c);
  }
  QString normalizeClipboardHtml(QString html) const {
    static const QRegularExpression sizeRule(
        R"(font-size\s*:\s*([0-9]+(?:\.[0-9]+)?)\s*(px|pt|em|rem|%))",
        QRegularExpression::CaseInsensitiveOption);
    double baseSize = document()->defaultFont().pointSizeF();
    if (baseSize <= 0)
      baseSize = 11.0;
    QString result;
    int last = 0;
    auto it = sizeRule.globalMatch(html);
    while (it.hasNext()) {
      const auto match = it.next();
      const double value = match.captured(1).toDouble();
      const QString unit = match.captured(2).toLower();
      double points = value;
      if (unit == "px")
        points = value * 0.75;
      else if (unit == "em" || unit == "rem")
        points = value * baseSize;
      else if (unit == "%")
        points = value * baseSize / 100.0;
      points = qBound(1.0, points, 400.0);
      result += html.mid(last, match.capturedStart() - last);
      result += QString("font-size:%1pt").arg(points, 0, 'g', 5);
      last = match.capturedEnd();
    }
    result += html.mid(last);
    return result;
  }
  void keyPressEvent(QKeyEvent *event) override {
    const bool ctrlOnly =
        (event->modifiers() & ~Qt::KeypadModifier) == Qt::ControlModifier;
    if (ctrlOnly && event->key() == Qt::Key_C) {
      if (preferences().value("copyRichByDefault", true).toBool())
        copyRich();
      else
        copyPlain();
      return;
    }
    if (ctrlOnly && event->key() == Qt::Key_V) {
      if (preferences().value("pasteRichByDefault", true).toBool())
        pasteRich();
      else
        pastePlain();
      return;
    }
    if (ctrlOnly && event->key() == Qt::Key_X) {
      auto c = textCursor();
      if (!c.hasSelection()) {
        event->ignore();
        return;
      }
      const bool rich = preferences().value("copyRichByDefault", true).toBool();
      if (rich)
        copyRich();
      else
        copyPlain();
      c.removeSelectedText();
      setTextCursor(c);
      return;
    }
    QTextEdit::keyPressEvent(event);
  }
  void contextMenuEvent(QContextMenuEvent *event) override {
    QMenu menu(this);
    const bool hasSelection = textCursor().hasSelection();
    auto *undoAction = menu.addAction("撤销", this, [this] { undo(); });
    undoAction->setEnabled(document()->isUndoAvailable());
    auto *redoAction = menu.addAction("重做", this, [this] { redo(); });
    redoAction->setEnabled(document()->isRedoAvailable());
    menu.addSeparator();
    auto *cutAction = menu.addAction("剪切", this, [this] { cut(); });
    cutAction->setEnabled(hasSelection);
    auto *copyRichAction =
        menu.addAction("复制（保留格式）", this, [this] { copyRich(); });
    copyRichAction->setEnabled(hasSelection);
    auto *copyPlainAction =
        menu.addAction("复制为纯文本", this, [this] { copyPlain(); });
    copyPlainAction->setEnabled(hasSelection);
    menu.addSeparator();
    menu.addAction("粘贴（保留格式）", this, [this] { pasteRich(); });
    menu.addAction("粘贴为纯文本", this, [this] { pastePlain(); });
    int imagePos = -1;
    QRect imageBox;
    const QPoint pos = event->pos();
    if (!imageAt(pos, &imagePos, &imageBox))
      imageAt(pos - viewport()->pos(), &imagePos, &imageBox);
    if (imagePos >= 0) {
      QTextCursor ic(document());
      ic.setPosition(imagePos);
      ic.setPosition(imagePos + 1, QTextCursor::KeepAnchor);
      if (ic.charFormat().isImageFormat()) {
        const QString name = ic.charFormat().toImageFormat().name();
        const QString filePath = resolveAssetFile(name);
        if (!filePath.isEmpty()) {
          menu.addSeparator();
          menu.addAction("打开图片", this, [filePath] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(filePath));
          });
          menu.addAction("打开所在目录", this, [filePath] {
            QDesktopServices::openUrl(
                QUrl::fromLocalFile(QFileInfo(filePath).absolutePath()));
          });
        }
      }
    }
    menu.addSeparator();
    menu.addAction("全选", this, [this] { selectAll(); });
    menu.exec(event->globalPos());
    event->accept();
  }
  bool canInsertFromMimeData(const QMimeData *data) const override {
    return data->hasImage() || data->hasUrls() ||
           QTextEdit::canInsertFromMimeData(data);
  }
  void insertFromMimeData(const QMimeData *data) override {
    if (data->hasImage()) {
      if (insertPicture)
        insertPicture(qvariant_cast<QImage>(data->imageData()));
      return;
    }
    if (data->hasUrls()) {
      bool handled = false;
      for (auto url : data->urls())
        if (url.isLocalFile()) {
          QImage image;
          decodeBoundedImageFile(url.toLocalFile(), true, image);
          if (!image.isNull() && insertPicture) {
            // Always store a copy under assets/: embedding the dropped
            // file's absolute path would leak local paths into saved
            // documents and exports, and display is asset-only now.
            insertPicture(image);
            handled = true;
          }
        }
      if (handled)
        return;
    }
    if (insertGuidanceRich(data))
      return;
    if (data->hasHtml()) {
      pasteHtml(data->html());
      return;
    }
    if (data->hasText()) {
      auto c = textCursor();
      c.insertText(data->text());
      setTextCursor(c);
      return;
    }
    QTextEdit::insertFromMimeData(data);
  }
  void paintEvent(QPaintEvent *event) override {
    QTextEdit::paintEvent(event);
    if (selectedImage < 0)
      return;
    QRect rect;
    if (!imageRectFor(selectedImage, &rect))
      return;
    QPainter painter(viewport());
    const QColor color = palette().highlight().color();
    painter.setPen(QPen(color, 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(rect.adjusted(0, 0, -1, -1));
    painter.setBrush(color);
    for (const QPoint &corner :
         {rect.topLeft(), rect.topRight(), rect.bottomLeft(), rect.bottomRight()}) {
      QRect handle(0, 0, 7, 7);
      handle.moveCenter(corner);
      painter.drawRect(handle);
    }
  }
  void mousePressEvent(QMouseEvent *event) override {
    if (event->button() == Qt::LeftButton) {
      const QPoint pos = event->position().toPoint();
      int imagePos = -1;
      QRect rect;
      if (imageAt(pos, &imagePos, &rect)) {
        int handle = 0;
        selectedImage = imagePos;
        if (nearImageHandle(rect, pos, handle)) {
          dragMode = ImageResize;
          dragImagePos = imagePos;
          dragHandle = handle;
          dragStartPos = pos;
          dragStartRect = rect;
        } else {
          QTextCursor c(document());
          c.setPosition(imagePos);
          c.setPosition(imagePos + 1, QTextCursor::KeepAnchor);
          setTextCursor(c);
        }
        viewport()->update();
        event->accept();
        return;
      }
      QTextTable *table = nullptr;
      int column = 0;
      if (tableBoundaryAt(pos, &table, &column)) {
        dragMode = TableResize;
        dragTable = table;
        dragColumn = column;
        dragStartPos = pos;
        // Drag from the stored original widths, not the fitted
        // display widths: scale converts display-pixel deltas to
        // original pixels (1.0 when the table is not fitted).
        const QList<int> displayWidths = tableColumnWidths(table);
        const QList<QTextLength> original =
            Markdown::originalConstraints(table);
        dragStartWidths =
            original.size() == table->columns()
                ? resolvedWidths(table, original)
                : displayWidths;
        int displayTotal = 0, originalTotal = 0;
        for (int w : displayWidths)
          displayTotal += w;
        for (int w : dragStartWidths)
          originalTotal += w;
        dragWidthScale = displayTotal > 0 && originalTotal > 0
                             ? double(originalTotal) / displayTotal
                             : 1.0;
        viewport()->setCursor(Qt::SplitHCursor);
        event->accept();
        return;
      }
      if (selectedImage >= 0) {
        selectedImage = -1;
        viewport()->update();
      }
    }
    QTextEdit::mousePressEvent(event);
  }
  void mouseMoveEvent(QMouseEvent *event) override {
    const QPoint pos = event->position().toPoint();
    if (dragMode == ImageResize) {
      resizeImageTo(pos);
      event->accept();
      return;
    }
    if (dragMode == TableResize) {
      resizeTableTo(pos);
      event->accept();
      return;
    }
    int imagePos = -1, handle = 0;
    QRect imageBox;
    if (imageAt(pos, &imagePos, &imageBox) &&
        nearImageHandle(imageBox, pos, handle)) {
      const bool horizontal = handle & (1 | 2);
      const bool vertical = handle & (4 | 8);
      Qt::CursorShape shape = Qt::SizeHorCursor;
      if (horizontal && vertical)
        shape = (handle == (1 | 4) || handle == (2 | 8)) ? Qt::SizeFDiagCursor
                                                         : Qt::SizeBDiagCursor;
      else if (vertical)
        shape = Qt::SizeVerCursor;
      viewport()->setCursor(shape);
      event->accept();
      return;
    }
    QTextTable *table = nullptr;
    int column = 0;
    if (tableBoundaryAt(pos, &table, &column)) {
      viewport()->setCursor(Qt::SplitHCursor);
      event->accept();
      return;
    }
    if (viewport()->cursor().shape() != Qt::IBeamCursor)
      viewport()->setCursor(Qt::IBeamCursor);
    QTextEdit::mouseMoveEvent(event);
  }
  bool eventFilter(QObject *watched, QEvent *event) override {
    if (watched == viewport() && event->type() == QEvent::Resize)
      updateScrollPastEnd();
    if (watched == viewport() && event->type() == QEvent::Leave &&
        dragMode == None)
      viewport()->setCursor(Qt::IBeamCursor);
    if (watched == this) {
      const auto type = event->type();
      if (type == QEvent::MouseButtonPress) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() == Qt::LeftButton &&
            inLeftMargin(mouse->position().toPoint())) {
          const QTextBlock block = blockAtPageY(mouse->position().toPoint().y());
          if (block.isValid()) {
            marginAnchorBlock = block.blockNumber();
            marginDragging = true;
            selectMarginLines(mouse->position().toPoint().y());
            setFocus();
            return true;
          }
        }
      } else if (type == QEvent::MouseMove) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        const QPoint pos = mouse->position().toPoint();
        if (inLeftMargin(pos)) {
          if (marginDragging)
            selectMarginLines(pos.y());
          if (!marginCursorActive) {
            setCursor(marginArrow);
            marginCursorActive = true;
          }
          return true;
        }
        if (marginCursorActive && !marginDragging) {
          setCursor(Qt::ArrowCursor);
          marginCursorActive = false;
        }
      } else if (type == QEvent::MouseButtonRelease) {
        if (marginDragging) {
          marginDragging = false;
          return true;
        }
      } else if (type == QEvent::Leave) {
        if (marginCursorActive && !marginDragging) {
          setCursor(Qt::ArrowCursor);
          marginCursorActive = false;
        }
      }
    }
    return QTextEdit::eventFilter(watched, event);
  }
  void mouseReleaseEvent(QMouseEvent *event) override {
    if (dragMode != None) {
      const bool wasImageResize = dragMode == ImageResize;
      dragMode = None;
      dragTable = nullptr;
      dragImagePos = -1;
      viewport()->setCursor(Qt::IBeamCursor);
      if (wasImageResize)
        fitLargeImages();
      event->accept();
      return;
    }
    QTextEdit::mouseReleaseEvent(event);
  }
  void updateScrollPastEnd() {
    if (adjustingScrollMargin)
      return;
    auto format = document()->rootFrame()->frameFormat();
    const qreal extra = qMax(0, viewport()->height());
    if (qAbs(format.bottomMargin() - extra) <= 0.5)
      return;
    format.setBottomMargin(extra);
    adjustingScrollMargin = true;
    document()->rootFrame()->setFrameFormat(format);
    adjustingScrollMargin = false;
  }
  void resizeEvent(QResizeEvent *event) override {
    // QTextEdit synchronizes the document text width with the
    // viewport inside its own resize handling (and a viewport
    // margin change can do the same before any nested resizeEvent
    // runs); that width sync changes the root frame format and
    // would otherwise leave a GroupFormatChange undo step and a
    // dirty mark for what is only a window resize. Treat the
    // margins/base/sync segment as derived state. A nested
    // resizeEvent triggered from inside it sees the flag already
    // set and restores it on the way out.
    const bool wasApplyingDerivedState = applyingDerivedState;
    applyingDerivedState = true;
    applyWithoutUndo(document(), [&] {
      updateSideMargins();
      QTextEdit::resizeEvent(event);
      document()->setTextWidth(viewport()->width());
    });
    applyingDerivedState = wasApplyingDerivedState;
    fitLargeImages();
    fitTablesToWidth();
    scheduleMonoApply();
    updateScrollPastEnd();
  }
};

class Editor : public QFrame {
  WritingPage *page = new WritingPage;
  Formatting formatting{page};
  Office *office = new Office(page, &formatting);
  QMarkdownTextEdit *source = new QMarkdownTextEdit;
  QStackedWidget *pages = new QStackedWidget;
  QToolBar *tools = new QToolBar;
  QToolBar *tableTools = new QToolBar;
  QToolBar *codeTools = new QToolBar;
  QToolBar *inlineTools = new QToolBar;
  QToolBar *sourceExtraTools = nullptr;
  QToolButton *modeButton = nullptr;
  QAction *language = nullptr;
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
  QAction *bold, *italic, *strike;
  bool loading = false;
  QString markdown, html;
  QToolButton *scale = new QToolButton;
  QStringList appliedDefaultQueue;
  QString appliedEnglishOverride;
  bool applyingScriptFonts = false;
  qreal baseSize = QFontInfo(page->font()).pointSizeF();
  int zoomSteps = 0;
  int wheelDelta = 0;
  QWidget *navPane = new QWidget;
  QListWidget *outline = new QListWidget;

  static int &cursorFlashDefault() {
    static int value = QApplication::cursorFlashTime();
    return value;
  }
  void refreshSourceHighlightFormats() {
    if (!source || !source->highlighter())
      return;
    // Source view uses the same code font at the same size as the
    // rich view: the system fixed font at the document default
    // size (zoom lives there). Syncing the widget font also keeps
    // the line-number area (which measures this font) in step.
    double size = page->document()->defaultFont().pointSizeF();
    if (size <= 0)
      size = source->font().pointSizeF();
    if (size <= 0)
      size = source->document()->defaultFont().pointSizeF();
    if (size <= 0)
      return;
    QFont codeFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    codeFont.setFixedPitch(true);
    codeFont.setStyleHint(QFont::Monospace);
    codeFont.setPointSizeF(size);
    source->setFont(codeFont);
    source->document()->setDefaultFont(codeFont);
    MarkdownHighlighter::refreshTextFormats(qMax(1, qRound(size)));
    source->highlighter()->rehighlight();
  }
  void applyCursorOptions() {
    const bool block = preferences().value("blockCursor", false).toBool();
    int pageWidth = 1, sourceWidth = 1;
    if (block) {
      pageWidth = qMax(
          2, QFontMetrics(page->document()->defaultFont()).horizontalAdvance('M'));
      sourceWidth = qMax(
          2, QFontMetrics(source->document()->defaultFont()).horizontalAdvance('M'));
    }
    page->setCursorWidth(pageWidth);
    source->setCursorWidth(sourceWidth);
  }
  void setCursorBlink(bool on) {
    preferences().setValue("cursorBlink", on);
    int normal = cursorFlashDefault();
    if (normal <= 0)
      normal = 1000;
    QApplication::setCursorFlashTime(on ? normal : 0);
  }
  void trimUndoStacks() {
    // Derived edits run with undo recording off, so they should
    // never reach here; guard anyway -- trimming the live stack
    // mid-apply would shift it under applyWithoutUndo's saved
    // state and corrupt the history.
    if (page->isApplyingDerivedState())
      return;
    const int limit =
        qBound(1, preferences().value("undoLimit", 50).toInt(), 2000);
    trimUndoHistory(page->document(), limit);
    trimUndoHistory(source->document(), limit);
  }
  void configureUndoLimit() {
    bool ok = false;
    const int current =
        qBound(1, preferences().value("undoLimit", 50).toInt(), 2000);
    const int value = QInputDialog::getInt(this, "撤销历史次数", "保留的撤销步数：",
                                           current, 1, 2000, 1, &ok);
    if (!ok)
      return;
    preferences().setValue("undoLimit", value);
    preferences().sync();
    trimUndoStacks();
  }
  void applyMarginPreset() {
    const int index =
        qBound(0, preferences().value("editorMarginPreset", 0).toInt(), 2);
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
  void customizeMarginPresets() {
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
  void zoom(int steps) {
    int next = qBound(qMin(0, 6 - qRound(baseSize)), steps, 32);
    QScopedValueRollback<bool> guard(loading, true);
    auto font = page->document()->defaultFont();
    font.setPointSizeF(baseSize + next);
    page->document()->setDefaultFont(font);
    source->QPlainTextEdit::zoomIn(next - zoomSteps);
    zoomSteps = next;
    preferences().setValue("zoom", next);
    refreshSourceHighlightFormats();
    applyCursorOptions();
    page->applyMonoSpacing();
    scale->setText(QString::number(qRound(100 * (baseSize + next) / baseSize)) +
                   "%");
  }
  void applyDefaultScriptFonts() {
    if (applyingScriptFonts)
      return;
    auto *doc = page->document();
    QStringList primary = preferences().value("fontQueue").toStringList();
    if (primary.isEmpty() && preferences().contains("font"))
      primary << preferences().value("font").toString();
    if (primary.isEmpty())
      primary = doc->defaultFont().families();
    const QString english =
        preferences().value("englishFontOverride").toString();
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
          changes.append({frag.position() + i, frag.position() + j, nf});
          i = j;
        }
      }
    }
    if (changes.isEmpty()) {
      appliedDefaultQueue = primary;
      appliedEnglishOverride = english;
      return;
    }
    applyingScriptFonts = true;
    QTextCursor edit(doc);
    edit.beginEditBlock();
    for (const auto &change : changes) {
      edit.setPosition(change.from);
      edit.setPosition(change.to, QTextCursor::KeepAnchor);
      edit.setCharFormat(change.format);
    }
    edit.endEditBlock();
    doc->clearUndoRedoStacks();
    appliedDefaultQueue = primary;
    appliedEnglishOverride = english;
    applyingScriptFonts = false;
  }
  void applyGlobal() {
    QScopedValueRollback<bool> guard(loading, true);
    QFont font = QApplication::font();
    QStringList queue = preferences().value("fontQueue").toStringList();
    if (queue.isEmpty() && preferences().contains("font"))
      queue << preferences().value("font").toString();
    if (!queue.isEmpty())
      font.setFamilies(queue);
    baseSize =
        qBound(5.0, preferences()
                        .value("fontSize", QFontInfo(font).pointSizeF())
                        .toDouble(),
               200.0);
    page->document()->setDefaultFont(font);
    zoom(preferences().value("zoom", 0).toInt());
    applyDefaultScriptFonts();
  }

public:
  QIcon icon(const QString &path) const {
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

private:
  void spaceParagraphs() {
    QTextCursor edit(page->document());
    edit.beginEditBlock();
    for (auto b = page->document()->begin(); b.isValid(); b = b.next()) {
      QTextCursor cursor(b);
      auto format = b.blockFormat();
      format.setLineHeight(format.headingLevel() ? 130 : 155,
                           QTextBlockFormat::ProportionalHeight);
      format.setBottomMargin(b.textList() ? 2 : 10);
      if (Markdown::code(b))
        codeAppearance(format);
      cursor.setBlockFormat(format);
    }
    edit.endEditBlock();
    page->document()->clearUndoRedoStacks();
  }
  double headingSize(int level) const {
    static const double scale[] = {2.0, 1.6, 1.35, 1.2, 1.1, 1.0};
    double body = page->document()->defaultFont().pointSizeF();
    if (body <= 0)
      body = QFontInfo(page->font()).pointSizeF();
    return level > 0 ? body * scale[qBound(1, level, 6) - 1] : body;
  }
  void normalizeHeadings() {
    bool changed = false;
    auto *doc = page->document();
    QTextCursor edit(doc);
    edit.beginEditBlock();
    for (auto b = doc->begin(); b.isValid(); b = b.next()) {
      int level = b.blockFormat().headingLevel();
      if (level <= 0)
        continue;
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        auto frag = it.fragment();
        auto f = frag.charFormat();
        if (!f.hasProperty(QTextFormat::FontSizeAdjustment))
          continue;
        f.clearProperty(QTextFormat::FontSizeAdjustment);
        if (f.fontPointSize() <= 0)
          f.setFontPointSize(headingSize(level));
        QTextCursor fc(doc);
        fc.setPosition(frag.position());
        fc.setPosition(frag.position() + frag.length(), QTextCursor::KeepAnchor);
        fc.setCharFormat(f);
        changed = true;
      }
    }
    edit.endEditBlock();
    if (changed)
      doc->clearUndoRedoStacks();
  }
  void updateOutline() {
    QSignalBlocker block(outline);
    outline->clear();
    auto *doc = page->document();
    for (auto b = doc->begin(); b.isValid(); b = b.next()) {
      int level = b.blockFormat().headingLevel();
      if (level <= 0)
        continue;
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
  void goToHeading(QListWidgetItem *item) {
    if (!item || !(item->flags() & Qt::ItemIsEnabled))
      return;
    auto b = page->document()->findBlock(item->data(Qt::UserRole).toInt());
    if (!b.isValid())
      return;
    QTextCursor c(b);
    c.setPosition(b.position());
    c.setPosition(b.position() + b.length() - 1, QTextCursor::KeepAnchor);
    page->setTextCursor(c);
    page->ensureCursorVisible();
    page->setFocus();
  }
  void render() {
    if (RichDocument::read(page->document(), html)) {
      normalizeHeadings();
      applyDefaultScriptFonts();
      page->fitLargeImages();
      page->fitTablesToWidth();
      page->applyMonoSpacing();
      page->updateScrollPastEnd();
      updateContext();
      updateOutline();
      return;
    }
    if (html.isEmpty() || markdown.contains("```") || markdown.contains('`') ||
        markdown.contains("<!--guidance-tables:") ||
        markdown.contains("<span ") || markdown.contains("![") ||
        markdown.contains("- [") || markdown.contains("> "))
      Markdown::read(page->document(), markdown);
    else {
      // Qt exports the view's zoom as a body font size. Inherit the current
      // view size instead, leaving explicit inline formatting intact.
      static const QRegularExpression bodySize("<body\\b[^>]*>");
      QString content = html;
      page->setHtml(content.replace(bodySize, "<body>"));
      // Same boundary as Markdown::read/RichDocument::read: HTML stored by
      // older versions may reference images outside assets/.
      Markdown::stripInvalidImages(page->document());
    }
    spaceParagraphs();
    normalizeHeadings();
    applyDefaultScriptFonts();
    page->fitLargeImages();
    page->fitTablesToWidth();
    page->applyMonoSpacing();
    page->updateScrollPastEnd();
    updateContext();
    updateOutline();
  }
  void showSource(bool raw) {
    // Serialize the outgoing view first: rich -> markdown/html for
    // the source widget, or source text -> markdown (rich cleared)
    // for rendering. Flushing here also stops the debounce timer,
    // so it can never fire against the newly shown page.
    flushPendingEdits();
    QScopedValueRollback<bool> guard(loading, true);
    office->updateSourceModeActions(raw);
    tools->setEnabled(!raw);
    if (sourceExtraTools)
      sourceExtraTools->setDisabled(raw);
    if (modeButton)
      modeButton->setToolTip(raw ? QStringLiteral("返回排版")
                                 : QStringLiteral("源码"));
    if (raw)
      source->setPlainText(markdown);
    else
      render();
    pages->setCurrentWidget(raw ? static_cast<QWidget *>(source) : page);
    updateContext();
    setFocusProxy(pages->currentWidget());
    pages->currentWidget()->setFocus();
    // The text swap above ran against the old page, so refresh the
    // status line for the newly visible document immediately
    // instead of waiting for its next cursor movement.
    office->sync();
  }
  void codeAppearance(QTextBlockFormat &format) {
    format.setBackground(palette().base().color().lightness() > 128
                             ? QColor("#edf1f6")
                             : QColor("#353943"));
    format.setLineHeight(145, QTextBlockFormat::ProportionalHeight);
    format.setLeftMargin(12);
    format.setRightMargin(12);
    format.setBottomMargin(0);
    format.setTopMargin(0);
    format.setNonBreakableLines(true);
  }
  bool hasInlineCode() const {
    auto c = page->textCursor();
    if (Markdown::code(c.block()))
      return false;
    auto *doc = page->document();
    if (!c.hasSelection())
      return c.charFormat().fontFixedPitch();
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
  void updateContext() {
    auto c = page->textCursor();
    bool visual = pages->currentWidget() == page;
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
  QTextCursor codeRange() {
    auto c = page->textCursor();
    auto a = c.block(), b = a;
    while (Markdown::code(a.previous()))
      a = a.previous();
    while (Markdown::code(b.next()))
      b = b.next();
    c.setPosition(a.position());
    c.setPosition(b.position() + b.length() - 1, QTextCursor::KeepAnchor);
    return c;
  }
  void exitCode() {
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
      append.insertBlock(QTextBlockFormat(), QTextCharFormat());
      page->setTextCursor(append);
    }
    page->setFocus();
    updateContext();
  }
  void blockStyle(bool code, QString lang = {}) {
    auto c = page->textCursor();
    if (code && c.currentTable())
      return;
    if (code && Markdown::code(c.block()))
      c = codeRange();
    c.beginEditBlock();
    if (code && !c.hasSelection() && !Markdown::code(c.block()) &&
        !c.block().text().isEmpty()) {
      c.movePosition(QTextCursor::EndOfBlock);
      c.insertBlock(QTextBlockFormat(), QTextCharFormat());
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
        f = QTextBlockFormat();
        if (turnOn) {
          codeAppearance(f);
          f.setProperty(QTextFormat::BlockCodeLanguage, lang);
          f.setProperty(QTextFormat::BlockCodeFence, QString("`"));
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
  void codeActions() {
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
      c.mergeBlockFormat(f);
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
      c.beginEditBlock();
      c.removeSelectedText();
      c.setBlockFormat(QTextBlockFormat());
      c.setBlockCharFormat(QTextCharFormat());
      if (c.block().next().isValid()) {
        auto next = c.block().next().blockFormat();
        c.deleteChar();
        c.setBlockFormat(next);
      }
      c.endEditBlock();
      page->setTextCursor(c);
      page->setFocus();
      updateContext();
    });
  }
  void task() {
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
    page->setFocus();
  }
  static void rememberInlineBase(QTextCharFormat &f) {
    if (f.hasProperty(InlineMeta::FamilySet))
      return;
    const bool hasFamily = f.hasProperty(QTextFormat::FontFamilies);
    f.setProperty(InlineMeta::FamilySet, hasFamily);
    f.setProperty(InlineMeta::Family,
                  hasFamily ? f.fontFamilies().toStringList().value(0) : QString());
    f.setProperty(InlineMeta::PointSize, f.fontPointSize());
  }
  static bool restoreInlineBase(QTextCharFormat &f) {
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
    if (size > 0)
      f.setFontPointSize(size);
    else
      f.clearProperty(QTextFormat::FontPointSize);
    f.clearProperty(InlineMeta::FamilySet);
    f.clearProperty(InlineMeta::Family);
    f.clearProperty(InlineMeta::PointSize);
    return true;
  }
  void setInlineCode(bool enable) {
    auto original = page->textCursor();
    if (Markdown::code(original.block()))
      return;
    auto *doc = page->document();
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
      if (!found) {
        // Empty inline code carries formatting only; clear the insertion
        // format so typing no longer stays in code style.
        if (!original.charFormat().fontFixedPitch())
          return;
        auto f = original.charFormat();
        f.clearProperty(QTextFormat::FontFixedPitch);
        if (!restoreInlineBase(f)) {
          QTextCharFormat neighbor;
          if (nearestNeighbor(b, original.position(), original.position(),
                              neighbor)) {
            f = neighbor;
            f.clearProperty(QTextFormat::FontFixedPitch);
          } else {
            f.clearProperty(QTextFormat::FontFamilies);
            f.clearProperty(QTextFormat::FontPointSize);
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
          if (!restoreInlineBase(f)) {
            QTextCharFormat neighbor;
            if (nearestNeighbor(b, from, to, neighbor)) {
              f = neighbor;
              f.clearProperty(QTextFormat::FontFixedPitch);
            } else {
              f.clearProperty(QTextFormat::FontFamilies);
              int level = b.blockFormat().headingLevel();
              if (level > 0) {
                f.setFontPointSize(headingSize(level));
                f.setFontWeight(QFont::Bold);
              } else {
                f.clearProperty(QTextFormat::FontPointSize);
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
  void toggleInlineCode() {
    if (Markdown::code(page->textCursor().block()))
      return;
    setInlineCode(!hasInlineCode());
    page->applyMonoSpacing();
  }
  void extraTools(QToolBar *bar) {
    bar->addAction(icon("M3 20L10 4h2l7 16M6 14h10M16 5h6M19 5v5"),
                   "字体和字号", this, [this] {
                     formatting.fonts([this] { applyGlobal(); });
                     page->applyMonoSpacing();
                   });
    bar->addAction(icon("M5 4v7a7 7 0 0 0 14 0V4M4 22h16"), "下划线",
                   QKeySequence::Underline, this,
                   [this] { page->setFontUnderline(!page->fontUnderline()); });
    bar->addAction(icon("M5 15L17 3l4 4L9 19zM3 21h10"), "高亮", this, [this] {
      QColor color(preferences().value("highlightColor", "#ffff00").toString());
      if (!color.isValid())
        color = QColor("#ffff00");
      auto allHighlighted = [this] {
        auto c = page->textCursor();
        if (!c.hasSelection())
          return false;
        bool any = false;
        const int start = c.selectionStart(), end = c.selectionEnd();
        for (auto b = page->document()->findBlock(start);
             b.isValid() && b.position() < end; b = b.next()) {
          if (Markdown::code(b))
            continue;
          for (auto it = b.begin(); !it.atEnd(); ++it) {
            auto frag = it.fragment();
            auto f = frag.charFormat();
            if (Markdown::special(f) && !f.fontFixedPitch())
              continue;
            const int from = qMax(start, frag.position());
            const int to = qMin(end, frag.position() + frag.length());
            if (from >= to)
              continue;
            any = true;
            if (!f.hasProperty(QTextFormat::BackgroundBrush))
              return false;
          }
        }
        return any;
      };
      auto c = page->textCursor();
      if (!c.hasSelection()) {
        QTextCursor word = c;
        word.select(QTextCursor::WordUnderCursor);
        if (word.hasSelection()) {
          page->setTextCursor(word);
        } else if (!Markdown::code(c.block()) &&
                   (!Markdown::special(page->currentCharFormat()) ||
                    page->currentCharFormat().fontFixedPitch())) {
          QTextCharFormat f = page->currentCharFormat();
          if (f.hasProperty(QTextFormat::BackgroundBrush))
            f.clearBackground();
          else
            f.setBackground(color);
          page->setCurrentCharFormat(f);
          return;
        } else {
          return;
        }
      }
      const bool remove = allHighlighted();
      formatting.changeSelection([remove, color](QTextCharFormat &f) {
        if (remove)
          f.clearBackground();
        else
          f.setBackground(color);
      });
    });
    bar->addAction(
        icon("M4 19l6-15h2l6 15M6 14h10M3 22h18"), "文字颜色", this, [this] {
          auto color = QColorDialog::getColor(page->textColor(), this);
          if (color.isValid())
            formatting.changeSelection(
                [color](auto &f) { f.setForeground(color); });
        });
    bar->addAction(icon("M3 4h14M10 4v14M4 19L20 3M16 17l5 5M21 17l-5 5"),
                   "清除选中格式", this, [this] {
                     formatting.changeSelection(
                         [](auto &f) { f = QTextCharFormat(); });
                   });
    bar->addSeparator();
    bar->addAction(icon("M4 6h6v8l-5 5m-1-7h6M14 6h6v8l-5 5m-1-7h6"), "引用",
                   this, [this] { blockStyle(false); });
    bar->addAction(icon("M4 4h16v16H4zM7 12l3 3 7-7"),
                   "任务列表：待办 / 完成 / 普通列表", this,
                   [this] { task(); });
    auto *inlineCode = bar->addAction(
        icon("M8 7l-5 5 5 5M16 7l5 5-5 5"), "行内代码", this,
        [this] { toggleInlineCode(); });
    inlineCode->setToolTip("行内代码（再次点击或使用“退出行内代码”取消）");
    auto *code = bar->addAction(icon("M2 4h20v16H2zM6 8l4 4-4 4M13 16h5"),
                                "代码块", QKeySequence("Ctrl+Alt+C"), this,
                                [this] { blockStyle(true); });
    bar->addAction(icon("M3 12h18"), "分隔线", this, [this] {
      auto c = page->textCursor();
      c.insertHtml("<hr>");
      c.insertBlock(QTextBlockFormat(), QTextCharFormat());
      page->setTextCursor(c);
    });
    bar->addSeparator();
    auto *image =
        bar->addAction(icon("M3 4h18v16H3zM3 17l5-5 4 4 4-6 5 6M8 8h1"), "图片",
                       this, [this] { formatting.picture(); page->fitLargeImages(); });
    image->setToolTip("插入图片（双击图片编辑尺寸）");
    auto *table =
        bar->addAction(icon("M3 4h18v16H3zM3 10h18M3 15h18M9 4v16M15 4v16"),
                       "表格", this, [this] { formatting.table(); });
    for (auto *action : {code, image, table})
      qobject_cast<QToolButton *>(bar->widgetForAction(action))
          ->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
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
          Markdown::layoutTable(t, widths, padding);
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
  void syncTools() {
    auto format = page->currentCharFormat();
    bold->setChecked(format.fontWeight() >= QFont::Bold);
    italic->setChecked(format.fontItalic());
    strike->setChecked(format.fontStrikeOut());
  }
  void heading(int level) {
    auto original = page->textCursor();
    auto c = original;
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
      f.setFontPointSize(preset);
      f.setFontWeight(level ? QFont::Bold : QFont::Normal);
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
        f.setFontPointSize(preset);
        f.setFontWeight(level ? QFont::Bold : QFont::Normal);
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
  void list(QTextListFormat::Style type) {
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
    page->setFocus();
  }
  QAction *toggle(const QString &name, QKeySequence key,
                  std::function<void(QTextCharFormat &, bool)> change) {
    auto *action = tools->addAction(name);
    action->setShortcut(key);
    action->setCheckable(true);
    connect(action, &QAction::triggered, this, [this, change](bool on) {
      QTextCharFormat format;
      change(format, on);
      page->mergeCurrentCharFormat(format);
      page->setFocus();
    });
    return action;
  }
  void insertLink() {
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
  bool eventFilter(QObject *object, QEvent *event) override {
    if (object == page->viewport() &&
        event->type() == QEvent::MouseButtonDblClick) {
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
    if (event->type() == QEvent::Wheel) {
      auto *wheel = static_cast<QWheelEvent *>(event);
      if (wheel->modifiers().testFlag(Qt::ControlModifier)) {
        wheelDelta += wheel->angleDelta().y();
        if (int count = wheelDelta / 120) {
          zoom(zoomSteps + count);
          wheelDelta %= 120;
        }
        wheel->accept();
        return true;
      }
    }
    if (object == page->viewport() &&
        event->type() == QEvent::MouseButtonRelease) {
      auto *mouse = static_cast<QMouseEvent *>(event);
      auto href = page->anchorAt(mouse->position().toPoint());
      if (mouse->modifiers() & Qt::ControlModifier && !href.isEmpty()) {
        openExternalUrl(href);
        return true;
      }
    }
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

public:
  std::function<void(const QString &, const QString &)> edited;
  void setupFileActions(std::function<void()> create,
                        std::function<void()> save) {
    office->newEntry = create;
    office->save = save;
  }
  QMenuBar *takeMenuBar() {
    QMenuBar *bar = office->menuWidget();
    office->setParent(this);
    office->hide();
    return bar;
  }
  void setupResetLayout(std::function<void()> reset) {
    office->resetLayout = std::move(reset);
  }
  void setupDataLocation(std::function<bool(const QString &)> choose) {
    office->chooseDataLocation = std::move(choose);
  }
  void resetLayoutState() {
    if (office->navAction)
      office->navAction->setChecked(false);
    navPane->setVisible(false);
  }
  QList<QToolBar *> toolbars() const { return office->toolbars(); }
  QList<QToolBar *> contextToolbars() const {
    return office->contextToolbars();
  }
  void syncToolbarChecks() { office->syncToolbarChecks(); }
  void matchMenuBarStyle() { office->matchMenuBarStyle(); }
  void refreshContext() { updateContext(); }
  explicit Editor() {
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
    connect(mode, &QToolButton::toggled, extra, &QToolBar::setDisabled);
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
              .arg(preferences().value("copyPastedImages", true).toBool()
                       ? QString()
                       : QStringLiteral("（可在「视图」开启粘贴保存内嵌图"
                                        "片后重试）")));
    };
    page->pasteTooLarge = [this] {
      office->flashStatus(
          QStringLiteral("粘贴内容过大，已取消粘贴。"));
    };
    applyGlobal();
    auto *line = new QFrame;
    line->setFrameShape(QFrame::HLine);
    line->setFrameShadow(QFrame::Sunken);
    layout->addWidget(line);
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
    bold = toggle("加粗", QKeySequence::Bold, [](auto &f, bool on) {
      f.setFontWeight(on ? QFont::Bold : QFont::Normal);
    });
    italic = toggle("斜体", QKeySequence::Italic,
                    [](auto &f, bool on) { f.setFontItalic(on); });
    strike = toggle("删除线", QKeySequence("Ctrl+Shift+X"),
                    [](auto &f, bool on) { f.setFontStrikeOut(on); });
    bold->setIcon(icon("M6 4h7a4 4 0 010 8H6zM6 12h8a4 4 0 010 8H6zM7 4v16"));
    italic->setIcon(icon("M11 4h9M4 20h9M15 4L9 20"));
    strike->setIcon(
        icon("M18 7c0-5-12-5-12 0 0 2 2 3 5 4M17 15c3 6-10 8-12 2M3 12h18"));
    tools->addAction(
        icon("M9 5H7a5 5 0 000 10h3M15 5h2a5 5 0 010 10h-3M7 10h10"), "链接",
        QKeySequence("Ctrl+K"), this, &Editor::insertLink);
    tools->addSeparator();
    tools->addAction(icon("M9 5h12M9 12h12M9 19h12M3 5h1M3 12h1M3 19h1"),
                     "无序列表", this,
                     [this] { list(QTextListFormat::ListDisc); });
    tools->addAction(
        icon("M10 6h11M10 17h11M3 4l2-1v6M3 15c1-3 6-1 3 2l-3 3h4"), "有序列表",
        this, [this] { list(QTextListFormat::ListDecimal); });
    tools->addSeparator();
    auto *undo = tools->addAction(icon("M4 11l5-5M4 11l5 5M4 11h11q6 0 6 7"),
                                  "撤销", page, &QTextEdit::undo);
    auto *redo =
        tools->addAction(icon("M20 11l-5-5M20 11l-5 5M20 11H9q-6 0-6 7"),
                         "重做", page, &QTextEdit::redo);
    undo->setEnabled(false);
    redo->setEnabled(false);
    connect(page, &QTextEdit::undoAvailable, undo, &QAction::setEnabled);
    connect(page, &QTextEdit::redoAvailable, redo, &QAction::setEnabled);
    connect(page, &QTextEdit::currentCharFormatChanged, this,
            &Editor::syncTools);
    connect(page, &QTextEdit::cursorPositionChanged, this, &Editor::syncTools);
    serializeTimer.setSingleShot(true);
    serializeTimer.setInterval(120);
    connect(&serializeTimer, &QTimer::timeout, this,
            [this] { flushPendingEdits(); });
    connect(page, &QTextEdit::textChanged, this, [this] {
      if (loading || page->isApplyingDerivedState() ||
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
    // having a receiver also suppresses the vendored openUrl fallback.
    connect(source, &QMarkdownTextEdit::urlClicked, this,
            [](const QString &url) { openExternalUrl(url); });
    connect(mode, &QToolButton::toggled, this,
            [this](bool raw) { showSource(raw); });
    outlineTimer.setSingleShot(true);
    connect(&outlineTimer, &QTimer::timeout, this, &Editor::updateOutline);
    connect(page->document(), &QTextDocument::contentsChanged, this, [this] {
      if (!loading)
        outlineTimer.start(120);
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
    office->navigation = [this](bool on) { navPane->setVisible(on); };
    office->openFontOptions = [this] {
      formatting.fonts([this] { applyGlobal(); });
      page->applyMonoSpacing();
    };
    office->setMarginPreset = [this](int index) {
      preferences().setValue("editorMarginPreset", index);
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
      preferences().setValue("blockCursor", on);
      applyCursorOptions();
    };
    office->build(layout, tools, extra, tableTools, codeTools, inlineTools,
                  mode, bar, [this](int level) { heading(level); });
    // The source editor drives the same status-line sync as the
    // rich page (Office::sync follows the visible document).
    connect(source, &QPlainTextEdit::cursorPositionChanged, office,
            &Office::sync);
    connect(source, &QPlainTextEdit::selectionChanged, office, &Office::sync);
    connect(source, &QPlainTextEdit::textChanged, office, &Office::sync);
    navPane->setVisible(office->navAction && office->navAction->isChecked());
    if (!preferences().value("cursorBlink", true).toBool())
      QApplication::setCursorFlashTime(0);
    applyCursorOptions();
    applyMarginPreset();
    connect(page->document(), &QTextDocument::undoCommandAdded, this,
            [this] { trimUndoStacks(); });
    connect(source->document(), &QTextDocument::undoCommandAdded, this,
            [this] { trimUndoStacks(); });
    trimUndoStacks();
    updateOutline();
  }
  bool isSourceMode() const {
    return pages && pages->currentWidget() == source;
  }
  void setSourceMode(bool raw) {
    if (modeButton && modeButton->isChecked() != raw) {
      QSignalBlocker block(modeButton);
      modeButton->setChecked(raw);
    }
    if (isSourceMode() == raw)
      return;
    showSource(raw);
  }
  // The currently visible editor's document and cursor. Office uses
  // these for find/replace so search never touches the hidden page.
  QTextDocument *activeDocument() const {
    return isSourceMode() ? source->document() : page->document();
  }
  QTextCursor activeCursor() const {
    return isSourceMode() ? source->textCursor() : page->textCursor();
  }
  void setActiveCursor(const QTextCursor &cursor) {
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
  void focusActiveEditor() {
    if (auto *widget = pages->currentWidget())
      widget->setFocus();
  }
  Office *officeWidget() const { return office; }
  // Serialize pending edits now and deliver them through edited().
  // Returns true when a pending serialization was flushed. No-op
  // while loading (load-time text changes never mark pending, and
  // every flush point flushes before loading is set).
  bool flushPendingEdits() {
    if (!serializePending || loading)
      return false;
    serializePending = false;
    serializeTimer.stop();
    if (pages->currentWidget() == source) {
      markdown = source->toPlainText();
      html.clear();
    } else {
      markdown = Markdown::write(page->document());
      html = RichDocument::write(page->document());
    }
    if (edited)
      edited(markdown, html);
    return true;
  }
  void load(const QString &body, const QString &rich) {
    // The outgoing entry's last keystrokes must reach its edited()
    // consumer before its documents are overwritten.
    flushPendingEdits();
    page->clearImageSelection();
    loading = true;
    markdown = body;
    html = rich;
    if (pages->currentWidget() == page)
      render();
    else {
      source->setPlainText(body);
      outline->clear();
      outline->addItem("无标题书签");
    }
    syncTools();
    loading = false;
  }
};
