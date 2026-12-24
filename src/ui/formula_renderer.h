#pragma once
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>
#include <functional>

class QObject;

// Read-only TeX-to-SVG rendering for external Markdown preview. Uses the
// bundled MathJax TeX->SVG component executed in QJSEngine worker threads;
// no network access and no formula editing/serialization are involved.
namespace FormulaRenderer {
QString renderSvg(const QString &texSource, bool display);
// Render a deduplicated batch of (TeX, display) requests in parallel across
// worker threads. The returned vector matches the request order; invalid,
// failed or timed-out requests yield an empty string.
QVector<QString> renderBatch(
    const QList<QPair<QString, bool>> &requests);
// Asynchronous variant. `finished` is invoked on the thread of `context`
// (queued; dropped if context is destroyed) with the same per-request results
// as renderBatch. When `progress` is set, it is invoked on the context thread
// as each request settles (empty string for failure/timeout) so callers can
// apply results without waiting for the slowest job in the batch. The optional
// `maxWorkers` caps the worker pool for this batch. The returned id can be
// passed to cancelBatch(); 0 means the callback was not scheduled (invalid
// context/callback or empty requests are still reported as an empty result
// vector).
using ProgressCallback = std::function<void(int requestIndex, const QString &svg)>;
quint64 renderBatchAsync(
    const QList<QPair<QString, bool>> &requests, QObject *context,
    std::function<void(const QVector<QString> &)> finished,
    ProgressCallback progress = {}, int maxWorkers = 0);
void cancelBatch(quint64 batchId);
// Stop and destroy idle worker threads, releasing their QJSEngine/MathJax
// heaps while keeping the SVG result cache. A no-op while work is queued or
// active. New renders transparently start fresh workers.
void releaseIdleWorkers();
// Maximum wall-clock time one formula may occupy a worker before it is
// interrupted and reported as failed (default 2000 ms; 0 disables the limit).
void setTimeLimitMs(int milliseconds);
int timeLimitMs();
void shutdown();
// MathJax renders characters missing from its math fonts (for example CJK in
// \text{}) as SVG <text> elements with a generic CSS font-family such as
// "serif". Qt's SVG renderer resolves that generic name through the system
// fallback instead of the preview font. Replace each such family with the
// first family in the configured queue that actually contains the glyphs, so
// rasterization uses the preview body font while the SVG cache stays font
// independent. Returns the input unchanged when there is nothing to adapt.
QString textFontSubstitutedSvg(const QString &svg,
                               const QStringList &fontFamilies);

// Test-only seam: replace the MathJax worker conversion with a controllable
// callback. The callback runs on a worker thread and receives an interruption
// query that becomes true when the watchdog times the job out or a batch is
// cancelled. Returning an SVG string completes the job; returning an empty
// string reports failure. No rendering is altered unless a hook is installed.
namespace Testing {
using InterruptCheck = std::function<bool()>;
using RenderHook = std::function<QString(const QString &source, bool display,
                                         const InterruptCheck &interrupted)>;
void setRenderHook(RenderHook hook);
void clearRenderHook();
} // namespace Testing
} // namespace FormulaRenderer
