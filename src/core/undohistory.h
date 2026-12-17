#pragma once
#include <functional>

class QTextDocument;

// Trim the oldest edit blocks from a document's internal undo stack
// so Ctrl+Z keeps only the configured number of steps without
// splitting a multi-command block. Implementation in undohistory.cpp
// (uses Qt private headers, kept out of this header).
void trimUndoHistory(QTextDocument *doc, int undoLimit);

// Run derived (recomputed) formatting edits without touching the
// undo stack, the redo tail, or the modified state. See
// undohistory.cpp for the full contract.
void applyWithoutUndo(QTextDocument *doc,
                      const std::function<void()> &apply);
