#pragma once
#include <QtWidgets>

// QTextDocument does not expose its undo limit publicly. Trim the oldest
// commands from its internal undo stack so Ctrl+Z keeps only the configured
// number of steps.
#define private public
#include <QtGui/private/qtextdocument_p.h>
#undef private

inline void trimUndoHistory(QTextDocument *doc, int limit) {
  if (!doc || limit <= 0)
    return;
  auto *priv = QTextDocumentPrivate::get(doc);
  while (priv->undoState > limit && !priv->undoStack.isEmpty()) {
    priv->undoStack.removeFirst();
    --priv->undoState;
  }
}
