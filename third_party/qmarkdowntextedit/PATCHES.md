# Local patches to qmarkdowntextedit

Base version: <https://github.com/pbek/qmarkdowntextedit> at
`1cf4547b33ab3dbb29f4cf76a3a0ecbf3f8e2a98` (MIT, see `LICENSE`).
The version pinned here also carries the upstream changes that were
present when it was vendored; this file lists only the Guidance
additions on top of it.

## Guidance hooks (the complete local patch)

1. `markdownhighlighter.h` — `applyMonoSpacing()` is `virtual`.
   The vendored definition in `markdownhighlighter.cpp` is a no-op.

2. `markdownhighlighter.cpp` — `MarkdownHighlighter::applyMonoSpacing()`
   has an empty body. `highlightBlock()` still calls it after
   `highlightMarkdown()`/`highlightWhitespaceMarkers()`.

   The real implementation lives in the application:
   `GuidanceMarkdownHighlighter` in `src/ui/guidance_highlighter.cpp`
   overrides the hook to add runtime CJK monospace letter spacing in
   source mode (wide clusters on two monospace cells).

3. `qmarkdowntextedit.h` / `qmarkdowntextedit.cpp` —
   `QMarkdownTextEdit::createHighlighter(QTextDocument *)` is a new
   protected virtual factory. The constructor creates its highlighter
   through it (`_highlighter = createHighlighter(document())`)
   instead of `new MarkdownHighlighter(...)` directly.

   Caveat: a virtual call made while the `QMarkdownTextEdit`
   constructor runs resolves to the base implementation, so
   `GuidanceSourceEdit` (in `src/ui/guidance_highlighter.h`) passes
   `initHighlighter=false` to the base constructor and then calls
   `createHighlighter()` itself, assigning `_highlighter` and
   `_highlightingEnabled`. Do not "simplify" this back into the base
   constructor — the Guidance spacing would silently stop applying
   in source mode (covered by the mono tests in
   `tests/test_mono_undo.cpp`).

4. Code-format font sizes and families (application-side, no vendored
   change): Guidance source view uses the synced default size (including
   fractional zoom sizes), fixed pitch and the configured monospace font
   queue for the code formats (`CodeBlock`, `InlineCodeBlock`,
   `CodeKeyWord`, `CodeString`, `CodeComment`, `CodeType`,
   `CodeOther`, `CodeNumLiteral`, `CodeBuiltIn`), and explicitly clears
   the vendored `Table` fixed font so table text inherits the standard
   source font. This used to be patched directly into vendored
   `initTextFormats()` (9 sites); it now lives in
   `GuidanceMarkdownHighlighter::applyGuidanceCodeFormats()` in
   `src/ui/guidance_highlighter.cpp`, applied from the subclass
   constructor (default size 12, mirroring the base constructor's
   `initTextFormats()` call) and from the hiding
   `GuidanceMarkdownHighlighter::refreshTextFormats()` override,
   which the editor calls instead of the base one. The vendored
   `initTextFormats()` is back to its upstream shape.

5. Line-number gutter font (`qmarkdowntextedit.cpp`,
   `updateLineNumberAreaWidth()`): the gutter is given the editor's current
   font instead of only copying the integer point size. This keeps the
   painted line numbers and `lineNumAreaWidth()` (which measures
   `textEdit->fontMetrics()`) on the same family/metrics when the source
   view uses a user-selected standard font.

Everything else in this directory is unmodified upstream code.
`grep -rn "Guidance" third_party/qmarkdowntextedit` finds every
remaining touch point (the hooks above).

## Upgrading / replaying the patch

1. Replace this directory with the new upstream snapshot (keep
   `LICENSE`).
2. Re-apply the vendored hooks in items 1, 2, 3 and 5 above — they are
   small and each is marked with a `Guidance hook` comment, so
   `grep -rn "Guidance" third_party/qmarkdowntextedit` finds every
   touch point. Item 4 needs no vendored change; just keep calling
   `GuidanceMarkdownHighlighter::refreshTextFormats()` from the
   editor.
3. Update the pinned commit hash in the top-level `CMakeLists.txt`.
4. Build with tests on and run `ctest --output-on-failure`; the
   source-mode spacing/zoom/undo tests (`monoSourceMode*`,
   `monoEditorLoadZoomRestabilises`, `monoCodeBlockSpacing*`) are the
   regression barrier for the hooks and the code-format sizes.
