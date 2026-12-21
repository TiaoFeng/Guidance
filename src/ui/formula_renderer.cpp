#include "formula_renderer.h"
#include <QCoreApplication>
#include <QFile>
#include <QHash>
#include <QJSEngine>
#include <QJSValue>
#include <QRegularExpression>
#include <QXmlStreamReader>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

// The bundled MathJax bridge (third_party/mathjax/mathjax_bundle.js) exposes
// __guidanceRenderFormula(source, display) and was adapted by upstream
// Guidance for QJSEngine. Only the rendering subset is reused here.
namespace {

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
  Worker() : thread_([this] { run(); }) {}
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
  std::thread thread_;
  bool stop_ = false;
  bool hasRequest_ = false;
  bool hasResponse_ = false;
  QString requestSource_;
  QString response_;
  bool requestDisplay_ = false;
};

std::mutex &poolMutex() {
  static std::mutex mutex;
  return mutex;
}
std::unique_ptr<Worker> &workerSlot() {
  static std::unique_ptr<Worker> worker;
  return worker;
}
std::mutex &cacheMutex() {
  static std::mutex mutex;
  return mutex;
}
QHash<QString, QString> &cacheSlot() {
  static QHash<QString, QString> cache;
  return cache;
}
bool &cleanupRegistered() {
  static bool registered = false;
  return registered;
}

void resetWorker() {
  std::unique_ptr<Worker> old;
  {
    std::lock_guard<std::mutex> lock(poolMutex());
    old = std::move(workerSlot());
  }
  old.reset();
  std::lock_guard<std::mutex> lock(cacheMutex());
  cacheSlot().clear();
}

} // namespace

namespace FormulaRenderer {

QString renderSvg(const QString &texSource, bool display) {
  if (texSource.isEmpty() || texSource.size() > 8192)
    return {};
  const QString key =
      QString(display ? QStringLiteral("D\n") : QStringLiteral("I\n")) +
      texSource;
  {
    std::lock_guard<std::mutex> lock(cacheMutex());
    const auto it = cacheSlot().constFind(key);
    if (it != cacheSlot().constEnd())
      return it.value();
  }
  Worker *worker = nullptr;
  {
    std::lock_guard<std::mutex> lock(poolMutex());
    if (!workerSlot())
      workerSlot() = std::make_unique<Worker>();
    worker = workerSlot().get();
    if (!cleanupRegistered() && qApp) {
      cleanupRegistered() = true;
      qAddPostRoutine([] { FormulaRenderer::shutdown(); });
    }
  }
  const QString svg = worker ? worker->render(texSource, display) : QString();
  {
    std::lock_guard<std::mutex> lock(cacheMutex());
    if (cacheSlot().size() >= 512)
      cacheSlot().clear();
    cacheSlot().insert(key, svg);
  }
  return svg;
}

void shutdown() {
  resetWorker();
}

} // namespace FormulaRenderer
