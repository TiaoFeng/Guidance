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

inline void trimUndoHistory(QTextDocument *doc, int undoLimit,
                            int redoLimit = -1) {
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
  // Optional redo cap, disabled unless the caller asks for one.
  if (redoLimit > 0 && priv->undoState < priv->undoStack.size()) {
    int seen = 0;
    int end = priv->undoState;
    for (int i = priv->undoState; i < priv->undoStack.size();) {
      const int next = stepEnd(i);
      if (next <= i)
        break;
      if (seen == redoLimit) {
        end = i;
        break;
      }
      i = next;
      end = i;
      ++seen;
    }
    if (end < priv->undoStack.size()) {
      priv->undoStack.resize(end);
      if (priv->modifiedState > end)
        priv->modifiedState = -1;
      priv->emitUndoAvailable(priv->isUndoAvailable());
      priv->emitRedoAvailable(priv->isRedoAvailable());
    }
  }
}

// Run derived (recomputed) formatting edits without touching the
// undo stack, the redo tail, or the modified state. Disabling
// undo/redo for the duration is not an option: enableUndoRedo(false)
// clears both stacks and destroys any custom undo items in them.
// Snapshotting the whole stack and restoring it afterwards is not
// either: applying an edit while a redo tail exists makes Qt
// truncate that tail and delete its custom items, leaving the
// restored stack holding dangling pointers. Instead the redo tail
// is detached first (plain command copies; the custom items stay
// alive, owned by the detached commands), the derived edits append
// their commands after the applied prefix, those derived commands
// are dropped again, and the tail is reattached untouched. The
// saved-state marker and modified flag are restored exactly, undo/
// redo availability is re-emitted for the restored state, and a
// final modificationChanged reports the restored value so listeners
// never end on the derived edit's intermediate dirty mark. `apply`
// must not be re-entrant and must run its own begin/endEditBlock if
// it groups commands.
inline void applyWithoutUndo(QTextDocument *doc,
                             const std::function<void()> &apply) {
  if (!doc || !apply)
    return;
  auto *priv = QTextDocumentPrivate::get(doc);
  const int savedState =
      qBound(0, priv->undoState, priv->undoStack.size());
  QList<QTextUndoCommand> tail;
  if (savedState < priv->undoStack.size()) {
    tail = priv->undoStack.mid(savedState);
    priv->undoStack.resize(savedState);
  }
  const int savedModifiedState = priv->modifiedState;
  const bool savedModified = priv->modified;
  apply();
  for (int i = priv->undoStack.size() - 1; i >= savedState; --i) {
    const auto &command = priv->undoStack.at(i);
    if (command.command == QTextUndoCommand::Custom && command.custom)
      delete command.custom;
  }
  priv->undoStack.resize(savedState);
  priv->undoStack += tail;
  priv->undoState = savedState;
  priv->modifiedState = savedModifiedState;
  priv->modified = savedModified;
  priv->emitUndoAvailable(priv->isUndoAvailable());
  priv->emitRedoAvailable(priv->isRedoAvailable());
  QMetaObject::invokeMethod(doc, "modificationChanged", Qt::DirectConnection,
                            Q_ARG(bool, savedModified));
}
