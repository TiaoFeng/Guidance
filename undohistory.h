#pragma once
#include <QtWidgets>
#include <functional>

// QTextDocument does not expose its undo limit publicly. Trim the oldest
// edit blocks from its internal undo stack so Ctrl+Z keeps only the
// configured number of steps without splitting a multi-command block:
// every command of a block between beginEditBlock()/endEditBlock() has
// block_part set, and the last one also has block_end set.
#define private public
#include <QtGui/private/qtextdocument_p.h>
#undef private

inline void trimUndoHistory(QTextDocument *doc, int undoLimit) {
  if (!doc || undoLimit <= 0)
    return;
  auto *priv = QTextDocumentPrivate::get(doc);
  if (priv->undoStack.isEmpty())
    return;
  // Index just past the edit block (step) starting at `start`: a lone
  // command is its own step, a block_part run ends after its block_end.
  auto stepEnd = [priv](int start) {
    if (start < 0 || start >= priv->undoStack.size())
      return start;
    if (!priv->undoStack.at(start).block_part)
      return start + 1;
    int i = start;
    while (i < priv->undoStack.size() && !priv->undoStack.at(i).block_end)
      ++i;
    return qMin(i + 1, int(priv->undoStack.size()));
  };
  // Undo steps are the blocks among the applied commands; commands in
  // the redo tail (indices >= undoState) do not count towards the limit.
  const int applied = qBound(0, priv->undoState, priv->undoStack.size());
  int steps = 0;
  for (int i = 0; i < applied;) {
    const int next = stepEnd(i);
    if (next <= i)
      break;
    i = next;
    ++steps;
  }
  if (steps > undoLimit) {
    // Drop whole oldest blocks until exactly undoLimit steps remain.
    int removeEnd = 0;
    for (int excess = steps - undoLimit; excess > 0 && removeEnd < applied;
         --excess) {
      const int next = stepEnd(removeEnd);
      if (next <= removeEnd)
        break;
      removeEnd = next;
    }
    removeEnd = qMin(removeEnd, applied);
    if (removeEnd > 0) {
      priv->undoStack.remove(0, removeEnd);
      priv->undoState -= removeEnd;
      // Keep the saved-state marker pointing at the same logical
      // state. A marker at or past the removed prefix shifts with
      // it (the boundary lands exactly on the new stack bottom);
      // a marker inside the removed prefix -- including the initial
      // 0 -- names a state that no longer exists, so invalidate it
      // with -1 instead of clamping to 0, which would falsely
      // report "unmodified" once the retained steps are undone.
      if (priv->modifiedState >= removeEnd)
        priv->modifiedState -= removeEnd;
      else
        priv->modifiedState = -1;
    }
  }
}

// Run derived (recomputed) formatting edits without touching the
// undo stack, the redo tail, or the modified state. While `apply`
// runs, recording is switched off at the source: clearing the
// private undoEnabled flag makes Qt's appendUndoItem return
// immediately, so no derived command is appended, no
// undoCommandAdded fires (listeners such as the undo-history
// trimmer therefore never see -- and cannot corrupt -- the stack
// mid-apply), and an existing redo tail, custom undo items
// included, is never truncated. Calling enableUndoRedo(false)
// instead would clear both stacks and destroy those items, and
// snapshot/restore around a live edit is unsafe for the same
// truncation reason. The
// saved-state marker and modified flag are restored exactly, undo/
// redo availability is re-emitted for the restored state, and when
// the derived edit flipped the modified flag mid-apply a final
// modificationChanged reports the restored value so listeners do
// not end on the intermediate dirty mark. `apply` must run its
// own begin/endEditBlock if it groups commands; nesting is safe
// (the previous enabled state is restored).
inline void applyWithoutUndo(QTextDocument *doc,
                             const std::function<void()> &apply) {
  if (!doc || !apply)
    return;
  auto *priv = QTextDocumentPrivate::get(doc);
  const bool savedEnabled = priv->undoEnabled;
  const int savedModifiedState = priv->modifiedState;
  const bool savedModified = priv->modified;
  priv->undoEnabled = false;
  apply();
  const bool changedDuringApply = priv->modified != savedModified;
  priv->undoEnabled = savedEnabled;
  priv->modifiedState = savedModifiedState;
  priv->modified = savedModified;
  priv->emitUndoAvailable(priv->isUndoAvailable());
  priv->emitRedoAvailable(priv->isRedoAvailable());
  if (changedDuringApply)
    QMetaObject::invokeMethod(doc, "modificationChanged",
                              Qt::DirectConnection,
                              Q_ARG(bool, savedModified));
}
