#include "formula_renderer.h"
#include <QCoreApplication>
#include <QFile>
#include <QFont>
#include <QHash>
#include <QJSEngine>
#include <QJSValue>
#include <QRawFont>
#include <QMetaObject>
#include <QObject>
#include <QRegularExpression>
#include <QThread>
#include <QXmlStreamReader>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

// The bundled MathJax bridge (third_party/mathjax/mathjax_bundle.js) exposes
// __guidanceRenderFormula(source, display) and was adapted by upstream
// Guidance for QJSEngine. Only the rendering subset is reused here.
namespace {

using Clock = std::chrono::steady_clock;
using Callback = std::function<void(const QVector<QString> &)>;
using Progress = std::function<void(int, const QString &)>;

constexpr int kMaxSvgCacheEntries = 4096;
constexpr qsizetype kMaxSvgCacheBytes = 32 * 1024 * 1024;
constexpr qsizetype kMaxBatchSvgBytes = 32 * 1024 * 1024;
constexpr int kMaxBatchTimeMs = 30000;
constexpr qsizetype kMaxTexSourceLength = 8192;
constexpr int kDefaultTimeLimitMs = 2000;
constexpr int kMaxWorkers = 4;

std::atomic<int> g_timeLimitMs{kDefaultTimeLimitMs};
bool g_cleanupRegistered = false;

// MathJax puts the straight middle of a stretchy delimiter in a nested
// viewport, scaled to 150% and cropped symmetrically. Qt SVG can skip the
// nested viewport; fit the extender to that same span in parent coordinates.
QString flattenExtenders(const QString &svg) {
  if (!svg.contains(QLatin1String("<svg width=")))
    return svg;
  static const QRegularExpression extender(
      R"rx(<svg width="[^"]+" height="[^"]+" [^>]*viewBox="[^"]+">(<path [^>]*transform="scale\(([^,]+),([^)]+)\)"[^>]*></path>)</svg>)rx");
  QString flat;
  qsizetype offset = 0;
  auto matches = extender.globalMatch(svg);
  while (matches.hasNext()) {
    const auto match = matches.next();
    QXmlStreamReader viewport(match.captured());
    if (!viewport.readNextStartElement())
      continue;
    const auto attributes = viewport.attributes();
    const auto box = attributes.value(QStringLiteral("viewBox"))
                         .split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (box.size() != 4)
      continue;
    const bool horizontal =
        match.capturedView(3) == u"1" &&
        (match.capturedView(2) != u"1" || box[0].toDouble() != 0);
    const double sx = horizontal ? 2.0 / 3 : 1;
    const double sy = horizontal ? 1 : 2.0 / 3;
    const double x =
        attributes.value(QStringLiteral("x")).toDouble() +
        (1 - sx) * box[2].toDouble() / 2 - sx * box[0].toDouble();
    const double y =
        attributes.value(QStringLiteral("y")).toDouble() +
        (1 - sy) * box[3].toDouble() / 2 - sy * box[1].toDouble();
    flat += QStringView(svg).mid(offset, match.capturedStart() - offset);
    flat += QStringLiteral("<g transform=\"translate(%1,%2) scale(%3,%4)\">")
                .arg(x)
                .arg(y)
                .arg(sx)
                .arg(sy);
    flat += match.capturedView(1);
    flat += QLatin1String("</g>");
    offset = match.capturedEnd();
  }
  return offset ? flat + svg.mid(offset) : svg;
}

QString svgCacheKey(const QString &texSource, bool display) {
  return (display ? QStringLiteral("D\n") : QStringLiteral("I\n")) + texSource;
}

QString decodeXmlEntities(const QString &text) {
  if (!text.contains(QLatin1Char('&')))
    return text;
  QString out;
  out.reserve(text.size());
  for (int i = 0; i < text.size(); ++i) {
    const QChar ch = text.at(i);
    if (ch != QLatin1Char('&')) {
      out += ch;
      continue;
    }
    const int semi = text.indexOf(QLatin1Char(';'), i + 1);
    if (semi < 0 || semi - i > 12) {
      out += ch;
      continue;
    }
    const QString entity = text.mid(i + 1, semi - i - 1);
    QString decoded;
    if (entity == QLatin1String("amp"))
      decoded = QStringLiteral("&");
    else if (entity == QLatin1String("lt"))
      decoded = QStringLiteral("<");
    else if (entity == QLatin1String("gt"))
      decoded = QStringLiteral(">");
    else if (entity == QLatin1String("quot"))
      decoded = QStringLiteral("\"");
    else if (entity == QLatin1String("apos"))
      decoded = QStringLiteral("'");
    else if (entity.startsWith(QLatin1Char('#'))) {
      bool ok = false;
      uint code = 0;
      if (entity.size() > 2 &&
          (entity.at(1) == QLatin1Char('x') ||
           entity.at(1) == QLatin1Char('X'))) {
        code = entity.mid(2).toUInt(&ok, 16);
      } else if (entity.size() > 1) {
        code = entity.mid(1).toUInt(&ok, 10);
      }
      if (ok && code > 0 && code <= 0x10FFFF &&
          !(code >= 0xD800 && code <= 0xDFFF)) {
        const char32_t character = static_cast<char32_t>(code);
        decoded = QString::fromUcs4(&character, 1);
      }
    }
    if (decoded.isEmpty()) {
      out += ch;
      continue;
    }
    out += decoded;
    i = semi;
  }
  return out;
}

bool fontCoversText(const QString &family, const QList<uint> &codePoints) {
  if (family.isEmpty() || codePoints.isEmpty())
    return false;
  const QRawFont raw = QRawFont::fromFont(QFont(family));
  if (!raw.isValid() ||
      raw.familyName().compare(family, Qt::CaseInsensitive) != 0)
    return false;
  for (uint codePoint : codePoints) {
    if (!raw.supportsCharacter(codePoint))
      return false;
  }
  return true;
}

QString chooseFontFamily(const QStringList &fontFamilies,
                         const QList<uint> &codePoints) {
  for (const QString &rawFamily : fontFamilies) {
    const QString family = rawFamily.trimmed();
    if (fontCoversText(family, codePoints))
      return family;
  }
  return {};
}

QString extractSvg(const QJSValue &out) {
  const QString html = out.toString();
  if (html.startsWith(QLatin1String("ERROR:")))
    return {};
  const int start = html.indexOf(QLatin1String("<svg"));
  const int end = html.lastIndexOf(QLatin1String("</svg>"));
  if (start < 0 || end < start)
    return {};
  QString svg = html.mid(start, end - start + 6);
  static const QRegularExpression exSize(
      QStringLiteral("\\s(?:width|height)=\"[^\"]*ex\""));
  svg.remove(exSize);
  return flattenExtenders(svg);
}

struct Batch;
class Worker;

struct Job {
  QSharedPointer<Batch> batch;
  int uniqueIndex = 0;
  QString key;
  QString source;
  bool display = false;
};

struct Batch {
  quint64 id = 0;
  QList<QPair<QString, bool>> requests;
  QVector<int> requestToUnique;
  QVector<QString> uniqueKeys;
  QVector<QString> uniqueResults;
  qsizetype svgBytes = 0;
  int remaining = 0;
  std::atomic<bool> cancelled{false};
  std::atomic<bool> expired{false};
  Clock::time_point deadline = Clock::time_point::max();
  QObject *context = nullptr;
  Callback callback;
  Progress progress;
  QHash<int, QVector<int>> uniqueRequests;
  int maxWorkers = 0;
  bool streaming = false;
  std::mutex waitMutex;
  std::condition_variable waitCv;
  bool done = false;
  QVector<QString> finalResults;
};

// Per-worker render state guarded by State::mutex. QJSEngine::setInterrupted
// is invoked under the same mutex so the worker never races the watchdog or
// cancelBatch while clearing the interruption flag.
class Worker {
public:
  Worker() : thread_([this] { run(); }) {}
  ~Worker() {
    if (thread_.joinable())
      thread_.join();
  }
  void run();

  std::thread thread_;
  QJSEngine *enginePtr = nullptr;
  // Set by the watchdog/cancel path and readable from the test render hook
  // without taking State::mutex (the hook may be polling on a worker thread).
  std::atomic<bool> interruptFlag{false};
  bool active = false;
  bool activeCancelled = false;
  bool timedOut = false;
  quint64 activeBatchId = 0;
  Clock::time_point deadline = Clock::time_point::max();
};

struct State {
  std::mutex mutex;
  std::condition_variable workerCv;
  std::condition_variable watchdogCv;
  bool watchdogWake = false;
  bool watchdogStop = false;
  bool watchdogRunning = false;
  std::thread watchdogThread;
  bool stopping = false;
  std::vector<std::unique_ptr<Worker>> workers;
  QList<QSharedPointer<Job>> queue;
  QHash<quint64, QSharedPointer<Batch>> batches;
  FormulaRenderer::Testing::RenderHook testRenderHook;
  QHash<QString, QString> svgCache;
  QStringList svgCacheLru;
  qsizetype cacheBytes = 0;
  quint64 nextBatchId = 1;
};

State &state() {
  static State s;
  return s;
}

void insertCacheLocked(const QString &key, const QString &svg) {
  if (svg.isEmpty())
    return;
  const qsizetype bytes = svg.size() * qsizetype(sizeof(QChar));
  if (bytes > kMaxSvgCacheBytes)
    return;
  State &s = state();
  const auto existing = s.svgCache.find(key);
  if (existing != s.svgCache.end()) {
    s.cacheBytes -= existing.value().size() * qsizetype(sizeof(QChar));
    s.svgCache.erase(existing);
    s.svgCacheLru.removeAll(key);
  }
  // Evict only the least-recently-used entries instead of clearing the whole
  // cache: a long document must not throw away every SVG each time the byte
  // budget is crossed.
  while (!s.svgCacheLru.isEmpty() &&
         (s.svgCache.size() >= kMaxSvgCacheEntries ||
          s.cacheBytes + bytes > kMaxSvgCacheBytes)) {
    const QString oldest = s.svgCacheLru.takeFirst();
    const auto it = s.svgCache.find(oldest);
    if (it != s.svgCache.end()) {
      s.cacheBytes -= it.value().size() * qsizetype(sizeof(QChar));
      s.svgCache.erase(it);
    }
  }
  s.svgCache.insert(key, svg);
  s.svgCacheLru.append(key);
  s.cacheBytes += bytes;
}

void touchCacheLocked(const QString &key) {
  State &s = state();
  if (!s.svgCache.contains(key))
    return;
  s.svgCacheLru.removeAll(key);
  s.svgCacheLru.append(key);
}

void deliverAsyncLocked(QObject *context, Callback callback,
                        QVector<QString> results) {
  if (!context || !callback)
    return;
  // Posted while State::mutex is held: cancelBatch() on the context thread
  // cannot destroy the context between this check and the event posting.
  QMetaObject::invokeMethod(
      context,
      [cb = std::move(callback), results = std::move(results)]() mutable {
        cb(results);
      },
      Qt::QueuedConnection);
}

void deliverProgressLocked(QObject *context, const Progress &progress,
                           int requestIndex, const QString &svg) {
  if (!context || !progress)
    return;
  // Copy the callback for each delivery, just like the synchronous batch
  // wait path copies its result. Queued progress callbacks and the final
  // callback are posted in order on the same receiver.
  QMetaObject::invokeMethod(
      context,
      [cb = progress, requestIndex, svg] { cb(requestIndex, svg); },
      Qt::QueuedConnection);
}

void completeJob(const QSharedPointer<Job> &job, const QString &svg) {
  QSharedPointer<Batch> batch = job->batch;
  bool notifySync = false;
  {
    State &s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (batch->cancelled.load())
      return;
    QString delivered;
    if (!svg.isEmpty() && !batch->expired.load()) {
      const qsizetype bytes = svg.size() * qsizetype(sizeof(QChar));
      if (bytes <= kMaxBatchSvgBytes &&
          batch->svgBytes + bytes <= kMaxBatchSvgBytes) {
        batch->svgBytes += bytes;
        insertCacheLocked(job->key, svg);
        batch->uniqueResults[job->uniqueIndex] = svg;
        delivered = svg;
      }
    }
    if (batch->progress && batch->context) {
      const auto requests = batch->uniqueRequests.constFind(job->uniqueIndex);
      if (requests != batch->uniqueRequests.constEnd()) {
        for (int requestIndex : requests.value())
          deliverProgressLocked(batch->context, batch->progress, requestIndex,
                                delivered);
      }
    }
    --batch->remaining;
    if (batch->remaining > 0)
      return;
    QVector<QString> finalResults(batch->requests.size());
    for (int i = 0; i < batch->requests.size(); ++i) {
      const int unique = batch->requestToUnique.at(i);
      if (unique >= 0)
        finalResults[i] = batch->uniqueResults.at(unique);
    }
    s.batches.remove(batch->id);
    if (batch->context) {
      deliverAsyncLocked(batch->context, std::move(batch->callback),
                         std::move(finalResults));
    } else {
      {
        std::lock_guard<std::mutex> waitLock(batch->waitMutex);
        batch->finalResults = std::move(finalResults);
        batch->done = true;
      }
      notifySync = true;
    }
  }
  if (notifySync)
    batch->waitCv.notify_all();
}

void watchdogLoop() {
  State &s = state();
  std::unique_lock<std::mutex> lock(s.mutex);
  while (!s.watchdogStop) {
    const Clock::time_point now = Clock::now();
    Clock::time_point next = Clock::time_point::max();
    for (auto &worker : s.workers) {
      if (!worker->active || worker->activeCancelled || worker->timedOut)
        continue;
      if (worker->deadline <= now) {
        worker->timedOut = true;
        worker->interruptFlag.store(true);
        if (worker->enginePtr)
          worker->enginePtr->setInterrupted(true);
      } else if (worker->deadline < next) {
        next = worker->deadline;
      }
    }
    for (auto &batch : s.batches) {
      if (batch->expired.load() ||
          batch->deadline == Clock::time_point::max())
        continue;
      if (batch->deadline <= now) {
        batch->expired.store(true);
      } else if (batch->deadline < next) {
        next = batch->deadline;
      }
    }
    if (next != Clock::time_point::max()) {
      s.watchdogCv.wait_until(lock, next, [&s] {
        return s.watchdogStop || s.watchdogWake;
      });
    } else {
      s.watchdogCv.wait(lock, [&s] { return s.watchdogStop || s.watchdogWake; });
    }
    s.watchdogWake = false;
  }
}

void startWatchdogLocked() {
  State &s = state();
  if (s.watchdogRunning)
    return;
  if (!g_cleanupRegistered && QCoreApplication::instance()) {
    g_cleanupRegistered = true;
    qAddPostRoutine([] { FormulaRenderer::shutdown(); });
  }
  s.watchdogRunning = true;
  s.watchdogStop = false;
  s.watchdogThread = std::thread(watchdogLoop);
}

void ensureWorkersLocked(int desired) {
  if (desired <= 0)
    return;
  startWatchdogLocked();
  State &s = state();
  while (static_cast<int>(s.workers.size()) < desired)
    s.workers.push_back(std::make_unique<Worker>());
}

void Worker::run() {
  QJSEngine engine;
  QJSValue function;
  QFile bundle(QStringLiteral(":/icons/mathjax/mathjax_bundle.js"));
  if (bundle.open(QIODevice::ReadOnly)) {
    const QJSValue result = engine.evaluate(
        QString::fromUtf8(bundle.readAll()),
        QStringLiteral("mathjax_bundle.js"));
    if (!result.isError())
      function = engine.globalObject().property(
          QStringLiteral("__guidanceRenderFormula"));
  }
  const bool ready = function.isCallable();
  State &s = state();
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    enginePtr = &engine;
  }
  for (;;) {
    QSharedPointer<Job> job;
    FormulaRenderer::Testing::RenderHook renderHook;
    bool skipRender = false;
    {
      std::unique_lock<std::mutex> lock(s.mutex);
      s.workerCv.wait(lock, [&s] {
        return s.stopping || !s.queue.isEmpty();
      });
      while (!s.queue.isEmpty()) {
        auto candidate = s.queue.takeFirst();
        if (candidate->batch->cancelled.load())
          continue;
        job = candidate;
        break;
      }
      if (!job) {
        if (s.stopping)
          break;
        continue;
      }
      skipRender = job->batch->expired.load();
      if (!skipRender) {
        engine.setInterrupted(false);
        interruptFlag.store(false);
        active = true;
        activeCancelled = false;
        timedOut = false;
        activeBatchId = job->batch->id;
        renderHook = s.testRenderHook;
        const int limit = g_timeLimitMs.load();
        deadline = limit > 0
                       ? Clock::now() + std::chrono::milliseconds(limit)
                       : Clock::time_point::max();
        s.watchdogWake = true;
        s.watchdogCv.notify_all();
      }
    }
    if (skipRender) {
      completeJob(job, QString());
      continue;
    }
    QJSValue out;
    QString hookSvg;
    const bool usedHook = bool(renderHook);
    if (usedHook) {
      try {
        hookSvg = renderHook(
            job->source, job->display,
            [this] { return interruptFlag.load(); });
      } catch (...) {
        hookSvg.clear();
      }
    } else if (ready) {
      out = function.call(QJSValueList{QJSValue(job->source),
                                       QJSValue(job->display)});
    }
    QString svg;
    bool skipComplete = false;
    {
      std::lock_guard<std::mutex> lock(s.mutex);
      const bool cancelled = activeCancelled;
      const bool didTimeOut = timedOut;
      active = false;
      activeCancelled = false;
      timedOut = false;
      activeBatchId = 0;
      deadline = Clock::time_point::max();
      interruptFlag.store(false);
      engine.setInterrupted(false);
      s.watchdogWake = true;
      s.watchdogCv.notify_all();
      if (cancelled)
        skipComplete = true;
      else if (!didTimeOut) {
        if (usedHook)
          svg = hookSvg;
        else if (ready)
          svg = extractSvg(out);
      }
    }
    if (!skipComplete)
      completeJob(job, svg);
  }
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    enginePtr = nullptr;
  }
}

// Shared submission path. For a synchronous batch (`syncResults` non-null)
// the context/callback are unused and the caller waits on the batch.
quint64 submitBatch(const QList<QPair<QString, bool>> &requests,
                    QObject *context, Callback callback, Progress progress,
                    int maxWorkers, QVector<QString> *syncResults) {
  auto batch = QSharedPointer<Batch>::create();
  batch->requests = requests;
  batch->context = context;
  batch->callback = std::move(callback);
  batch->progress = std::move(progress);
  batch->maxWorkers = maxWorkers;
  batch->streaming = bool(batch->progress);
  bool completedImmediately = false;
  QVector<QString> immediateResults;
  int desiredWorkers = 0;
  {
    State &s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    batch->id = s.nextBatchId++;
    batch->requestToUnique.fill(-1, requests.size());
    QHash<QString, int> keyToUnique;
    QVector<int> pendingUnique;
    auto &uniqueKeys = batch->uniqueKeys;
    auto &uniqueResults = batch->uniqueResults;
    QList<QPair<QString, bool>> pendingRequests;
    for (int i = 0; i < requests.size(); ++i) {
      const QString &source = requests.at(i).first;
      const bool display = requests.at(i).second;
      if (source.isEmpty() || source.size() > kMaxTexSourceLength)
        continue;
      const QString key = svgCacheKey(source, display);
      const auto existing = keyToUnique.constFind(key);
      if (existing != keyToUnique.constEnd()) {
        batch->requestToUnique[i] = existing.value();
        continue;
      }
      const int uniqueIndex = uniqueKeys.size();
      keyToUnique.insert(key, uniqueIndex);
      uniqueKeys.append(key);
      const auto cached = s.svgCache.constFind(key);
      if (cached != s.svgCache.constEnd()) {
        touchCacheLocked(key);
        uniqueResults.append(cached.value());
      } else {
        uniqueResults.append(QString());
        pendingUnique.append(uniqueIndex);
        pendingRequests.append(qMakePair(source, display));
      }
      batch->requestToUnique[i] = uniqueIndex;
      batch->uniqueRequests[uniqueIndex].append(i);
    }
    batch->remaining = pendingUnique.size();
    if (batch->remaining == 0) {
      completedImmediately = true;
      immediateResults.resize(requests.size());
      for (int i = 0; i < requests.size(); ++i) {
        const int unique = batch->requestToUnique.at(i);
        if (unique >= 0)
          immediateResults[i] = uniqueResults.at(unique);
        if (batch->progress && !immediateResults.at(i).isEmpty())
          deliverProgressLocked(context, batch->progress, i,
                                immediateResults.at(i));
      }
      if (syncResults) {
        std::lock_guard<std::mutex> waitLock(batch->waitMutex);
        batch->finalResults = immediateResults;
        batch->done = true;
      } else {
        deliverAsyncLocked(context, std::move(batch->callback),
                           immediateResults);
      }
    } else {
      if (batch->progress) {
        // Cached entries should reach the caller immediately; only genuinely
        // pending unique requests go to workers.
        for (int i = 0; i < requests.size(); ++i) {
          const int unique = batch->requestToUnique.at(i);
          if (unique >= 0 && !uniqueResults.at(unique).isEmpty())
            deliverProgressLocked(context, batch->progress, i,
                                  uniqueResults.at(unique));
        }
      }
      if (batch->maxWorkers > 0) {
        const int cap = qMin(kMaxWorkers, batch->maxWorkers);
        desiredWorkers =
            qBound(1, qMin(int(pendingUnique.size()), cap), cap);
      } else if (pendingUnique.size() >= 4) {
        desiredWorkers = std::min(
            static_cast<int>(pendingUnique.size()),
            qBound(2, QThread::idealThreadCount(), kMaxWorkers));
      } else {
        desiredWorkers = 1;
      }
      ensureWorkersLocked(desiredWorkers);
      if (!batch->streaming) {
        batch->deadline =
            Clock::now() + std::chrono::milliseconds(kMaxBatchTimeMs);
      }
      s.batches.insert(batch->id, batch);
      for (int u = 0; u < pendingUnique.size(); ++u) {
        auto job = QSharedPointer<Job>::create();
        job->batch = batch;
        job->uniqueIndex = pendingUnique.at(u);
        job->key = uniqueKeys.at(pendingUnique.at(u));
        job->source = pendingRequests.at(u).first;
        job->display = pendingRequests.at(u).second;
        s.queue.append(job);
      }
      s.workerCv.notify_all();
    }
  }
  if (syncResults) {
    if (!completedImmediately) {
      std::unique_lock<std::mutex> waitLock(batch->waitMutex);
      batch->waitCv.wait(waitLock, [&batch] { return batch->done; });
      *syncResults = batch->finalResults;
    } else {
      *syncResults = immediateResults;
    }
  }
  return batch->id;
}

} // namespace

namespace FormulaRenderer {

QString textFontSubstitutedSvg(const QString &svg,
                               const QStringList &fontFamilies) {
  if (svg.isEmpty() || fontFamilies.isEmpty() ||
      !svg.contains(QLatin1String("<text")))
    return svg;
  static const QRegularExpression textElement(
      QStringLiteral("<text\\b([^>]*)>([^<]*)</text>"));
  static const QRegularExpression familyAttribute(
      QStringLiteral("\\bfont-family\\s*=\\s*(\"[^\"]*\"|'[^']*')"));
  QVector<QRegularExpressionMatch> matches;
  QList<uint> allCodePoints;
  for (auto it = textElement.globalMatch(svg); it.hasNext();) {
    const QRegularExpressionMatch match = it.next();
    matches.append(match);
    const QString text = decodeXmlEntities(match.captured(2));
    allCodePoints += text.toUcs4();
  }
  if (matches.isEmpty())
    return svg;

  // Common case: one family covers every unknown glyph in the formula.
  const QString sharedFamily = chooseFontFamily(fontFamilies, allCodePoints);
  QString out;
  out.reserve(svg.size() + 64);
  qsizetype offset = 0;
  for (const QRegularExpressionMatch &match : matches) {
    const QString attrs = match.captured(1);
    const QString inner = match.captured(2);
    QString family = sharedFamily;
    if (family.isEmpty()) {
      const QString text = decodeXmlEntities(inner);
      family = chooseFontFamily(fontFamilies, text.toUcs4());
    }
    out += QStringView(svg).mid(offset, match.capturedStart() - offset);
    if (family.isEmpty()) {
      out += match.captured(0);
    } else {
      const QString replacement =
          QStringLiteral("font-family=\"%1\"").arg(family.toHtmlEscaped());
      QString newAttrs = attrs;
      if (familyAttribute.match(newAttrs).hasMatch()) {
        newAttrs.replace(familyAttribute, replacement);
      } else {
        newAttrs += QLatin1Char(' ') + replacement;
      }
      out += QStringLiteral("<text") + newAttrs + QLatin1Char('>') + inner +
             QStringLiteral("</text>");
    }
    offset = match.capturedEnd();
  }
  out += QStringView(svg).mid(offset);
  return out;
}

QString renderSvg(const QString &texSource, bool display) {
  QList<QPair<QString, bool>> request;
  request.append(qMakePair(texSource, display));
  return renderBatch(request).value(0);
}

QVector<QString> renderBatch(
    const QList<QPair<QString, bool>> &requests) {
  QVector<QString> results;
  submitBatch(requests, nullptr, {}, {}, 0, &results);
  return results;
}

quint64 renderBatchAsync(
    const QList<QPair<QString, bool>> &requests, QObject *context,
    std::function<void(const QVector<QString> &)> finished,
    ProgressCallback progress, int maxWorkers) {
  if (!context || !finished)
    return 0;
  return submitBatch(requests, context, std::move(finished),
                     std::move(progress), maxWorkers, nullptr);
}

void cancelBatch(quint64 batchId) {
  if (batchId == 0)
    return;
  State &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  const auto it = s.batches.find(batchId);
  if (it == s.batches.end())
    return;
  const QSharedPointer<Batch> batch = it.value();
  batch->cancelled.store(true);
  batch->callback = nullptr;
  batch->progress = nullptr;
  s.batches.erase(it);
  QList<QSharedPointer<Job>> kept;
  kept.reserve(s.queue.size());
  for (const auto &job : s.queue) {
    if (job->batch != batch)
      kept.append(job);
  }
  s.queue.swap(kept);
  for (auto &worker : s.workers) {
    if (worker->active && worker->activeBatchId == batchId) {
      worker->activeCancelled = true;
      worker->interruptFlag.store(true);
      if (worker->enginePtr)
        worker->enginePtr->setInterrupted(true);
    }
  }
}

void setTimeLimitMs(int milliseconds) {
  g_timeLimitMs.store(std::max(0, milliseconds));
  State &s = state();
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    s.watchdogWake = true;
  }
  s.watchdogCv.notify_all();
}

int timeLimitMs() { return g_timeLimitMs.load(); }

namespace Testing {
void setRenderHook(RenderHook hook) {
  State &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  s.testRenderHook = std::move(hook);
}

void clearRenderHook() {
  State &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  s.testRenderHook = {};
}
} // namespace Testing

void releaseIdleWorkers() {
  State &s = state();
  std::vector<std::unique_ptr<Worker>> oldWorkers;
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.batches.isEmpty() || !s.queue.isEmpty() || s.workers.empty())
      return;
    s.stopping = true;
    oldWorkers.swap(s.workers);
    s.workerCv.notify_all();
  }
  // Joining happens outside the state lock: workers take the lock on exit.
  // No batch owns a worker here, so every thread leaves its wait promptly.
  oldWorkers.clear();
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    s.stopping = false;
  }
}

void shutdown() {
  State &s = state();
  std::vector<std::unique_ptr<Worker>> oldWorkers;
  std::thread oldWatchdog;
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    s.stopping = true;
    s.watchdogStop = true;
    for (auto &batch : s.batches) {
      batch->cancelled.store(true);
      batch->callback = nullptr;
      batch->progress = nullptr;
      if (!batch->context) {
        std::lock_guard<std::mutex> waitLock(batch->waitMutex);
        batch->finalResults =
            QVector<QString>(batch->requests.size());
        batch->done = true;
      }
    }
    s.batches.clear();
    s.queue.clear();
    for (auto &worker : s.workers) {
      if (worker->active) {
        worker->activeCancelled = true;
        worker->interruptFlag.store(true);
        if (worker->enginePtr)
          worker->enginePtr->setInterrupted(true);
      }
    }
    oldWorkers.swap(s.workers);
    if (s.watchdogThread.joinable())
      oldWatchdog = std::move(s.watchdogThread);
    s.watchdogRunning = false;
    s.watchdogWake = true;
    s.workerCv.notify_all();
    s.watchdogCv.notify_all();
  }
  if (oldWatchdog.joinable())
    oldWatchdog.join();
  oldWorkers.clear();
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    s.stopping = false;
    s.watchdogStop = false;
    s.watchdogWake = false;
    s.svgCache.clear();
    s.svgCacheLru.clear();
    s.cacheBytes = 0;
  }
}

} // namespace FormulaRenderer
