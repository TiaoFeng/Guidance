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
   source mode (wide clusters on two monospace cells). It was moved
   out of this file in phase 3; behaviour is unchanged.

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

Everything else in this directory is unmodified upstream code. In
particular there are no remaining font-setting patches: code fonts
are resolved by `MonoMetrics::codeFontFor` in
`src/core/preferences.h` and applied from application code.

## Upgrading / replaying the patch

1. Replace this directory with the new upstream snapshot (keep
   `LICENSE`).
2. Re-apply the three hooks above — they are small and each is
   marked with a `Guidance hook` / `Guidance addition` comment, so
   `grep -rn "Guidance" third_party/qmarkdowntextedit` finds every
   touch point.
3. Update the pinned commit hash in the top-level `CMakeLists.txt`.
4. Build with tests on and run `ctest --output-on-failure`; the
   source-mode spacing/zoom/undo tests (`monoSourceMode*`,
   `monoEditorLoadZoomRestabilises`, `monoCodeBlockSpacing*`) are the
   regression barrier for the hook.
