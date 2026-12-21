# Local patches to the bundled MathJax renderer

Base version: MathJax **3.2.2** (<https://github.com/mathjax/MathJax-src>,
Apache-2.0, see `LICENSE`).

`mathjax_bundle.js` is the single-file CommonJS bundle adapted by upstream
Guidance for QJSEngine. It loads the MathJax 3.2.2 modules
`mathjax.js`, `input/tex.js` (with `AllPackages`), `output/svg.js`,
`adaptors/liteAdaptor.js` and `handlers/html.js` through its embedded
module registry and exposes `globalThis.__guidanceRenderFormula(source,
display)` for the C++ formula renderer (`src/ui/formula_renderer.*`).

To regenerate the bundle, rebundle the same MathJax 3.2.2 modules into the
same single-file CommonJS layout and append the bridge below, then run
`ctest --preset dev` (or your local `local-dev` preset; the formula preview
tests in `tests/test_external_docs.cpp` are the regression barrier).

## Guidance hooks

1. Bundle header (lines 1–7): identifies MathJax 3.2.2 and points to this
   file.

2. Bridge at the end of the bundle: creates a fresh `TeX` input jax and
   MathJax document for every conversion, reusing the `liteAdaptor` and the
   SVG output jax (`fontCache: 'none'`, whose per-typeset state is reset on
   each call). This prevents `\def`, `\newcommand`, `\newenvironment`,
   `\newdelimiter`, equation tags and other TeX parser state from leaking
   between formulas or documents processed by the same QJSEngine worker.

```js
var adaptor = liteAdaptor();
RegisterHTMLHandler(adaptor);
var svg = new SVG({fontCache: 'none'});
(typeof globalThis !== "undefined" ? globalThis : this).__guidanceRenderFormula = function(source, display) {
  try {
    var tex = new TeX({packages: AllPackages});
    var html = mathjax.document('', {InputJax: tex, OutputJax: svg});
    var node = html.convert(String(source), {display: !!display});
    return adaptor.innerHTML(node);
  } catch (e) {
    return 'ERROR:' + (e && e.message ? e.message : String(e));
  }
};
```

The module bodies are the MathJax 3.2.2 CommonJS sources wrapped in the
single-file module registry laid out by upstream Guidance. Local Guidance
modifications are limited to the header and the bridge below; nothing in
the MathJax rendering modules themselves is patched here.
