#include "formula_renderer.h"
#include <QCoreApplication>
#include <QFile>
#include <QHash>
#include <QJSEngine>
#include <QJSValue>
#include <QRegularExpression>
#include <QThread>
#include <QXmlStreamReader>
#include <algorithm>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

// The bundled MathJax bridge (third_party/mathjax/mathjax_bundle.js) exposes
// __guidanceRenderFormula(source, display) and was adapted by upstream
// Guidance for QJSEngine. Only the rendering subset is reused here.
namespace {

constexpr int kMaxSvgCacheEntries = 4096;
constexpr qsizetype kMaxSvgCacheBytes = 32 * 1024 * 1024;
constexpr qsizetype kMaxTexSourceLength = 8192;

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

class Worker {
public:
  Worker() { thread_ = std::thread([this] { run(); }); }
  ~Worker() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stop_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable())
      thread_.join();
  }
  QString render(const QString &source, bool display) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (stop_)
      return {};
    requestSource_ = source;
    requestDisplay_ = display;
    hasRequest_ = true;
    hasResponse_ = false;
    cv_.notify_all();
    cv_.wait(lock, [this] { return hasResponse_ || stop_; });
    return hasResponse_ ? response_ : QString();
  }

private:
  void run() {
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
    for (;;) {
      QString source;
      bool display = false;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait(lock, [this] { return hasRequest_ || stop_; });
        if (stop_ && !hasRequest_) {
          hasResponse_ = true;
          cv_.notify_all();
          return;
        }
        source = requestSource_;
        display = requestDisplay_;
        hasRequest_ = false;
      }
      QString svg;
      if (ready) {
        const QJSValue out =
            function.call(QJSValueList{QJSValue(source), QJSValue(display)});
        const QString html = out.toString();
        if (!html.startsWith(QLatin1String("ERROR:"))) {
          const int start = html.indexOf(QLatin1String("<svg"));
          const int end = html.lastIndexOf(QLatin1String("</svg>"));
          if (start >= 0 && end >= start) {
            svg = html.mid(start, end - start + 6);
            static const QRegularExpression exSize(
                QStringLiteral("\\s(?:width|height)=\"[^\"]*ex\""));
            svg.remove(exSize);
            svg = flattenExtenders(svg);
          }
        }
      }
      {
        std::lock_guard<std::mutex> lock(mutex_);
        response_ = svg;
        hasResponse_ = true;
      }
      cv_.notify_all();
    }
  }

  std::mutex mutex_;
  std::condition_variable cv_;
  bool stop_ = false;
  bool hasRequest_ = false;
  bool hasResponse_ = false;
  QString requestSource_;
  QString response_;
  bool requestDisplay_ = false;
  std::thread thread_;
};

std::mutex &poolMutex() {
  static std::mutex mutex;
  return mutex;
}
std::vector<std::unique_ptr<Worker>> &workersSlot() {
  static std::vector<std::unique_ptr<Worker>> workers;
  return workers;
}
std::mutex &cacheMutex() {
  static std::mutex mutex;
  return mutex;
}
struct SvgCache {
  QHash<QString, QString> entries;
  qsizetype bytes = 0;
};
SvgCache &cacheSlot() {
  static SvgCache cache;
  return cache;
}
bool &cleanupRegistered() {
  static bool registered = false;
  return registered;
}

Worker *workerAt(size_t index) {
  Worker *worker = nullptr;
  {
    std::lock_guard<std::mutex> lock(poolMutex());
    auto &workers = workersSlot();
    while (workers.size() <= index)
      workers.push_back(std::make_unique<Worker>());
    worker = workers[index].get();
    if (!cleanupRegistered() && qApp) {
      cleanupRegistered() = true;
      qAddPostRoutine([] { FormulaRenderer::shutdown(); });
    }
  }
  return worker;
}

void resetWorkers() {
  std::vector<std::unique_ptr<Worker>> old;
  {
    std::lock_guard<std::mutex> lock(poolMutex());
    old.swap(workersSlot());
  }
  old.clear();
  std::lock_guard<std::mutex> lock(cacheMutex());
  cacheSlot().entries.clear();
  cacheSlot().bytes = 0;
}

QString svgCacheKey(const QString &texSource, bool display) {
  return QString(display ? QStringLiteral("D\n") : QStringLiteral("I\n")) +
         texSource;
}

} // namespace

namespace FormulaRenderer {

QVector<QString> renderBatch(
    const QList<QPair<QString, bool>> &requests) {
  QVector<QString> results(requests.size());
  QVector<QString> requestKeys(requests.size());
  QHash<QString, QString> values;
  QList<QString> pendingKeys;
  QList<QPair<QString, bool>> pendingRequests;
  QHash<QString, int> pendingIndex;
  for (int i = 0; i < requests.size(); ++i) {
    const QString &source = requests.at(i).first;
    if (source.isEmpty() || source.size() > kMaxTexSourceLength)
      continue;
    const bool display = requests.at(i).second;
    const QString key = svgCacheKey(source, display);
    requestKeys[i] = key;
    if (values.contains(key))
      continue;
    bool cached = false;
    QString svg;
    {
      std::lock_guard<std::mutex> lock(cacheMutex());
      const auto it = cacheSlot().entries.constFind(key);
      if (it != cacheSlot().entries.constEnd()) {
        cached = true;
        svg = it.value();
      }
    }
    if (cached) {
      values.insert(key, svg);
      continue;
    }
    if (!pendingIndex.contains(key)) {
      pendingIndex.insert(key, pendingRequests.size());
      pendingKeys.append(key);
      pendingRequests.append(requests.at(i));
    }
  }
  if (!pendingRequests.isEmpty()) {
    QVector<QString> pendingResults(pendingRequests.size());
    const int ideal = qMax(1, QThread::idealThreadCount());
    int workerCount = 1;
    if (pendingRequests.size() >= 4)
      workerCount = qMin(int(pendingRequests.size()), qBound(2, ideal, 4));
    std::vector<Worker *> pool;
    pool.reserve(size_t(workerCount));
    for (int i = 0; i < workerCount; ++i)
      pool.push_back(workerAt(size_t(i)));
    if (workerCount == 1) {
      Worker *worker = pool.front();
      for (int k = 0; k < pendingRequests.size(); ++k) {
        if (!worker)
          break;
        pendingResults[k] = worker->render(pendingRequests.at(k).first,
                                           pendingRequests.at(k).second);
      }
    } else {
      std::vector<std::thread> threads;
      threads.reserve(size_t(workerCount));
      for (int workerIndex = 0; workerIndex < workerCount; ++workerIndex) {
        threads.emplace_back([&, workerIndex] {
          Worker *worker = pool[size_t(workerIndex)];
          if (!worker)
            return;
          for (int k = workerIndex; k < pendingRequests.size();
               k += workerCount) {
            pendingResults[k] =
                worker->render(pendingRequests.at(k).first,
                               pendingRequests.at(k).second);
          }
        });
      }
      for (auto &thread : threads)
        thread.join();
    }
    {
      std::lock_guard<std::mutex> lock(cacheMutex());
      auto &cache = cacheSlot();
      qsizetype pendingBytes = 0;
      for (const QString &result : pendingResults)
        pendingBytes += result.size();
      if (cache.entries.size() + pendingKeys.size() > kMaxSvgCacheEntries ||
          cache.bytes + pendingBytes > kMaxSvgCacheBytes) {
        cache.entries.clear();
        cache.bytes = 0;
      }
      for (int k = 0; k < pendingKeys.size(); ++k) {
        values.insert(pendingKeys.at(k), pendingResults.at(k));
        const auto existing = cache.entries.find(pendingKeys.at(k));
        if (existing != cache.entries.end()) {
          cache.bytes -= existing.value().size();
          existing.value() = pendingResults.at(k);
        } else {
          cache.entries.insert(pendingKeys.at(k), pendingResults.at(k));
        }
        cache.bytes += pendingResults.at(k).size();
      }
    }
  }
  for (int i = 0; i < requests.size(); ++i)
    if (!requestKeys.at(i).isEmpty())
      results[i] = values.value(requestKeys.at(i));
  return results;
}

QString renderSvg(const QString &texSource, bool display) {
  QList<QPair<QString, bool>> request;
  request.append(qMakePair(texSource, display));
  return renderBatch(request).value(0);
}

void shutdown() { resetWorkers(); }

} // namespace FormulaRenderer
