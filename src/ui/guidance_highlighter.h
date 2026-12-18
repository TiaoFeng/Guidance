#pragma once
#include <markdownhighlighter.h>
#include <qmarkdowntextedit.h>

class QTextDocument;

// Application highlighter: adds runtime CJK monospace spacing in
// source mode (see guidance_highlighter.cpp). The vendored
// MarkdownHighlighter::applyMonoSpacing hook is a no-op.
class GuidanceMarkdownHighlighter : public MarkdownHighlighter {
public:
  explicit GuidanceMarkdownHighlighter(QTextDocument *parent = nullptr)
      : MarkdownHighlighter(parent) {}

protected:
  void applyMonoSpacing(const QString &text) override;
};

// Source-mode edit widget that creates the Guidance highlighter
// through the vendored QMarkdownTextEdit::createHighlighter hook.
// The base constructor is asked not to create a highlighter
// (initHighlighter=false): a virtual call made from the base
// constructor would resolve to the base implementation, so this
// class creates its highlighter via the hook once the derived
// part is constructed.
class GuidanceSourceEdit : public QMarkdownTextEdit {
public:
  explicit GuidanceSourceEdit(QWidget *parent = nullptr)
      : QMarkdownTextEdit(parent, false) {
    _highlighter = createHighlighter(document());
    _highlightingEnabled = true;
  }

protected:
  MarkdownHighlighter *createHighlighter(QTextDocument *doc) override {
    return new GuidanceMarkdownHighlighter(doc);
  }
};
