#pragma once
#include <markdownhighlighter.h>
#include <qmarkdowntextedit.h>

class QTextDocument;

// Application highlighter: adds runtime CJK monospace spacing in
// source mode (see guidance_highlighter.cpp). The vendored
// MarkdownHighlighter::applyMonoSpacing hook is a no-op.
class GuidanceMarkdownHighlighter : public MarkdownHighlighter {
public:
  explicit GuidanceMarkdownHighlighter(QTextDocument *parent = nullptr);

  // Hides MarkdownHighlighter::refreshTextFormats: refreshes the
  // vendored formats, then re-applies Guidance code-format sizes and the
  // configured monospace families so source view matches the rich view's
  // code size (fractional point sizes included) at every zoom level.
  static void refreshTextFormats(double defaultFontSize,
                                 const QStringList &codeFamilies = {});

protected:
  void applyMonoSpacing(const QString &text) override;

private:
  static void applyGuidanceCodeFormats(double defaultFontSize,
                                       const QStringList &codeFamilies);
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
    // Upstream's temporary hanging-indent relayout mutates visible list
    // blocks' QTextLayout during paint/input events without updating
    // QPlainTextDocumentLayout's block geometry. Wrapped list items then
    // overlap other blocks until a full relayout/scroll jumps. Guidance does
    // not expose that feature; disable it so document and painted geometry
    // always agree.
    setHangingIndentEnabled(false);
  }

  // Recompute the line-number gutter after the editor font changes so its
  // width and painted digits use the same font metrics.
  void refreshLineNumberArea() {
    QMetaObject::invokeMethod(this, "updateLineNumberAreaWidth",
                              Qt::DirectConnection, Q_ARG(int, 0));
  }

protected:
  MarkdownHighlighter *createHighlighter(QTextDocument *doc) override {
    return new GuidanceMarkdownHighlighter(doc);
  }
};
