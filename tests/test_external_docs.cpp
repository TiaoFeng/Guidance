#include "test_support.h"
#include "diary_window.h"
#include "external_preview.h"
#include "formula_editor_dialog.h"
#include "formula_renderer.h"
#include "linked_document.h"
#include "table_editor_dialog.h"
#include <QComboBox>
#include <QDir>
#include <QDialog>
#include <QDebug>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonDocument>
#include <QImage>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMutex>
#include <QWaitCondition>
#include <QMenu>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPrinter>
#include <QPushButton>
#include <QRawFont>
#include <QTableWidget>
#include <QTextBrowser>
#include <QToolButton>
#include <QTextDocument>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSet>
#include <QtTest>
#include <cmath>
#include <functional>
#include <memory>

namespace {
void answerMessageBoxLater(QMessageBox::StandardButton button) {
  static std::function<void()> poll;
  poll = [button] {
    for (QWidget *widget : QApplication::topLevelWidgets()) {
      auto *box = qobject_cast<QMessageBox *>(widget);
      if (!box || !box->isVisible())
        continue;
      if (QAbstractButton *candidate = box->button(button)) {
        candidate->click();
        return;
      }
    }
    QTimer::singleShot(20, poll);
  };
  QTimer::singleShot(20, poll);
}

void answerMessageBoxTextLater(const QString &text) {
  static std::function<void()> poll;
  poll = [text] {
    for (QWidget *widget : QApplication::topLevelWidgets()) {
      auto *box = qobject_cast<QMessageBox *>(widget);
      if (!box || !box->isVisible())
        continue;
      for (QAbstractButton *button : box->buttons()) {
        if (button->text() == text) {
          button->click();
          return;
        }
      }
    }
    QTimer::singleShot(20, poll);
  };
  QTimer::singleShot(20, poll);
}

// Keep a failed modal automation from hanging a whole suite until QtTest's
// function timeout: reject visible modal dialogs and leave a diagnostic line.
void failModalAutomation(const QString &stage) {
  QStringList visible;
  for (QWidget *widget : QApplication::topLevelWidgets()) {
    if (!widget || !widget->isVisible())
      continue;
    visible << QString::fromLatin1(widget->metaObject()->className()) +
                   QLatin1Char(':') + widget->windowTitle();
    if (auto *dialog = qobject_cast<QDialog *>(widget)) {
      if (dialog->isModal())
        dialog->reject();
    }
  }
  qWarning().noquote() << "modal dialog automation timed out waiting for"
                       << stage << "- visible top-level widgets:"
                       << visible.join(QStringLiteral(", "));
}

// Bounded variant so a regression that removes the prompt cannot leave a
// polling timer or modal dialog alive for later tests.
void answerMessageBoxTextLaterBounded(const QString &text) {
  auto *timer = new QTimer;
  timer->setInterval(10);
  auto elapsed = std::make_shared<QElapsedTimer>();
  elapsed->start();
  auto handled = std::make_shared<bool>(false);
  QObject::connect(timer, &QTimer::timeout, timer,
                   [timer, elapsed, handled, text] {
                     if (*handled) {
                       bool stillVisible = false;
                       for (QWidget *widget : QApplication::topLevelWidgets()) {
                         auto *box = qobject_cast<QMessageBox *>(widget);
                         if (box && box->isVisible())
                           stillVisible = true;
                       }
                       if (!stillVisible) {
                         timer->stop();
                         timer->deleteLater();
                         return;
                       }
                     } else {
                       for (QWidget *widget : QApplication::topLevelWidgets()) {
                         auto *box = qobject_cast<QMessageBox *>(widget);
                         if (!box || !box->isVisible())
                           continue;
                         for (QAbstractButton *button : box->buttons()) {
                           if (button->text() == text) {
                             *handled = true;
                             QTimer::singleShot(0, button,
                                                [button] { button->click(); });
                             return;
                           }
                         }
                       }
                     }
                     if (elapsed->elapsed() > 10000) {
                       timer->stop();
                       timer->deleteLater();
                       failModalAutomation(QStringLiteral("message box button \"") +
                                           text + QLatin1Char('"'));
                     }
                   });
  timer->start();
}

void answerMessageBoxAndOpenFileLater(const QString &buttonText,
                                      const QString &filePath) {
  struct State {
    bool messageClicked = false;
    bool fileDialogSeen = false;
    int selectTries = 0;
    qint64 directorySetMs = -1;
    qint64 lastAcceptMs = -1;
  };
  auto state = std::make_shared<State>();
  auto *timer = new QTimer;
  timer->setInterval(10);
  auto elapsed = std::make_shared<QElapsedTimer>();
  elapsed->start();
  const QFileInfo target(filePath);
  const QString targetDir = target.absolutePath();
  const QString targetName = target.fileName();
  const QString targetAbsolute = QDir::cleanPath(target.absoluteFilePath());
  QObject::connect(
      timer, &QTimer::timeout, timer,
      [timer, elapsed, state, buttonText, targetDir, targetName,
       targetAbsolute] {
        const auto finish = [timer] {
          timer->stop();
          timer->deleteLater();
        };
        if (elapsed->elapsed() > 10000) {
          finish();
          failModalAutomation(QStringLiteral("message box button \"") +
                              buttonText +
                              QStringLiteral("\" / file dialog"));
          return;
        }
        if (!state->messageClicked) {
          for (QWidget *widget : QApplication::topLevelWidgets()) {
            auto *box = qobject_cast<QMessageBox *>(widget);
            if (!box || !box->isVisible())
              continue;
            for (QAbstractButton *button : box->buttons()) {
              if (button->text() == buttonText) {
                state->messageClicked = true;
                QTimer::singleShot(0, button, [button] { button->click(); });
                return;
              }
            }
          }
        } else {
          for (QWidget *widget : QApplication::topLevelWidgets()) {
            auto *box = qobject_cast<QMessageBox *>(widget);
            if (box && box->isVisible())
              return;
          }
        }

        QFileDialog *dialog = nullptr;
        for (QWidget *widget : QApplication::topLevelWidgets()) {
          auto *candidate = qobject_cast<QFileDialog *>(widget);
          if (candidate && candidate->isVisible()) {
            dialog = candidate;
            break;
          }
        }
        if (!dialog) {
          if (state->fileDialogSeen)
            finish();
          return;
        }
        if (!state->fileDialogSeen) {
          state->fileDialogSeen = true;
          state->directorySetMs = elapsed->elapsed();
          dialog->setDirectory(targetDir);
          return;
        }
        if (elapsed->elapsed() - state->directorySetMs < 50)
          return;
        auto *lineEdit =
            dialog->findChild<QLineEdit *>(QStringLiteral("fileNameEdit"));
        if (!lineEdit || lineEdit->text() != targetName) {
          // Relative selection does not reset the directory (and its model
          // loading) the way an absolute selectFile() would.
          dialog->selectFile(targetName);
          if (lineEdit && lineEdit->text() != targetName)
            lineEdit->setText(targetName);
          return;
        }
        const QStringList selected = dialog->selectedFiles();
        bool selectedOk = false;
        for (const QString &file : selected) {
          if (QDir::cleanPath(QFileInfo(file).absoluteFilePath()) ==
              targetAbsolute) {
            selectedOk = true;
            break;
          }
        }
        if (!selectedOk && state->selectTries < 5) {
          ++state->selectTries;
          dialog->selectFile(targetName);
        }
        const qint64 now = elapsed->elapsed();
        if (state->lastAcceptMs >= 0 && now - state->lastAcceptMs < 100)
          return;
        state->lastAcceptMs = now;
        bool scheduled = false;
        if (auto *box = dialog->findChild<QDialogButtonBox *>()) {
          if (QPushButton *open = box->button(QDialogButtonBox::Open)) {
            if (open->isEnabled()) {
              QTimer::singleShot(0, open, [open] { open->click(); });
              scheduled = true;
            }
          }
        }
        if (!scheduled) {
          QTimer::singleShot(0, dialog, [dialog] {
            static_cast<QDialog *>(dialog)->accept();
          });
        }
      });
  timer->start();
}

QAction *findEditorAction(Editor &editor, const QString &text) {
  for (QToolBar *bar : editor.toolbars())
    for (QAction *action : bar->actions())
      if (action && action->text() == text)
        return action;
  Office *office = editor.officeWidget();
  if (!office)
    return nullptr;
  for (QObject *root : {static_cast<QObject *>(&editor),
                        static_cast<QObject *>(office),
                        static_cast<QObject *>(office->menuWidget())}) {
    if (!root)
      continue;
    for (QAction *action : root->findChildren<QAction *>())
      if (action->text() == text)
        return action;
  }
  return nullptr;
}

bool triggerActionAcceptingDialog(QAction *action,
                                  const std::function<void(QDialog *)> &visit =
                                      {}) {
  if (!action)
    return false;
  QTimer timer;
  timer.setInterval(5);
  bool accepted = false;
  QObject::connect(&timer, &QTimer::timeout, &timer, [&] {
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog)
      return;
    if (visit)
      visit(dialog);
    timer.stop();
    accepted = true;
    dialog->accept();
  });
  timer.start();
  action->trigger();
  timer.stop();
  return accepted;
}

bool triggerContextMenuAction(QWidget *target, const QPoint &pos,
                              const QString &text) {
  auto fired = std::make_shared<bool>(false);
  auto *timer = new QTimer;
  timer->setInterval(0);
  QObject::connect(timer, &QTimer::timeout, timer,
                   [timer, text, fired] {
                     auto *menu = qobject_cast<QMenu *>(
                         QApplication::activePopupWidget());
                     if (!menu) {
                       for (QWidget *widget : QApplication::allWidgets()) {
                         auto *candidate = qobject_cast<QMenu *>(widget);
                         if (candidate && candidate->isVisible()) {
                           menu = candidate;
                           break;
                         }
                       }
                     }
                     if (!menu)
                       return;
                     for (QAction *action : menu->actions()) {
                       if (action->text() != text)
                         continue;
                       *fired = true;
                       timer->stop();
                       timer->deleteLater();
                       action->trigger();
                       menu->close();
                       return;
                     }
                     timer->stop();
                     timer->deleteLater();
                     menu->close();
                   });
  timer->start();
  const QPoint globalPos = target->mapToGlobal(pos);
  QContextMenuEvent event(QContextMenuEvent::Mouse, pos, globalPos);
  QApplication::sendEvent(target, &event);
  if (!*fired) {
    timer->stop();
    timer->deleteLater();
  }
  return *fired;
}

QAction *diarySaveAction(Diary &diary) {
  for (QAction *action : diary.actions())
    if (action->text() == QStringLiteral("保存"))
      return action;
  // QWidget::actions() may not include shortcut actions added only to the
  // window; fall back to the unique Save-shortcut action.
  for (QAction *action : diary.findChildren<QAction *>())
    if (action->shortcut() == QKeySequence::Save)
      return action;
  return nullptr;
}

QByteArray readFileBytes(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeFileBytes(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

int countFormulaImages(QTextDocument *doc) {
  if (!doc)
    return 0;
  int count = 0;
  for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const QTextCharFormat cf = it.fragment().charFormat();
      if (cf.isImageFormat() &&
          cf.toImageFormat().name().startsWith(
              QLatin1String("guidance-formula-")))
        ++count;
    }
  }
  return count;
}

struct FormulaImageSnapshot {
  QString name;
  QImage image;
  double width = 0;
  double height = 0;
  double baseWidth = 0;
  double baseHeight = 0;
  QString source;
  bool display = false;
};

QList<FormulaImageSnapshot> formulaImageSnapshots(QTextDocument *doc) {
  QList<FormulaImageSnapshot> result;
  if (!doc)
    return result;
  for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const QTextCharFormat cf = it.fragment().charFormat();
      if (!cf.isImageFormat() ||
          !PreviewMeta::hasFormulaBase(cf))
        continue;
      const QTextImageFormat img = cf.toImageFormat();
      FormulaImageSnapshot snapshot;
      snapshot.name = img.name();
      snapshot.image = doc->resource(QTextDocument::ImageResource,
                                     QUrl(img.name()))
                           .value<QImage>();
      snapshot.width = img.width();
      snapshot.height = img.height();
      snapshot.baseWidth =
          cf.property(PreviewMeta::FormulaBaseWidth).toDouble();
      snapshot.baseHeight =
          cf.property(PreviewMeta::FormulaBaseHeight).toDouble();
      snapshot.source =
          cf.property(PreviewMeta::FormulaSource).toString();
      snapshot.display =
          cf.property(PreviewMeta::FormulaDisplay).toBool();
      result.append(snapshot);
    }
  }
  return result;
}

QStringList availableCjkFontFamilies(int limit) {
  QStringList result;
  for (const QString &family : QFontDatabase::families()) {
    if (family.isEmpty() || family.startsWith(QLatin1Char('@')))
      continue;
    const QRawFont raw = QRawFont::fromFont(QFont(family));
    if (!raw.isValid() ||
        raw.familyName().compare(family, Qt::CaseInsensitive) != 0)
      continue;
    bool covers = true;
    for (uint codePoint : {0x7387u, 0x5bc6u}) {
      if (!raw.supportsCharacter(codePoint)) {
        covers = false;
        break;
      }
    }
    if (covers)
      result << family;
    if (result.size() >= limit)
      break;
  }
  return result;
}

struct FormulaTimeLimitScope {
  int previous = FormulaRenderer::timeLimitMs();
  explicit FormulaTimeLimitScope(int ms) { FormulaRenderer::setTimeLimitMs(ms); }
  ~FormulaTimeLimitScope() { FormulaRenderer::setTimeLimitMs(previous); }
};

// Test seam for formula rendering. Blocked formulas stay pending indefinitely
// until the test releases them or the production watchdog/cancel path sets the
// interruption flag, so tests never race real MathJax execution time.
class FormulaRenderGate {
public:
  FormulaRenderGate() {
    FormulaRenderer::Testing::setRenderHook(
        [this](const QString &source, bool display,
               const FormulaRenderer::Testing::InterruptCheck &interrupted) {
          return render(source, display, interrupted);
        });
  }

  ~FormulaRenderGate() {
    // Stop new workers from copying the hook before waiting for active jobs
    // that may still reference this gate.
    FormulaRenderer::Testing::clearRenderHook();
    {
      QMutexLocker lock(&mutex);
      blocked.clear();
      failures.clear();
      wake.wakeAll();
    }
    QMutexLocker lock(&mutex);
    QElapsedTimer timer;
    timer.start();
    while (active > 0 && timer.elapsed() < 5000)
      wake.wait(&mutex, 5);
  }

  FormulaRenderGate(const FormulaRenderGate &) = delete;
  FormulaRenderGate &operator=(const FormulaRenderGate &) = delete;

  void block(const QString &source) {
    QMutexLocker lock(&mutex);
    blocked.insert(source);
    failures.remove(source);
  }

  void releaseSuccess(const QString &source) {
    QMutexLocker lock(&mutex);
    blocked.remove(source);
    failures.remove(source);
    wake.wakeAll();
  }

  void releaseFailure(const QString &source) {
    QMutexLocker lock(&mutex);
    blocked.remove(source);
    failures.insert(source);
    wake.wakeAll();
  }

  // Most tests only need a deterministic SVG. Size-sensitive tests use a
  // taller viewBox so replacing a literal formula measurably changes height.
  void setSvgSize(int width, int height) {
    QMutexLocker lock(&mutex);
    svgWidth = width;
    svgHeight = height;
  }

  bool waitUntilInterrupted(const QString &source, int timeoutMs = 5000) {
    QMutexLocker lock(&mutex);
    QElapsedTimer timer;
    timer.start();
    while (!interrupted.contains(source) && timer.elapsed() < timeoutMs)
      wake.wait(&mutex, 5);
    return interrupted.contains(source);
  }

  bool isActive(const QString &source) {
    QMutexLocker lock(&mutex);
    return activeBlocked.contains(source);
  }

  bool waitUntilActive(const QString &source, int timeoutMs = 5000) {
    QMutexLocker lock(&mutex);
    QElapsedTimer timer;
    timer.start();
    while (!activeBlocked.contains(source) && timer.elapsed() < timeoutMs)
      wake.wait(&mutex, 5);
    return activeBlocked.contains(source);
  }

  bool waitUntilCompleted(const QSet<QString> &sources,
                          int timeoutMs = 5000) {
    QMutexLocker lock(&mutex);
    QElapsedTimer timer;
    timer.start();
    for (;;) {
      bool all = true;
      for (const QString &source : sources) {
        if (!completed.contains(source)) {
          all = false;
          break;
        }
      }
      if (all)
        return true;
      if (timer.elapsed() >= timeoutMs)
        return false;
      wake.wait(&mutex, 5);
    }
  }

private:
  QString svg() const {
    return QStringLiteral(
               "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%1\" height=\"%2\" "
               "viewBox=\"0 0 %1 %2\"><rect width=\"%1\" height=\"%2\" "
               "fill=\"#202020\"/></svg>")
        .arg(svgWidth)
        .arg(svgHeight);
  }

  QString render(const QString &source, bool,
                 const FormulaRenderer::Testing::InterruptCheck &isInterrupted) {
    QMutexLocker lock(&mutex);
    ++active;
    const bool willBlock = blocked.contains(source);
    if (willBlock) {
      activeBlocked.insert(source);
      wake.wakeAll();
    }
    while (blocked.contains(source) && !isInterrupted())
      wake.wait(&mutex, 5);
    QString result;
    if (isInterrupted()) {
      interrupted.insert(source);
    } else if (!failures.contains(source)) {
      result = svg();
    }
    activeBlocked.remove(source);
    completed.insert(source);
    --active;
    wake.wakeAll();
    return result;
  }

  QMutex mutex;
  QWaitCondition wake;
  QSet<QString> blocked;
  QSet<QString> activeBlocked;
  QSet<QString> failures;
  QSet<QString> interrupted;
  QSet<QString> completed;
  int active = 0;
  int svgWidth = 2000;
  int svgHeight = 1000;
};

struct DiaryWidgets {
  Tree *tree = nullptr;
  Branch *branch = nullptr;
  Editor *editor = nullptr;
};

DiaryWidgets findDiaryWidgets(Diary &diary) {
  DiaryWidgets widgets;
  for (QTreeView *view : diary.findChildren<QTreeView *>()) {
    if (auto *asTree = dynamic_cast<Tree *>(view))
      widgets.tree = asTree;
    else if (auto *asBranch = dynamic_cast<Branch *>(view))
      widgets.branch = asBranch;
  }
  for (QWidget *widget : diary.findChildren<QWidget *>())
    if (auto *asEditor = dynamic_cast<Editor *>(widget))
      widgets.editor = asEditor;
  return widgets;
}

QAction *branchDeleteAction(Branch *branch) {
  if (!branch)
    return nullptr;
  for (QAction *action : branch->actions())
    if (action->shortcut() == QKeySequence::Delete)
      return action;
  return nullptr;
}

bool writeDiaryDocument(const QString &dataDir, const QString &file,
                        const QString &title, const QString &body,
                        const QString &link = {}) {
  QJsonObject payload{{"title", title}, {"body", body}, {"rich", QString()}};
  if (!link.isEmpty())
    payload.insert("link", link);
  return writeJson(QDir(dataDir).filePath(file), payload);
}

QJsonObject diaryDocumentRef(const QString &title, const QString &file,
                             const QJsonArray &children = QJsonArray()) {
  return QJsonObject{{"title", title}, {"file", file}, {"children", children}};
}

bool writeDiaryIndex(const QString &dataDir, const QJsonArray &notebooks) {
  DiaryStore store(dataDir);
  return writeJson(store.indexPath(),
                   QJsonObject{{"format", 3}, {"about", notebooks}});
}
} // namespace

class ExternalDocumentTests : public QObject {
  Q_OBJECT

private slots:
  void externalPathValidationRejectsUnsafeTargets() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(dataDir));
    QVERIFY(QDir().mkpath(QDir(docsDir).filePath("实验1")));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;

    const QString report =
        QDir(docsDir).filePath(QStringLiteral("实验1/report.md"));
    {
      QFile file(report);
      QVERIFY(file.open(QIODevice::WriteOnly));
      QVERIFY(file.write("# 实验1\n") == QByteArray("# 实验1\n").size());
    }
    QString error;
    const QString normalized = normalizedExternalMarkdownPath(report, &error);
    QVERIFY2(!normalized.isEmpty(), qPrintable(error));
    QCOMPARE(normalized, QDir::cleanPath(QFileInfo(report).canonicalFilePath()));
    QVERIFY(validateExternalMarkdownPath(normalized, &error));

    // Relative, missing, wrong suffix, directory and data-directory targets.
    QVERIFY(normalizedExternalMarkdownPath(QStringLiteral("report.md"),
                                           &error).isEmpty());
    QVERIFY(normalizedExternalMarkdownPath(
                QDir(docsDir).filePath("missing.md"), &error).isEmpty());
    const QString textFile = QDir(docsDir).filePath("note.txt");
    {
      QFile file(textFile);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("x");
    }
    QVERIFY(normalizedExternalMarkdownPath(textFile, &error).isEmpty());
    QVERIFY(normalizedExternalMarkdownPath(docsDir, &error).isEmpty());

    const QString insideData =
        QDir(dataDir).filePath("entries/leak.md");
    QVERIFY(QDir(dataDir).mkpath("entries"));
    {
      QFile file(insideData);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("# leak\n");
    }
    QVERIFY(normalizedExternalMarkdownPath(insideData, &error).isEmpty());
    QVERIFY(!error.isEmpty());

    // A symlink to a valid outside file resolves to the canonical target.
    const QString linkPath = QDir(docsDir).filePath("link.md");
    if (createSymlinkFile(report, linkPath)) {
      SymlinkCleanup cleanup(linkPath, false);
      const QString linked = normalizedExternalMarkdownPath(linkPath, &error);
      QVERIFY2(!linked.isEmpty(), qPrintable(error));
      QCOMPARE(linked, normalized);
    }

    // A stored symlink is refused on read/write validation.
    if (createSymlinkFile(report, linkPath)) {
      SymlinkCleanup cleanup(linkPath, false);
      QVERIFY(!validateExternalMarkdownPath(linkPath, &error));
      QVERIFY(!error.isEmpty());
    }
  }

  void externalPathRejectsDataDirectoryEvenWhenDataDirIsSymlink() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString realData = QDir(dir.path()).filePath("real-data");
    QVERIFY(QDir().mkpath(QDir(realData).filePath("docs")));
    const QString dataLink = QDir(dir.path()).filePath("data-link");
    if (!createSymlinkFile(realData, dataLink, true)) {
      SYMLINK_STRICT_FAIL();
      QSKIP("cannot create directory symlinks on this platform");
    }
    SymlinkCleanup cleanup(dataLink, true);
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataLink;
    const QString target = QDir(realData).filePath("docs/in-data.md");
    QFile file(target);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("# inside\n");
    QString error;
    QVERIFY(normalizedExternalMarkdownPath(target, &error).isEmpty());
    QVERIFY(!error.isEmpty());
  }

  void linkedDocumentRoundTripPreservesEncodingAndLineEndings() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(dataDir));
    QVERIFY(QDir().mkpath(docsDir));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;

    auto writeRaw = [&](const QString &path, const QByteArray &bytes) {
      QFile file(path);
      return file.open(QIODevice::WriteOnly) &&
             file.write(bytes) == bytes.size();
    };
    auto readRaw = [&](const QString &path) {
      QFile file(path);
      return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };

    // UTF-8 without BOM, CRLF, trailing newline.
    const QString crlfPath = QDir(docsDir).filePath("crlf.md");
    const QByteArray crlfBytes("# 标题\r\n\r\n正文\r\n");
    QVERIFY(writeRaw(crlfPath, crlfBytes));
    LinkedDocument doc;
    QString error;
    QVERIFY2(readLinkedDocument(crlfPath, &doc, &error), qPrintable(error));
    QCOMPARE(doc.encoding, QStringLiteral("UTF-8"));
    QVERIFY(!doc.bom);
    QCOMPARE(doc.lineEnding, QStringLiteral("\r\n"));
    QCOMPARE(doc.text, QStringLiteral("# 标题\n\n正文\n"));
    bool missing = false;
    QVERIFY2(linkedDocumentMatchesDisk(doc, &missing, &error),
             qPrintable(error));

    QVERIFY2(writeLinkedDocument(&doc, QStringLiteral("# 标题\n\n正文\n修改\n"),
                                 doc.hash, &error),
             qPrintable(error));
    QCOMPARE(readRaw(crlfPath), QByteArray("# 标题\r\n\r\n正文\r\n修改\r\n"));

    // UTF-8 BOM is preserved.
    const QString bomPath = QDir(docsDir).filePath("bom.md");
    const QByteArray bomBytes = QByteArray::fromHex("efbbbf") + "line\n";
    QVERIFY(writeRaw(bomPath, bomBytes));
    QVERIFY2(readLinkedDocument(bomPath, &doc, &error), qPrintable(error));
    QVERIFY(doc.bom);
    QCOMPARE(doc.encoding, QStringLiteral("UTF-8"));
    QVERIFY2(writeLinkedDocument(&doc, QStringLiteral("line\nnext\n"), doc.hash,
                                 &error),
             qPrintable(error));
    QCOMPARE(readRaw(bomPath), QByteArray::fromHex("efbbbf") + "line\nnext\n");

    // UTF-16LE with BOM and CRLF.
    const QString utf16Path = QDir(docsDir).filePath("utf16.md");
    QStringEncoder encoder(QStringConverter::Utf16LE);
    QByteArray utf16Payload = encoder.encode(QStringLiteral("甲\r\n乙\r\n"));
    QVERIFY(!encoder.hasError());
    const QByteArray utf16Bytes = QByteArray::fromHex("fffe") + utf16Payload;
    QVERIFY(writeRaw(utf16Path, utf16Bytes));
    QVERIFY2(readLinkedDocument(utf16Path, &doc, &error), qPrintable(error));
    QCOMPARE(doc.encoding, QStringLiteral("UTF-16LE"));
    QVERIFY(doc.bom);
    QCOMPARE(doc.lineEnding, QStringLiteral("\r\n"));
    QCOMPARE(doc.text, QStringLiteral("甲\n乙\n"));
    QVERIFY2(writeLinkedDocument(&doc, QStringLiteral("甲\n丙\n"), doc.hash,
                                 &error),
             qPrintable(error));
    QStringDecoder decoder(QStringConverter::Utf16LE);
    const QByteArray rewritten = readRaw(utf16Path);
    QVERIFY(rewritten.startsWith(QByteArray::fromHex("fffe")));
    const QString decoded =
        decoder.decode(QByteArrayView(rewritten.constData() + 2,
                                      rewritten.size() - 2));
    QVERIFY(!decoder.hasError());
    QCOMPARE(decoded, QStringLiteral("甲\r\n丙\r\n"));

    // Invalid UTF-8 is refused instead of being silently replaced.
    const QString badPath = QDir(docsDir).filePath("bad.md");
    QVERIFY(writeRaw(badPath, QByteArray("ok\xff\xfe", 4)));
    QVERIFY(!readLinkedDocument(badPath, &doc, &error));
    QVERIFY(!error.isEmpty());
  }

  void linkedDocumentRefusesBomlessUtf16AndRoundTripsBomEncodings() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(dataDir));
    QVERIFY(QDir().mkpath(docsDir));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;

    auto writeRaw = [&](const QString &path, const QByteArray &bytes) {
      QFile file(path);
      return file.open(QIODevice::WriteOnly) &&
             file.write(bytes) == bytes.size();
    };
    auto readRaw = [&](const QString &path) {
      QFile file(path);
      return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    auto encoded = [](const QString &text, QStringConverter::Encoding encoding) {
      QStringEncoder encoder(encoding);
      const QByteArray payload = encoder.encode(QStringView(text));
      return encoder.hasError() ? QByteArray() : payload;
    };

    // BOM-less UTF-16/UTF-32 ASCII text is valid UTF-8 with NUL code units.
    // It must be refused instead of being decoded as UTF-8 and rewritten.
    struct BomlessCase {
      const char *name;
      QStringConverter::Encoding encoding;
    };
    for (const BomlessCase &testCase :
         {BomlessCase{"utf16le.md", QStringConverter::Utf16LE},
          BomlessCase{"utf16be.md", QStringConverter::Utf16BE},
          BomlessCase{"utf32le.md", QStringConverter::Utf32LE},
          BomlessCase{"utf32be.md", QStringConverter::Utf32BE}}) {
      const QString path = QDir(docsDir).filePath(QLatin1String(testCase.name));
      const QByteArray bytes = encoded(QStringLiteral("a\r\nb\r\n"),
                                       testCase.encoding);
      QVERIFY(!bytes.isEmpty());
      QVERIFY(writeRaw(path, bytes));
      LinkedDocument doc;
      QString error;
      QVERIFY2(!readLinkedDocument(path, &doc, &error), testCase.name);
      QVERIFY(!error.isEmpty());
      QCOMPARE(readRaw(path), bytes);
    }
    const QString nulPath = QDir(docsDir).filePath("nul.md");
    const QByteArray nulBytes("ok\0bad", 6);
    QVERIFY(writeRaw(nulPath, nulBytes));
    {
      LinkedDocument doc;
      QString error;
      QVERIFY(!readLinkedDocument(nulPath, &doc, &error));
      QVERIFY(!error.isEmpty());
      QCOMPARE(readRaw(nulPath), nulBytes);
    }

    // BOM-marked UTF-16BE and UTF-32 round-trip with encoding, BOM and CRLF.
    struct BomCase {
      const char *name;
      const char *encodingName;
      const char *bomHex;
      QStringConverter::Encoding encoding;
    };
    for (const BomCase &testCase :
         {BomCase{"utf16be-bom.md", "UTF-16BE", "feff",
                  QStringConverter::Utf16BE},
          BomCase{"utf32le-bom.md", "UTF-32LE", "fffe0000",
                  QStringConverter::Utf32LE},
          BomCase{"utf32be-bom.md", "UTF-32BE", "0000feff",
                  QStringConverter::Utf32BE}}) {
      const QString path = QDir(docsDir).filePath(QLatin1String(testCase.name));
      const QByteArray bom = QByteArray::fromHex(testCase.bomHex);
      const QByteArray payload =
          encoded(QStringLiteral("甲\r\n乙\r\n"), testCase.encoding);
      QVERIFY(!payload.isEmpty());
      QVERIFY(writeRaw(path, bom + payload));
      LinkedDocument doc;
      QString error;
      QVERIFY2(readLinkedDocument(path, &doc, &error), qPrintable(error));
      QCOMPARE(doc.encoding, QString::fromLatin1(testCase.encodingName));
      QVERIFY(doc.bom);
      QCOMPARE(doc.lineEnding, QStringLiteral("\r\n"));
      QCOMPARE(doc.text, QStringLiteral("甲\n乙\n"));
      QVERIFY2(writeLinkedDocument(&doc, QStringLiteral("甲\n丙\n"), doc.hash,
                                   &error),
               qPrintable(error));
      const QByteArray rewritten = readRaw(path);
      QVERIFY(rewritten.startsWith(bom));
      QStringDecoder decoder(testCase.encoding);
      const QString decoded = decoder.decode(
          QByteArrayView(rewritten.constData() + bom.size(),
                         rewritten.size() - bom.size()));
      QVERIFY(!decoder.hasError());
      QCOMPARE(decoded, QStringLiteral("甲\r\n丙\r\n"));
      bool missing = false;
      QVERIFY2(linkedDocumentMatchesDisk(doc, &missing, &error),
               qPrintable(error));
    }
  }

  void linkedDocumentDetectsExternalChangeAndMissingFile() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(dataDir));
    QVERIFY(QDir().mkpath(docsDir));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;
    const QString path = QDir(docsDir).filePath("report.md");
    {
      QFile file(path);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("v1\n");
    }
    LinkedDocument doc;
    QString error;
    QVERIFY2(readLinkedDocument(path, &doc, &error), qPrintable(error));
    bool missing = false;
    QVERIFY(linkedDocumentMatchesDisk(doc, &missing, &error));
    // External edit changes the hash.
    {
      QFile file(path);
      QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
      file.write("v2\n");
    }
    QVERIFY(!linkedDocumentMatchesDisk(doc, &missing, &error));
    QVERIFY(!missing);
    // Writing with the stale expected hash is refused and leaves v2 intact.
    QString writeError;
    QVERIFY(!writeLinkedDocument(&doc, QStringLiteral("local\n"), doc.hash,
                                 &writeError));
    QVERIFY(!writeError.isEmpty());
    QCOMPARE(readFileBytes(path), QByteArray("v2\n"));
    // Removing the file reports missing separately from a conflict.
    QVERIFY(QFile::remove(path));
    QVERIFY(!linkedDocumentMatchesDisk(doc, &missing, &error));
    QVERIFY(missing);
    // A missing target is only created when the caller explicitly allows it.
    QVERIFY(!writeLinkedDocument(&doc, QStringLiteral("new\n"), doc.hash,
                                 &writeError));
    QVERIFY(!QFile::exists(path));
    QVERIFY2(writeLinkedDocument(&doc, QStringLiteral("new\n"), doc.hash,
                                 &writeError, LinkedWritePolicy::AllowCreate),
             qPrintable(writeError));
    QCOMPARE(readFileBytes(path), QByteArray("new\n"));
  }

  void diaryStoreLinkRoundTripFormatUpgradeAndRebuild() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(dataDir));
    QVERIFY(QDir().mkpath(QDir(docsDir).filePath("实验1")));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;
    const QString external =
        QDir(docsDir).filePath(QStringLiteral("实验1/report.md"));
    {
      QFile file(external);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("# report\n");
    }
    QString error;
    const QString link = normalizedExternalMarkdownPath(external, &error);
    QVERIFY2(!link.isEmpty(), qPrintable(error));

    DiaryStore store(dataDir);
    EntryRecord root;
    EntryRecord notebook;
    notebook.title = QStringLiteral("实验报告");
    notebook.body = QStringLiteral("cover");
    EntryRecord internal;
    internal.title = QStringLiteral("普通文档");
    internal.body = QStringLiteral("body");
    EntryRecord linked;
    linked.title = QStringLiteral("实验1-report.md");
    linked.link = link;
    // Even if an in-memory body were present, linked content must not be
    // written into the internal entry file.
    linked.body = QStringLiteral("external content must not persist");
    notebook.children = {internal, linked};
    root.children = {notebook};

    DiaryStore::SaveStats stats;
    QVERIFY2(store.save(&root, &stats, &error), qPrintable(error));
    QVERIFY(QFile::exists(external));
    {
      QFile index(store.indexPath());
      QVERIFY(index.open(QIODevice::ReadOnly));
      QCOMPARE(
          QJsonDocument::fromJson(index.readAll()).object()["format"].toInt(),
          3);
    }
    {
      QFile linkedFile(QDir(dataDir).filePath("entries/实验1-report.md.json"));
      QVERIFY(linkedFile.exists());
      QVERIFY(linkedFile.open(QIODevice::ReadOnly));
      const auto linkedJson =
          QJsonDocument::fromJson(linkedFile.readAll()).object();
      QCOMPARE(linkedJson["link"].toString(), link);
      QVERIFY(linkedJson["body"].toString().isEmpty());
      QVERIFY(linkedJson["rich"].toString().isEmpty());
    }

    // The external file was never written by DiaryStore::save().
    {
      QFile externalCheck(external);
      QVERIFY(externalCheck.open(QIODevice::ReadOnly));
      QCOMPARE(externalCheck.readAll(), QByteArray("# report\n"));
    }

    // Reload and save again: both entry files hit the hash cache.
    DiaryStore store2(dataDir);
    EntryRecord loaded;
    QVERIFY2(store2.loadIndexFile(&loaded, &error), qPrintable(error));
    QCOMPARE(loaded.children.size(), 1);
    QCOMPARE(loaded.children.at(0).children.size(), 2);
    const EntryRecord &loadedLinked = loaded.children.at(0).children.at(1);
    QCOMPARE(loadedLinked.link, link);
    QVERIFY(loadedLinked.body.isEmpty());
    DiaryStore::SaveStats secondStats;
    QVERIFY2(store2.save(&loaded, &secondStats, &error), qPrintable(error));
    QCOMPARE(secondStats.entriesWritten, 0);
    QCOMPARE(secondStats.entriesSkipped, 3);

    // Removing the linked entry deletes only its metadata file.
    loaded.children[0].children.removeAt(1);
    QVERIFY2(store2.save(&loaded, &secondStats, &error), qPrintable(error));
    QVERIFY(!QFile::exists(QDir(dataDir).filePath("entries/实验1-report.md.json")));
    QVERIFY(QFile::exists(external));

    // A format-2 index is still readable and upgrades to format 3.
    const QString legacyDir = QDir(dir.path()).filePath("legacy");
    QVERIFY(QDir().mkpath(QDir(legacyDir).filePath("entries")));
    DiaryStore legacyStore(legacyDir);
    const QJsonObject entryPayload{{"title", QStringLiteral("旧条目")},
                                   {"body", QStringLiteral("旧正文")},
                                   {"rich", QString()}};
    QVERIFY(writeJson(QDir(legacyDir).filePath("entries/旧条目.json"),
                      entryPayload, &error));
    const QJsonObject legacyIndex{
        {"format", 2},
        {"about", QJsonArray{QJsonObject{{"title", QStringLiteral("旧条目")},
                                         {"file", QStringLiteral("entries/旧条目.json")},
                                         {"children", QJsonArray()}}}}};
    QVERIFY(writeJson(legacyStore.indexPath(), legacyIndex, &error));
    EntryRecord legacyRoot;
    QVERIFY2(legacyStore.loadIndexFile(&legacyRoot, &error), qPrintable(error));
    QCOMPARE(legacyRoot.children.size(), 1);
    QCOMPARE(legacyRoot.children.at(0).body, QStringLiteral("旧正文"));
    QVERIFY2(legacyStore.save(&legacyRoot, nullptr, &error), qPrintable(error));
    QFile upgraded(legacyStore.indexPath());
    QVERIFY(upgraded.open(QIODevice::ReadOnly));
    QCOMPARE(QJsonDocument::fromJson(upgraded.readAll()).object()["format"].toInt(),
             3);
  }

  void rebuildRecoversLinkedEntryFlatWithoutTouchingTarget() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(QDir(dataDir).filePath("entries")));
    QVERIFY(QDir().mkpath(docsDir));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;
    const QString external = QDir(docsDir).filePath("report.md");
    {
      QFile file(external);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("report\n");
    }
    QString error;
    const QString link = normalizedExternalMarkdownPath(external, &error);
    QVERIFY2(!link.isEmpty(), qPrintable(error));
    const QJsonObject payload{{"title", QStringLiteral("实验1-report.md")},
                              {"body", QString()},
                              {"rich", QString()},
                              {"link", link}};
    QVERIFY(writeJson(QDir(dataDir).filePath("entries/实验1-report.md.json"),
                      payload, &error));
    DiaryStore store(dataDir);
    EntryRecord root;
    int skipped = 0;
    QVERIFY2(store.rebuildFromEntries(&root, &skipped), qPrintable(error));
    QCOMPARE(skipped, 0);
    QCOMPARE(root.children.size(), 1);
    QCOMPARE(root.children.at(0).title, QStringLiteral("实验1-report.md"));
    QVERIFY(root.children.at(0).body.isEmpty());
    QVERIFY(root.children.at(0).rich.isEmpty());
    QCOMPARE(root.children.at(0).link, link);
    QCOMPARE(readFileBytes(external), QByteArray("report\n"));
  }

  void externalImageResolverEnforcesDirectoryContainment() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).filePath("notes");
    const QString outside = QDir(dir.path()).filePath("outside");
    QVERIFY(QDir().mkpath(QDir(root).filePath("images")));
    QVERIFY(QDir().mkpath(outside));
    QImage image(8, 8, QImage::Format_ARGB32);
    image.fill(Qt::red);
    const QString rootImage = QDir(root).filePath("images/pic.png");
    const QString outsideImage = QDir(outside).filePath("secret.png");
    QVERIFY(image.save(rootImage, "PNG"));
    QVERIFY(image.save(outsideImage, "PNG"));

    const QString canonicalRootImage =
        QDir::cleanPath(QFileInfo(rootImage).canonicalFilePath());
    QCOMPARE(resolveExternalDocumentImage(root, QStringLiteral("images/pic.png")),
             canonicalRootImage);
    QCOMPARE(
        resolveExternalDocumentImage(root, QStringLiteral("./images/pic.png")),
        canonicalRootImage);
    QCOMPARE(resolveExternalDocumentImage(
                 root, QStringLiteral("images/../images/pic.png")),
             canonicalRootImage);

    QVERIFY(resolveExternalDocumentImage(root, QStringLiteral("../outside/secret.png"))
                .isEmpty());
    QVERIFY(resolveExternalDocumentImage(root, rootImage).isEmpty());
    QVERIFY(resolveExternalDocumentImage(root, QStringLiteral("/etc/passwd"))
                .isEmpty());
    QVERIFY(resolveExternalDocumentImage(root, QStringLiteral("https://x/a.png"))
                .isEmpty());
    QVERIFY(resolveExternalDocumentImage(root, QStringLiteral("file:///a.png"))
                .isEmpty());
    QVERIFY(resolveExternalDocumentImage(root, QStringLiteral("data:image/png;base64,AA"))
                .isEmpty());
    QVERIFY(resolveExternalDocumentImage(root, QStringLiteral("images\\pic.png"))
                .isEmpty());
    QVERIFY(resolveExternalDocumentImage(root, QStringLiteral("images/pic.png:ads"))
                .isEmpty());
    QVERIFY(resolveExternalDocumentImage(root, QStringLiteral("images/missing.png"))
                .isEmpty());
    QVERIFY(resolveExternalDocumentImage(QString(), QStringLiteral("images/pic.png"))
                .isEmpty());

    const QString escapeLink = QDir(root).filePath("escape.png");
    if (createSymlinkFile(outsideImage, escapeLink)) {
      SymlinkCleanup cleanup(escapeLink, false);
      QVERIFY(resolveExternalDocumentImage(root, QStringLiteral("escape.png"))
                  .isEmpty());
    }
    // A symlinked directory inside the document root pointing outside it must
    // not let a relative image escape the canonical subtree.
    const QString escapeDir = QDir(root).filePath("escape-dir");
    if (createSymlinkFile(outside, escapeDir, true)) {
      SymlinkCleanup cleanup(escapeDir, true);
      QVERIFY(resolveExternalDocumentImage(
                  root, QStringLiteral("escape-dir/secret.png"))
                  .isEmpty());
    }

    GuidanceDocument externalDoc;
    externalDoc.setExternalImageRoot(root);
    externalDoc.setBaseUrl(QUrl::fromLocalFile(root + "/"));
    const QVariant loaded = externalDoc.loadResource(
        QTextDocument::ImageResource, QUrl(QStringLiteral("images/pic.png")));
    QVERIFY(loaded.isValid());
    QVERIFY(!loaded.value<QImage>().isNull());
    const QVariant loadedResolved = externalDoc.loadResource(
        QTextDocument::ImageResource, QUrl::fromLocalFile(rootImage));
    QVERIFY(loadedResolved.isValid());
    QVERIFY(!loadedResolved.value<QImage>().isNull());
    const QVariant escaped = externalDoc.loadResource(
        QTextDocument::ImageResource,
        QUrl(QStringLiteral("../outside/secret.png")));
    QVERIFY(!escaped.isValid());
    const QVariant escapedResolved = externalDoc.loadResource(
        QTextDocument::ImageResource, QUrl::fromLocalFile(outsideImage));
    QVERIFY(!escapedResolved.isValid());

    // Default (diary) documents must not load external relative images.
    GuidanceDocument diaryDoc;
    const QVariant diaryImage = diaryDoc.loadResource(
        QTextDocument::ImageResource, QUrl(QStringLiteral("images/pic.png")));
    QVERIFY(!diaryImage.isValid());
  }

  void externalPreviewRendersRelativeImagesAndFormulasWithoutRewriting() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).filePath("notes");
    const QString outside = QDir(dir.path()).filePath("outside");
    QVERIFY(QDir().mkpath(QDir(root).filePath("images")));
    QVERIFY(QDir().mkpath(outside));
    QImage image(8, 8, QImage::Format_ARGB32);
    image.fill(Qt::blue);
    QVERIFY(image.save(QDir(root).filePath("images/pic.png"), "PNG"));
    QVERIFY(image.save(QDir(root).filePath("images/my image.png"), "PNG"));
    QVERIFY(image.save(QDir(root).filePath("images/中文.png"), "PNG"));
    QVERIFY(image.save(QDir(outside).filePath("secret.png"), "PNG"));

    const QString markdown = QStringLiteral(
        "# 标题\n\n"
        "相对图片 ![图](images/pic.png) ![空格](images/my%20image.png) "
        "![中文](images/%E4%B8%AD%E6%96%87.png) 与非法图片 "
        "![](../outside/secret.png) ![](..%2Foutside%2Fsecret.png)\n\n"
        "行内公式 $E=mc^2$ 与代码 `$notmath$`。\n\n"
        "$$\n\\frac{a}{b}\n$$\n\n"
        "```\n$x$\n```\n\n"
        "> ```\n> $quoted$\n> ```\n\n"
        "> ~~~\n> $tilde$\n> ~~~\n");
    const QString original = markdown;
    QTextDocument doc;
    doc.setBaseUrl(QUrl::fromLocalFile(root + "/"));
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11);
    buildExternalMarkdownPreview(&doc, markdown, root, font, QColor(Qt::black));
    QCOMPARE(markdown, original);

    int relativeImages = 0, formulaImages = 0, invalidImages = 0;
    QStringList formulaNames;
    QSet<QString> seenRelative;
    for (QTextBlock b = doc.begin(); b.isValid(); b = b.next()) {
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat cf = it.fragment().charFormat();
        if (!cf.isImageFormat())
          continue;
        const QString name = cf.toImageFormat().name();
        if (name == QLatin1String("images/pic.png") ||
            name == QLatin1String("images/my image.png") ||
            name == QStringLiteral("images/中文.png")) {
          ++relativeImages;
          seenRelative.insert(name);
          const QVariant res =
              doc.resource(QTextDocument::ImageResource, QUrl(name));
          QVERIFY(res.isValid());
          QVERIFY(!res.value<QImage>().isNull());
          const QVariant resolved = doc.resource(
              QTextDocument::ImageResource,
              doc.baseUrl().resolved(QUrl(name)));
          QVERIFY(resolved.isValid());
          QVERIFY(!resolved.value<QImage>().isNull());
        } else if (name.startsWith(QLatin1String("guidance-formula-"))) {
          ++formulaImages;
          formulaNames << name;
          const QVariant res =
              doc.resource(QTextDocument::ImageResource, QUrl(name));
          QVERIFY(res.isValid());
          QVERIFY(!res.value<QImage>().isNull());
          const QVariant resolved = doc.resource(
              QTextDocument::ImageResource,
              doc.baseUrl().resolved(QUrl(name)));
          QVERIFY(resolved.isValid());
          QVERIFY(!resolved.value<QImage>().isNull());
        } else if (name.contains(QLatin1String("secret.png"))) {
          ++invalidImages;
        }
      }
    }
    QCOMPARE(relativeImages, 3);
    QVERIFY(seenRelative.contains(QStringLiteral("images/pic.png")));
    QVERIFY(seenRelative.contains(QStringLiteral("images/my image.png")));
    QVERIFY(seenRelative.contains(QStringLiteral("images/中文.png")));
    QVERIFY(formulaImages >= 2);
    QCOMPARE(formulaNames.removeDuplicates(), 0);
    QVERIFY(invalidImages == 0);
    // Inline code and fenced code must keep their literal dollar source.
    QVERIFY(doc.toPlainText().contains(QStringLiteral("`$notmath$`")) ||
            doc.toPlainText().contains(QStringLiteral("$notmath$")));
    QVERIFY(doc.toPlainText().contains(QStringLiteral("$x$")));
    QVERIFY(doc.toPlainText().contains(QStringLiteral("$quoted$")));
    QVERIFY(doc.toPlainText().contains(QStringLiteral("$tilde$")));
    QVERIFY(!doc.toPlainText().contains(QStringLiteral("$E=mc^2$")));
  }

  void markdownPreviewFontOverrideIsIndependent() {
    QScopeGuard cleanup([] {
      preferences().remove(PreferenceKey::kMarkdownPreviewFontOverride);
      preferences().remove(PreferenceKey::kMarkdownPreviewFontQueue);
      preferences().remove(
          PreferenceKey::kMarkdownPreviewEnglishFontOverride);
      preferences().remove(PreferenceKey::kFontQueue);
      preferences().remove(PreferenceKey::kEnglishFontOverride);
      preferences().remove(PreferenceKey::kFontSize);
    });
    Editor editor;
    const QStringList mainQueue{QStringLiteral("MainTestFont")};
    const QString previewQueue = QStringLiteral("PreviewCJKTestFont");
    const QString previewEnglish = QStringLiteral("PreviewEnglishTestFont");
    preferences().setValue(PreferenceKey::kFontQueue, mainQueue);
    preferences().setValue(PreferenceKey::kEnglishFontOverride,
                           QStringLiteral("MainEnglishTestFont"));
    preferences().setValue(PreferenceKey::kFontSize, 11.0);
    preferences().setValue(PreferenceKey::kMarkdownPreviewFontOverride,
                           true);
    preferences().setValue(PreferenceKey::kMarkdownPreviewFontQueue,
                           QStringList{previewQueue});
    preferences().setValue(
        PreferenceKey::kMarkdownPreviewEnglishFontOverride, previewEnglish);

    editor.loadExternal(QStringLiteral("中文 abc\n"), QString());
    editor.setSourceMode(false);
    QApplication::processEvents();
    QTextDocument *preview = richDocumentOf(editor);
    QCOMPARE(preview->defaultFont().families(),
             QStringList{previewQueue});
    QStringList cjkFamilies, westernFamilies;
    for (QTextBlock block = preview->begin(); block.isValid();
         block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment fragment = it.fragment();
        if (fragment.charFormat().isImageFormat())
          continue;
        if (fragment.text().contains(QStringLiteral("中")))
          cjkFamilies = fragment.charFormat().fontFamilies().toStringList();
        if (fragment.text().contains(QStringLiteral("abc")))
          westernFamilies =
              fragment.charFormat().fontFamilies().toStringList();
      }
    }
    QCOMPARE(cjkFamilies, QStringList{previewQueue});
    QCOMPARE(westernFamilies, QStringList{previewEnglish});

    // Removing the override makes the next preview follow the normal font
    // again instead of retaining the previous preview family.
    preferences().remove(PreferenceKey::kMarkdownPreviewFontOverride);
    preferences().remove(PreferenceKey::kMarkdownPreviewFontQueue);
    preferences().remove(
        PreferenceKey::kMarkdownPreviewEnglishFontOverride);
    editor.loadExternal(QStringLiteral("中文 abc\n"), QString());
    editor.setSourceMode(false);
    QApplication::processEvents();
    QCOMPARE(richDocumentOf(editor)->defaultFont().families(), mainQueue);

    // Loading a normal entry must restore the normal document font after the
    // preview used an override.
    preferences().setValue(PreferenceKey::kMarkdownPreviewFontOverride,
                           true);
    preferences().setValue(PreferenceKey::kMarkdownPreviewFontQueue,
                           QStringList{previewQueue});
    preferences().setValue(
        PreferenceKey::kMarkdownPreviewEnglishFontOverride, previewEnglish);
    editor.loadExternal(QStringLiteral("中文 abc\n"), QString());
    editor.setSourceMode(false);
    QApplication::processEvents();
    QCOMPARE(richDocumentOf(editor)->defaultFont().families(),
             QStringList{previewQueue});
    editor.load(QStringLiteral("internal"),
                QStringLiteral("<p>中文 abc</p>"));
    editor.setSourceMode(false);
    QApplication::processEvents();
    QCOMPARE(richDocumentOf(editor)->defaultFont().families(), mainQueue);

    // Loading another external document resets the "preview font applied"
    // flag; leaving for an internal entry must still restore the main font.
    editor.loadExternal(QStringLiteral("中文 abc\n"), QString());
    editor.setSourceMode(false);
    QApplication::processEvents();
    QCOMPARE(richDocumentOf(editor)->defaultFont().families(),
             QStringList{previewQueue});
    editor.loadExternal(QStringLiteral("second external\n"), QString());
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(),
             QStringLiteral("second external\n"));
    editor.load(QStringLiteral("internal again"),
                QStringLiteral("<p>中文 abc</p>"));
    editor.setSourceMode(false);
    QApplication::processEvents();
    QCOMPARE(richDocumentOf(editor)->defaultFont().families(), mainQueue);
  }

  void sourceCodeFontChangeRefreshesHiddenPreview() {
    QScopeGuard cleanup([] {
      preferences().remove(PreferenceKey::kSourceCodeFontOverride);
      preferences().remove(PreferenceKey::kSourceCodeFontQueue);
    });
    const QStringList fonts = QFontDatabase::families();
    QVERIFY(fonts.size() >= 2);
    const QString oldFamily = fonts.at(0);
    const QString newFamily = fonts.at(1);
    QVERIFY(oldFamily != newFamily);
    preferences().setValue(PreferenceKey::kSourceCodeFontOverride, true);
    preferences().setValue(PreferenceKey::kSourceCodeFontQueue,
                           QStringList{oldFamily});

    Editor editor;
    const QString markdown =
        QStringLiteral("正文\n\n```cpp\nint value = 1;\n```\n");
    editor.loadExternal(markdown, QString());
    editor.setSourceMode(false);
    QApplication::processEvents();
    auto codeFamilies = [&] {
      QTextDocument *doc = richDocumentOf(editor);
      for (QTextBlock block = doc->begin(); block.isValid();
           block = block.next()) {
        if (!Markdown::code(block))
          continue;
        for (auto it = block.begin(); !it.atEnd(); ++it) {
          const QTextFragment fragment = it.fragment();
          if (fragment.text().trimmed().isEmpty())
            continue;
          return fragment.charFormat().fontFamilies().toStringList();
        }
      }
      return QStringList();
    };
    QCOMPARE(codeFamilies(), QStringList{oldFamily});

    // The preview has been rendered once. Editing the code font while the
    // source view is visible must invalidate the hidden preview so switching
    // back rebuilds it with the new monospace queue.
    editor.setSourceMode(true);
    QApplication::processEvents();
    preferences().setValue(PreferenceKey::kSourceCodeFontQueue,
                           QStringList{newFamily});
    QAction *sourceFonts =
        findEditorAction(editor, QStringLiteral("源码模式字体…"));
    QVERIFY(sourceFonts);
    QVERIFY(triggerActionAcceptingDialog(sourceFonts));
    QApplication::processEvents();
    editor.setSourceMode(false);
    QApplication::processEvents();
    QCOMPARE(codeFamilies(), QStringList{newFamily});
  }

  void sourceFontDialogDefaultsToMainFontInPreview() {
    const QString previewOnly = QStringLiteral("PreviewOnlyDialogFont");
    QScopeGuard cleanup([&] {
      preferences().remove(PreferenceKey::kMarkdownPreviewFontOverride);
      preferences().remove(PreferenceKey::kMarkdownPreviewFontQueue);
      preferences().remove(PreferenceKey::kFontQueue);
      preferences().remove(PreferenceKey::kFont);
    });
    preferences().remove(PreferenceKey::kFontQueue);
    preferences().remove(PreferenceKey::kFont);
    preferences().setValue(PreferenceKey::kMarkdownPreviewFontOverride,
                           true);
    preferences().setValue(PreferenceKey::kMarkdownPreviewFontQueue,
                           QStringList{previewOnly});
    Editor editor;
    editor.loadExternal(QStringLiteral("正文 abc\n"), QString());
    editor.setSourceMode(false);
    QApplication::processEvents();
    QCOMPARE(richDocumentOf(editor)->defaultFont().families(),
             QStringList{previewOnly});

    QAction *sourceFonts =
        findEditorAction(editor, QStringLiteral("源码模式字体…"));
    QVERIFY(sourceFonts);
    bool visited = false;
    const bool accepted = triggerActionAcceptingDialog(
        sourceFonts, [&](QDialog *dialog) {
          const QList<QListWidget *> lists =
              dialog->findChildren<QListWidget *>();
          QVERIFY(!lists.isEmpty());
          for (QListWidget *list : lists)
            for (int i = 0; i < list->count(); ++i) {
              QVERIFY(list->item(i)->text() != previewOnly);
              visited = true;
            }
        });
    QVERIFY(accepted);
    QVERIFY(visited);
  }

  void externalMarkdownOutputUsesPrintColors() {
    Editor editor;
    WritingPage *page = writingPageOf(editor);
    QVERIFY(page);
    QPalette dark = page->palette();
    dark.setColor(QPalette::Text, QColor(235, 235, 235));
    dark.setColor(QPalette::Base, QColor(25, 25, 25));
    dark.setColor(QPalette::Mid, QColor(150, 150, 150));
    page->setPalette(dark);

    editor.loadExternal(QStringLiteral("公式 $x^2$\n"), QString());
    GuidanceDocument output;
    QString notice;
    QVERIFY(editor.prepareExternalOutputDocument(&output, &notice));
    QVERIFY2(notice.isEmpty(), qPrintable(notice));

    int formulas = 0;
    for (QTextBlock block = output.begin(); block.isValid();
         block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat cf = it.fragment().charFormat();
        if (!cf.isImageFormat() || !PreviewMeta::hasFormulaBase(cf))
          continue;
        ++formulas;
        const QTextImageFormat imageFormat = cf.toImageFormat();
        const QVariant resource = output.resource(
            QTextDocument::ImageResource, QUrl(imageFormat.name()));
        QVERIFY(resource.isValid());
        const QImage image = resource.value<QImage>();
        QVERIFY(!image.isNull());
        int opaquePixels = 0;
        int darkPixels = 0;
        for (int y = 0; y < image.height(); ++y) {
          for (int x = 0; x < image.width(); ++x) {
            const QColor pixel = image.pixelColor(x, y);
            if (pixel.alpha() < 128)
              continue;
            ++opaquePixels;
            if (pixel.red() < 64 && pixel.green() < 64 && pixel.blue() < 64)
              ++darkPixels;
          }
        }
        QVERIFY(opaquePixels > 0);
        QCOMPARE(darkPixels, opaquePixels);
      }
    }
    QCOMPARE(formulas, 1);
  }

  void sourceModeToolbarActionsEditSourceAndDisableInPreview() {
    Editor editor;
    editor.resize(900, 700);
    editor.show();
    QApplication::processEvents();
    const QString markdown = QStringLiteral(
        "# Title\n\nparagraph text\n\n```\ncode\n```\n");
    editor.loadExternal(markdown, QString());
    QVERIFY(editor.isExternalMode());
    QVERIFY(editor.isSourceMode());
    QVERIFY(!editor.findChild<QToolBar *>(
        QStringLiteral("sourceMarkdownToolbar")));
    QAction *bold = findEditorAction(editor, QStringLiteral("加粗"));
    QAction *codeBlock = findEditorAction(editor, QStringLiteral("代码块"));
    QAction *editFormula =
        findEditorAction(editor, QStringLiteral("编辑公式…"));
    QAction *editTable = findEditorAction(editor, QStringLiteral("编辑表格…"));
    QVERIFY(bold && codeBlock && editFormula && editTable);
    QVERIFY(bold->isEnabled());
    QVERIFY(codeBlock->isEnabled());
    QVERIFY(editFormula->isEnabled() && editFormula->isVisible());
    QVERIFY(editTable->isEnabled() && editTable->isVisible());
    for (const QString &text :
         {QStringLiteral("加粗"), QStringLiteral("斜体"),
          QStringLiteral("删除线"), QStringLiteral("链接"),
          QStringLiteral("无序列表"), QStringLiteral("有序列表"),
          QStringLiteral("引用"), QStringLiteral("任务列表：待办 / 完成 / 普通列表"),
          QStringLiteral("行内代码"), QStringLiteral("代码块"),
          QStringLiteral("分隔线"), QStringLiteral("图片"),
          QStringLiteral("表格")}) {
      QAction *action = findEditorAction(editor, text);
      QVERIFY2(action && action->isEnabled(), qPrintable(text));
    }
    auto *sourceEdit = editor.findChild<QPlainTextEdit *>();
    QVERIFY(sourceEdit);
    QTextCursor cursor(sourceDocumentOf(editor));
    cursor.setPosition(2);
    cursor.setPosition(5, QTextCursor::KeepAnchor); // "Tit"
    sourceEdit->setTextCursor(cursor);
    bold->trigger();
    QVERIFY(sourceDocumentOf(editor)->toPlainText().startsWith(
        QStringLiteral("# **Tit**le")));
    QVERIFY(bold->isChecked());
    sourceEdit->undo();
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);
    QVERIFY(!bold->isChecked());

    cursor = QTextCursor(sourceDocumentOf(editor));
    cursor.setPosition(2);
    cursor.setPosition(5, QTextCursor::KeepAnchor);
    sourceEdit->setTextCursor(cursor);
    QAction *inlineCode = findEditorAction(editor, QStringLiteral("行内代码"));
    QVERIFY(inlineCode);
    inlineCode->trigger();
    QVERIFY(sourceDocumentOf(editor)->toPlainText().startsWith(
        QStringLiteral("# `Tit`le")));
    sourceEdit->undo();
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);

    sourceEdit->setTextCursor(
        QTextCursor(sourceDocumentOf(editor)->findBlockByNumber(2)));
    codeBlock->trigger();
    QVERIFY(sourceDocumentOf(editor)->toPlainText().contains(
        QStringLiteral("```\nparagraph text\n```")));
    sourceEdit->undo();
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);

    sourceEdit->setTextCursor(
        QTextCursor(sourceDocumentOf(editor)->findBlockByNumber(2)));
    QAction *quote = findEditorAction(editor, QStringLiteral("引用"));
    QVERIFY(quote);
    quote->trigger();
    QVERIFY(sourceDocumentOf(editor)->toPlainText().contains(
        QStringLiteral("> paragraph text")));
    sourceEdit->undo();
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);

    sourceEdit->setTextCursor(
        QTextCursor(sourceDocumentOf(editor)->findBlockByNumber(2)));
    QAction *task = findEditorAction(
        editor, QStringLiteral("任务列表：待办 / 完成 / 普通列表"));
    QVERIFY(task);
    task->trigger();
    QVERIFY(sourceDocumentOf(editor)->toPlainText().contains(
        QStringLiteral("- [ ] paragraph text")));
    sourceEdit->undo();
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);

    sourceEdit->setTextCursor(
        QTextCursor(sourceDocumentOf(editor)->findBlockByNumber(2)));
    QAction *unordered = findEditorAction(editor, QStringLiteral("无序列表"));
    QVERIFY(unordered);
    unordered->trigger();
    QVERIFY(sourceDocumentOf(editor)->toPlainText().contains(
        QStringLiteral("- paragraph text")));
    sourceEdit->undo();
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);

    QComboBox *styles = nullptr;
    auto findStyles = [&]() -> QComboBox * {
      for (QToolBar *bar : editor.toolbars())
        for (QComboBox *combo : bar->findChildren<QComboBox *>())
          if (combo->count() == 7 &&
              combo->itemText(0) == QStringLiteral("正文") &&
              combo->itemText(1) == QStringLiteral("标题 1"))
            return combo;
      return nullptr;
    };
    styles = findStyles();
    QVERIFY(styles);
    QVERIFY(styles->isEnabled());
    styles->setCurrentIndex(2);
    QMetaObject::invokeMethod(styles, "activated", Q_ARG(int, 2));
    QVERIFY(sourceDocumentOf(editor)->toPlainText().startsWith(
        QStringLiteral("## Title")));
    sourceEdit->undo();
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);

    editor.setSourceMode(false);
    QApplication::processEvents();
    QVERIFY(editor.isExternalMode());
    QVERIFY(!editor.isSourceMode());
    QVERIFY(!bold->isEnabled());
    QVERIFY(!codeBlock->isEnabled());
    QVERIFY(!editFormula->isEnabled());
    QVERIFY(!editFormula->isVisible());
    QVERIFY(!editTable->isVisible());
    bold->trigger();
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);
  }

  void sourceHeadingStyleSyncIgnoresCodeLines() {
    Editor editor;
    const QString markdown = QStringLiteral(
        "# Title\n\n"
        "```\n"
        "# not a heading\n"
        "```\n\n"
        "    # indented code\n\n"
        "## Sub\n");
    editor.loadExternal(markdown, QString());
    auto *sourceEdit = editor.findChild<QPlainTextEdit *>();
    QVERIFY(sourceEdit);
    QComboBox *styles = nullptr;
    for (QToolBar *bar : editor.toolbars())
      for (QComboBox *combo : bar->findChildren<QComboBox *>())
        if (combo->count() == 7 &&
            combo->itemText(0) == QStringLiteral("正文") &&
            combo->itemText(1) == QStringLiteral("标题 1"))
          styles = combo;
    QVERIFY(styles);
    auto moveTo = [&](const QString &needle) {
      const int pos = int(sourceDocumentOf(editor)->toPlainText().indexOf(needle));
      QVERIFY(pos >= 0);
      QTextCursor cursor(sourceDocumentOf(editor));
      cursor.setPosition(pos + 1);
      sourceEdit->setTextCursor(cursor);
      QApplication::processEvents();
    };
    moveTo(QStringLiteral("Title"));
    QCOMPARE(styles->currentIndex(), 1);
    moveTo(QStringLiteral("not a heading"));
    QCOMPARE(styles->currentIndex(), 0);
    moveTo(QStringLiteral("indented code"));
    QCOMPARE(styles->currentIndex(), 0);
    moveTo(QStringLiteral("Sub"));
    QCOMPARE(styles->currentIndex(), 2);
  }

  void internalSourceModeDisablesFormulaEditor() {
    Editor editor;
    editor.resize(900, 700);
    editor.show();
    QApplication::processEvents();
    editor.load(QStringLiteral("$x^2$ text"),
                QStringLiteral("<p>$x^2$ text</p>"));
    editor.setSourceMode(true);
    QApplication::processEvents();
    QAction *editFormula =
        findEditorAction(editor, QStringLiteral("编辑公式…"));
    QVERIFY(editFormula);
    QVERIFY(!editFormula->isEnabled());
    QVERIFY(!editFormula->isVisible());
    QAction *editTable =
        findEditorAction(editor, QStringLiteral("编辑表格…"));
    QVERIFY(editTable);
    QVERIFY(editTable->isEnabled());
    auto *sourceEdit = editor.findChild<QPlainTextEdit *>();
    QVERIFY(sourceEdit);
    const QString source = sourceDocumentOf(editor)->toPlainText();
    QVERIFY2(source.contains(QStringLiteral("$x^2$")), qPrintable(source));
    const int pos = int(source.indexOf(QStringLiteral("$x^2$"))) + 1;
    QTextCursor cursor(sourceDocumentOf(editor));
    cursor.setPosition(pos);
    sourceEdit->setTextCursor(cursor);
    sourceEdit->ensureCursorVisible();
    QApplication::processEvents();
    const QRect rect = sourceEdit->cursorRect(cursor);
    QTest::mouseDClick(sourceEdit->viewport(), Qt::LeftButton,
                       Qt::NoModifier, QPoint(rect.left() + 4, rect.center().y()));
    QApplication::processEvents();
    for (QWidget *widget : QApplication::topLevelWidgets()) {
      auto *dialog = qobject_cast<QDialog *>(widget);
      if (dialog && dialog->isVisible())
        QVERIFY2(dialog->windowTitle() != QStringLiteral("编辑公式"),
                 "internal source mode must not open the formula editor");
    }
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), source);
  }

  void sourceLinkInsertEscapesSelectedText() {
    Editor editor;
    const QString markdown = QStringLiteral("a]b\n");
    editor.loadExternal(markdown, QString());
    auto *sourceEdit = editor.findChild<QPlainTextEdit *>();
    QVERIFY(sourceEdit);
    QTextCursor selection(sourceDocumentOf(editor));
    selection.setPosition(0);
    selection.setPosition(3, QTextCursor::KeepAnchor);
    sourceEdit->setTextCursor(selection);
    QAction *link = findEditorAction(editor, QStringLiteral("链接"));
    QVERIFY(link);
    QVERIFY(link->isEnabled());

    QTimer timer;
    timer.setInterval(10);
    QElapsedTimer elapsed;
    elapsed.start();
    connect(&timer, &QTimer::timeout, &timer, [&] {
      if (elapsed.elapsed() > 5000) {
        timer.stop();
        return;
      }
      for (QWidget *widget : QApplication::topLevelWidgets()) {
        auto *dialog = qobject_cast<QInputDialog *>(widget);
        if (!dialog || !dialog->isVisible())
          continue;
        dialog->setTextValue(QStringLiteral("https://x"));
        dialog->accept();
        timer.stop();
        return;
      }
    });
    timer.start();
    link->trigger();
    timer.stop();
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(),
             QStringLiteral("[a\\]b](https://x)\n"));
  }

  void previewDoubleClickOnAdjacentFormulasSelectsClickedSpan() {
    Editor editor;
    editor.resize(900, 700);
    editor.show();
    QApplication::processEvents();
    const QString markdown = QStringLiteral("$a$$b$\n");
    editor.loadExternal(markdown, QString());
    editor.setSourceMode(false);
    QApplication::processEvents();
    QTextDocument *doc = richDocumentOf(editor);
    QTRY_VERIFY_WITH_TIMEOUT(countFormulaImages(doc) == 2, 5000);
    WritingPage *page = writingPageOf(editor);
    QVERIFY(page);
    int firstPos = -1;
    for (QTextBlock block = doc->begin(); block.isValid() && firstPos < 0;
         block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment fragment = it.fragment();
        if (fragment.charFormat().isImageFormat()) {
          firstPos = fragment.position();
          break;
        }
      }
    }
    QVERIFY(firstPos >= 0);
    QTextCursor firstCursor(doc);
    firstCursor.setPosition(firstPos);
    page->setTextCursor(firstCursor);
    page->ensureCursorVisible();
    QApplication::processEvents();
    const QRect firstRect = page->cursorRect(firstCursor);
    QTextCursor endCursor(doc);
    endCursor.setPosition(firstPos + 1);
    const QRect endRect = page->cursorRect(endCursor);
    const int left = qMin(firstRect.x(), endRect.x());
    const int right = qMax(firstRect.x(), endRect.x());
    QVERIFY(right > left);
    const QPoint click(left + (right - left) * 3 / 4,
                       firstRect.center().y());
    QTest::mouseDClick(page->viewport(), Qt::LeftButton, Qt::NoModifier,
                       click);
    QApplication::processEvents();
    QVERIFY(editor.isSourceMode());
    QCOMPARE(editor.activeCursor().selectedText(), QStringLiteral("$a$"));
  }

  void sourceFormulaEditorReplacesSpanInOneUndoStep() {
    Editor editor;
    const QString markdown = QStringLiteral(
        "before $x + 1$ after\n\n$$\na+b\n$$\n");
    editor.loadExternal(markdown, QString());
    QAction *editFormula =
        findEditorAction(editor, QStringLiteral("编辑公式…"));
    QVERIFY(editFormula);
    QVERIFY(editFormula->isEnabled());
    auto *sourceEdit = editor.findChild<QPlainTextEdit *>();
    QVERIFY(sourceEdit);
    const int inside = int(sourceDocumentOf(editor)->toPlainText().indexOf(
        QStringLiteral("x + 1"))) + 1;
    QTextCursor cursor(sourceDocumentOf(editor));
    cursor.setPosition(inside);
    sourceEdit->setTextCursor(cursor);

    QTimer::singleShot(0, this, [] {
      for (QWidget *widget : QApplication::topLevelWidgets()) {
        auto *dialog = qobject_cast<QDialog *>(widget);
        if (!dialog || !dialog->isVisible() ||
            dialog->windowTitle() != QStringLiteral("编辑公式"))
          continue;
        auto *code = dialog->findChild<QPlainTextEdit *>(
            QStringLiteral("formulaSourceEditor"));
        auto *buttons = dialog->findChild<QDialogButtonBox *>();
        if (!code || !buttons)
          continue;
        code->setPlainText(QStringLiteral("y^2"));
        buttons->button(QDialogButtonBox::Ok)->click();
        return;
      }
      QTimer::singleShot(20, qApp, [] {
        for (QWidget *widget : QApplication::topLevelWidgets()) {
          auto *dialog = qobject_cast<QDialog *>(widget);
          if (!dialog || !dialog->isVisible() ||
              dialog->windowTitle() != QStringLiteral("编辑公式"))
            continue;
          auto *code = dialog->findChild<QPlainTextEdit *>(
              QStringLiteral("formulaSourceEditor"));
          auto *buttons = dialog->findChild<QDialogButtonBox *>();
          if (!code || !buttons)
            continue;
          code->setPlainText(QStringLiteral("y^2"));
          buttons->button(QDialogButtonBox::Ok)->click();
          return;
        }
      });
    });
    editFormula->trigger();
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(),
             QStringLiteral("before $y^2$ after\n\n$$\na+b\n$$\n"));
    sourceEdit->undo();
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);
  }

  void formulaPreviewRasterUsesTargetPixelRatio() {
    const QString markdown = QStringLiteral(
        "正文 $x^2 + y^2$\n\n$$\n\\frac{a}{b}\n$$\n");
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11.0);
    const QList<double> ratios = {1.0, 1.25, 1.5, 2.0};
    QList<int> inlineWidths;
    QList<int> displayWidths;
    for (double ratio : ratios) {
      QTextDocument doc;
      ExternalPreviewStats stats;
      buildExternalMarkdownPreview(&doc, markdown, QString(), font,
                                   QColor(Qt::black), QBrush(Qt::gray), &stats,
                                   ratio);
      QCOMPARE(stats.formulaCount, 2);
      QCOMPARE(stats.renderedFormulaCount, 2);
      const QList<FormulaImageSnapshot> images = formulaImageSnapshots(&doc);
      QCOMPARE(images.size(), 2);
      const FormulaImageSnapshot *inlineImage = nullptr;
      const FormulaImageSnapshot *displayImage = nullptr;
      for (const FormulaImageSnapshot &image : images) {
        QVERIFY(!image.image.isNull());
        QVERIFY(!image.source.isEmpty());
        const int logicalWidth = qMax(1, qRound(image.baseWidth));
        const int logicalHeight = qMax(1, qRound(image.baseHeight));
        QCOMPARE(image.image.width(),
                 int(std::lround(logicalWidth * ratio)));
        QCOMPARE(image.image.height(),
                 int(std::lround(logicalHeight * ratio)));
        if (image.display)
          displayImage = &image;
        else
          inlineImage = &image;
      }
      QVERIFY(inlineImage && displayImage);
      QCOMPARE(inlineImage->source, QStringLiteral("x^2 + y^2"));
      QCOMPARE(displayImage->source, QStringLiteral("\\frac{a}{b}"));
      inlineWidths << inlineImage->image.width();
      displayWidths << displayImage->image.width();
    }
    for (int i = 1; i < ratios.size(); ++i) {
      QVERIFY(inlineWidths.at(i) > inlineWidths.at(i - 1));
      QVERIFY(displayWidths.at(i) > displayWidths.at(i - 1));
    }

    // The refresh path re-rasterizes existing images from the cached SVG at
    // the new pixel ratio without rebuilding the document.
    QTextDocument refreshedDoc;
    ExternalPreviewStats refreshedStats;
    buildExternalMarkdownPreview(&refreshedDoc, markdown, QString(), font,
                                 QColor(Qt::black), QBrush(Qt::gray),
                                 &refreshedStats, 1.0);
    const QList<FormulaImageSnapshot> beforeRefresh =
        formulaImageSnapshots(&refreshedDoc);
    QCOMPARE(beforeRefresh.size(), 2);
    const FormulaImageSnapshot beforeInline =
        beforeRefresh.first().display ? beforeRefresh.at(1)
                                      : beforeRefresh.first();
    QVERIFY(refreshExternalPreviewFormulaImages(
        &refreshedDoc, QColor(Qt::black), 2.0));
    const QList<FormulaImageSnapshot> afterRefresh =
        formulaImageSnapshots(&refreshedDoc);
    QCOMPARE(afterRefresh.size(), 2);
    const FormulaImageSnapshot afterInline =
        afterRefresh.first().display ? afterRefresh.at(1)
                                     : afterRefresh.first();
    QCOMPARE(afterInline.image.width(),
             int(std::lround(qRound(beforeInline.baseWidth) * 2.0)));
    QCOMPARE(afterInline.image.height(),
             int(std::lround(qRound(beforeInline.baseHeight) * 2.0)));
    QVERIFY(afterInline.image.width() > beforeInline.image.width());
  }

  void formulaRendererSubstitutesUnknownTextFont() {
    const QStringList fonts = availableCjkFontFamilies(1);
    if (fonts.isEmpty())
      QSKIP("No CJK-capable system font available");
    const QString family = fonts.first();
    const QString svg = QStringLiteral(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 100\">"
        "<text transform=\"scale(1,-1)\" font-size=\"100px\" "
        "font-family=\"serif\" font-style=\"italic\">A&amp;B\u7387</text>"
        "</svg>");
    const QString adapted = FormulaRenderer::textFontSubstitutedSvg(
        svg, {QStringLiteral("NoSuchFontXYZ"), family});
    QVERIFY(adapted.contains(
        QStringLiteral("font-family=\"%1\"").arg(family)));
    QVERIFY(!adapted.contains(QLatin1String("font-family=\"serif\"")));
    QVERIFY(adapted.contains(QLatin1String("transform=\"scale(1,-1)\"")));
    QVERIFY(adapted.contains(QLatin1String("font-style=\"italic\"")));
    QVERIFY(adapted.contains(QLatin1String("font-size=\"100px\"")));
    QVERIFY(adapted.contains(QStringLiteral("A&amp;B\u7387")));

    const QString pathOnly = QStringLiteral(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 10 10\">"
        "<path d=\"M0 0L10 10\"/></svg>");
    QCOMPARE(FormulaRenderer::textFontSubstitutedSvg(pathOnly, {family}),
             pathOnly);

    const QString math = FormulaRenderer::renderSvg(
        QStringLiteral("\\underset{\\cdot}{\\text{\u7387}}"), false);
    QVERIFY(!math.isEmpty());
    QVERIFY(math.contains(QLatin1String("font-family=\"serif\"")));
    const QString adaptedMath =
        FormulaRenderer::textFontSubstitutedSvg(math, {family});
    QVERIFY(adaptedMath.contains(
        QStringLiteral("font-family=\"%1\"").arg(family)));
    QVERIFY(!adaptedMath.contains(QLatin1String("font-family=\"serif\"")));
  }

  void undersetFormulaKeepsDotAndCjkText() {
    const QString svg = FormulaRenderer::renderSvg(
        QStringLiteral("\\underset{\\cdot}{\\text{\u7387}}"), false);
    QVERIFY(!svg.isEmpty());
    QVERIFY(svg.contains(QLatin1String("data-mml-node=\"munder\"")));
    QVERIFY(svg.contains(QLatin1String("data-c=\"22C5\"")));
    QVERIFY(svg.contains(QLatin1String("font-family=\"serif\"")));
  }

  void externalPreviewFormulaTextUsesConfiguredFont() {
    const QStringList fonts = availableCjkFontFamilies(2);
    if (fonts.size() < 2)
      QSKIP("Need two CJK-capable system fonts");
    const QString markdown = QStringLiteral("$ \\text{\u7387} $");
    auto renderWith = [&](const QString &family, QImage *out) {
      QTextDocument doc;
      QFont font(family);
      font.setPointSizeF(12.0);
      ExternalPreviewStats stats;
      buildExternalMarkdownPreview(&doc, markdown, QString(), font,
                                   QColor(Qt::black), QBrush(Qt::gray), &stats);
      QCOMPARE(stats.formulaCount, 1);
      QCOMPARE(stats.renderedFormulaCount, 1);
      const QList<FormulaImageSnapshot> images =
          formulaImageSnapshots(&doc);
      if (images.size() != 1)
        return;
      *out = images.first().image;
    };
    QImage first, second, repeated;
    renderWith(fonts.at(0), &first);
    renderWith(fonts.at(1), &second);
    renderWith(fonts.at(0), &repeated);
    QVERIFY(!first.isNull());
    QVERIFY(!second.isNull());
    QVERIFY(first != second);
    QCOMPARE(repeated, first);
  }

  void externalPreviewFormulaRasterRefreshUsesFont() {
    const QStringList fonts = availableCjkFontFamilies(2);
    if (fonts.size() < 2)
      QSKIP("Need two CJK-capable system fonts");
    const QString markdown = QStringLiteral("$ \\text{\u7387} $");
    QTextDocument doc;
    QFont font(fonts.at(0));
    font.setPointSizeF(12.0);
    ExternalPreviewStats stats;
    buildExternalMarkdownPreview(&doc, markdown, QString(), font,
                                 QColor(Qt::black), QBrush(Qt::gray), &stats);
    const QList<FormulaImageSnapshot> initial = formulaImageSnapshots(&doc);
    QCOMPARE(initial.size(), 1);
    QVERIFY(!initial.first().image.isNull());
    QVERIFY(refreshExternalPreviewFormulaImages(
        &doc, QColor(Qt::black), 1.0, nullptr, nullptr, nullptr,
        {fonts.at(1)}));
    const QList<FormulaImageSnapshot> refreshed =
        formulaImageSnapshots(&doc);
    QCOMPARE(refreshed.size(), 1);
    QCOMPARE(refreshed.first().image.size(), initial.first().image.size());
    QVERIFY(refreshed.first().image != initial.first().image);
    QCOMPARE(refreshed.first().width, initial.first().width);
    QCOMPARE(refreshed.first().height, initial.first().height);
  }

  void externalPreviewRendersUnderdotCjkFormulas() {
    const QString markdown = QStringLiteral(
        "称 $ \\rho(\\bar{r},t) $ 为概率密度分布函数，简称 "
        "$ \\underset{\\cdot}{\\text{\u7387}}\\underset{\\cdot}{\\text{\u5bc6}} $。\n\n"
        "所以 A 又称为 "
        "$ \\underset{\\cdot}{\\text{\u5f52}}\\underset{\\cdot}{\\text{\u4e00}} $。\n");
    QTextDocument doc;
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11.0);
    ExternalPreviewStats stats;
    buildExternalMarkdownPreview(&doc, markdown, QString(), font,
                                 QColor(Qt::black), QBrush(Qt::gray), &stats);
    QVERIFY(!stats.formulaLimitReached);
    QCOMPARE(stats.formulaCount, 3);
    QCOMPARE(stats.renderedFormulaCount, 3);
    QCOMPARE(countFormulaImages(&doc), 3);
    const QString plain = doc.toPlainText();
    QVERIFY(!plain.contains(QStringLiteral("\\rho")));
    QVERIFY(!plain.contains(QStringLiteral("\\underset")));
    QVERIFY(!plain.contains(QLatin1Char('$')));
  }

  void externalPreviewFormulaRasterRefreshesOnZoom() {
    const QVariant oldZoom = preferences().value(PreferenceKey::kZoom);
    QScopeGuard restoreZoom([&] {
      if (oldZoom.isValid())
        preferences().setValue(PreferenceKey::kZoom, oldZoom);
      else
        preferences().remove(PreferenceKey::kZoom);
    });
    preferences().setValue(PreferenceKey::kZoom, 0);
    Editor editor;
    editor.resize(900, 600);
    editor.show();
    QApplication::processEvents();
    editor.setSourceMode(true);
    const QString markdown = QStringLiteral("正文 $\\frac{a+b}{c}$\n");
    editor.loadExternal(markdown, QString());
    editor.setSourceMode(false);
    QTextDocument *doc = richDocumentOf(editor);
    QVERIFY(doc);
    QTRY_VERIFY_WITH_TIMEOUT(countFormulaImages(doc) == 1, 5000);

    auto dpr = [&editor] {
      const double value = writingPageOf(editor)->devicePixelRatioF();
      return value > 0.0 ? value : 1.0;
    };
    auto expectedWidth = [&](const FormulaImageSnapshot &snap) {
      return int(std::lround(qRound(snap.width) * dpr()));
    };
    auto expectedHeight = [&](const FormulaImageSnapshot &snap) {
      return int(std::lround(qRound(snap.height) * dpr()));
    };
    const QList<FormulaImageSnapshot> initialImages =
        formulaImageSnapshots(doc);
    QCOMPARE(initialImages.size(), 1);
    const FormulaImageSnapshot initial = initialImages.first();
    QVERIFY(!initial.image.isNull());
    QCOMPARE(initial.image.width(), expectedWidth(initial));
    QCOMPARE(initial.image.height(), expectedHeight(initial));

    QAction *grow = nullptr;
    QAction *resetZoom = nullptr;
    for (QAction *action : editor.findChildren<QAction *>()) {
      if (action->text() == QStringLiteral("放大"))
        grow = action;
      else if (action->text() == QStringLiteral("恢复默认大小"))
        resetZoom = action;
    }
    QVERIFY(grow && resetZoom);

    grow->trigger();
    QApplication::processEvents();
    const FormulaImageSnapshot zoomed =
        formulaImageSnapshots(doc).first();
    QVERIFY(zoomed.width > initial.width);
    QVERIFY(zoomed.image.width() > initial.image.width());
    QCOMPARE(zoomed.image.width(), expectedWidth(zoomed));
    QCOMPARE(zoomed.image.height(), expectedHeight(zoomed));
    QCOMPARE(zoomed.baseWidth, initial.baseWidth);
    QCOMPARE(zoomed.baseHeight, initial.baseHeight);

    // Zooming while the source editor is visible must refresh the hidden
    // preview document too, so returning to preview stays sharp.
    resetZoom->trigger();
    QApplication::processEvents();
    const FormulaImageSnapshot restored =
        formulaImageSnapshots(doc).first();
    QCOMPARE(restored.image.width(), initial.image.width());
    QCOMPARE(restored.image.height(), initial.image.height());
    editor.setSourceMode(true);
    grow->trigger();
    QApplication::processEvents();
    editor.setSourceMode(false);
    QApplication::processEvents();
    const FormulaImageSnapshot sourceZoomed =
        formulaImageSnapshots(doc).first();
    QVERIFY(sourceZoomed.width > initial.width);
    QCOMPARE(sourceZoomed.image.width(), expectedWidth(sourceZoomed));
    QCOMPARE(sourceZoomed.image.height(), expectedHeight(sourceZoomed));
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);
  }

  void formulaEditorPreviewUsesWidgetPixelRatio() {
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11.0);
    FormulaEditorDialog dialog(nullptr, QStringLiteral("x^2 + 1"), false,
                               font);
    dialog.show();
    QApplication::processEvents();
    auto *preview =
        dialog.findChild<QLabel *>(QStringLiteral("formulaPreview"));
    QVERIFY(preview);
    QTRY_VERIFY_WITH_TIMEOUT(!preview->pixmap().isNull(), 5000);
    const double expectedRatio = preview->devicePixelRatioF() > 0.0
                                     ? preview->devicePixelRatioF()
                                     : 1.0;
    QVERIFY(qAbs(preview->pixmap().devicePixelRatio() - expectedRatio) <
            0.01);
    QVERIFY(preview->pixmap().width() > 0);
    QVERIFY(preview->pixmap().height() > 0);
  }

  void sourceTableEditorEditsCellsColumnsAndMetadata() {
    Editor editor;
    const QString markdown = QStringLiteral(
        "| A | B |\n"
        "|:---|---:|\n"
        "| one | two |\n"
        "| three | four |\n\n"
        "<!--guidance-tables:[[5,120,180]]-->\n");
    editor.loadExternal(markdown, QString());
    QAction *editTable =
        findEditorAction(editor, QStringLiteral("编辑表格…"));
    QVERIFY(editTable);
    QVERIFY(editTable->isEnabled());
    auto *sourceEdit = editor.findChild<QPlainTextEdit *>();
    QVERIFY(sourceEdit);
    const int inside = int(sourceDocumentOf(editor)->toPlainText().indexOf(
        QStringLiteral("two")));
    QTextCursor cursor(sourceDocumentOf(editor));
    cursor.setPosition(inside);
    sourceEdit->setTextCursor(cursor);

    QTimer::singleShot(0, this, [] {
      for (QWidget *widget : QApplication::topLevelWidgets()) {
        auto *dialog = qobject_cast<QDialog *>(widget);
        if (!dialog || !dialog->isVisible() ||
            dialog->windowTitle() != QStringLiteral("编辑表格"))
          continue;
        auto *grid = dialog->findChild<QTableWidget *>(
            QStringLiteral("tableEditorGrid"));
        auto *buttons = dialog->findChild<QDialogButtonBox *>();
        if (!grid || !buttons)
          continue;
        grid->item(1, 1)->setText(QStringLiteral("changed"));
        for (QPushButton *button : dialog->findChildren<QPushButton *>())
          if (button->text() == QStringLiteral("添加列"))
            button->click();
        buttons->button(QDialogButtonBox::Ok)->click();
        return;
      }
      QTimer::singleShot(20, qApp, [] {
        for (QWidget *widget : QApplication::topLevelWidgets()) {
          auto *dialog = qobject_cast<QDialog *>(widget);
          if (!dialog || !dialog->isVisible() ||
              dialog->windowTitle() != QStringLiteral("编辑表格"))
            continue;
          auto *grid = dialog->findChild<QTableWidget *>(
              QStringLiteral("tableEditorGrid"));
          auto *buttons = dialog->findChild<QDialogButtonBox *>();
          if (!grid || !buttons)
            continue;
          grid->item(1, 1)->setText(QStringLiteral("changed"));
          for (QPushButton *button : dialog->findChildren<QPushButton *>())
            if (button->text() == QStringLiteral("添加列"))
              button->click();
          buttons->button(QDialogButtonBox::Ok)->click();
          return;
        }
      });
    });
    editTable->trigger();
    const QString edited = sourceDocumentOf(editor)->toPlainText();
    QVERIFY(edited.contains(QStringLiteral("| one | changed |  |")));
    QVERIFY(edited.contains(QStringLiteral("| :--- | ---: | --- |")));
    QVERIFY(edited.contains(
        QStringLiteral("<!--guidance-tables:[[5,120,180,180]]-->")));
    QVERIFY(edited.contains(QStringLiteral("| three | four |  |")));
    sourceEdit->undo();
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);
  }

  void sourcePreviewNavigationUsesDoubleClickForFormulaAndParagraph() {
    Editor editor;
    const QString markdown = QStringLiteral(
        "# Title\n\n"
        "Intro paragraph before the formula.\n\n"
        "$$x^2$$\n\n"
        "Paragraph B is a target after the formula with enough text.\n");
    editor.loadExternal(markdown, QString());
    auto *sourceEdit = editor.findChild<QPlainTextEdit *>();
    QVERIFY(sourceEdit);
    const int formulaStart = int(markdown.indexOf(QStringLiteral("$$x^2$$")));
    QTextCursor sourceCursor(sourceDocumentOf(editor));
    sourceCursor.setPosition(formulaStart + 3);
    sourceEdit->setTextCursor(sourceCursor);

    editor.setSourceMode(false);
    QApplication::processEvents();
    WritingPage *page = writingPageOf(editor);
    QVERIFY(page);
    QVERIFY(!editor.isSourceMode());
    // The preview cursor lands on the formula fragment that carries the
    // exact source range of the formula being edited in source mode.
    bool cursorOnFormula = false;
    const QTextCursor previewCursor = page->textCursor();
    for (QTextBlock block = previewCursor.block();
         block.isValid() && block.blockNumber() <= previewCursor.blockNumber() + 1;
         block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment fragment = it.fragment();
        const auto format = fragment.charFormat();
        if (format.hasProperty(PreviewMeta::SourceStart) &&
            format.property(PreviewMeta::SourceStart).toInt() == formulaStart) {
          cursorOnFormula = true;
          break;
        }
      }
      if (cursorOnFormula)
        break;
    }
    QVERIFY(cursorOnFormula);

    // A single click remains a normal preview click (selection/caret) and
    // double-clicking a plain paragraph returns to the corresponding source
    // line with a collapsed cursor.
    QTextBlock targetBlock;
    for (QTextBlock block = richDocumentOf(editor)->begin(); block.isValid();
         block = block.next()) {
      if (block.text().startsWith(QStringLiteral("Paragraph B"))) {
        targetBlock = block;
        break;
      }
    }
    QVERIFY(targetBlock.isValid());
    page->setTextCursor(QTextCursor(targetBlock));
    page->ensureCursorVisible();
    QApplication::processEvents();
    const QRect targetRect = page->cursorRect(QTextCursor(targetBlock));
    const QPoint targetPoint(targetRect.left() + 2, targetRect.center().y());
    QTest::mouseClick(page->viewport(), Qt::LeftButton, Qt::NoModifier,
                      targetPoint);
    QVERIFY(!editor.isSourceMode());
    QTest::mouseDClick(page->viewport(), Qt::LeftButton, Qt::NoModifier,
                       targetPoint);
    QVERIFY(editor.isSourceMode());
    const int paragraphCursor = editor.activeCursor().position();
    QVERIFY2(sourceDocumentOf(editor)->toPlainText().mid(paragraphCursor)
                 .startsWith(QStringLiteral("Paragraph B")),
             qPrintable(QString::number(paragraphCursor)));

    // Double-clicking the preview formula selects the whole source formula so
    // the formula editor shortcut can be used immediately.
    editor.setSourceMode(false);
    QApplication::processEvents();
    QTextBlock formulaBlock;
    for (QTextBlock block = richDocumentOf(editor)->begin(); block.isValid();
         block = block.next()) {
      bool hasFormula = false;
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const auto format = it.fragment().charFormat();
        if (format.hasProperty(PreviewMeta::SourceStart) &&
            format.property(PreviewMeta::SourceStart).toInt() == formulaStart)
          hasFormula = true;
      }
      if (hasFormula) {
        formulaBlock = block;
        break;
      }
    }
    QVERIFY(formulaBlock.isValid());
    page->setTextCursor(QTextCursor(formulaBlock));
    page->ensureCursorVisible();
    QApplication::processEvents();
    const QRect formulaRect = page->cursorRect(QTextCursor(formulaBlock));
    const QPoint formulaPoint(formulaRect.left() + 8,
                              formulaRect.center().y());
    QTest::mouseClick(page->viewport(), Qt::LeftButton, Qt::NoModifier,
                      formulaPoint);
    QVERIFY(!editor.isSourceMode());
    QTest::mouseDClick(page->viewport(), Qt::LeftButton, Qt::NoModifier,
                       formulaPoint);
    QVERIFY(editor.isSourceMode());
    QCOMPARE(editor.activeCursor().selectedText(), QStringLiteral("$$x^2$$"));
  }

  void sourceTableInsertUpdatesMetadataInOneUndo() {
    Editor editor;
    const QString markdown = QStringLiteral(
        "intro\n\n"
        "| A | B |\n"
        "|---|---|\n"
        "| 1 | 2 |\n\n"
        "<!--guidance-tables:[[4,50,60]]-->\n");
    editor.loadExternal(markdown, QString());
    QAction *insertTable = findEditorAction(editor, QStringLiteral("表格"));
    QVERIFY(insertTable);
    QVERIFY(insertTable->isEnabled());
    auto *sourceEdit = editor.findChild<QPlainTextEdit *>();
    QVERIFY(sourceEdit);
    QTextCursor cursor(sourceDocumentOf(editor));
    cursor.setPosition(0);
    sourceEdit->setTextCursor(cursor);

    QTimer::singleShot(0, this, [] {
      for (QWidget *widget : QApplication::topLevelWidgets()) {
        auto *dialog = qobject_cast<QDialog *>(widget);
        if (!dialog || !dialog->isVisible() ||
            dialog->windowTitle() != QStringLiteral("插入表格"))
          continue;
        auto *buttons = dialog->findChild<QDialogButtonBox *>();
        if (!buttons)
          continue;
        buttons->button(QDialogButtonBox::Ok)->click();
        return;
      }
      QTimer::singleShot(20, qApp, [] {
        for (QWidget *widget : QApplication::topLevelWidgets()) {
          auto *dialog = qobject_cast<QDialog *>(widget);
          if (!dialog || !dialog->isVisible() ||
              dialog->windowTitle() != QStringLiteral("插入表格"))
            continue;
          auto *buttons = dialog->findChild<QDialogButtonBox *>();
          if (!buttons)
            continue;
          buttons->button(QDialogButtonBox::Ok)->click();
          return;
        }
      });
    });
    insertTable->trigger();
    const QString edited = sourceDocumentOf(editor)->toPlainText();
    QVERIFY(edited.contains(
        QStringLiteral("<!--guidance-tables:[[5],[4,50,60]]-->")));
    sourceEdit->undo();
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);
  }

  void tableEditorProtectsHeaderAndTracksColumnOrigins() {
    MarkdownTable model;
    model.rows = {{QStringLiteral("H1"), QStringLiteral("H2"),
                   QStringLiteral("H3")},
                  {QStringLiteral("a"), QStringLiteral("b"),
                   QStringLiteral("c")},
                  {QStringLiteral("d"), QStringLiteral("e"),
                   QStringLiteral("f")}};
    model.alignments = {0, 0, 0};
    TableEditorDialog dialog(nullptr, model, QFont(), QString());
    auto *grid = dialog.findChild<QTableWidget *>(
        QStringLiteral("tableEditorGrid"));
    QVERIFY(grid);
    QCOMPARE(grid->rowCount(), 3);
    QCOMPARE(grid->currentRow(), 1);
    auto button = [&dialog](const QString &text) -> QPushButton * {
      for (QPushButton *candidate : dialog.findChildren<QPushButton *>())
        if (candidate->text() == text)
          return candidate;
      return nullptr;
    };
    QPushButton *deleteRow = button(QStringLiteral("删除行"));
    QPushButton *addColumn = button(QStringLiteral("添加列"));
    QPushButton *deleteColumn = button(QStringLiteral("删除列"));
    QVERIFY(deleteRow && addColumn && deleteColumn);

    grid->setCurrentCell(0, 0); // header selected
    deleteRow->click();
    QCOMPARE(grid->rowCount(), 3);
    grid->setCurrentCell(1, 0);
    deleteRow->click();
    QCOMPARE(grid->rowCount(), 2);
    QCOMPARE(grid->item(1, 0)->text(), QStringLiteral("d"));

    addColumn->click();
    QCOMPARE(dialog.columnOrigins(),
             QList<int>({0, 1, 2, -1}));
    grid->setCurrentCell(0, 1);
    deleteColumn->click();
    QCOMPARE(dialog.columnOrigins(),
             QList<int>({0, 2, -1}));
  }

  void tableEditorLivePreviewUpdatesWhileTyping() {
    MarkdownTable model;
    model.rows = {{QStringLiteral("H1"), QStringLiteral("H2")},
                  {QStringLiteral("alpha"), QStringLiteral("beta")}};
    model.alignments = {0, 0};
    TableEditorDialog dialog(nullptr, model, QFont(), QString());
    dialog.show();
    QApplication::processEvents();
    auto *grid = dialog.findChild<QTableWidget *>(
        QStringLiteral("tableEditorGrid"));
    auto *preview = dialog.findChild<QTextBrowser *>(
        QStringLiteral("tableEditorPreview"));
    QVERIFY(grid && preview);
    QTRY_VERIFY_WITH_TIMEOUT(
        preview->document()->toPlainText().contains(QStringLiteral("alpha")),
        3000);
    auto activeEditor = [&]() -> QLineEdit * {
      if (auto *line = qobject_cast<QLineEdit *>(QApplication::focusWidget()))
        return line;
      for (QLineEdit *line : grid->viewport()->findChildren<QLineEdit *>())
        if (line->isVisible())
          return line;
      return nullptr;
    };
    QTableWidgetItem *item = grid->item(1, 0);
    QVERIFY(item);
    grid->setCurrentCell(1, 0);
    grid->editItem(item);
    QApplication::processEvents();
    QLineEdit *line = activeEditor();
    QVERIFY(line);
    line->selectAll();
    QTest::keyClicks(line, QStringLiteral("gamma"));
    // No Enter/commit needed: the live delegate text reaches the preview.
    QTRY_VERIFY_WITH_TIMEOUT(
        preview->document()->toPlainText().contains(QStringLiteral("gamma")),
        3000);
    QVERIFY(!preview->document()->toPlainText().contains(
        QStringLiteral("alpha")));
    QTest::keyClicks(line, QStringLiteral("2"));
    QTRY_VERIFY_WITH_TIMEOUT(
        preview->document()->toPlainText().contains(QStringLiteral("gamma2")),
        3000);
    // Esc cancels the edit and reverts the live preview overlay.
    QTest::keyClick(line, Qt::Key_Escape);
    QTRY_VERIFY_WITH_TIMEOUT(
        preview->document()->toPlainText().contains(QStringLiteral("alpha")),
        3000);
    QCOMPARE(item->text(), QStringLiteral("alpha"));
    grid->editItem(item);
    QApplication::processEvents();
    line = activeEditor();
    QVERIFY(line);
    line->selectAll();
    QTest::keyClicks(line, QStringLiteral("delta"));
    QTest::keyClick(line, Qt::Key_Return);
    QApplication::processEvents();
    QCOMPARE(item->text(), QStringLiteral("delta"));
    QTRY_VERIFY_WITH_TIMEOUT(
        preview->document()->toPlainText().contains(QStringLiteral("delta")),
        3000);
  }

  void tableEditorDoubleClickFormulaEditsCellAndPreview() {
    MarkdownTable model;
    model.rows = {{QStringLiteral("H1"), QStringLiteral("H2")},
                  {QStringLiteral("a | b $x^2$ tail"),
                   QStringLiteral("other")},
                  {QStringLiteral("plain"), QStringLiteral("two")}};
    model.alignments = {0, 0};
    TableEditorDialog dialog(nullptr, model, QFont(), QString());
    dialog.show();
    QApplication::processEvents();
    auto *grid = dialog.findChild<QTableWidget *>(
        QStringLiteral("tableEditorGrid"));
    auto *preview = dialog.findChild<QTextBrowser *>(
        QStringLiteral("tableEditorPreview"));
    QVERIFY(grid && preview);
    QTRY_VERIFY_WITH_TIMEOUT(
        countFormulaImages(preview->document()) == 1, 5000);
    auto formulaName = [preview]() -> QString {
      for (QTextBlock block = preview->document()->begin();
           block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
          const QTextCharFormat format = it.fragment().charFormat();
          if (!format.isImageFormat())
            continue;
          const QString name = format.toImageFormat().name();
          if (name.startsWith(QLatin1String("guidance-formula-")))
            return name;
        }
      }
      return {};
    };
    const QString beforeName = formulaName();
    QVERIFY(!beforeName.isEmpty());
    int formulaPos = -1;
    for (QTextBlock block = preview->document()->begin();
         block.isValid() && formulaPos < 0; block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment fragment = it.fragment();
        const QTextCharFormat format = fragment.charFormat();
        if (format.isImageFormat() &&
            format.toImageFormat().name().startsWith(
                QLatin1String("guidance-formula-"))) {
          formulaPos = fragment.position();
          break;
        }
      }
    }
    QVERIFY(formulaPos >= 0);
    QTextCursor formulaCursor(preview->document());
    formulaCursor.setPosition(formulaPos);
    preview->setTextCursor(formulaCursor);
    preview->ensureCursorVisible();
    QApplication::processEvents();
    const QRect formulaRect = preview->cursorRect(formulaCursor);

    QTimer timer;
    timer.setInterval(10);
    QElapsedTimer elapsed;
    elapsed.start();
    bool edited = false;
    connect(&timer, &QTimer::timeout, &timer, [&] {
      if (elapsed.elapsed() > 5000) {
        timer.stop();
        return;
      }
      for (QWidget *widget : QApplication::topLevelWidgets()) {
        auto *editorDialog = qobject_cast<QDialog *>(widget);
        if (!editorDialog || !editorDialog->isVisible() ||
            editorDialog->windowTitle() != QStringLiteral("编辑公式"))
          continue;
        auto *code = editorDialog->findChild<QPlainTextEdit *>(
            QStringLiteral("formulaSourceEditor"));
        auto *buttons =
            editorDialog->findChild<QDialogButtonBox *>();
        if (!code || !buttons)
          continue;
        code->setPlainText(QStringLiteral("y^3"));
        buttons->button(QDialogButtonBox::Ok)->click();
        edited = true;
        timer.stop();
        return;
      }
    });
    timer.start();
    QTest::mouseDClick(preview->viewport(), Qt::LeftButton,
                       Qt::NoModifier,
                       QPoint(formulaRect.left() + 4,
                              formulaRect.center().y()));
    timer.stop();
    QVERIFY(edited);
    QCOMPARE(grid->item(1, 0)->text(),
             QStringLiteral("a | b $y^3$ tail"));
    QTRY_VERIFY_WITH_TIMEOUT(
        countFormulaImages(preview->document()) == 1 &&
            formulaName() != beforeName,
        5000);
  }

  void tableEditorFormulaEditPreservesNewerCellText() {
    MarkdownTable model;
    model.rows = {{QStringLiteral("H1"), QStringLiteral("H2")},
                  {QStringLiteral("$x^2$"), QStringLiteral("other")}};
    model.alignments = {0, 0};
    TableEditorDialog dialog(nullptr, model, QFont(), QString());
    dialog.show();
    QApplication::processEvents();
    auto *grid = dialog.findChild<QTableWidget *>(
        QStringLiteral("tableEditorGrid"));
    auto *preview = dialog.findChild<QTextBrowser *>(
        QStringLiteral("tableEditorPreview"));
    QVERIFY(grid && preview);
    QTRY_VERIFY_WITH_TIMEOUT(
        countFormulaImages(preview->document()) == 1, 5000);
    int formulaPos = -1;
    for (QTextBlock block = preview->document()->begin();
         block.isValid() && formulaPos < 0; block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment fragment = it.fragment();
        const QTextCharFormat format = fragment.charFormat();
        if (format.isImageFormat() &&
            format.toImageFormat().name().startsWith(
                QLatin1String("guidance-formula-"))) {
          formulaPos = fragment.position();
          break;
        }
      }
    }
    QVERIFY(formulaPos >= 0);
    QTextCursor formulaCursor(preview->document());
    formulaCursor.setPosition(formulaPos);
    preview->setTextCursor(formulaCursor);
    preview->ensureCursorVisible();
    QApplication::processEvents();
    const QRect formulaRect = preview->cursorRect(formulaCursor);

    // Simulate a committed cell edit whose preview refresh is still pending:
    // the grid contains extra text that the old preview does not show yet.
    {
      QSignalBlocker block(grid);
      grid->item(1, 0)->setText(QStringLiteral("$x^2$ tail"));
    }

    QTimer timer;
    timer.setInterval(10);
    QElapsedTimer elapsed;
    elapsed.start();
    bool edited = false;
    connect(&timer, &QTimer::timeout, &timer, [&] {
      if (elapsed.elapsed() > 5000) {
        timer.stop();
        return;
      }
      for (QWidget *widget : QApplication::topLevelWidgets()) {
        auto *editorDialog = qobject_cast<QDialog *>(widget);
        if (!editorDialog || !editorDialog->isVisible() ||
            editorDialog->windowTitle() != QStringLiteral("编辑公式"))
          continue;
        auto *code = editorDialog->findChild<QPlainTextEdit *>(
            QStringLiteral("formulaSourceEditor"));
        auto *buttons = editorDialog->findChild<QDialogButtonBox *>();
        if (!code || !buttons)
          continue;
        code->setPlainText(QStringLiteral("y^3"));
        buttons->button(QDialogButtonBox::Ok)->click();
        edited = true;
        timer.stop();
        return;
      }
    });
    timer.start();
    QTest::mouseDClick(preview->viewport(), Qt::LeftButton, Qt::NoModifier,
                       QPoint(formulaRect.left() + 4,
                              formulaRect.center().y()));
    timer.stop();
    QVERIFY(edited);
    QCOMPARE(grid->item(1, 0)->text(), QStringLiteral("$y^3$ tail"));
    QTRY_VERIFY_WITH_TIMEOUT(
        preview->document()->toPlainText().contains(QStringLiteral("tail")),
        3000);
  }

  void tableEditorRefusesOverWideRowsWithoutChangingSource() {
    Editor editor;
    const QString markdown = QStringLiteral(
        "| A | B |\n"
        "|---|---|\n"
        "| 1 | 2 | 3 |\n");
    editor.loadExternal(markdown, QString());
    QAction *editTable =
        findEditorAction(editor, QStringLiteral("编辑表格…"));
    QVERIFY(editTable);
    QVERIFY(editTable->isEnabled());
    auto *sourceEdit = editor.findChild<QPlainTextEdit *>();
    QVERIFY(sourceEdit);
    QTextCursor cursor(sourceDocumentOf(editor));
    cursor.setPosition(int(markdown.indexOf(QStringLiteral("1 | 2"))));
    sourceEdit->setTextCursor(cursor);

    bool sawMessage = false;
    bool sawTableDialog = false;
    QTimer timer;
    timer.setInterval(10);
    connect(&timer, &QTimer::timeout, &timer, [&] {
      for (QWidget *widget : QApplication::topLevelWidgets()) {
        if (auto *box = qobject_cast<QMessageBox *>(widget)) {
          if (!box->isVisible())
            continue;
          sawMessage = true;
          if (QAbstractButton *ok = box->button(QMessageBox::Ok))
            ok->click();
          return;
        }
        auto *dialog = qobject_cast<QDialog *>(widget);
        if (dialog && dialog->isVisible() &&
            dialog->windowTitle() == QStringLiteral("编辑表格")) {
          sawTableDialog = true;
          dialog->reject();
          return;
        }
      }
    });
    timer.start();
    editTable->trigger();
    timer.stop();
    QVERIFY(sawMessage);
    QVERIFY(!sawTableDialog);
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);
  }

  void sourceInsertAtEndKeepsTableMetadataLast() {
    Editor editor;
    const QString markdown = QStringLiteral(
        "| A | B |\n"
        "|---|---|\n"
        "| 1 | 2 |\n\n"
        "<!--guidance-tables:[[4,50,60]]-->\n");
    editor.loadExternal(markdown, QString());
    QAction *insertTable = findEditorAction(editor, QStringLiteral("表格"));
    QAction *horizontalRule = findEditorAction(editor, QStringLiteral("分隔线"));
    QVERIFY(insertTable);
    QVERIFY(horizontalRule);
    auto *sourceEdit = editor.findChild<QPlainTextEdit *>();
    QVERIFY(sourceEdit);

    auto moveToEnd = [&] {
      QTextCursor cursor(sourceDocumentOf(editor));
      cursor.movePosition(QTextCursor::End);
      sourceEdit->setTextCursor(cursor);
    };
    moveToEnd();
    QTimer::singleShot(0, this, [] {
      for (QWidget *widget : QApplication::topLevelWidgets()) {
        auto *dialog = qobject_cast<QDialog *>(widget);
        if (!dialog || !dialog->isVisible() ||
            dialog->windowTitle() != QStringLiteral("插入表格"))
          continue;
        if (auto *buttons = dialog->findChild<QDialogButtonBox *>())
          buttons->button(QDialogButtonBox::Ok)->click();
        return;
      }
      QTimer::singleShot(20, qApp, [] {
        for (QWidget *widget : QApplication::topLevelWidgets()) {
          auto *dialog = qobject_cast<QDialog *>(widget);
          if (!dialog || !dialog->isVisible() ||
              dialog->windowTitle() != QStringLiteral("插入表格"))
            continue;
          if (auto *buttons = dialog->findChild<QDialogButtonBox *>())
            buttons->button(QDialogButtonBox::Ok)->click();
          return;
        }
      });
    });
    insertTable->trigger();
    const QString withTable = sourceDocumentOf(editor)->toPlainText();
    QVERIFY2(withTable.trimmed().endsWith(QStringLiteral("-->")),
             qPrintable(withTable));
    QVERIFY(withTable.contains(
        QStringLiteral("<!--guidance-tables:[[4,50,60],[5]]-->")));
    QVERIFY(withTable.indexOf(QStringLiteral("<!--guidance-tables:")) >
            withTable.indexOf(QStringLiteral("|  |  |")));
    sourceEdit->undo();
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);

    moveToEnd();
    horizontalRule->trigger();
    const QString withRule = sourceDocumentOf(editor)->toPlainText();
    QVERIFY2(withRule.trimmed().endsWith(QStringLiteral("-->")),
             qPrintable(withRule));
    QVERIFY(withRule.contains(
        QStringLiteral("---\n\n<!--guidance-tables:[[4,50,60]]-->")));
    sourceEdit->undo();
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);
  }

  void externalMarkdownOutputAppliesExportStyleOverrides() {
    QStringList families = QFontDatabase::families();
    families.removeDuplicates();
    if (families.size() < 2)
      QSKIP("not enough installed fonts for export override test");
    const QString bodyFamily = families.at(0);
    const QString codeFamily = families.at(families.size() - 1);
    const QString englishFamily =
        families.size() > 2 ? families.at(families.size() / 2) : bodyFamily;

    Editor editor;
    const QString markdown = QStringLiteral(
        "# Heading\n\n"
        "正文 body English **粗体**\n\n"
        "`inline_code`\n\n"
        "```cpp\n"
        "int code_value = 1;\n"
        "```\n");
    editor.loadExternal(markdown, QString());
    ExternalMarkdownExportStyle style;
    style.overrideFonts = true;
    style.bodyFamilies = QStringList{bodyFamily};
    style.englishFamily = englishFamily;
    style.codeFamilies = QStringList{codeFamily};
    style.overrideBaseSize = true;
    style.baseSizePx = 14.0; // 14px at 96 dpi = 10.5pt
    style.overrideLineHeight = true;
    style.lineHeight = 1.5;

    GuidanceDocument output;
    QString notice;
    QVERIFY(editor.prepareExternalOutputDocument(&output, &notice, &style));
    QVERIFY2(notice.isEmpty(), qPrintable(notice));
    QCOMPARE(output.defaultFont().families(), QStringList{bodyFamily});
    QVERIFY(qAbs(output.defaultFont().pointSizeF() - 10.5) < 0.05);

    bool sawHeading = false, sawBody = false, sawEnglish = false;
    bool sawInlineCode = false, sawCodeBlock = false;
    for (QTextBlock block = output.begin(); block.isValid();
         block = block.next()) {
      if (block.blockFormat().headingLevel() > 0) {
        QVERIFY(qAbs(block.blockFormat().lineHeight() - 130.0) < 0.1);
        const auto it = block.begin();
        if (!it.atEnd()) {
          const auto format = it.fragment().charFormat();
          if (!format.isImageFormat() && !it.fragment().text().trimmed().isEmpty()) {
            QVERIFY(qAbs(format.fontPointSize() - 21.0) < 0.1);
            sawHeading = true;
          }
        }
        continue;
      }
      if (Markdown::code(block)) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
          const QTextFragment fragment = it.fragment();
          if (!fragment.text().contains(QStringLiteral("code_value")))
            continue;
          QCOMPARE(fragment.charFormat().fontFamilies().toStringList(),
                   QStringList{codeFamily});
          sawCodeBlock = true;
        }
        continue;
      }
      if (!block.text().trimmed().isEmpty())
        QCOMPARE(block.blockFormat().lineHeight(), 150.0);
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment fragment = it.fragment();
        const auto format = fragment.charFormat();
        if (format.isImageFormat())
          continue;
        if (fragment.text().contains(QStringLiteral("正文")) ||
            fragment.text().contains(QStringLiteral("粗体"))) {
          QCOMPARE(format.fontFamilies().toStringList(),
                   QStringList{bodyFamily});
          sawBody = true;
        }
        if (fragment.text().contains(QStringLiteral("English"))) {
          QCOMPARE(format.fontFamilies().toStringList(),
                   QStringList{englishFamily});
          sawEnglish = true;
        }
        if (fragment.text().contains(QStringLiteral("inline_code"))) {
          QCOMPARE(format.fontFamilies().toStringList(),
                   QStringList{codeFamily});
          sawInlineCode = true;
        }
      }
    }
    QVERIFY(sawHeading && sawBody && sawEnglish && sawInlineCode &&
            sawCodeBlock);
    // Building an export clone with overrides never edits the source text.
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);
  }

  void externalPreviewCodeBlocksUseConfiguredMonospaceFont() {
    Editor editor;
    const QString markdown = QStringLiteral(
        "# 标题\n\n"
        "正文 `inline_code` 与 `inline 中` 结束\n\n"
        "```cpp\n"
        "int value = 1;\n"
        "int 中 = 2;\n"
        "```\n\n"
        "| A | B |\n"
        "|---|---|\n"
        "| table | text |\n");
    auto fixedFamilies = [] {
      const QFont fixed =
          QFontDatabase::systemFont(QFontDatabase::FixedFont);
      QStringList families = fixed.families();
      if (families.isEmpty() && !fixed.family().isEmpty())
        families << fixed.family();
      return families;
    };
    auto checkPreview = [&](const QStringList &expectedCodeFamilies) {
      editor.setSourceMode(false);
      QApplication::processEvents();
      QTextDocument *doc = richDocumentOf(editor);
      QVERIFY(doc);
      int codeBlocks = 0, codeCjk = 0, inlineCode = 0, inlineCjk = 0;
      bool tableChecked = false, normalChecked = false;
      for (QTextBlock block = doc->begin(); block.isValid();
           block = block.next()) {
        if (Markdown::code(block)) {
          ++codeBlocks;
          for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (fragment.text().trimmed().isEmpty())
              continue;
            const QTextCharFormat cf = fragment.charFormat();
            QVERIFY(cf.fontFixedPitch());
            QCOMPARE(cf.fontFamilies().toStringList(), expectedCodeFamilies);
            if (fragment.text().contains(QStringLiteral("中"))) {
              ++codeCjk;
              QVERIFY(cf.hasProperty(MonoMeta::CjkSpacing));
            }
          }
          continue;
        }
        const QString text = block.text();
        for (auto it = block.begin(); !it.atEnd(); ++it) {
          const QTextFragment fragment = it.fragment();
          const QTextCharFormat cf = fragment.charFormat();
          if (fragment.text().contains(QStringLiteral("inline_code"))) {
            ++inlineCode;
            QVERIFY(cf.fontFixedPitch());
            QCOMPARE(cf.fontFamilies().toStringList(), expectedCodeFamilies);
          }
          if (text.contains(QStringLiteral("inline 中")) &&
              fragment.text().contains(QStringLiteral("中"))) {
            ++inlineCjk;
            QVERIFY(cf.fontFixedPitch());
            QCOMPARE(cf.fontFamilies().toStringList(), expectedCodeFamilies);
            QVERIFY(cf.hasProperty(MonoMeta::CjkSpacing));
          }
          if (text.contains(QStringLiteral("table")) &&
              fragment.text().contains(QStringLiteral("table"))) {
            tableChecked = true;
            QVERIFY(!cf.fontFixedPitch());
            QVERIFY(cf.fontFamilies().toStringList() != expectedCodeFamilies);
            QVERIFY(!cf.hasProperty(MonoMeta::CjkSpacing));
          }
          if (text.startsWith(QStringLiteral("正文")) &&
              fragment.text().contains(QStringLiteral("正文"))) {
            normalChecked = true;
            QVERIFY(!cf.fontFixedPitch());
            QVERIFY(cf.fontFamilies().toStringList() != expectedCodeFamilies);
          }
        }
      }
      QVERIFY(codeBlocks >= 1);
      QVERIFY(codeCjk >= 1);
      QCOMPARE(inlineCode, 1);
      QCOMPARE(inlineCjk, 1);
      QVERIFY(tableChecked);
      QVERIFY(normalChecked);
    };

    // Default: preview code is still monospace via the system fixed font.
    editor.loadExternal(markdown, QString());
    checkPreview(fixedFamilies());

    // A configured code queue is shared by source, preview and PDF export.
    const QStringList codeQueue{
        QStringLiteral("PreviewCodeTestFont"),
        QStringLiteral("PreviewCodeFallbackFont")};
    preferences().setValue(PreferenceKey::kSourceCodeFontOverride, true);
    preferences().setValue(PreferenceKey::kSourceCodeFontQueue, codeQueue);
    auto cleanup = qScopeGuard([] {
      preferences().remove(PreferenceKey::kSourceCodeFontOverride);
      preferences().remove(PreferenceKey::kSourceCodeFontQueue);
    });
    editor.loadExternal(markdown, QString());
    checkPreview(codeQueue);

    GuidanceDocument output;
    QString notice;
    QVERIFY(editor.prepareExternalOutputDocument(&output, &notice));
    QVERIFY2(notice.isEmpty(), qPrintable(notice));
    int outputCodeFragments = 0;
    for (QTextBlock block = output.begin(); block.isValid();
         block = block.next()) {
      if (!Markdown::code(block))
        continue;
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment fragment = it.fragment();
        if (fragment.text().trimmed().isEmpty())
          continue;
        ++outputCodeFragments;
        QCOMPARE(fragment.charFormat().fontFamilies().toStringList(),
                 codeQueue);
        QVERIFY(fragment.charFormat().fontFixedPitch());
      }
    }
    QVERIFY(outputCodeFragments >= 1);
  }

  void externalMarkdownOutputDocumentKeepsImagesFormulasAndPreviewFont() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).filePath("notes");
    QVERIFY(QDir().mkpath(root));
    QImage image(12, 12, QImage::Format_ARGB32);
    image.fill(Qt::blue);
    QVERIFY(image.save(QDir(root).filePath("pic.png"), "PNG"));

    const QString previewFont = QStringLiteral("PreviewOutputFont");
    preferences().setValue(PreferenceKey::kMarkdownPreviewFontOverride, true);
    preferences().setValue(PreferenceKey::kMarkdownPreviewFontQueue,
                           QStringList{previewFont});
    preferences().setValue(
        PreferenceKey::kMarkdownPreviewEnglishFontOverride,
        QStringLiteral("PreviewOutputEnglish"));
    auto cleanup = qScopeGuard([] {
      preferences().remove(PreferenceKey::kMarkdownPreviewFontOverride);
      preferences().remove(PreferenceKey::kMarkdownPreviewFontQueue);
      preferences().remove(
          PreferenceKey::kMarkdownPreviewEnglishFontOverride);
      preferences().remove(PreferenceKey::kMarkdownPreviewUseFontQueue);
    });

    Editor editor;
    editor.loadExternal(
        QStringLiteral("# 标题\n\n![图](pic.png) 公式 $x^2$\n"), root);
    // Export uses the current source text, including unsaved source edits.
    QTextCursor edit(sourceDocumentOf(editor));
    edit.movePosition(QTextCursor::End);
    edit.insertText(QStringLiteral("\n新增 alpha\n"));

    GuidanceDocument output;
    QString notice;
    QVERIFY(editor.prepareExternalOutputDocument(&output, &notice));
    QVERIFY2(notice.isEmpty(), qPrintable(notice));
    QCOMPARE(output.defaultFont().families(), QStringList{previewFont});
    QVERIFY(output.toPlainText().contains(QStringLiteral("alpha")));

    int relativeImages = 0, formulaImages = 0;
    bool sawEnglishFont = false;
    for (QTextBlock block = output.begin(); block.isValid();
         block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat cf = it.fragment().charFormat();
        if (!cf.isImageFormat()) {
          if (it.fragment().text().contains(QStringLiteral("alpha")) &&
              cf.fontFamilies().toStringList() ==
                  QStringList{QStringLiteral("PreviewOutputEnglish")})
            sawEnglishFont = true;
          continue;
        }
        const QTextImageFormat img = cf.toImageFormat();
        const QVariant resource =
            output.resource(QTextDocument::ImageResource, QUrl(img.name()));
        QVERIFY(resource.isValid());
        QVERIFY(!resource.value<QImage>().isNull());
        if (PreviewMeta::hasFormulaBase(img)) {
          ++formulaImages;
        } else if (img.name() == QLatin1String("pic.png")) {
          ++relativeImages;
        }
      }
    }
    QCOMPARE(relativeImages, 1);
    QCOMPARE(formulaImages, 1);
    QVERIFY(sawEnglishFont);

    QPrinter pdf(QPrinter::HighResolution);
    pdf.setOutputFormat(QPrinter::PdfFormat);
    const QString pdfPath = QDir(dir.path()).filePath("out.pdf");
    pdf.setOutputFileName(pdfPath);
    fitOutputDocumentToPage(&output, printableContentWidthDocUnits(pdf));
    output.print(&pdf);
    QVERIFY(pdf.printerState() != QPrinter::Error);
    QFile pdfFile(pdfPath);
    QVERIFY(pdfFile.open(QIODevice::ReadOnly));
    QVERIFY(pdfFile.read(5) == QByteArray("%PDF-"));
    QVERIFY(pdfFile.size() > 1000);
  }

  void externalMarkdownOutputMatchesPreviewLayout() {
    const QVariant oldZoom =
        preferences().value(PreferenceKey::kZoom);
    const QVariant oldFontSize =
        preferences().value(PreferenceKey::kFontSize);
    const QVariant oldQueue =
        preferences().value(PreferenceKey::kFontQueue);
    const QVariant oldEnglish =
        preferences().value(PreferenceKey::kEnglishFontOverride);
    QScopeGuard restore([&] {
      auto restoreValue = [](const char *key, const QVariant &value) {
        if (value.isValid())
          preferences().setValue(key, value);
        else
          preferences().remove(key);
      };
      restoreValue(PreferenceKey::kZoom, oldZoom);
      restoreValue(PreferenceKey::kFontSize, oldFontSize);
      restoreValue(PreferenceKey::kFontQueue, oldQueue);
      restoreValue(PreferenceKey::kEnglishFontOverride, oldEnglish);
    });
    const QStringList mainQueue{QStringLiteral("MainLayoutFont")};
    const QStringList englishQueue{QStringLiteral("EnglishLayoutFont")};
    preferences().setValue(PreferenceKey::kZoom, 0);
    preferences().setValue(PreferenceKey::kFontSize, 11.0);
    preferences().setValue(PreferenceKey::kFontQueue, mainQueue);
    preferences().setValue(PreferenceKey::kEnglishFontOverride,
                           englishQueue.value(0));

    Editor editor;
    WritingPage *page = writingPageOf(editor);
    QVERIFY(page);
    QPalette dark = QApplication::palette();
    dark.setColor(QPalette::Text, QColor(235, 235, 235));
    dark.setColor(QPalette::Base, QColor(25, 25, 25));
    dark.setColor(QPalette::Mid, QColor(150, 150, 150));
    editor.setPalette(dark);
    page->setPalette(dark);

    const QString markdown = QStringLiteral(
        "# 标题\n\n"
        "正文段落 $a+b$\n\n"
        "```cpp\n"
        "int value = 1;\n"
        "```\n\n"
        "1. 第一项\n"
        "2. 第二项\n\n"
        "| 公式 | 文本 |\n"
        "| --- | --- |\n"
        "| $R_1 = 10\\,\\mathrm{k}\\Omega$ | 说明 |\n");
    editor.loadExternal(markdown, QString());
    editor.setSourceMode(false);
    QApplication::processEvents();

    QColor previewCodeBackground;
    QTextDocument *preview = richDocumentOf(editor);
    for (QTextBlock block = preview->begin(); block.isValid();
         block = block.next()) {
      if (Markdown::code(block)) {
        previewCodeBackground = block.blockFormat().background().color();
        break;
      }
    }
    QCOMPARE(previewCodeBackground, QColor("#353943"));

    GuidanceDocument output;
    QString notice;
    QVERIFY(editor.prepareExternalOutputDocument(&output, &notice));
    QVERIFY2(notice.isEmpty(), qPrintable(notice));

    bool sawHeading = false, sawParagraph = false, sawCode = false;
    bool sawOrderedMarker = false;
    for (QTextBlock block = output.begin(); block.isValid();
         block = block.next()) {
      const QTextBlockFormat bf = block.blockFormat();
      if (bf.headingLevel() == 1) {
        sawHeading = true;
        const QTextCharFormat heading =
            charFormatAt(&output, block.position());
        QVERIFY(qAbs(heading.fontPointSize() - 22.0) < 0.1);
      }
      if (block.text().startsWith(QStringLiteral("正文段落"))) {
        sawParagraph = true;
        QCOMPARE(bf.lineHeight(), 155.0);
        QCOMPARE(bf.lineHeightType(),
                 QTextBlockFormat::ProportionalHeight);
        QCOMPARE(bf.bottomMargin(), 10.0);
      }
      if (Markdown::code(block)) {
        sawCode = true;
        QCOMPARE(bf.background().color(), QColor("#edf1f6"));
        QCOMPARE(bf.leftMargin(), 12.0);
        QCOMPARE(bf.lineHeight(), 100.0);
        QVERIFY(bf.nonBreakableLines());
      }
      if (block.textList() && !sawOrderedMarker &&
          !Markdown::code(block)) {
        sawOrderedMarker = true;
        QCOMPARE(QTextCursor(block).blockCharFormat().fontFamilies()
                     .toStringList(),
                 englishQueue);
      }
    }
    QVERIFY(sawHeading && sawParagraph && sawCode && sawOrderedMarker);

    const auto tables = Markdown::tables(&output);
    QCOMPARE(tables.size(), 1);
    QVERIFY(tables.first()
                ->format()
                .property(PreviewMeta::FormulaTable)
                .toBool());
    fitOutputDocumentToPage(&output, 180.0);
    int fittedWidth = 0;
    for (int width : Markdown::widths(tables.first()))
      fittedWidth += width;
    QVERIFY(fittedWidth <= 181);
  }

  void formulaTableExportFitsImagesInsideCells() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).filePath("notes");
    QVERIFY(QDir().mkpath(root));
    QImage image(900, 60, QImage::Format_ARGB32);
    image.fill(Qt::red);
    QVERIFY(image.save(QDir(root).filePath("wide.png"), "PNG"));

    Editor editor;
    editor.loadExternal(
        QStringLiteral("| Formula | Text | Image |\n"
                       "| --- | --- | --- |\n"
                       "| $x$ | hello world | ![wide](wide.png) |\n"),
        root);
    GuidanceDocument output;
    QString notice;
    QVERIFY(editor.prepareExternalOutputDocument(&output, &notice));
    QVERIFY2(notice.isEmpty(), qPrintable(notice));
    const auto tables = Markdown::tables(&output);
    QCOMPARE(tables.size(), 1);
    QTextTable *table = tables.first();
    QVERIFY(table->format().property(PreviewMeta::FormulaTable).toBool());
    fitOutputDocumentToPage(&output, 300.0);

    const QList<int> widths = Markdown::widths(table);
    QCOMPARE(widths.size(), 3);
    int imageColumn = -1;
    double imageWidth = 0.0;
    for (int row = 0; row < table->rows(); ++row) {
      for (int column = 0; column < table->columns(); ++column) {
        const QTextTableCell cell = table->cellAt(row, column);
        if (!cell.isValid())
          continue;
        const QTextCursor first = cell.firstCursorPosition();
        for (QTextBlock block = first.block();
             block.isValid() && block.position() < cell.lastCursorPosition().position();
             block = block.next()) {
          for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextCharFormat format = it.fragment().charFormat();
            if (!format.isImageFormat())
              continue;
            if (format.toImageFormat().name() != QStringLiteral("wide.png"))
              continue;
            imageColumn = column;
            imageWidth = format.toImageFormat().width();
          }
        }
      }
    }
    QVERIFY(imageColumn >= 0);
    QVERIFY(widths.at(imageColumn) > 0);
    QVERIFY2(imageWidth <= widths.at(imageColumn) + 0.01,
             qPrintable(QStringLiteral("image=%1 column=%2")
                            .arg(imageWidth)
                            .arg(widths.at(imageColumn))));
  }

  void externalMarkdownOutputWarnsAboutReadStageOmittedImages() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).filePath("notes");
    QVERIFY(QDir().mkpath(root));
    QImage image(10, 10, QImage::Format_ARGB32);
    image.fill(Qt::red);
    QVERIFY(image.save(QDir(root).filePath("ok.png"), "PNG"));

    Editor editor;
    editor.loadExternal(
        QStringLiteral("![好的](ok.png)\n\n![越界](../outside.png)\n"), root);
    GuidanceDocument output;
    QString notice;
    QVERIFY(editor.prepareExternalOutputDocument(&output, &notice));
    QVERIFY2(notice.contains(QStringLiteral("1 张图片无法导出")),
             qPrintable(notice));

    int keptImages = 0;
    for (QTextBlock block = output.begin(); block.isValid();
         block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat cf = it.fragment().charFormat();
        if (!cf.isImageFormat())
          continue;
        ++keptImages;
        QCOMPARE(cf.toImageFormat().name(), QStringLiteral("ok.png"));
      }
    }
    QCOMPARE(keptImages, 1);
  }

  void externalPreviewKeepsUserImageNamedLikeFormula() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).filePath("notes");
    QVERIFY(QDir().mkpath(root));
    QImage image(8, 8, QImage::Format_ARGB32);
    image.fill(Qt::green);
    QVERIFY(image.save(QDir(root).filePath("guidance-formula-0.png"), "PNG"));

    const QString markdown = QStringLiteral(
        "用户图片 ![用户图片](guidance-formula-0.png) 与公式 $x^2$\n");
    QTextDocument doc;
    doc.setBaseUrl(QUrl::fromLocalFile(root + "/"));
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11);
    buildExternalMarkdownPreview(&doc, markdown, root, font, QColor(Qt::black));

    int userImages = 0, formulaImages = 0;
    for (QTextBlock b = doc.begin(); b.isValid(); b = b.next()) {
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat cf = it.fragment().charFormat();
        if (!cf.isImageFormat())
          continue;
        const QTextImageFormat img = cf.toImageFormat();
        if (PreviewMeta::hasFormulaBase(img)) {
          ++formulaImages;
          QVERIFY(img.name() != QLatin1String("guidance-formula-0.png"));
        } else if (img.name() == QLatin1String("guidance-formula-0.png")) {
          ++userImages;
          const QVariant res =
              doc.resource(QTextDocument::ImageResource, QUrl(img.name()));
          QVERIFY(res.isValid());
          QCOMPARE(res.value<QImage>().pixelColor(0, 0), QColor(Qt::green));
        }
      }
    }
    QCOMPARE(userImages, 1);
    QCOMPARE(formulaImages, 1);
  }

  void externalPreviewMathScanSkipsCodeRegions() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).filePath("notes");
    QVERIFY(QDir().mkpath(root));
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11);

    // An unmatched $$ before a fenced code block must not swallow the fence.
    const QString fenceCase = QStringLiteral(
        "孤立 $$ 前文\n\n"
        "```\n"
        "$x$\n"
        "$$\n"
        "```\n\n"
        "正常 $y$ 结束\n");
    QTextDocument fenceDoc;
    ExternalPreviewStats fenceStats;
    buildExternalMarkdownPreview(&fenceDoc, fenceCase, root, font,
                                 QColor(Qt::black), QBrush(Qt::gray),
                                 &fenceStats);
    QCOMPARE(fenceStats.formulaCount, 1);
    QCOMPARE(fenceStats.renderedFormulaCount, 1);
    QCOMPARE(countFormulaImages(&fenceDoc), 1);
    QVERIFY(fenceDoc.toPlainText().contains(QStringLiteral("$x$")));
    QVERIFY(fenceDoc.toPlainText().contains(QStringLiteral("$$")));

    // An inline code span containing $$ must not close display math either.
    const QString inlineCase = QStringLiteral("$$ 前 `$$` 后\n\n正常 $y$\n");
    QTextDocument inlineDoc;
    ExternalPreviewStats inlineStats;
    buildExternalMarkdownPreview(&inlineDoc, inlineCase, root, font,
                                 QColor(Qt::black), QBrush(Qt::gray),
                                 &inlineStats);
    QCOMPARE(inlineStats.formulaCount, 1);
    QCOMPARE(inlineStats.renderedFormulaCount, 1);
    QCOMPARE(countFormulaImages(&inlineDoc), 1);
    QVERIFY(inlineDoc.toPlainText().contains(QStringLiteral("$$")));
  }

  void externalPreviewMathScanSkipsHtmlAndLinkDestinations() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).filePath("notes");
    QVERIFY(QDir().mkpath(root));
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11);

    const QString markdown = QStringLiteral(
        "<span title=\"$attr$\">ok</span>\n\n"
        "[x](notes/$HOME$.md)\n\n"
        "[ref]: notes/$REF$.md\n\n"
        "可见 $x^2$、[链接 $y^2$](https://example.com/$Z$) 与 **$b^2$**\n");
    QTextDocument doc;
    ExternalPreviewStats stats;
    buildExternalMarkdownPreview(&doc, markdown, root, font, QColor(Qt::black),
                                 QBrush(Qt::gray), &stats);
    QCOMPARE(stats.formulaCount, 3);
    QCOMPARE(stats.renderedFormulaCount, 3);
    QCOMPARE(countFormulaImages(&doc), 3);
    QVERIFY(!doc.toPlainText().contains(QStringLiteral("$attr$")));

    bool sawLiteralDestination = false;
    bool sawLinkFormula = false;
    bool sawBoldFormula = false;
    for (QTextBlock block = doc.begin(); block.isValid(); block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat cf = it.fragment().charFormat();
        if (cf.isAnchor() && cf.anchorHref().contains(QStringLiteral("$HOME$")) &&
            !cf.anchorHref().contains(QChar(0xE100)))
          sawLiteralDestination = true;
        if (!cf.isImageFormat() ||
            !cf.toImageFormat().name().startsWith(
                QLatin1String("guidance-formula-")))
          continue;
        if (cf.isAnchor() &&
            cf.anchorHref() == QStringLiteral("https://example.com/$Z$"))
          sawLinkFormula = true;
        if (cf.fontWeight() >= QFont::Bold)
          sawBoldFormula = true;
      }
    }
    QVERIFY(sawLiteralDestination);
    QVERIFY(sawLinkFormula);
    QVERIFY(sawBoldFormula);
  }

  void externalPreviewDeduplicatesAndBoundsDecodedImages() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).filePath("notes");
    QVERIFY(QDir().mkpath(QDir(root).filePath("images")));
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11);

    // A 4096x4096 ARGB32 image decodes to exactly the 64 MiB per-preview
    // budget. Two spellings of the same relative file must share that one
    // decode (and both stay), while a second distinct image no longer fits.
    QImage big(4096, 4096, QImage::Format_ARGB32);
    big.fill(QColor(10, 20, 30, 128));
    const QString bigPath = QDir(root).filePath("images/big.png");
    QVERIFY(big.save(bigPath, "PNG"));
    QImage tiny(8, 8, QImage::Format_ARGB32);
    tiny.fill(Qt::green);
    QVERIFY(tiny.save(QDir(root).filePath("images/tiny.png"), "PNG"));
    big = QImage();

    const QString markdown = QStringLiteral(
        "![a](images/big.png) ![b](images/./big.png) ![c](images/tiny.png)\n");
    QTextDocument doc;
    ExternalPreviewStats stats;
    buildExternalMarkdownPreview(&doc, markdown, root, font, QColor(Qt::black),
                                 QBrush(Qt::gray), &stats);
    QList<QImage> keptImages;
    QStringList keptNames;
    for (QTextBlock b = doc.begin(); b.isValid(); b = b.next()) {
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat cf = it.fragment().charFormat();
        if (!cf.isImageFormat())
          continue;
        const QString name = cf.toImageFormat().name();
        keptNames << name;
        const QVariant res =
            doc.resource(QTextDocument::ImageResource, QUrl(name));
        QVERIFY(res.isValid());
        const QImage image = res.value<QImage>();
        QVERIFY(!image.isNull());
        keptImages << image;
      }
    }
    QCOMPARE(keptNames.size(), 2);
    for (const QString &name : keptNames)
      QVERIFY(name.contains(QLatin1String("big.png")));
    QVERIFY(!keptNames.join(QLatin1Char(' ')).contains(
        QLatin1String("tiny.png")));
    // Both references share the same decoded pixel storage.
    QCOMPARE(keptImages.at(0).constBits(), keptImages.at(1).constBits());
  }

  void editorExternalModeKeepsSourceAuthoritative() {
    Editor editor;
    QStringList externalEmits;
    int internalEmits = 0;
    editor.externalEdited = [&](const QString &text) {
      externalEmits << text;
    };
    editor.edited = [&](const QString &, const QString &) { ++internalEmits; };
    editor.setSourceMode(true);

    const QString original = QStringLiteral("# 标题\n\n正文 $x^2$ 结束");
    editor.loadExternal(original, QString());
    QVERIFY(editor.isExternalMode());
    QVERIFY(editor.isSourceMode());
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), original);
    QVERIFY(writingPageOf(editor)->isReadOnly());

    // Edit the source document, then switch to the read-only rich preview.
    QTextCursor cursor(sourceDocumentOf(editor));
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(QStringLiteral("\n\n新增 $y$"));
    const QString edited = original + QStringLiteral("\n\n新增 $y$");
    QVERIFY(editor.flushPendingEdits());
    QCOMPARE(externalEmits.last(), edited);
    QCOMPARE(internalEmits, 0);

    editor.setSourceMode(false);
    QVERIFY(!editor.isSourceMode());
    QVERIFY(editor.isExternalMode());
    QVERIFY(writingPageOf(editor)->isReadOnly());
    // Formula rendering is asynchronous: the text preview appears first and
    // the formula images replace the source placeholders when workers finish.
    QTRY_VERIFY_WITH_TIMEOUT(
        countFormulaImages(richDocumentOf(editor)) >= 2, 5000);
    // The rich preview resolves formula images against the real page baseUrl.
    int previewFormulas = 0;
    {
      QTextDocument *previewDoc = richDocumentOf(editor);
      for (QTextBlock block = previewDoc->begin(); block.isValid();
           block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
          const QTextCharFormat cf = it.fragment().charFormat();
          if (!cf.isImageFormat() ||
              !cf.toImageFormat().name().startsWith(
                  QLatin1String("guidance-formula-")))
            continue;
          ++previewFormulas;
          const QUrl url(cf.toImageFormat().name());
          const QVariant relative =
              previewDoc->resource(QTextDocument::ImageResource, url);
          const QVariant resolved = previewDoc->resource(
              QTextDocument::ImageResource, previewDoc->baseUrl().resolved(url));
          QVERIFY(relative.isValid());
          QVERIFY(resolved.isValid());
          QVERIFY(!relative.value<QImage>().isNull());
          QVERIFY(!resolved.value<QImage>().isNull());
        }
      }
    }
    QVERIFY(previewFormulas >= 2);
    // The rich preview renders content but is never serialized back, and
    // read-only editing paths (typing/paste/drag) must not mutate it.
    QVERIFY(!richDocumentOf(editor)->isEmpty());
    const QString previewText = richDocumentOf(editor)->toPlainText();
    QTest::keyClicks(writingPageOf(editor), QStringLiteral("NO_EDIT"));
    QApplication::clipboard()->setText(QStringLiteral("clipboard text"));
    QTest::keyClick(writingPageOf(editor), Qt::Key_V, Qt::ControlModifier);
    QCOMPARE(richDocumentOf(editor)->toPlainText(), previewText);
    QVERIFY(editor.flushPendingEdits() == false);
    QCOMPARE(internalEmits, 0);

    editor.setSourceMode(true);
    QVERIFY(editor.isSourceMode());
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), edited);

    // Loading an ordinary entry leaves external mode and makes the rich
    // page editable again.
    editor.load(QStringLiteral("internal"), QStringLiteral("<p>internal</p>"));
    QVERIFY(!editor.isExternalMode());
    editor.setSourceMode(false);
    QVERIFY(!writingPageOf(editor)->isReadOnly());
    QCOMPARE(richDocumentOf(editor)->toPlainText(), QStringLiteral("internal"));
  }

  void externalPreviewDisablesEditingActions() {
    Editor editor;
    editor.resize(900, 700);
    editor.show();
    QApplication::processEvents();
    editor.setSourceMode(true);
    const QString markdown = QStringLiteral("# 标题 $x$\n\n正文 alpha beta\n");
    editor.loadExternal(markdown, QString());
    Office *office = editor.officeWidget();
    QVERIFY(office);

    auto findAction = [&](const QString &text) -> QAction * {
      for (QToolBar *bar : editor.toolbars())
        for (QAction *action : bar->actions())
          if (action->text() == text)
            return action;
      for (QObject *root : {static_cast<QObject *>(&editor),
                            static_cast<QObject *>(office),
                            static_cast<QObject *>(office->menuWidget())}) {
        for (QAction *action : root->findChildren<QAction *>())
          if (action->text() == text)
            return action;
      }
      return nullptr;
    };
    auto menuByTitle = [office](const QString &title) -> QMenu * {
      for (QMenu *menu : office->menuWidget()->findChildren<QMenu *>())
        if (menu->title() == title)
          return menu;
      return nullptr;
    };
    QMenu *fileMenu = menuByTitle(QStringLiteral("文件(&F)"));
    QMenu *editMenu = menuByTitle(QStringLiteral("编辑(&E)"));
    QMenu *viewMenu = menuByTitle(QStringLiteral("视图(&V)"));
    QMenu *insertMenu = menuByTitle(QStringLiteral("插入(&I)"));
    QMenu *formatMenu = menuByTitle(QStringLiteral("格式(&O)"));
    QMenu *toolsMenu = menuByTitle(QStringLiteral("工具(&T)"));
    QMenu *tableMenu = menuByTitle(QStringLiteral("表格(&A)"));
    QMenu *helpMenu = menuByTitle(QStringLiteral("帮助(&H)"));
    QVERIFY(fileMenu && editMenu && viewMenu && insertMenu && formatMenu &&
            toolsMenu && tableMenu && helpMenu);
    auto verifyMarkdownMenuAvailability = [&] {
      QVERIFY(fileMenu->isEnabled());
      QVERIFY(editMenu->isEnabled());
      QVERIFY(viewMenu->isEnabled());
      QVERIFY(helpMenu->isEnabled());
      QVERIFY(!insertMenu->isEnabled());
      QVERIFY(!formatMenu->isEnabled());
      QVERIFY(!toolsMenu->isEnabled());
      QVERIFY(!tableMenu->isEnabled());
    };
    QAction *underline = findAction(QStringLiteral("下划线"));
    QAction *codeBlock = findAction(QStringLiteral("代码块"));
    QAction *font = findAction(QStringLiteral("字体和字号"));
    QAction *replace = findAction(QStringLiteral("替换"));
    QAction *find = findAction(QStringLiteral("查找"));
    QAction *save = findAction(QStringLiteral("保存"));
    QAction *copy = findAction(QStringLiteral("复制"));
    QAction *copyRich = findAction(QStringLiteral("复制（保留格式）"));
    QAction *copyPlain = findAction(QStringLiteral("复制为纯文本"));
    QAction *heading1 = findAction(QStringLiteral("标题 1"));
    QAction *doubleSpacing = findAction(QStringLiteral("两倍行距"));
    QAction *pasteFormat = findAction(QStringLiteral("粘贴格式"));
    QAction *exportPdf = findAction(QStringLiteral("PDF…"));
    QAction *exportHtml = findAction(QStringLiteral("HTML…"));
    QAction *print = findAction(QStringLiteral("打印…"));
    QVERIFY(underline && codeBlock && font && replace && find);
    QVERIFY(save && copy && copyRich && copyPlain && heading1 &&
            doubleSpacing && pasteFormat && exportPdf && exportHtml && print);
    QPushButton *replaceButton = nullptr;
    QPushButton *replaceAllButton = nullptr;
    for (QObject *root : {static_cast<QObject *>(&editor),
                          static_cast<QObject *>(office)}) {
      for (QPushButton *button : root->findChildren<QPushButton *>()) {
        if (button->text() == QStringLiteral("替换"))
          replaceButton = button;
        else if (button->text() == QStringLiteral("全部替换"))
          replaceAllButton = button;
      }
    }
    QVERIFY(replaceButton && replaceAllButton);
    auto toolbarContaining = [&](QAction *action) -> QToolBar * {
      for (QToolBar *bar : editor.toolbars())
        if (bar->actions().contains(action))
          return bar;
      return nullptr;
    };
    QToolBar *formatToolbar = toolbarContaining(underline);
    QToolBar *extraToolbar = toolbarContaining(codeBlock);
    QVERIFY(formatToolbar && extraToolbar);
    QVERIFY(toolbarContaining(font) == formatToolbar);
    QAction *editFormula =
        findAction(QStringLiteral("编辑公式…"));
    QAction *editTable = findAction(QStringLiteral("编辑表格…"));
    QVERIFY(editFormula && editTable);
    QComboBox *styles = nullptr;
    for (QToolBar *bar : editor.toolbars())
      for (QComboBox *combo : bar->findChildren<QComboBox *>())
        if (combo->count() == 7 &&
            combo->itemText(0) == QStringLiteral("正文") &&
            combo->itemText(1) == QStringLiteral("标题 1"))
          styles = combo;
    QVERIFY(styles);
    auto *sourceEdit = editor.findChild<QPlainTextEdit *>();
    QVERIFY(sourceEdit);

    // External source mode reuses the existing toolbars: source-capable
    // actions work on the source while rich-only controls stay disabled.
    QVERIFY(editor.isExternalMode());
    QVERIFY(editor.isSourceMode());
    QVERIFY(formatToolbar->isEnabled());
    QVERIFY(extraToolbar->isEnabled());
    QVERIFY(styles->isEnabled());
    QVERIFY(!underline->isEnabled());
    QVERIFY(!font->isEnabled());
    QVERIFY(codeBlock->isEnabled());
    QVERIFY(editFormula->isEnabled() && editFormula->isVisible());
    QVERIFY(editTable->isEnabled() && editTable->isVisible());
    QVERIFY(replace->isEnabled());
    QVERIFY(replaceButton->isEnabled());
    QVERIFY(replaceAllButton->isEnabled());
    QVERIFY(find->isEnabled());
    // The File menu exposes Save and the dedicated PDF/print output for
    // externally mounted source documents; other export formats stay disabled.
    verifyMarkdownMenuAvailability();
    QVERIFY(save->isEnabled());
    QVERIFY(exportPdf->isEnabled());
    QVERIFY(print->isEnabled());
    QVERIFY(!exportHtml->isEnabled());
    // Menu-only formatting shortcuts stay disabled with the format menu.
    QVERIFY(!heading1->isEnabled());
    QVERIFY(!doubleSpacing->isEnabled());
    // A source-capable toolbar action edits the source, not the hidden rich
    // preview, and undoes in one step.
    QTextCursor sourceCursor(sourceDocumentOf(editor)->find(QStringLiteral("alpha")));
    QVERIFY(!sourceCursor.isNull());
    sourceEdit->setTextCursor(sourceCursor);
    codeBlock->trigger();
    QVERIFY(sourceDocumentOf(editor)->toPlainText() != markdown);
    QVERIFY(richDocumentOf(editor)->toPlainText().isEmpty());
    sourceEdit->undo();
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);

    editor.setSourceMode(false);
    QApplication::processEvents();
    QVERIFY(editor.isExternalMode());
    QVERIFY(!editor.isSourceMode());
    QVERIFY(writingPageOf(editor)->isReadOnly());
    QTRY_VERIFY_WITH_TIMEOUT(
        countFormulaImages(richDocumentOf(editor)) == 1, 5000);
    QVERIFY(!formatToolbar->isEnabled());
    QVERIFY(!extraToolbar->isEnabled());
    QVERIFY(!styles->isEnabled());
    QVERIFY(!editFormula->isEnabled());
    QVERIFY(!editFormula->isVisible());
    QVERIFY(!editTable->isVisible());
    QVERIFY(!underline->isEnabled());
    QVERIFY(!font->isEnabled());
    QVERIFY(!codeBlock->isEnabled());
    QVERIFY(!replace->isEnabled());
    QVERIFY(!replaceButton->isEnabled());
    QVERIFY(!replaceAllButton->isEnabled());
    QVERIFY(find->isEnabled());
    // Preview keeps the File menu available only for PDF/print output;
    // Save and the other export formats remain disabled.
    verifyMarkdownMenuAvailability();
    QVERIFY(!save->isEnabled());
    QVERIFY(exportPdf->isEnabled());
    QVERIFY(print->isEnabled());
    QVERIFY(!exportHtml->isEnabled());
    // Copy stays available in the read-only preview.
    QVERIFY(copy->isEnabled());
    QVERIFY(copyRich->isEnabled());
    QVERIFY(copyPlain->isEnabled());
    QVERIFY(!heading1->isEnabled());
    QVERIFY(!doubleSpacing->isEnabled());
    QVERIFY(!pasteFormat->isEnabled());
    for (QToolButton *button : editor.findChildren<QToolButton *>())
      if (auto *painter = dynamic_cast<FormatPainterButton *>(button))
        QVERIFY(!painter->isEnabled());

    const QString previewText = richDocumentOf(editor)->toPlainText();
    underline->trigger();
    font->trigger();
    codeBlock->trigger();
    office->setSearchText(QStringLiteral("alpha"));
    office->setReplacementText(QStringLiteral("XXX"));
    office->showSearch();
    office->runFind();
    office->runReplace();
    office->runReplaceAll();
    QApplication::processEvents();
    QCOMPARE(richDocumentOf(editor)->toPlainText(), previewText);

    // Even if a read-only action is forced enabled, the mutating entry points
    // and the format painter remain no-ops on the preview page.
    {
      QTextCursor selection(richDocumentOf(editor));
      selection.setPosition(0);
      selection.setPosition(
          qMin(3, richDocumentOf(editor)->characterCount() - 1),
          QTextCursor::KeepAnchor);
      writingPageOf(editor)->setTextCursor(selection);
    }
    heading1->setEnabled(true);
    heading1->trigger();
    doubleSpacing->setEnabled(true);
    doubleSpacing->trigger();
    pasteFormat->setEnabled(true);
    pasteFormat->trigger();
    for (QToolButton *button : editor.findChildren<QToolButton *>())
      if (auto *painter = dynamic_cast<FormatPainterButton *>(button))
        painter->singleClick();
    QApplication::processEvents();
    QCOMPARE(richDocumentOf(editor)->toPlainText(), previewText);
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);

    // External source mode restores source-capable actions only; internal
    // rich mode restores formatting actions and replace.
    editor.setSourceMode(true);
    QApplication::processEvents();
    QVERIFY(replace->isEnabled());
    QVERIFY(formatToolbar->isEnabled());
    QVERIFY(extraToolbar->isEnabled());
    QVERIFY(styles->isEnabled());
    QVERIFY(!underline->isEnabled());
    QVERIFY(!font->isEnabled());
    QVERIFY(codeBlock->isEnabled());
    editor.load(QStringLiteral("internal"), QStringLiteral("<p>alpha beta</p>"));
    editor.setSourceMode(false);
    QApplication::processEvents();
    QVERIFY(!writingPageOf(editor)->isReadOnly());
    QVERIFY(formatToolbar->isEnabled());
    QVERIFY(extraToolbar->isEnabled());
    QVERIFY(styles->isEnabled());
    QVERIFY(underline->isEnabled());
    QVERIFY(font->isEnabled());
    QVERIFY(codeBlock->isEnabled());
    QVERIFY(replace->isEnabled());
    QVERIFY(replaceButton->isEnabled());
    QVERIFY(replaceAllButton->isEnabled());
  }

  void disabledMarkdownMenusRenderDistinctMutedColor() {
    Editor editor;
    editor.resize(900, 700);
    editor.show();
    QApplication::processEvents();
    editor.setSourceMode(true);
    editor.loadExternal(QStringLiteral("# 标题\n\n正文\n"), QString());
    Office *office = editor.officeWidget();
    QVERIFY(office);
    QMenuBar *bar = office->menuWidget();
    QVERIFY(bar);
    auto menuByTitle = [bar](const QString &title) -> QMenu * {
      for (QMenu *menu : bar->findChildren<QMenu *>())
        if (menu->title() == title)
          return menu;
      return nullptr;
    };
    QMenu *fileMenu = menuByTitle(QStringLiteral("文件(&F)"));
    QMenu *insertMenu = menuByTitle(QStringLiteral("插入(&I)"));
    QVERIFY(fileMenu && insertMenu);
    QVERIFY(fileMenu->isEnabled());
    QVERIFY(!insertMenu->isEnabled());

    QApplication::processEvents();
    const QImage shot =
        bar->grab().toImage().convertToFormat(QImage::Format_RGB32);
    QVERIFY(!shot.isNull());
    QHash<QRgb, int> counts;
    for (int y = 0; y < shot.height(); ++y)
      for (int x = 0; x < shot.width(); ++x)
        ++counts[shot.pixel(x, y)];
    QVERIFY(!counts.isEmpty());
    QRgb background = shot.pixel(0, 0);
    int bestCount = -1;
    for (auto it = counts.constBegin(); it != counts.constEnd(); ++it)
      if (it.value() > bestCount) {
        bestCount = it.value();
        background = it.key();
      }
    auto strongestTextColor = [&](QAction *action) -> QColor {
      const QRect rect = bar->actionGeometry(action);
      if (!rect.isValid() || !shot.rect().contains(rect))
        return {};
      int bestDistance = -1;
      QColor result;
      for (int y = rect.top(); y <= rect.bottom(); ++y)
        for (int x = rect.left(); x <= rect.right(); ++x) {
          const QRgb pixel = shot.pixel(x, y);
          const int distance = qAbs(qRed(pixel) - qRed(background)) +
                               qAbs(qGreen(pixel) - qGreen(background)) +
                               qAbs(qBlue(pixel) - qBlue(background));
          if (distance > bestDistance) {
            bestDistance = distance;
            result = QColor::fromRgb(pixel);
          }
        }
      return result;
    };
    const QColor enabledText = strongestTextColor(fileMenu->menuAction());
    const QColor disabledText = strongestTextColor(insertMenu->menuAction());
    QVERIFY(enabledText.isValid() && disabledText.isValid());
    const int difference =
        qAbs(enabledText.red() - disabledText.red()) +
        qAbs(enabledText.green() - disabledText.green()) +
        qAbs(enabledText.blue() - disabledText.blue());
    QVERIFY2(difference >= 60,
             qPrintable(QStringLiteral("enabled=%1 disabled=%2")
                            .arg(enabledText.name(), disabledText.name())));
    const QColor backgroundCol = QColor::fromRgb(background);
    const int disabledContrast =
        qAbs(disabledText.red() - backgroundCol.red()) +
        qAbs(disabledText.green() - backgroundCol.green()) +
        qAbs(disabledText.blue() - backgroundCol.blue());
    QVERIFY2(disabledContrast >= 20,
             qPrintable(QStringLiteral("background=%1 disabled=%2")
                            .arg(backgroundCol.name(), disabledText.name())));
  }

  void diaryLoadsAndSavesLinkedDocumentInPlace() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(QDir(dataDir).filePath("entries")));
    QVERIFY(QDir().mkpath(docsDir));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;
    const QString external = QDir(docsDir).filePath("report.md");
    {
      QFile file(external);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("# 原始\n\n正文\n");
    }
    QString error;
    const QString link = normalizedExternalMarkdownPath(external, &error);
    QVERIFY2(!link.isEmpty(), qPrintable(error));
    QVERIFY(writeJson(
        QDir(dataDir).filePath("entries/实验报告.json"),
        QJsonObject{{"title", QStringLiteral("实验报告")},
                    {"body", QStringLiteral("封面")},
                    {"rich", QString()}},
        &error));
    QVERIFY(writeJson(
        QDir(dataDir).filePath("entries/实验1-report.md.json"),
        QJsonObject{{"title", QStringLiteral("实验1-report.md")},
                    {"body", QString()},
                    {"rich", QString()},
                    {"link", link}},
        &error));
    QJsonArray children;
    children.append(QJsonObject{
        {"title", QStringLiteral("实验1-report.md")},
        {"file", QStringLiteral("entries/实验1-report.md.json")},
        {"children", QJsonArray()}});
    QJsonArray about;
    about.append(QJsonObject{
        {"title", QStringLiteral("实验报告")},
        {"file", QStringLiteral("entries/实验报告.json")},
        {"children", children}});
    DiaryStore store(dataDir);
    QVERIFY(writeJson(store.indexPath(), QJsonObject{{"format", 3},
                                                    {"about", about}},
                      &error));

    Diary diary(dataDir);
    QVERIFY(diary.start());
    diary.show();
    QApplication::processEvents();
    Tree *tree = nullptr;
    Branch *branch = nullptr;
    Editor *editor = nullptr;
    for (QTreeView *view : diary.findChildren<QTreeView *>()) {
      if (auto *asTree = dynamic_cast<Tree *>(view))
        tree = asTree;
      else if (auto *asBranch = dynamic_cast<Branch *>(view))
        branch = asBranch;
    }
    for (QWidget *widget : diary.findChildren<QWidget *>())
      if (auto *asEditor = dynamic_cast<Editor *>(widget))
        editor = asEditor;
    QVERIFY(tree && branch && editor);
    QCOMPARE(tree->topLevelItemCount(), 1);
    Item *notebook = tree->topLevelItem(0);
    QCOMPARE(notebook->text(0), QStringLiteral("实验报告"));
    QCOMPARE(notebook->childCount(), 1);
    QVERIFY(!tree->isExpanded(tree->indexFromItem(notebook)));
    Item *linked = notebook->child(0);
    QVERIFY(!linked->data(0, EntryLink).toString().isEmpty());
    branch->showBranch(notebook);
    branch->selectItem(linked);
    QApplication::processEvents();
    QVERIFY(editor->isExternalMode());
    QCOMPARE(sourceDocumentOf(*editor)->toPlainText(),
             QStringLiteral("# 原始\n\n正文\n"));
    QVERIFY(writingPageOf(*editor)->isReadOnly());

    QTextCursor cursor(sourceDocumentOf(*editor));
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(QStringLiteral("修改\n"));
    QVERIFY(editor->flushPendingEdits());
    QApplication::processEvents();
    QVERIFY(diary.windowTitle().contains(QLatin1Char('*')));
    // Renaming the notebook dirties the internal diary and schedules its
    // 350ms auto-save. That save must write the index without writing the
    // dirty mounted external file.
    notebook->setText(0, QStringLiteral("实验报告2"));
    QApplication::processEvents();
    QTest::qWait(500);
    QApplication::processEvents();
    // The 350ms auto-save must actually have written the renamed notebook.
    {
      QFile index(store.indexPath());
      QVERIFY(index.open(QIODevice::ReadOnly));
      const QJsonObject saved =
          QJsonDocument::fromJson(index.readAll()).object();
      QCOMPARE(saved["format"].toInt(), 3);
      const QJsonArray savedAbout = saved["about"].toArray();
      QVERIFY(!savedAbout.isEmpty());
      QCOMPARE(savedAbout.at(0).toObject()["title"].toString(),
               QStringLiteral("实验报告2"));
    }
    QVERIFY(diary.windowTitle().contains(QLatin1Char('*')));
    {
      QFile file(external);
      QVERIFY(file.open(QIODevice::ReadOnly));
      QCOMPARE(file.readAll(), QByteArray("# 原始\n\n正文\n"));
    }
    QAction *saveAction = nullptr;
    for (QAction *action : diary.actions())
      if (action->text() == QStringLiteral("保存"))
        saveAction = action;
    // QWidget::actions() may not include shortcut actions added only to the
    // window; fall back to the unique Save-shortcut action.
    if (!saveAction) {
      for (QAction *action : diary.findChildren<QAction *>())
        if (action->shortcut() == QKeySequence::Save)
          saveAction = action;
    }
    QVERIFY(saveAction);
    saveAction->trigger();
    QApplication::processEvents();
    {
      QFile file(external);
      QVERIFY(file.open(QIODevice::ReadOnly));
      QCOMPARE(file.readAll(), QByteArray("# 原始\n\n正文\n修改\n"));
    }
    diary.close();
    QApplication::processEvents();
    QVERIFY(QFile::exists(external));
  }

  void diaryExternalSaveHandlesConflictOverwriteReloadCancel() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(QDir(dataDir).filePath("entries")));
    QVERIFY(QDir().mkpath(docsDir));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;
    const QString external = QDir(docsDir).filePath("report.md");
    QVERIFY(writeFileBytes(external, "# v1\n"));
    QString error;
    const QString link = normalizedExternalMarkdownPath(external, &error);
    QVERIFY2(!link.isEmpty(), qPrintable(error));
    QVERIFY(writeDiaryDocument(dataDir, "entries/notebook.json",
                               QStringLiteral("实验报告"), QStringLiteral("封面")));
    QVERIFY(writeDiaryDocument(dataDir, "entries/l1.json", QStringLiteral("L1"),
                               QString(), link));
    QVERIFY(writeDiaryIndex(
        dataDir,
        QJsonArray{diaryDocumentRef(
            QStringLiteral("实验报告"), QStringLiteral("entries/notebook.json"),
            QJsonArray{diaryDocumentRef(QStringLiteral("L1"),
                                        QStringLiteral("entries/l1.json"))})}));

    Diary diary(dataDir);
    QVERIFY(diary.start());
    diary.show();
    QApplication::processEvents();
    const DiaryWidgets widgets = findDiaryWidgets(diary);
    QVERIFY(widgets.tree && widgets.branch && widgets.editor);
    Item *notebook = widgets.tree->topLevelItem(0);
    QVERIFY(notebook && notebook->childCount() == 1);
    widgets.branch->showBranch(notebook);
    widgets.branch->selectItem(notebook->child(0));
    QApplication::processEvents();
    QVERIFY(widgets.editor->isExternalMode());
    QCOMPARE(sourceDocumentOf(*widgets.editor)->toPlainText(),
             QStringLiteral("# v1\n"));
    QAction *save = diarySaveAction(diary);
    QVERIFY(save);
    auto editSource = [&](const QString &suffix) {
      QTextCursor cursor(sourceDocumentOf(*widgets.editor));
      cursor.movePosition(QTextCursor::End);
      cursor.insertText(suffix);
      QVERIFY(widgets.editor->flushPendingEdits());
      QApplication::processEvents();
    };

    // Overwrite resolves the conflict with the locally edited text.
    editSource(QStringLiteral("+local\n"));
    QVERIFY(writeFileBytes(external, "# remote\n"));
    answerMessageBoxTextLater(QStringLiteral("覆盖文件"));
    save->trigger();
    QApplication::processEvents();
    QCOMPARE(readFileBytes(external), QByteArray("# v1\n+local\n"));
    QVERIFY(!diary.windowTitle().contains(QLatin1Char('*')));

    // Reload discards the pending text and adopts the on-disk version.
    editSource(QStringLiteral("+second\n"));
    QVERIFY(writeFileBytes(external, "# remote 2\n"));
    answerMessageBoxTextLater(QStringLiteral("重新加载"));
    save->trigger();
    QApplication::processEvents();
    QCOMPARE(readFileBytes(external), QByteArray("# remote 2\n"));
    QCOMPARE(sourceDocumentOf(*widgets.editor)->toPlainText(),
             QStringLiteral("# remote 2\n"));
    QVERIFY(!diary.windowTitle().contains(QLatin1Char('*')));

    // Cancel keeps both the on-disk change and the pending edits untouched.
    editSource(QStringLiteral("+third\n"));
    QVERIFY(writeFileBytes(external, "# remote 3\n"));
    answerMessageBoxTextLater(QStringLiteral("取消"));
    save->trigger();
    QApplication::processEvents();
    QCOMPARE(readFileBytes(external), QByteArray("# remote 3\n"));
    QVERIFY(diary.windowTitle().contains(QLatin1Char('*')));

    // Resolve the remaining conflict with overwrite so closing saves cleanly.
    answerMessageBoxTextLater(QStringLiteral("覆盖文件"));
    save->trigger();
    QApplication::processEvents();
    QCOMPARE(readFileBytes(external), QByteArray("# remote 2\n+third\n"));
    diary.close();
    QApplication::processEvents();
    QCOMPARE(readFileBytes(external), QByteArray("# remote 2\n+third\n"));
  }

  void diarySaveAndCloseAllowDiscardingUnavailableExternalEdits() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(QDir(dataDir).filePath("entries")));
    QVERIFY(QDir().mkpath(docsDir));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;
    const QString external = QDir(docsDir).filePath("report.md");
    QVERIFY(writeFileBytes(external, "# v1\n"));
    QString error;
    const QString link = normalizedExternalMarkdownPath(external, &error);
    QVERIFY2(!link.isEmpty(), qPrintable(error));
    QVERIFY(writeDiaryDocument(dataDir, "entries/notebook.json",
                               QStringLiteral("实验报告"), QStringLiteral("封面")));
    QVERIFY(writeDiaryDocument(dataDir, "entries/l1.json", QStringLiteral("L1"),
                               QString(), link));
    QVERIFY(writeDiaryIndex(
        dataDir,
        QJsonArray{diaryDocumentRef(
            QStringLiteral("实验报告"), QStringLiteral("entries/notebook.json"),
            QJsonArray{diaryDocumentRef(QStringLiteral("L1"),
                                        QStringLiteral("entries/l1.json"))})}));

    Diary diary(dataDir);
    QVERIFY(diary.start());
    diary.show();
    QApplication::processEvents();
    const DiaryWidgets widgets = findDiaryWidgets(diary);
    QVERIFY(widgets.tree && widgets.branch && widgets.editor);
    Item *notebook = widgets.tree->topLevelItem(0);
    QVERIFY(notebook && notebook->childCount() == 1);
    widgets.branch->showBranch(notebook);
    widgets.branch->selectItem(notebook->child(0));
    QApplication::processEvents();
    QVERIFY(widgets.editor->isExternalMode());
    QAction *save = diarySaveAction(diary);
    QVERIFY(save);
    auto editSource = [&](const QString &suffix) {
      QTextCursor cursor(sourceDocumentOf(*widgets.editor));
      cursor.movePosition(QTextCursor::End);
      cursor.insertText(suffix);
      QVERIFY(widgets.editor->flushPendingEdits());
      QApplication::processEvents();
    };

    // A missing target can be discarded instead of blocking the save.
    editSource(QStringLiteral("missing edit\n"));
    QVERIFY(QFile::remove(external));
    answerMessageBoxTextLaterBounded(QStringLiteral("放弃修改"));
    save->trigger();
    QApplication::processEvents();
    QVERIFY(!diary.windowTitle().contains(QLatin1Char('*')));
    QVERIFY(!QFile::exists(external));
    QCOMPARE(sourceDocumentOf(*widgets.editor)->toPlainText(),
             QStringLiteral("# v1\n"));

    // A target replaced by a non-file (read error) is handled the same way.
    editSource(QStringLiteral("directory edit\n"));
    QVERIFY(QDir().mkpath(external));
    answerMessageBoxTextLaterBounded(QStringLiteral("放弃修改"));
    save->trigger();
    QApplication::processEvents();
    QVERIFY(!diary.windowTitle().contains(QLatin1Char('*')));
    QCOMPARE(sourceDocumentOf(*widgets.editor)->toPlainText(),
             QStringLiteral("# v1\n"));
    QVERIFY(QDir(external).removeRecursively());

    // Closing with unsaved edits to a missing target must not be a dead end.
    editSource(QStringLiteral("close edit\n"));
    QVERIFY(diary.windowTitle().contains(QLatin1Char('*')));
    answerMessageBoxTextLaterBounded(QStringLiteral("放弃修改"));
    QVERIFY(diary.close());
    QApplication::processEvents();
    QVERIFY(!diary.isVisible());
    QVERIFY(!QFile::exists(external));
  }

  void diaryDiscardResetsEditorBeforeLaterEdits() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(QDir(dataDir).filePath("entries")));
    QVERIFY(QDir().mkpath(docsDir));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;
    const QString external = QDir(docsDir).filePath("report.md");
    QVERIFY(writeFileBytes(external, "# v1\n"));
    QString error;
    const QString link = normalizedExternalMarkdownPath(external, &error);
    QVERIFY2(!link.isEmpty(), qPrintable(error));
    QVERIFY(writeDiaryDocument(dataDir, "entries/notebook.json",
                               QStringLiteral("实验报告"), QStringLiteral("封面")));
    QVERIFY(writeDiaryDocument(dataDir, "entries/l1.json", QStringLiteral("L1"),
                               QString(), link));
    QVERIFY(writeDiaryIndex(
        dataDir,
        QJsonArray{diaryDocumentRef(
            QStringLiteral("实验报告"), QStringLiteral("entries/notebook.json"),
            QJsonArray{diaryDocumentRef(QStringLiteral("L1"),
                                        QStringLiteral("entries/l1.json"))})}));

    Diary diary(dataDir);
    QVERIFY(diary.start());
    diary.show();
    QApplication::processEvents();
    const DiaryWidgets widgets = findDiaryWidgets(diary);
    QVERIFY(widgets.tree && widgets.branch && widgets.editor);
    Item *notebook = widgets.tree->topLevelItem(0);
    widgets.branch->showBranch(notebook);
    widgets.branch->selectItem(notebook->child(0));
    QApplication::processEvents();
    QVERIFY(widgets.editor->isExternalMode());

    QTextCursor cursor(sourceDocumentOf(*widgets.editor));
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(QStringLiteral("discarded\n"));
    QVERIFY(widgets.editor->flushPendingEdits());
    QApplication::processEvents();
    QVERIFY(diary.windowTitle().contains(QLatin1Char('*')));

    // Choose "不保存" for the dirty document, then decline the deletion.
    QAction *del = branchDeleteAction(widgets.branch);
    QVERIFY(del);
    answerMessageBoxTextLaterBounded(QStringLiteral("不保存"));
    answerMessageBoxLater(QMessageBox::No);
    del->trigger();
    QApplication::processEvents();

    QVERIFY(widgets.editor->isExternalMode());
    QCOMPARE(sourceDocumentOf(*widgets.editor)->toPlainText(),
             QStringLiteral("# v1\n"));
    QVERIFY(!diary.windowTitle().contains(QLatin1Char('*')));

    // One more edit must save the reset text plus the new character, not the
    // discarded text.
    QTextCursor again(sourceDocumentOf(*widgets.editor));
    again.movePosition(QTextCursor::End);
    again.insertText(QStringLiteral("x\n"));
    QVERIFY(widgets.editor->flushPendingEdits());
    QApplication::processEvents();
    QAction *save = diarySaveAction(diary);
    QVERIFY(save);
    save->trigger();
    QApplication::processEvents();
    QCOMPARE(readFileBytes(external), QByteArray("# v1\nx\n"));
    diary.close();
    QApplication::processEvents();
  }

  void diaryClickingActiveOfflineDocumentReloadsAfterRestore() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(QDir(dataDir).filePath("entries")));
    QVERIFY(QDir().mkpath(docsDir));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;
    const QString external = QDir(docsDir).filePath("report.md");
    QVERIFY(writeFileBytes(external, "# v1\n"));
    QString error;
    const QString link = normalizedExternalMarkdownPath(external, &error);
    QVERIFY2(!link.isEmpty(), qPrintable(error));
    QVERIFY(writeDiaryDocument(dataDir, "entries/notebook.json",
                               QStringLiteral("实验报告"), QStringLiteral("封面")));
    QVERIFY(writeDiaryDocument(dataDir, "entries/l1.json", QStringLiteral("L1"),
                               QString(), link));
    QVERIFY(writeDiaryIndex(
        dataDir,
        QJsonArray{diaryDocumentRef(
            QStringLiteral("实验报告"), QStringLiteral("entries/notebook.json"),
            QJsonArray{diaryDocumentRef(QStringLiteral("L1"),
                                        QStringLiteral("entries/l1.json"))})}));
    QVERIFY(QFile::remove(external));

    Diary diary(dataDir);
    QVERIFY(diary.start());
    diary.show();
    QApplication::processEvents();
    const DiaryWidgets widgets = findDiaryWidgets(diary);
    QVERIFY(widgets.tree && widgets.branch && widgets.editor);
    Item *notebook = widgets.tree->topLevelItem(0);
    Item *linked = notebook->child(0);
    QVERIFY(linked->toolTip(0).contains(QStringLiteral("离线")));
    widgets.branch->showBranch(notebook);
    answerMessageBoxLater(QMessageBox::Ok);
    widgets.branch->selectItem(linked);
    QApplication::processEvents();
    QVERIFY(linked->toolTip(0).contains(QStringLiteral("离线")));

    // Restore the target and click the already-current offline item: it must
    // reload and clear the offline marker.
    QVERIFY(writeFileBytes(external, "# restored\n"));
    const QModelIndex index = widgets.tree->indexFromItem(linked);
    QVERIFY(QMetaObject::invokeMethod(widgets.branch, "clicked",
                                      Qt::DirectConnection,
                                      Q_ARG(QModelIndex, index)));
    QApplication::processEvents();
    QVERIFY(widgets.editor->isExternalMode());
    QVERIFY(widgets.editor->isEnabled());
    QCOMPARE(sourceDocumentOf(*widgets.editor)->toPlainText(),
             QStringLiteral("# restored\n"));
    QCOMPARE(linked->toolTip(0), link);
    QVERIFY(!linked->data(0, Qt::ForegroundRole).isValid());
    diary.close();
    QApplication::processEvents();
  }

  void diaryOfflineLinkedDocumentIsMarkedAndStillLoads() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(QDir(dataDir).filePath("entries")));
    QVERIFY(QDir().mkpath(docsDir));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;
    const QString external = QDir(docsDir).filePath("report.md");
    QVERIFY(writeFileBytes(external, "# report\n"));
    QString error;
    const QString link = normalizedExternalMarkdownPath(external, &error);
    QVERIFY2(!link.isEmpty(), qPrintable(error));
    QVERIFY(writeDiaryDocument(dataDir, "entries/notebook.json",
                               QStringLiteral("实验报告"), QStringLiteral("封面")));
    QVERIFY(writeDiaryDocument(dataDir, "entries/l1.json", QStringLiteral("L1"),
                               QString(), link));
    QVERIFY(writeDiaryIndex(
        dataDir,
        QJsonArray{diaryDocumentRef(
            QStringLiteral("实验报告"), QStringLiteral("entries/notebook.json"),
            QJsonArray{diaryDocumentRef(QStringLiteral("L1"),
                                        QStringLiteral("entries/l1.json"))})}));
    QVERIFY(QFile::remove(external));

    // A missing external target must not prevent the index from loading, and
    // the entry is visibly marked offline in the branch list.
    Diary diary(dataDir);
    QVERIFY(diary.start());
    diary.show();
    QApplication::processEvents();
    const DiaryWidgets widgets = findDiaryWidgets(diary);
    QVERIFY(widgets.tree && widgets.branch && widgets.editor);
    Item *notebook = widgets.tree->topLevelItem(0);
    QVERIFY(notebook);
    QCOMPARE(notebook->childCount(), 1);
    Item *linked = notebook->child(0);
    QCOMPARE(linked->data(0, EntryLink).toString(), link);
    QVERIFY(linked->toolTip(0).contains(QStringLiteral("离线")));
    QVERIFY(!linked->icon(0).isNull());
    QVERIFY(linked->data(0, Qt::ForegroundRole).isValid());

    // Restoring the file and selecting the entry clears the offline marker.
    QVERIFY(writeFileBytes(external, "# 恢复\n"));
    widgets.branch->showBranch(notebook);
    widgets.branch->selectItem(linked);
    QApplication::processEvents();
    QVERIFY(widgets.editor->isExternalMode());
    QCOMPARE(sourceDocumentOf(*widgets.editor)->toPlainText(),
             QStringLiteral("# 恢复\n"));
    QCOMPARE(linked->toolTip(0), link);
    QVERIFY(!linked->data(0, Qt::ForegroundRole).isValid());

    // Removing it again and reloading marks the entry offline without
    // dropping the link or touching the missing file.
    QVERIFY(QFile::remove(external));
    answerMessageBoxLater(QMessageBox::Ok);
    const QPoint pos =
        widgets.branch->visualRect(widgets.tree->indexFromItem(linked)).center();
    QVERIFY(triggerContextMenuAction(widgets.branch->viewport(), pos,
                                     QStringLiteral("重新加载")));
    QApplication::processEvents();
    QVERIFY(linked->toolTip(0).contains(QStringLiteral("离线")));
    QVERIFY(!linked->icon(0).isNull());
    QCOMPARE(linked->data(0, EntryLink).toString(), link);
    QCOMPARE(notebook->childCount(), 1);
    diary.close();
    QApplication::processEvents();
    QVERIFY(!QFile::exists(external));
  }

  void moveEntriesToNotebookPreservesOrderAndLinks() {
    Tree tree;
    auto *a = new Entry(tree.invisibleRootItem(), QStringLiteral("活页本 A"));
    auto *b = new Entry(tree.invisibleRootItem(), QStringLiteral("活页本 B"));
    auto *first = new Entry(a, QStringLiteral("实验1-report.md"));
    first->setData(0, EntryLink, QStringLiteral("/tmp/one/report.md"));
    auto *internal = new Entry(a, QStringLiteral("内部文档"));
    internal->setData(0, Body, QStringLiteral("body"));
    auto *second = new Entry(a, QStringLiteral("实验2-report.md"));
    second->setData(0, EntryLink, QStringLiteral("/tmp/two/report.md"));
    moveEntriesToOwner({first, internal}, b);
    QCOMPARE(a->childCount(), 1);
    QCOMPARE(a->child(0), second);
    QCOMPARE(b->childCount(), 2);
    QCOMPARE(b->child(0), first);
    QCOMPARE(b->child(1), internal);
    const EntryRecord root = collectEntryRecords(tree.invisibleRootItem());
    QCOMPARE(root.children.size(), 2);
    const EntryRecord &recordA = root.children.at(0);
    const EntryRecord &recordB = root.children.at(1);
    QCOMPARE(recordA.children.size(), 1);
    QVERIFY(recordA.children.at(0).link.endsWith(QStringLiteral("two/report.md")));
    QCOMPARE(recordB.children.size(), 2);
    QVERIFY(recordB.children.at(0).link.endsWith(QStringLiteral("one/report.md")));
    QCOMPARE(recordB.children.at(1).title, QStringLiteral("内部文档"));
  }

  void moveEntriesToRowMovesSelectedBlock() {
    Tree tree;
    auto *owner = new Entry(tree.invisibleRootItem(), QStringLiteral("活页本"));
    QList<Item *> items;
    for (const QString &title : {QStringLiteral("A"), QStringLiteral("B"),
                                 QStringLiteral("C"), QStringLiteral("D"),
                                 QStringLiteral("E")})
      items.append(new Entry(owner, title));
    auto titles = [owner] {
      QStringList result;
      for (int i = 0; i < owner->childCount(); ++i)
        result.append(owner->child(i)->text(0));
      return result;
    };
    QCOMPARE(titles(), QStringList({QStringLiteral("A"), QStringLiteral("B"),
                                    QStringLiteral("C"), QStringLiteral("D"),
                                    QStringLiteral("E")}));
    // Non-contiguous selection moves as one block to the front, keeping its
    // relative order.
    QVERIFY(moveEntriesToRow(owner, {items.at(1), items.at(3)}, 0));
    QCOMPARE(titles(), QStringList({QStringLiteral("B"), QStringLiteral("D"),
                                    QStringLiteral("A"), QStringLiteral("C"),
                                    QStringLiteral("E")}));
    // And to the end (targetRow == childCount).
    QVERIFY(moveEntriesToRow(owner, {items.at(1), items.at(3)}, 5));
    QCOMPARE(titles(), QStringList({QStringLiteral("A"), QStringLiteral("C"),
                                    QStringLiteral("E"), QStringLiteral("B"),
                                    QStringLiteral("D")}));
    // Unsorted input still moves the contiguous block E,B before A.
    QVERIFY(moveEntriesToRow(owner, {items.at(4), items.at(1)}, 0));
    QCOMPARE(titles(), QStringList({QStringLiteral("E"), QStringLiteral("B"),
                                    QStringLiteral("A"), QStringLiteral("C"),
                                    QStringLiteral("D")}));
    // Dropping a contiguous block on its own boundary is a no-op.
    QVERIFY(!moveEntriesToRow(owner, {items.at(1), items.at(0)}, 3));
    QCOMPARE(titles(), QStringList({QStringLiteral("E"), QStringLiteral("B"),
                                    QStringLiteral("A"), QStringLiteral("C"),
                                    QStringLiteral("D")}));
    // Items from another notebook are ignored.
    auto *other = new Entry(tree.invisibleRootItem(), QStringLiteral("其他"));
    auto *foreign = new Entry(other, QStringLiteral("X"));
    QVERIFY(!moveEntriesToRow(owner, {foreign}, 0));
    // Single-item moves and out-of-range targets clamp to the ends.
    QVERIFY(moveEntriesToRow(owner, {items.at(2)}, 1));
    QCOMPARE(titles(), QStringList({QStringLiteral("E"), QStringLiteral("C"),
                                    QStringLiteral("B"), QStringLiteral("A"),
                                    QStringLiteral("D")}));
    QVERIFY(!moveEntriesToRow(owner, {items.at(3)}, 99));
    QVERIFY(moveEntriesToRow(owner, {items.at(0)}, -5));
    QCOMPARE(titles(), QStringList({QStringLiteral("A"), QStringLiteral("E"),
                                    QStringLiteral("C"), QStringLiteral("B"),
                                    QStringLiteral("D")}));
  }

  void diaryUnmountAndDeleteNotebookNeverTouchExternalFiles() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(QDir(dataDir).filePath("entries")));
    QVERIFY(QDir().mkpath(docsDir));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;
    const QString external = QDir(docsDir).filePath("report.md");
    {
      QFile file(external);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("# report\n");
    }
    QString error;
    const QString link = normalizedExternalMarkdownPath(external, &error);
    QVERIFY2(!link.isEmpty(), qPrintable(error));
    QVERIFY(writeJson(
        QDir(dataDir).filePath("entries/实验报告.json"),
        QJsonObject{{"title", QStringLiteral("实验报告")},
                    {"body", QString()},
                    {"rich", QString()}},
        &error));
    QVERIFY(writeJson(
        QDir(dataDir).filePath("entries/内部.md.json"),
        QJsonObject{{"title", QStringLiteral("内部.md")},
                    {"body", QStringLiteral("internal")},
                    {"rich", QString()}},
        &error));
    QVERIFY(writeJson(
        QDir(dataDir).filePath("entries/实验1-report.md.json"),
        QJsonObject{{"title", QStringLiteral("实验1-report.md")},
                    {"body", QString()},
                    {"rich", QString()},
                    {"link", link}},
        &error));
    QJsonArray children;
    children.append(QJsonObject{
        {"title", QStringLiteral("内部.md")},
        {"file", QStringLiteral("entries/内部.md.json")},
        {"children", QJsonArray()}});
    children.append(QJsonObject{
        {"title", QStringLiteral("实验1-report.md")},
        {"file", QStringLiteral("entries/实验1-report.md.json")},
        {"children", QJsonArray()}});
    QJsonArray about;
    about.append(QJsonObject{
        {"title", QStringLiteral("实验报告")},
        {"file", QStringLiteral("entries/实验报告.json")},
        {"children", children}});
    DiaryStore store(dataDir);
    QVERIFY(writeJson(store.indexPath(),
                      QJsonObject{{"format", 3}, {"about", about}}, &error));

    // 1) Unmount the linked document: only its link/metadata is removed.
    {
      Diary diary(dataDir);
      QVERIFY(diary.start());
      diary.show();
      QApplication::processEvents();
      Tree *tree = nullptr;
      Branch *branch = nullptr;
      for (QTreeView *view : diary.findChildren<QTreeView *>()) {
        if (auto *asTree = dynamic_cast<Tree *>(view))
          tree = asTree;
        else if (auto *asBranch = dynamic_cast<Branch *>(view))
          branch = asBranch;
      }
      QVERIFY(tree && branch);
      Item *notebook = tree->topLevelItem(0);
      branch->showBranch(notebook);
      branch->selectItem(notebook->child(1));
      QApplication::processEvents();
      QAction *del = nullptr;
      for (QAction *action : branch->actions())
        if (action->shortcut() == QKeySequence::Delete)
          del = action;
      QVERIFY(del);
      QVERIFY(del->text() == QStringLiteral("解除挂载"));
      answerMessageBoxLater(QMessageBox::Yes);
      del->trigger();
      QApplication::processEvents();
      QCOMPARE(notebook->childCount(), 1);
      QCOMPARE(notebook->child(0)->text(0), QStringLiteral("内部.md"));
      QVERIFY(QFile::exists(external));
      diary.close();
      QApplication::processEvents();
      QVERIFY(QFile::exists(external));
      QVERIFY(!QFile::exists(
          QDir(dataDir).filePath("entries/实验1-report.md.json")));
      QVERIFY(QFile::exists(QDir(dataDir).filePath("entries/内部.md.json")));
    }

    // 2) Delete the notebook: internal entries are deleted, the external
    // file survives.
    {
      Diary diary(dataDir);
      QVERIFY(diary.start());
      diary.show();
      QApplication::processEvents();
      Tree *tree = nullptr;
      for (QTreeView *view : diary.findChildren<QTreeView *>())
        if (auto *asTree = dynamic_cast<Tree *>(view))
          tree = asTree;
      QVERIFY(tree);
      QVERIFY(tree->topLevelItemCount() == 1);
      QAction *del = nullptr;
      for (QAction *action : tree->actions())
        if (action->shortcut() == QKeySequence::Delete)
          del = action;
      QVERIFY(del);
      answerMessageBoxLater(QMessageBox::Yes);
      del->trigger();
      QApplication::processEvents();
      QCOMPARE(tree->topLevelItemCount(), 0);
      QVERIFY(QFile::exists(external));
      diary.close();
      QApplication::processEvents();
      QVERIFY(QFile::exists(external));
      QVERIFY(!QFile::exists(QDir(dataDir).filePath("entries/内部.md.json")));
      QVERIFY(!QFile::exists(QDir(dataDir).filePath("entries/实验报告.json")));
    }
  }

  void diaryFlattensLegacyNestedDocumentsOnLoad() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(QDir(dataDir).filePath("entries")));
    QVERIFY(QDir().mkpath(docsDir));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;

    const QString external = QDir(docsDir).filePath("report.md");
    {
      QFile file(external);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("# linked\n");
    }
    QString error;
    const QString link = normalizedExternalMarkdownPath(external, &error);
    QVERIFY2(!link.isEmpty(), qPrintable(error));
    QVERIFY(writeDiaryDocument(dataDir, "entries/notebook.json",
                               QStringLiteral("实验报告"), QStringLiteral("封面")));
    QVERIFY(writeDiaryDocument(dataDir, "entries/a.json", QStringLiteral("内部A"),
                               QStringLiteral("A")));
    QVERIFY(writeDiaryDocument(dataDir, "entries/b.json", QStringLiteral("内部B"),
                               QStringLiteral("B")));
    QVERIFY(writeDiaryDocument(dataDir, "entries/l.json", QStringLiteral("挂载L"),
                               QString(), link));
    QVERIFY(writeDiaryDocument(dataDir, "entries/c.json", QStringLiteral("内部C"),
                               QStringLiteral("C")));

    const QJsonObject nestedB =
        diaryDocumentRef(QStringLiteral("内部B"), QStringLiteral("entries/b.json"));
    const QJsonObject nestedC =
        diaryDocumentRef(QStringLiteral("内部C"), QStringLiteral("entries/c.json"));
    QJsonArray children;
    children.append(diaryDocumentRef(QStringLiteral("内部A"),
                                     QStringLiteral("entries/a.json"),
                                     QJsonArray{nestedB}));
    children.append(diaryDocumentRef(QStringLiteral("挂载L"),
                                     QStringLiteral("entries/l.json"),
                                     QJsonArray{nestedC}));
    // A legacy format-2 index with both nested documents and an external link
    // loads, flattens and later saves as format 3.
    DiaryStore legacyStore(dataDir);
    QVERIFY(writeJson(
        legacyStore.indexPath(),
        QJsonObject{{"format", 2},
                    {"about", QJsonArray{diaryDocumentRef(
                                  QStringLiteral("实验报告"),
                                  QStringLiteral("entries/notebook.json"),
                                  children)}}},
        &error));

    Diary diary(dataDir);
    QVERIFY(diary.start());
    diary.show();
    QApplication::processEvents();
    const DiaryWidgets widgets = findDiaryWidgets(diary);
    QVERIFY(widgets.tree && widgets.branch && widgets.editor);
    QCOMPARE(widgets.tree->topLevelItemCount(), 1);
    Item *notebook = widgets.tree->topLevelItem(0);
    QCOMPARE(notebook->childCount(), 4);
    const QStringList expectedTitles{
        QStringLiteral("内部A"), QStringLiteral("内部B"),
        QStringLiteral("挂载L"), QStringLiteral("内部C")};
    for (int i = 0; i < expectedTitles.size(); ++i) {
      QCOMPARE(notebook->child(i)->text(0), expectedTitles.at(i));
      QCOMPARE(notebook->child(i)->childCount(), 0);
    }
    Item *linked = notebook->child(2);
    QCOMPARE(linked->data(0, EntryLink).toString(), link);

    // The former parent is now an ordinary document: removing it keeps its
    // previously nested document and never touches the external file.
    widgets.branch->showBranch(notebook);
    widgets.branch->selectItem(linked);
    QApplication::processEvents();
    QVERIFY(widgets.editor->isExternalMode());
    QAction *del = branchDeleteAction(widgets.branch);
    QVERIFY(del);
    QCOMPARE(del->text(), QStringLiteral("解除挂载"));
    answerMessageBoxLater(QMessageBox::Yes);
    del->trigger();
    QApplication::processEvents();
    QCOMPARE(notebook->childCount(), 3);
    QCOMPARE(notebook->child(0)->text(0), QStringLiteral("内部A"));
    QCOMPARE(notebook->child(1)->text(0), QStringLiteral("内部B"));
    QCOMPARE(notebook->child(2)->text(0), QStringLiteral("内部C"));
    QVERIFY(QFile::exists(external));
    QVERIFY(!widgets.editor->isExternalMode());

    diary.close();
    QApplication::processEvents();
    DiaryStore store(dataDir);
    QFile index(store.indexPath());
    QVERIFY(index.open(QIODevice::ReadOnly));
    const QJsonObject saved = QJsonDocument::fromJson(index.readAll()).object();
    QCOMPARE(saved["format"].toInt(), 3);
    const QJsonArray about = saved["about"].toArray();
    QCOMPARE(about.size(), 1);
    const QJsonArray savedChildren =
        about.at(0).toObject()["children"].toArray();
    QCOMPARE(savedChildren.size(), 3);
    const QStringList savedTitles{QStringLiteral("内部A"),
                                  QStringLiteral("内部B"),
                                  QStringLiteral("内部C")};
    for (int i = 0; i < savedTitles.size(); ++i) {
      const QJsonObject child = savedChildren.at(i).toObject();
      QCOMPARE(child["title"].toString(), savedTitles.at(i));
      QVERIFY(child["children"].toArray().isEmpty());
    }
    QVERIFY(QFile::exists(external));
  }

  void diaryDocumentsStayDirectlyUnderNotebooks() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    QVERIFY(QDir().mkpath(QDir(dataDir).filePath("entries")));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;

    Diary diary(dataDir);
    QVERIFY(diary.start());
    diary.show();
    QApplication::processEvents();
    const DiaryWidgets widgets = findDiaryWidgets(diary);
    QVERIFY(widgets.tree && widgets.branch && widgets.editor);
    QVERIFY(widgets.tree->topLevelItemCount() >= 1);
    Item *notebook = widgets.tree->topLevelItem(0);
    QVERIFY(notebook->childCount() == 0);

    for (QAction *action : diary.findChildren<QAction *>())
      QVERIFY2(action->text() != QStringLiteral("新建子词条"),
               "nested-document action must not exist");
    for (QAction *action : widgets.branch->actions()) {
      QVERIFY(!action->text().startsWith(QStringLiteral("挂载")));
      QVERIFY(action->text() != QStringLiteral("新建子词条"));
    }

    QAction *newDocument = nullptr;
    for (QAction *action : diary.findChildren<QAction *>())
      if (action->shortcut() == QKeySequence("Ctrl+Alt+N"))
        newDocument = action;
    QVERIFY(newDocument);
    newDocument->trigger();
    QApplication::processEvents();
    QCOMPARE(notebook->childCount(), 1);
    QCOMPARE(notebook->child(0)->childCount(), 0);
    newDocument->trigger();
    QApplication::processEvents();
    QCOMPARE(notebook->childCount(), 2);
    QCOMPARE(notebook->child(1)->childCount(), 0);
    // Selecting a document in the branch column and creating another one must
    // still add a sibling under the notebook, never a third level.
    widgets.branch->showBranch(notebook);
    widgets.branch->selectItem(notebook->child(0));
    QApplication::processEvents();
    QCOMPARE(notebook->child(0)->childCount(), 0);
    newDocument->trigger();
    QApplication::processEvents();
    QCOMPARE(notebook->childCount(), 3);
    for (int i = 0; i < notebook->childCount(); ++i)
      QCOMPARE(notebook->child(i)->childCount(), 0);
    QCOMPARE(widgets.tree->topLevelItemCount(), 1);

    diary.close();
    QApplication::processEvents();
  }

  void diaryUnmountingDirtyActiveDocumentSelectsNext() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(QDir(dataDir).filePath("entries")));
    QVERIFY(QDir().mkpath(docsDir));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;

    const QString external1 = QDir(docsDir).filePath("report1.md");
    const QString external3 = QDir(docsDir).filePath("report3.md");
    {
      QFile file(external1);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("# report1\n");
    }
    {
      QFile file(external3);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("# report3\n");
    }
    QString error;
    const QString link1 = normalizedExternalMarkdownPath(external1, &error);
    QVERIFY2(!link1.isEmpty(), qPrintable(error));
    const QString link3 = normalizedExternalMarkdownPath(external3, &error);
    QVERIFY2(!link3.isEmpty(), qPrintable(error));
    QVERIFY(writeDiaryDocument(dataDir, "entries/notebook.json",
                               QStringLiteral("实验报告"), QStringLiteral("封面")));
    QVERIFY(writeDiaryDocument(dataDir, "entries/l1.json", QStringLiteral("L1"),
                               QString(), link1));
    QVERIFY(writeDiaryDocument(dataDir, "entries/i2.json", QStringLiteral("内部I2"),
                               QStringLiteral("内部I2正文")));
    QVERIFY(writeDiaryDocument(dataDir, "entries/l3.json", QStringLiteral("L3"),
                               QString(), link3));
    QJsonArray children;
    children.append(diaryDocumentRef(QStringLiteral("L1"),
                                     QStringLiteral("entries/l1.json")));
    children.append(diaryDocumentRef(QStringLiteral("内部I2"),
                                     QStringLiteral("entries/i2.json")));
    children.append(diaryDocumentRef(QStringLiteral("L3"),
                                     QStringLiteral("entries/l3.json")));
    QVERIFY(writeDiaryIndex(
        dataDir,
        QJsonArray{diaryDocumentRef(QStringLiteral("实验报告"),
                                    QStringLiteral("entries/notebook.json"),
                                    children)}));

    Diary diary(dataDir);
    QVERIFY(diary.start());
    diary.show();
    QApplication::processEvents();
    const DiaryWidgets widgets = findDiaryWidgets(diary);
    QVERIFY(widgets.tree && widgets.branch && widgets.editor);
    Item *notebook = widgets.tree->topLevelItem(0);
    QCOMPARE(notebook->childCount(), 3);
    widgets.branch->showBranch(notebook);
    widgets.branch->selectItem(notebook->child(0));
    QApplication::processEvents();
    QVERIFY(widgets.editor->isExternalMode());
    QTextCursor cursor(sourceDocumentOf(*widgets.editor));
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(QStringLiteral("\n未保存修改\n"));
    QVERIFY(widgets.editor->flushPendingEdits());
    QApplication::processEvents();

    QAction *del = branchDeleteAction(widgets.branch);
    QVERIFY(del);
    answerMessageBoxTextLater(QStringLiteral("不保存"));
    answerMessageBoxLater(QMessageBox::Yes);
    del->trigger();
    QApplication::processEvents();

    QCOMPARE(notebook->childCount(), 2);
    QCOMPARE(notebook->child(0)->text(0), QStringLiteral("内部I2"));
    QCOMPARE(notebook->child(1)->text(0), QStringLiteral("L3"));
    QCOMPARE(widgets.branch->current(), notebook->child(0));
    QVERIFY(!widgets.editor->isExternalMode());
    QCOMPARE(widgets.editor->activeDocument()->toPlainText(),
             QStringLiteral("内部I2正文"));
    {
      QFile file(external1);
      QVERIFY(file.open(QIODevice::ReadOnly));
      QCOMPARE(file.readAll(), QByteArray("# report1\n"));
    }
    diary.close();
    QApplication::processEvents();
    QVERIFY(QFile::exists(external1));
    QVERIFY(QFile::exists(external3));
  }

  void diaryDeletingSelectedDocumentsPromptsForDirtyActive() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(QDir(dataDir).filePath("entries")));
    QVERIFY(QDir().mkpath(docsDir));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;

    const QString external1 = QDir(docsDir).filePath("report1.md");
    const QString external3 = QDir(docsDir).filePath("report3.md");
    {
      QFile file(external1);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("# report1\n");
    }
    {
      QFile file(external3);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("# report3\n");
    }
    QString error;
    const QString link1 = normalizedExternalMarkdownPath(external1, &error);
    QVERIFY2(!link1.isEmpty(), qPrintable(error));
    const QString link3 = normalizedExternalMarkdownPath(external3, &error);
    QVERIFY2(!link3.isEmpty(), qPrintable(error));
    QVERIFY(writeDiaryDocument(dataDir, "entries/notebook.json",
                               QStringLiteral("实验报告"), QStringLiteral("封面")));
    QVERIFY(writeDiaryDocument(dataDir, "entries/l1.json", QStringLiteral("L1"),
                               QString(), link1));
    QVERIFY(writeDiaryDocument(dataDir, "entries/i2.json", QStringLiteral("内部I2"),
                               QStringLiteral("内部I2正文")));
    QVERIFY(writeDiaryDocument(dataDir, "entries/l3.json", QStringLiteral("L3"),
                               QString(), link3));
    QJsonArray children;
    children.append(diaryDocumentRef(QStringLiteral("L1"),
                                     QStringLiteral("entries/l1.json")));
    children.append(diaryDocumentRef(QStringLiteral("内部I2"),
                                     QStringLiteral("entries/i2.json")));
    children.append(diaryDocumentRef(QStringLiteral("L3"),
                                     QStringLiteral("entries/l3.json")));
    QVERIFY(writeDiaryIndex(
        dataDir,
        QJsonArray{diaryDocumentRef(QStringLiteral("实验报告"),
                                    QStringLiteral("entries/notebook.json"),
                                    children)}));

    Diary diary(dataDir);
    QVERIFY(diary.start());
    diary.show();
    QApplication::processEvents();
    const DiaryWidgets widgets = findDiaryWidgets(diary);
    QVERIFY(widgets.tree && widgets.branch && widgets.editor);
    Item *notebook = widgets.tree->topLevelItem(0);
    widgets.branch->showBranch(notebook);
    widgets.branch->selectItem(notebook->child(0));
    QApplication::processEvents();
    QVERIFY(widgets.editor->isExternalMode());
    QTextCursor cursor(sourceDocumentOf(*widgets.editor));
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(QStringLiteral("\n未保存修改\n"));
    QVERIFY(widgets.editor->flushPendingEdits());
    widgets.branch->selectAll();
    QApplication::processEvents();
    QVERIFY(widgets.branch->selectionModel()->isSelected(
        widgets.tree->indexFromItem(notebook->child(2))));

    QAction *del = branchDeleteAction(widgets.branch);
    QVERIFY(del);
    answerMessageBoxTextLater(QStringLiteral("不保存"));
    answerMessageBoxLater(QMessageBox::Yes);
    del->trigger();
    QApplication::processEvents();

    QCOMPARE(notebook->childCount(), 0);
    QVERIFY(QFile::exists(external1));
    QVERIFY(QFile::exists(external3));
    QVERIFY(!widgets.editor->isExternalMode());
    QCOMPARE(widgets.editor->activeDocument()->toPlainText(),
             QStringLiteral("封面"));
    diary.close();
    QApplication::processEvents();
    {
      QFile file(external1);
      QVERIFY(file.open(QIODevice::ReadOnly));
      QCOMPARE(file.readAll(), QByteArray("# report1\n"));
    }
    QVERIFY(QFile::exists(external1));
    QVERIFY(QFile::exists(external3));
  }

  void diaryReloadAndRelocateFlushPendingExternalEdits() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString docsDir = QDir(dir.path()).filePath("docs");
    QVERIFY(QDir().mkpath(QDir(dataDir).filePath("entries")));
    QVERIFY(QDir().mkpath(docsDir));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;

    const QString external1 = QDir(docsDir).filePath("report1.md");
    const QString external2 = QDir(docsDir).filePath("report2.md");
    QVERIFY(writeFileBytes(external1, "# v1\n"));
    QVERIFY(writeFileBytes(external2, "# other\n"));
    QString error;
    const QString link1 = normalizedExternalMarkdownPath(external1, &error);
    QVERIFY2(!link1.isEmpty(), qPrintable(error));
    QVERIFY(writeDiaryDocument(dataDir, "entries/notebook.json",
                               QStringLiteral("实验报告"), QStringLiteral("封面")));
    QVERIFY(writeDiaryDocument(dataDir, "entries/l1.json", QStringLiteral("L1"),
                               QString(), link1));
    QVERIFY(writeDiaryIndex(
        dataDir,
        QJsonArray{diaryDocumentRef(
            QStringLiteral("实验报告"), QStringLiteral("entries/notebook.json"),
            QJsonArray{diaryDocumentRef(QStringLiteral("L1"),
                                        QStringLiteral("entries/l1.json"))})}));

    Diary diary(dataDir);
    QVERIFY(diary.start());
    diary.show();
    QApplication::processEvents();
    const DiaryWidgets widgets = findDiaryWidgets(diary);
    QVERIFY(widgets.tree && widgets.branch && widgets.editor);
    Item *notebook = widgets.tree->topLevelItem(0);
    Item *linked = notebook->child(0);
    widgets.branch->showBranch(notebook);
    widgets.branch->selectItem(linked);
    QApplication::processEvents();
    QVERIFY(widgets.editor->isExternalMode());
    QCOMPARE(sourceDocumentOf(*widgets.editor)->toPlainText(),
             QStringLiteral("# v1\n"));
    QAction *saveAction = diarySaveAction(diary);
    QVERIFY(saveAction);
    auto branchItemPos = [&] {
      return widgets.branch
          ->visualRect(widgets.tree->indexFromItem(linked))
          .center();
    };

    // Reload while a debounced source edit is still pending and the file
    // changed on disk: the pending edit must be offered for save/discard
    // before the reload instead of being applied to the freshly loaded state.
    QVERIFY(writeFileBytes(external1, "# version 2\n"));
    {
      QTextCursor cursor(sourceDocumentOf(*widgets.editor));
      cursor.movePosition(QTextCursor::End);
      cursor.insertText(QStringLiteral("pending reload edit\n"));
    }
    answerMessageBoxTextLaterBounded(QStringLiteral("不保存"));
    QVERIFY(triggerContextMenuAction(widgets.branch->viewport(), branchItemPos(),
                                     QStringLiteral("重新加载")));
    QApplication::processEvents();
    QCOMPARE(sourceDocumentOf(*widgets.editor)->toPlainText(),
             QStringLiteral("# version 2\n"));
    QVERIFY(!diary.windowTitle().contains(QLatin1Char('*')));
    QVERIFY(!widgets.editor->flushPendingEdits());
    saveAction->trigger();
    QApplication::processEvents();
    QCOMPARE(readFileBytes(external1), QByteArray("# version 2\n"));

    // Relocate while another edit is pending: flush and prompt first, then
    // open the new target and never write the old pending text to either file.
    {
      QTextCursor cursor(sourceDocumentOf(*widgets.editor));
      cursor.movePosition(QTextCursor::End);
      cursor.insertText(QStringLiteral("pending relocate edit\n"));
    }
    answerMessageBoxAndOpenFileLater(QStringLiteral("不保存"), external2);
    QVERIFY(triggerContextMenuAction(widgets.branch->viewport(), branchItemPos(),
                                     QStringLiteral("重新定位…")));
    QApplication::processEvents();
    QVERIFY(widgets.editor->isExternalMode());
    QCOMPARE(sourceDocumentOf(*widgets.editor)->toPlainText(),
             QStringLiteral("# other\n"));
    QVERIFY(!diary.windowTitle().contains(QLatin1Char('*')));
    QVERIFY(!widgets.editor->flushPendingEdits());
    const QString link2 = normalizedExternalMarkdownPath(external2, &error);
    QVERIFY2(!link2.isEmpty(), qPrintable(error));
    QCOMPARE(linked->data(0, EntryLink).toString(), link2);
    saveAction->trigger();
    QApplication::processEvents();
    QCOMPARE(readFileBytes(external1), QByteArray("# version 2\n"));
    QCOMPARE(readFileBytes(external2), QByteArray("# other\n"));
    diary.close();
    QApplication::processEvents();
    QCOMPARE(readFileBytes(external1), QByteArray("# version 2\n"));
    QCOMPARE(readFileBytes(external2), QByteArray("# other\n"));
  }

  void editorExternalPreviewResolvesImagesAndNormalizesStyles() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString root = QDir(dir.path()).filePath("notes");
    QVERIFY(QDir().mkpath(dataDir));
    QVERIFY(QDir().mkpath(QDir(root).filePath("images")));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;
    QImage image(12, 8, QImage::Format_ARGB32);
    image.fill(Qt::green);
    QVERIFY(image.save(QDir(root).filePath("images/pic.png"), "PNG"));
    const QString markdown = QStringLiteral(
        "# 标题 $x$\n\n"
        "正文 $x$ 结束\n\n"
        "图片 ![图](images/pic.png)\n\n"
        "```text\n"
        "code line\n"
        "```\n");
    Editor editor;
    editor.setSourceMode(true);
    editor.loadExternal(markdown, root);
    editor.setSourceMode(false);
    QTextDocument *doc = richDocumentOf(editor);
    QVERIFY(doc);
    QTRY_VERIFY_WITH_TIMEOUT(countFormulaImages(doc) == 2, 5000);
    // The preview base URL points at the external document directory, and
    // internal asset callers get the data directory again after leaving.
    QCOMPARE(QDir::cleanPath(doc->baseUrl().toLocalFile()),
             QDir::cleanPath(QFileInfo(root).canonicalFilePath()));
    int formulaImages = 0, relativeImages = 0;
    double headingFormulaWidth = 0, bodyFormulaWidth = 0;
    bool codeStyled = false;
    bool inlineParagraphLineHeightOk = false;
    for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
      if (Markdown::code(block)) {
        if (block.blockFormat().hasProperty(QTextFormat::BackgroundBrush) &&
            block.blockFormat().lineHeight() == 100)
          codeStyled = true;
        continue;
      }
      if (block.blockFormat().headingLevel() > 0) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
          const QTextCharFormat cf = it.fragment().charFormat();
          if (cf.isImageFormat() &&
              cf.toImageFormat().name().startsWith(
                  QLatin1String("guidance-formula-"))) {
            ++formulaImages;
            headingFormulaWidth = cf.toImageFormat().width();
          }
        }
        continue;
      }
      bool hasInlineFormula = false;
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat cf = it.fragment().charFormat();
        if (!cf.isImageFormat())
          continue;
        const QString name = cf.toImageFormat().name();
        if (name == QLatin1String("images/pic.png")) {
          ++relativeImages;
          const QVariant relative =
              doc->resource(QTextDocument::ImageResource, QUrl(name));
          const QVariant resolved = doc->resource(
              QTextDocument::ImageResource, doc->baseUrl().resolved(QUrl(name)));
          QVERIFY(relative.isValid());
          QVERIFY(resolved.isValid());
          QVERIFY(!relative.value<QImage>().isNull());
          QVERIFY(!resolved.value<QImage>().isNull());
        } else if (name.startsWith(QLatin1String("guidance-formula-"))) {
          ++formulaImages;
          hasInlineFormula = true;
          bodyFormulaWidth = cf.toImageFormat().width();
          const QVariant relative =
              doc->resource(QTextDocument::ImageResource, QUrl(name));
          const QVariant resolved = doc->resource(
              QTextDocument::ImageResource, doc->baseUrl().resolved(QUrl(name)));
          QVERIFY(relative.isValid());
          QVERIFY(resolved.isValid());
          QVERIFY(!relative.value<QImage>().isNull());
          QVERIFY(!resolved.value<QImage>().isNull());
        }
      }
      if (hasInlineFormula && block.blockFormat().lineHeight() == 155)
        inlineParagraphLineHeightOk = true;
    }
    QCOMPARE(formulaImages, 2);
    QCOMPARE(relativeImages, 1);
    QVERIFY(headingFormulaWidth > bodyFormulaWidth * 1.5);
    QVERIFY(codeStyled);
    QVERIFY(inlineParagraphLineHeightOk);

    // Switching back to an internal entry restores the data-directory base.
    editor.load(QStringLiteral("internal"), QStringLiteral("<p>internal</p>"));
    QCOMPARE(QDir::cleanPath(writingPageOf(editor)->document()->baseUrl().toLocalFile()),
             QDir::cleanPath(QFileInfo(dataDir).canonicalFilePath()));
  }

  void editorExternalPreviewZoomScalesBodyFormulasAndImages() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString root = QDir(dir.path()).filePath("notes");
    QVERIFY(QDir().mkpath(dataDir));
    QVERIFY(QDir().mkpath(QDir(root).filePath("images")));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;
    QImage image(100, 50, QImage::Format_ARGB32);
    image.fill(Qt::blue);
    QVERIFY(image.save(QDir(root).filePath("images/pic.png"), "PNG"));

    const QString markdown = QStringLiteral(
        "# 标题\n\n正文 $x^2$ 结束\n\n"
        "![图](images/pic.png)\n\n"
        "![图2|40x20](images/pic.png)\n");
    Editor editor;
    editor.resize(900, 600);
    editor.show();
    QApplication::processEvents();
    editor.setSourceMode(true);
    editor.loadExternal(markdown, root);
    editor.setSourceMode(false);
    QTextDocument *doc = richDocumentOf(editor);
    QVERIFY(doc);
    QTRY_VERIFY_WITH_TIMEOUT(countFormulaImages(doc) == 1, 5000);

    struct Sizes {
      double formulaW = 0, formulaH = 0;
      double naturalW = 0, naturalH = 0;
      double explicitW = 0, explicitH = 0;
    };
    auto sizes = [doc] {
      Sizes result;
      for (QTextBlock block = doc->begin(); block.isValid();
           block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
          const QTextCharFormat cf = it.fragment().charFormat();
          if (!cf.isImageFormat())
            continue;
          const QTextImageFormat img = cf.toImageFormat();
          const QString name = img.name();
          if (name.startsWith(QLatin1String("guidance-formula-"))) {
            result.formulaW = img.width();
            result.formulaH = img.height();
          } else if (name == QLatin1String("images/pic.png")) {
            if (img.stringProperty(QTextFormat::ImageAltText) ==
                QStringLiteral("图2")) {
              result.explicitW = img.width();
              result.explicitH = img.height();
            } else {
              result.naturalW = img.width();
              result.naturalH = img.height();
            }
          }
        }
      }
      return result;
    };
    const Sizes initial = sizes();
    QVERIFY(initial.formulaW > 0 && initial.formulaH > 0);
    QCOMPARE(initial.naturalW, 100.0);
    QCOMPARE(initial.naturalH, 50.0);
    QCOMPARE(initial.explicitW, 40.0);
    QCOMPARE(initial.explicitH, 20.0);

    QAction *grow = nullptr;
    QAction *resetZoom = nullptr;
    for (QAction *action : editor.findChildren<QAction *>()) {
      if (action->text() == QStringLiteral("放大"))
        grow = action;
      else if (action->text() == QStringLiteral("恢复默认大小"))
        resetZoom = action;
    }
    QVERIFY(grow && resetZoom);
    grow->trigger();
    QApplication::processEvents();
    const double factor = ZoomMeta::factor(doc);
    QVERIFY(factor > 1.0);
    const Sizes zoomed = sizes();
    auto approxEqual = [](double actual, double expected) {
      return qAbs(actual - expected) <= qMax(0.05, expected * 0.01);
    };
    QVERIFY(approxEqual(zoomed.formulaW, initial.formulaW * factor));
    QVERIFY(approxEqual(zoomed.formulaH, initial.formulaH * factor));
    QVERIFY(approxEqual(zoomed.naturalW, initial.naturalW * factor));
    QVERIFY(approxEqual(zoomed.naturalH, initial.naturalH * factor));
    QVERIFY(approxEqual(zoomed.explicitW, initial.explicitW * factor));
    QVERIFY(approxEqual(zoomed.explicitH, initial.explicitH * factor));

    resetZoom->trigger();
    QApplication::processEvents();
    const Sizes restored = sizes();
    QVERIFY(approxEqual(restored.formulaW, initial.formulaW));
    QVERIFY(approxEqual(restored.formulaH, initial.formulaH));
    QVERIFY(approxEqual(restored.naturalW, initial.naturalW));
    QVERIFY(approxEqual(restored.naturalH, initial.naturalH));
    QVERIFY(approxEqual(restored.explicitW, initial.explicitW));
    QVERIFY(approxEqual(restored.explicitH, initial.explicitH));
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);
  }

  void editorExternalPreviewRendersDeferredAndCancels() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).filePath("notes");
    QVERIFY(QDir().mkpath(root));
    FormulaRenderGate gate;
    Editor editor;
    editor.resize(900, 600);
    editor.show();
    QApplication::processEvents();
    editor.setSourceMode(true);

    // The initial preview never waits for the worker pool: it shows the
    // readable text with literal formula sources immediately, then replaces
    // them with formula images once the queued results arrive.
    const QString markdown =
        QStringLiteral("# 标题\n\n正文 $gated_init_a$ 与 $gated_init_b$\n");
    editor.loadExternal(markdown, root);
    editor.setSourceMode(false);
    QTextDocument *doc = richDocumentOf(editor);
    QVERIFY(doc);
    QCOMPARE(countFormulaImages(doc), 0);
    QVERIFY(doc->toPlainText().contains(QStringLiteral("$gated_init_a$")));
    QVERIFY(doc->toPlainText().contains(QStringLiteral("$gated_init_b$")));
    QTRY_COMPARE_WITH_TIMEOUT(countFormulaImages(doc), 2, 5000);
    QVERIFY(!doc->toPlainText().contains(QStringLiteral("$gated_init_a$")));
    QVERIFY(!doc->toPlainText().contains(QStringLiteral("$gated_init_b$")));
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);

    // Leaving the preview cancels pending work; returning starts a fresh
    // render and completes for the same document.
    editor.loadExternal(QStringLiteral("返回 $gated_return$\n"), root);
    editor.setSourceMode(false);
    QCOMPARE(countFormulaImages(richDocumentOf(editor)), 0);
    editor.setSourceMode(true);
    QVERIFY(editor.isSourceMode());
    QTest::qWait(30);
    QApplication::processEvents();
    QCOMPARE(countFormulaImages(richDocumentOf(editor)), 0);
    editor.setSourceMode(false);
    QTRY_COMPARE_WITH_TIMEOUT(countFormulaImages(richDocumentOf(editor)), 1,
                              5000);

    // Loading another external document while a gated formula is pending
    // cancels the old batch and never applies its stale result.
    const QString cancelSource = QStringLiteral("gated_cancel_slow");
    gate.block(cancelSource);
    editor.loadExternal(QStringLiteral("慢 $") + cancelSource + QStringLiteral("$\n"),
                        root);
    editor.setSourceMode(false);
    QTRY_VERIFY_WITH_TIMEOUT(gate.isActive(cancelSource), 5000);
    QCOMPARE(countFormulaImages(richDocumentOf(editor)), 0);
    editor.loadExternal(QStringLiteral("plain text only\n"), root);
    QVERIFY(editor.isExternalMode());
    QVERIFY(editor.isSourceMode());
    QTRY_VERIFY_WITH_TIMEOUT(!gate.isActive(cancelSource), 5000);
    QApplication::processEvents();
    QCOMPARE(countFormulaImages(richDocumentOf(editor)), 0);
    editor.setSourceMode(false);
    QCOMPARE(richDocumentOf(editor)->toPlainText(),
             QStringLiteral("plain text only"));

    // A formula interrupted by the per-formula time limit falls back to its
    // literal source while another formula in the same preview still renders.
    // The gate blocks the slow job independently of CPU speed; the fast job
    // returns the fixed test SVG immediately.
    FormulaTimeLimitScope limit(100);
    const QString timeoutSource = QStringLiteral("gated_timeout_slow");
    const QString fastSource = QStringLiteral("gated_timeout_fast");
    gate.block(timeoutSource);
    const QString timedMarkdown = QStringLiteral("慢 $") + timeoutSource +
                                  QStringLiteral("$ 与快 $") + fastSource +
                                  QStringLiteral("$\n");
    editor.loadExternal(timedMarkdown, root);
    editor.setSourceMode(false);
    QVERIFY(gate.waitUntilInterrupted(timeoutSource, 5000));
    QTextDocument *timeoutDoc = richDocumentOf(editor);
    QTRY_COMPARE_WITH_TIMEOUT(countFormulaImages(timeoutDoc), 1, 5000);
    QVERIFY(timeoutDoc->toPlainText().contains(
        QStringLiteral("$") + timeoutSource + QStringLiteral("$")));
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), timedMarkdown);
  }

  void externalPreviewFormulaProgressUsesInWindowOverlay() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).filePath("notes");
    QVERIFY(QDir().mkpath(root));
    FormulaRenderGate gate;
    Editor editor;
    editor.resize(900, 600);
    editor.show();
    QCoreApplication::processEvents();

    const QString slow = QStringLiteral("gated_overlay_slow");
    gate.block(slow);
    QString markdown = QStringLiteral("慢 $") + slow + QStringLiteral("$\n\n");
    for (int i = 0; i < 5; ++i)
      markdown += QStringLiteral("快 %1：$gated_overlay_fast_%2$\n\n")
                      .arg(i)
                      .arg(i);
    // Give the preview enough height to scroll while the overlay stays up.
    for (int i = 0; i < 40; ++i)
      markdown += QStringLiteral("填充段落 %1。\n\n").arg(i);
    editor.loadExternal(markdown, root);
    editor.setSourceMode(false);
    QCoreApplication::processEvents();
    QVERIFY(gate.waitUntilActive(slow, 5000));

    QWidget *overlay =
        editor.findChild<QWidget *>(QStringLiteral("formulaProgressOverlay"));
    QVERIFY(overlay);
    QTRY_VERIFY_WITH_TIMEOUT(overlay->isVisible(), 5000);
    QTest::qWait(100);
    QCoreApplication::processEvents();
    QVERIFY(!overlay->isWindow());
    WritingPage *page = writingPageOf(editor);
    QWidget *viewport = page->viewport();
    // The overlay is parented to the scroll area, not the scrolling viewport.
    QCOMPARE(overlay->parentWidget(), static_cast<QWidget *>(page));
    QVERIFY(overlay->testAttribute(Qt::WA_ShowWithoutActivating));
    QCOMPARE(overlay->focusPolicy(), Qt::NoFocus);
    QWidget *cancelWidget =
        overlay->findChild<QWidget *>(QStringLiteral("formulaProgressCancel"));
    QVERIFY(cancelWidget);
    QCOMPARE(cancelWidget->focusPolicy(), Qt::NoFocus);
    const auto checkAnchored = [&] {
      const QRect viewportRect(viewport->mapTo(page, QPoint(0, 0)),
                               viewport->size());
      const QRect geometry = overlay->geometry();
      QVERIFY(overlay->width() <= viewport->width());
      QVERIFY(geometry.left() >= viewportRect.left());
      QVERIFY(geometry.top() >= viewportRect.top());
      QVERIFY(geometry.right() <= viewportRect.right());
      QVERIFY(geometry.bottom() <= viewportRect.bottom());
      QVERIFY(viewportRect.right() - geometry.right() <= 20);
      QVERIFY(viewportRect.bottom() - geometry.bottom() <= 18);
    };
    checkAnchored();

    QScrollBar *scroll = page->verticalScrollBar();
    QVERIFY(scroll);
    QVERIFY(scroll->maximum() > 100);
    const QRect anchoredBeforeScroll = overlay->geometry();
    scroll->setValue(qMin(scroll->maximum(), 120));
    QCoreApplication::processEvents();
    QCOMPARE(overlay->geometry(), anchoredBeforeScroll);
    checkAnchored();

    editor.resize(720, 460);
    QCoreApplication::processEvents();
    checkAnchored();

    QPointer<QWidget> guard(overlay);
    auto *cancel = qobject_cast<QToolButton *>(cancelWidget);
    QVERIFY(cancel);
    cancel->click();
    QCoreApplication::processEvents();
    QVERIFY(gate.waitUntilInterrupted(slow, 5000));
    QTRY_VERIFY_WITH_TIMEOUT(!guard || !guard->isVisible(), 5000);
  }

  void externalPreviewRendersIncrementalFormulaChunks() {
    Editor editor;
    editor.resize(900, 600);
    editor.show();
    QApplication::processEvents();

    constexpr int kFormulaCount = 13; // More than one render chunk (12).
    QString markdown;
    for (int i = 0; i < kFormulaCount; ++i)
      markdown += QStringLiteral("第 %1 项：$x_{%2} + %3$\n\n")
                      .arg(i + 1)
                      .arg(i + 1)
                      .arg(i + 1);
    editor.loadExternal(markdown, QString());
    editor.setSourceMode(false);
    QApplication::processEvents();
    QTextDocument *doc = richDocumentOf(editor);
    QVERIFY(doc);
    QTRY_VERIFY_WITH_TIMEOUT(countFormulaImages(doc) == kFormulaCount, 8000);
    QVERIFY(!doc->toPlainText().contains(QLatin1Char('$')));
  }

  void externalPreviewRendersFormulasNearViewportOnDemand() {
    Editor editor;
    editor.resize(900, 520);
    editor.show();
    QCoreApplication::processEvents();

    constexpr int kFormulaCount = 200;
    QString markdown;
    for (int i = 0; i < kFormulaCount; ++i)
      markdown += QStringLiteral("第 %1 段：$x_{%2}$\n\n").arg(i + 1).arg(i + 1);
    editor.loadExternal(markdown, QString());
    editor.setSourceMode(false);
    QCoreApplication::processEvents();
    QTextDocument *doc = richDocumentOf(editor);
    QVERIFY(doc);

    // Opening a long document must not eagerly render every offscreen formula.
    QTRY_VERIFY_WITH_TIMEOUT(countFormulaImages(doc) >= 2, 8000);
    QTest::qWait(250);
    QApplication::processEvents();
    const int topImages = countFormulaImages(doc);
    QVERIFY(topImages >= 2);
    QVERIFY(topImages < kFormulaCount / 2);

    // Scrolling the preview to the end schedules the formulas now near the
    // viewport instead of requiring a full-document render first.
    QScrollBar *scroll = writingPageOf(editor)->verticalScrollBar();
    scroll->setValue(scroll->maximum());
    QTRY_VERIFY_WITH_TIMEOUT(countFormulaImages(doc) > topImages, 8000);
    QVERIFY(countFormulaImages(doc) < kFormulaCount);
    QTextBlock lastBlock = doc->lastBlock();
    bool sawBottomFormula = false;
    for (QTextBlock block = lastBlock; block.isValid(); block = block.previous()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat cf = it.fragment().charFormat();
        if (cf.isImageFormat() &&
            cf.toImageFormat().name().startsWith(
                QLatin1String("guidance-formula-"))) {
          sawBottomFormula = true;
          break;
        }
      }
      if (sawBottomFormula || block.blockNumber() < kFormulaCount - 6)
        break;
    }
    QVERIFY(sawBottomFormula);
  }

  void externalPreviewRendersNewlyVisibleFormulasAfterResize() {
    Editor editor;
    editor.resize(900, 260);
    editor.show();
    QCoreApplication::processEvents();

    constexpr int kFormulaCount = 120;
    QString markdown;
    for (int i = 0; i < kFormulaCount; ++i)
      markdown += QStringLiteral("第 %1 段：$x_{%2}$\n\n").arg(i + 1).arg(i + 1);
    editor.loadExternal(markdown, QString());
    editor.setSourceMode(false);
    QCoreApplication::processEvents();
    QTextDocument *doc = richDocumentOf(editor);
    QVERIFY(doc);
    QTRY_VERIFY_WITH_TIMEOUT(countFormulaImages(doc) >= 2, 8000);
    QTest::qWait(300);
    QApplication::processEvents();
    const int topImages = countFormulaImages(doc);
    QVERIFY(topImages >= 2);
    QVERIFY(topImages < kFormulaCount / 2);

    editor.resize(900, 900);
    QCoreApplication::processEvents();
    QTRY_VERIFY_WITH_TIMEOUT(countFormulaImages(doc) > topImages, 8000);
  }

  void externalPreviewFormulaPatchKeepsLongDocumentScrollStable() {
    FormulaRenderGate gate;
    gate.setSvgSize(2000, 16000);
    const QString slow = QStringLiteral("gated_scroll_long_document");
    gate.block(slow);

    QString fillerChunk = QStringLiteral(
        "这是用于撑开长文档的普通正文段落，不包含任何公式标记。"
        "这段文字用来确保文档长度超过 Qt 懒布局首先处理的范围。");
    fillerChunk = fillerChunk.repeated(18);
    QString markdown;
    for (int i = 0; i < 120; ++i) {
      if (i == 60)
        markdown += QStringLiteral("第 60 段目标 $$") + slow +
                    QStringLiteral("$$ 之后的正文。\n\n");
      else
        markdown += QStringLiteral("第 %1 段 %2\n\n").arg(i).arg(fillerChunk);
    }
    QVERIFY(markdown.size() > 100000);

    Editor editor;
    editor.resize(900, 520);
    editor.show();
    QCoreApplication::processEvents();
    editor.setSourceMode(true);
    editor.loadExternal(markdown, QString());
    editor.setSourceMode(false);
    QCoreApplication::processEvents();
    QTest::qWait(50);
    QCoreApplication::processEvents();

    QTextDocument *doc = richDocumentOf(editor);
    QVERIFY(doc);
    WritingPage *page = writingPageOf(editor);
    QVERIFY(page);
    QScrollBar *bar = page->verticalScrollBar();
    QVERIFY(bar);
    QVERIFY(bar->maximum() > 1000);
    QVERIFY2(doc->toPlainText().contains(slow),
             qPrintable(doc->toPlainText().left(240)));

    QTextBlock targetBlock;
    for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
      if (block.text().contains(slow)) {
        targetBlock = block;
        break;
      }
    }
    QVERIFY(targetBlock.isValid());
    const qreal targetTop =
        doc->documentLayout()->blockBoundingRect(targetBlock).top();
    const int scrollBefore =
        qBound(0, qRound(targetTop) - 120, bar->maximum());
    bar->setValue(scrollBefore);
    QCoreApplication::processEvents();
    QVERIFY(scrollBefore > 1000);
    QTRY_VERIFY_WITH_TIMEOUT(gate.isActive(slow), 5000);

    const QTextCursor topBefore = page->cursorForPosition(QPoint(0, 0));
    const int topBlockBefore = topBefore.block().blockNumber();
    const int topPositionBefore = topBefore.position();
    const int rangeMaxBefore = bar->maximum();
    int minRangeMax = rangeMaxBefore;
    int minValue = bar->value();
    QObject::connect(bar, &QScrollBar::rangeChanged, &editor,
                     [&](int, int maxValue) {
                       minRangeMax = qMin(minRangeMax, maxValue);
                     });
    QObject::connect(bar, &QScrollBar::valueChanged, &editor,
                     [&](int value) { minValue = qMin(minValue, value); });

    gate.releaseSuccess(slow);
    QTRY_VERIFY_WITH_TIMEOUT(countFormulaImages(doc) >= 1, 5000);
    QCoreApplication::processEvents();

    // The formula sits below the viewport anchor and only grows downward:
    // patching it must neither collapse the scroll range nor clamp the value.
    QVERIFY2(minRangeMax >= rangeMaxBefore - 2,
             qPrintable(QStringLiteral("range maximum dropped from %1 to %2")
                            .arg(rangeMaxBefore)
                            .arg(minRangeMax)));
    QVERIFY2(minValue >= scrollBefore - 2,
             qPrintable(QStringLiteral("scroll value dropped from %1 to %2")
                            .arg(scrollBefore)
                            .arg(minValue)));
    QVERIFY2(qAbs(bar->value() - scrollBefore) <= 2,
             qPrintable(QStringLiteral("scroll value moved from %1 to %2")
                            .arg(scrollBefore)
                            .arg(bar->value())));
    const QTextCursor topAfter = page->cursorForPosition(QPoint(0, 0));
    QCOMPARE(topAfter.block().blockNumber(), topBlockBefore);
    QCOMPARE(topAfter.position(), topPositionBefore);
  }

  void externalPreviewFormulaPatchAnchorsWithinTopParagraph() {
    FormulaRenderGate gate;
    gate.setSvgSize(2000, 12000);
    const QString slow = QStringLiteral("gated_inline_paragraph_anchor");
    gate.block(slow);
    QString markdown = QStringLiteral("段首 $") + slow + QStringLiteral("$ ");
    for (int i = 0; i < 60; ++i)
      markdown += QStringLiteral("这是用于填满同一段落的连续正文文字，滚动后顶部仍然属于这个段落。");
    markdown += QLatin1Char('\n');

    Editor editor;
    editor.resize(900, 420);
    editor.show();
    QCoreApplication::processEvents();
    editor.setSourceMode(true);
    editor.loadExternal(markdown, QString());
    editor.setSourceMode(false);
    QCoreApplication::processEvents();

    QTextDocument *doc = richDocumentOf(editor);
    QVERIFY(doc);
    WritingPage *page = writingPageOf(editor);
    QVERIFY(page);
    QScrollBar *bar = page->verticalScrollBar();
    QVERIFY(bar);
    QVERIFY2(doc->toPlainText().contains(slow),
             qPrintable(doc->toPlainText().left(240)));
    QVERIFY(bar->maximum() > 120);
    QTRY_VERIFY_WITH_TIMEOUT(gate.isActive(slow), 5000);

    const int scrollBefore = qMin(180, bar->maximum());
    bar->setValue(scrollBefore);
    QCoreApplication::processEvents();
    const QTextCursor anchor = page->cursorForPosition(QPoint(0, 0));
    QVERIFY(anchor.block().isValid());
    const int topBefore = page->cursorRect(anchor).top();
    const int anchorPositionBefore = anchor.position();
    const QString anchorText = doc->toPlainText().mid(anchorPositionBefore, 12);

    gate.releaseSuccess(slow);
    QTRY_VERIFY_WITH_TIMEOUT(countFormulaImages(doc) >= 1, 5000);
    QCoreApplication::processEvents();

    // The tracked cursor follows the shorter image text while keeping the
    // same anchored line content in view.
    QVERIFY(anchor.position() < anchorPositionBefore);
    QCOMPARE(doc->toPlainText().mid(anchor.position(), 12), anchorText);
    // The formula grows inside the same long paragraph above the anchored
    // line; block-top anchoring would leave the scrollbar untouched and push
    // the readable line down.
    const int topAfter = page->cursorRect(anchor).top();
    QVERIFY2(qAbs(topAfter - topBefore) <= 2,
             qPrintable(QStringLiteral("anchored line moved from y=%1 to y=%2 "
                                       "(scroll %3 -> %4)")
                            .arg(topBefore)
                            .arg(topAfter)
                            .arg(scrollBefore)
                            .arg(bar->value())));
    QVERIFY(bar->value() > scrollBefore);
  }

  void externalPreviewDeferredMultilineFormulaRendersOnce() {
    FormulaRenderGate gate;
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11.0);
    const QString markdown = QStringLiteral(
        "行内 $x+y$。\n\n"
        "$$\n"
        "a = \\frac{b}{c}\n"
        "\\quad\\Longrightarrow\\quad d\n"
        "$$\n\n"
        "$$\n"
        "u = v\n"
        "w = z\n"
        "p = q\n"
        "$$\n\n"
        "\\[\n"
        "r = s\n"
        "t = u\n"
        "\\]\n");
    QTextDocument doc;
    ExternalPreviewStats stats;
    QList<QPair<QString, bool>> pending;
    buildExternalMarkdownPreviewDeferred(
        &doc, markdown, QString(), font, QColor(Qt::black), QBrush(Qt::gray),
        &stats, &pending);
    QCOMPARE(stats.formulaCount, 4);
    QCOMPARE(stats.renderedFormulaCount, 0);
    QCOMPARE(pending.size(), 4);

    int markerFragments = 0;
    QSet<int> markedSpans;
    for (QTextBlock block = doc.begin(); block.isValid(); block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat format = it.fragment().charFormat();
        if (!format.hasProperty(PreviewMeta::FormulaSpan))
          continue;
        ++markerFragments;
        markedSpans.insert(format.property(PreviewMeta::FormulaSpan).toInt());
      }
    }
    // Each logical formula keeps exactly one marker fragment while waiting
    // for its asynchronous render result.
    QCOMPARE(markerFragments, 4);
    QCOMPARE(markedSpans.size(), 4);
    QVERIFY(doc.toPlainText().contains(QStringLiteral(
        "$$a = \\frac{b}{c} \\quad\\Longrightarrow\\quad d$$")));
    const int blockCountBefore = doc.blockCount();

    const QVector<QString> svgs = FormulaRenderer::renderBatch(pending);
    QHash<int, QString> rendered;
    for (int i = 0; i < svgs.size(); ++i) {
      QVERIFY(!svgs.at(i).isEmpty());
      rendered.insert(i, svgs.at(i));
    }
    ExternalPreviewFormulaState state;
    bool touchedTable = false;
    QVERIFY(applyExternalPreviewFormulaResults(
        &doc, font, QColor(Qt::black), 1.0, 1.0, pending, rendered, &state,
        &stats, &touchedTable));
    QVERIFY(!touchedTable);
    QCOMPARE(countFormulaImages(&doc), 4);
    QCOMPARE(stats.renderedFormulaCount, stats.formulaCount);
    QCOMPARE(doc.blockCount(), blockCountBefore);
    for (QTextBlock block = doc.begin(); block.isValid(); block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        QVERIFY(!it.fragment().charFormat().hasProperty(
            PreviewMeta::FormulaSpan));
      }
    }
    const QList<FormulaImageSnapshot> images = formulaImageSnapshots(&doc);
    QCOMPARE(images.size(), 4);
    int multilineSources = 0;
    for (const FormulaImageSnapshot &image : images) {
      if (image.source.contains(QLatin1Char('\n')))
        ++multilineSources;
    }
    QCOMPARE(multilineSources, 3);

    // A multiline formula inside a Markdown table cell becomes a single
    // placeholder token before table parsing, so it must also apply once.
    const QString tableMarkdown = QStringLiteral(
        "| 项目 | 公式 |\n"
        "| --- | --- |\n"
        "| A | $$\n"
        "line1\n"
        "line2\n"
        "$$ |\n");
    QTextDocument tableDoc;
    ExternalPreviewStats tableStats;
    QList<QPair<QString, bool>> tablePending;
    buildExternalMarkdownPreviewDeferred(
        &tableDoc, tableMarkdown, QString(), font, QColor(Qt::black),
        QBrush(Qt::gray), &tableStats, &tablePending);
    const QList<QTextTable *> tables = Markdown::tables(&tableDoc);
    QCOMPARE(tables.size(), 1);
    QVERIFY(tables.first()
                ->format()
                .property(PreviewMeta::FormulaTablePending)
                .toBool());
    QCOMPARE(tablePending.size(), 1);
    const QVector<QString> tableSvgs =
        FormulaRenderer::renderBatch(tablePending);
    QCOMPARE(tableSvgs.size(), 1);
    QVERIFY(!tableSvgs.first().isEmpty());
    QHash<int, QString> tableRendered;
    tableRendered.insert(0, tableSvgs.first());
    ExternalPreviewFormulaState tableState;
    bool formulaTableTouched = false;
    QVERIFY(applyExternalPreviewFormulaResults(
        &tableDoc, font, QColor(Qt::black), 1.0, 1.0, tablePending,
        tableRendered, &tableState, &tableStats, &formulaTableTouched));
    QVERIFY(formulaTableTouched);
    QCOMPARE(countFormulaImages(&tableDoc), 1);
    QCOMPARE(tableStats.renderedFormulaCount, 1);
    QVERIFY(tables.first()
                ->format()
                .property(PreviewMeta::FormulaTable)
                .toBool());

    // Failed/timed-out multiline formulas fall back to one readable literal
    // run without leaving pending markers or duplicating images.
    const QString failedMarkdown = QStringLiteral("$$\nline1\nline2\n$$\n");
    QTextDocument failedDoc;
    ExternalPreviewStats failedStats;
    QList<QPair<QString, bool>> failedPending;
    buildExternalMarkdownPreviewDeferred(
        &failedDoc, failedMarkdown, QString(), font, QColor(Qt::black),
        QBrush(Qt::gray), &failedStats, &failedPending);
    QCOMPARE(failedPending.size(), 1);
    QHash<int, QString> failedResult;
    failedResult.insert(0, QString());
    ExternalPreviewFormulaState failedState;
    bool failedTouchedTable = false;
    QVERIFY(!applyExternalPreviewFormulaResults(
        &failedDoc, font, QColor(Qt::black), 1.0, 1.0, failedPending,
        failedResult, &failedState, &failedStats, &failedTouchedTable));
    QCOMPARE(countFormulaImages(&failedDoc), 0);
    QCOMPARE(failedStats.renderedFormulaCount, 0);
    QVERIFY(failedDoc.toPlainText().contains(QStringLiteral("$$line1 line2$$")));
    for (QTextBlock block = failedDoc.begin(); block.isValid();
         block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        QVERIFY(!it.fragment().charFormat().hasProperty(
            PreviewMeta::FormulaSpan));
      }
    }
    QVERIFY(!applyExternalPreviewFormulaResults(
        &failedDoc, font, QColor(Qt::black), 1.0, 1.0, failedPending,
        failedResult, &failedState, &failedStats, &failedTouchedTable));
  }

  void externalPreviewFormulaApplyMergesSplitMarkers() {
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11.0);
    QTextDocument doc;
    QTextCursor edit(&doc);
    edit.insertText(QStringLiteral("前文 "));
    QTextCharFormat marker;
    marker.setProperty(PreviewMeta::FormulaSpan, 7);
    marker.setProperty(PreviewMeta::FormulaRequest, 0);
    marker.setProperty(PreviewMeta::FormulaStandalone, true);
    marker.setProperty(PreviewMeta::SourceStart, 0);
    marker.setProperty(PreviewMeta::SourceEnd, 8);
    edit.insertText(QStringLiteral("line1"), marker);
    edit.insertBlock();
    edit.insertText(QStringLiteral("line2"), marker);
    edit.insertBlock();
    edit.insertBlock();
    edit.insertText(QStringLiteral("line3"), marker);
    edit.insertText(QStringLiteral(" 后文"), QTextCharFormat());
    QVERIFY(doc.blockCount() >= 4);

    const QList<QPair<QString, bool>> requests{
        {QStringLiteral("a+b"), true}};
    QHash<int, QString> rendered;
    rendered.insert(0, QStringLiteral(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2000\" "
        "height=\"1000\" viewBox=\"0 0 2000 1000\"><rect width=\"2000\" "
        "height=\"1000\" fill=\"#202020\"/></svg>"));
    ExternalPreviewFormulaState state;
    ExternalPreviewStats stats;
    bool touchedTable = false;
    QVERIFY(applyExternalPreviewFormulaResults(
        &doc, font, QColor(Qt::black), 1.0, 1.0, requests, rendered, &state,
        &stats, &touchedTable));
    QVERIFY(!touchedTable);
    QCOMPARE(countFormulaImages(&doc), 1);
    QCOMPARE(stats.renderedFormulaCount, 1);
    QVERIFY(doc.toPlainText().contains(QStringLiteral("前文 ")));
    QVERIFY(doc.toPlainText().contains(QStringLiteral(" 后文")));
    QVERIFY(!doc.toPlainText().contains(QStringLiteral("line1")));
    QVERIFY(!doc.toPlainText().contains(QStringLiteral("line2")));
    QVERIFY(!doc.toPlainText().contains(QStringLiteral("line3")));
    const QList<FormulaImageSnapshot> images = formulaImageSnapshots(&doc);
    QCOMPARE(images.size(), 1);
    QCOMPARE(images.first().source, QStringLiteral("a+b"));
  }

  void editorExternalPreviewMultilineFormulaRendersOnce() {
    FormulaRenderGate gate;
    const QString formulaSource =
        QStringLiteral("gated_multiline_formula\n+ second_line");
    gate.block(formulaSource);
    const QString markdown =
        QStringLiteral("## 多行公式\n\n$$\n") + formulaSource +
        QStringLiteral("\n$$\n\n后文\n");

    Editor editor;
    editor.resize(900, 600);
    editor.show();
    QCoreApplication::processEvents();
    editor.setSourceMode(true);
    editor.loadExternal(markdown, QString());
    editor.setSourceMode(false);
    QCoreApplication::processEvents();

    QTextDocument *doc = richDocumentOf(editor);
    QVERIFY(doc);
    QTRY_VERIFY_WITH_TIMEOUT(gate.isActive(formulaSource), 5000);
    QCOMPARE(countFormulaImages(doc), 0);
    QVERIFY2(doc->toPlainText().contains(QStringLiteral(
                 "$$gated_multiline_formula + second_line$$")),
             qPrintable(doc->toPlainText()));

    gate.releaseSuccess(formulaSource);
    QTRY_COMPARE_WITH_TIMEOUT(countFormulaImages(doc), 1, 5000);
    QVERIFY(!doc->toPlainText().contains(
        QStringLiteral("gated_multiline_formula")));
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);
  }

  void externalPreviewAcceptsSpacedAndLatexMathDelimiters() {
    const QString markdown = QStringLiteral(
        "行内 $ a + b $ 与 \\( c = d \\)。\n\n"
        "\\[\n  e = f\n  \\\\[2pt] g\n\\]\n\n"
        "`$ not math $` 与 \\$escaped\\$。\n");
    QTextDocument doc;
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11.0);
    ExternalPreviewStats stats;
    buildExternalMarkdownPreview(&doc, markdown, QString(), font, QColor(Qt::black),
                                 QBrush(Qt::gray), &stats);
    QVERIFY(!stats.formulaLimitReached);
    QCOMPARE(stats.formulaCount, 3);
    QCOMPARE(stats.renderedFormulaCount, 3);
    QCOMPARE(countFormulaImages(&doc), 3);
    QVERIFY(!doc.toPlainText().contains(QStringLiteral("$ a + b $")));
    QVERIFY(!doc.toPlainText().contains(QStringLiteral("\\( c = d \\)")));
    QVERIFY(!doc.toPlainText().contains(QStringLiteral("e = f")));
    QVERIFY(doc.toPlainText().contains(QStringLiteral("`$ not math $`")) ||
            doc.toPlainText().contains(QStringLiteral("$ not math $")));
    QVERIFY(doc.toPlainText().contains(QStringLiteral("$escaped$")));
  }

  void externalPreviewRendersManyFormulasWithoutTruncation() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString root = QDir(dir.path()).filePath("notes");
    QVERIFY(QDir().mkpath(dataDir));
    QVERIFY(QDir().mkpath(root));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;

    QString markdown;
    constexpr int kParagraphs = 420;
    constexpr int kDisplayFormulas = 23;
    for (int i = 0; i < kParagraphs; ++i) {
      markdown += QStringLiteral(
                      "第 %1 段：$v_i + R_%2 = %3$，重复 $v_i$。\n\n")
                      .arg(i)
                      .arg(i % 9 + 1)
                      .arg(i + 1);
    }
    for (int i = 0; i < kDisplayFormulas; ++i) {
      markdown += QStringLiteral("$$\n\\frac{a_%1}{b_%1} = c_%1\n$$\n\n")
                      .arg(i + 1);
    }
    const int expected = kParagraphs * 2 + kDisplayFormulas;
    QTextDocument doc;
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11);
    QElapsedTimer timer;
    timer.start();
    ExternalPreviewStats stats;
    buildExternalMarkdownPreview(&doc, markdown, root, font, QColor(Qt::black),
                                 QBrush(Qt::gray), &stats);
    const qint64 elapsedMs = timer.elapsed();
    QVERIFY(!stats.formulaLimitReached);
    QCOMPARE(stats.formulaCount, expected);
    QCOMPARE(stats.renderedFormulaCount, expected);
    int formulaImages = 0;
    for (QTextBlock block = doc.begin(); block.isValid(); block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat cf = it.fragment().charFormat();
        if (!cf.isImageFormat())
          continue;
        const QString name = cf.toImageFormat().name();
        if (name.startsWith(QLatin1String("guidance-formula-")))
          ++formulaImages;
      }
    }
    QCOMPARE(formulaImages, expected);
    QVERIFY(!doc.toPlainText().contains(QLatin1Char('$')));
    QVERIFY2(elapsedMs < 30000,
             qPrintable(QStringLiteral("preview took %1 ms").arg(elapsedMs)));
  }

  void externalPreviewBoundsPathologicalMathAndHugeFormulas() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).filePath("notes");
    QVERIFY(QDir().mkpath(root));
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11);

    const QString pathological = QStringLiteral("\\( a ").repeated(60000) +
                                 QStringLiteral("\n\n正常 $x$\n");
    QTextDocument boundedDoc;
    QElapsedTimer timer;
    timer.start();
    ExternalPreviewStats boundedStats;
    buildExternalMarkdownPreview(&boundedDoc, pathological, root, font,
                                 QColor(Qt::black), QBrush(Qt::gray),
                                 &boundedStats);
    QVERIFY(boundedStats.formulaLimitReached);
    QVERIFY(timer.elapsed() < 5000);
    QVERIFY(boundedDoc.toPlainText().contains(QStringLiteral("( a")));
    QVERIFY(boundedDoc.toPlainText().contains(QStringLiteral("$x$")));
    QCOMPARE(boundedStats.renderedFormulaCount, 0);

    const QString hugeFormula = QStringLiteral(
        "正常\n\n$$\\rule{10em}{100000em}$$\n\n行内 $y$\n");
    QTextDocument hugeDoc;
    ExternalPreviewStats hugeStats;
    buildExternalMarkdownPreview(&hugeDoc, hugeFormula, root, font,
                                 QColor(Qt::black), QBrush(Qt::gray),
                                 &hugeStats);
    QCOMPARE(hugeStats.formulaCount, 2);
    QVERIFY(hugeStats.renderedFormulaCount < hugeStats.formulaCount);
    QVERIFY(hugeDoc.toPlainText().contains(
        QStringLiteral("\\rule{10em}{100000em}")));
  }

  void externalPreviewBoundsInlineMathLineScan() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).filePath("notes");
    QVERIFY(QDir().mkpath(root));
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11);

    // 5000 inline formulas followed by a long tail on one line. Without a
    // cached line end every formula start rescans the tail (O(n^2)).
    QString markdown;
    markdown.reserve(12 * 1024 * 1024 + 30000);
    for (int i = 0; i < 5000; ++i)
      markdown += QStringLiteral("$a$ ");
    markdown += QString(12 * 1024 * 1024, QLatin1Char('x'));
    markdown += QLatin1Char('\n');
    QTextDocument doc;
    ExternalPreviewStats stats;
    QList<QPair<QString, bool>> pending;
    QElapsedTimer timer;
    timer.start();
    buildExternalMarkdownPreviewDeferred(&doc, markdown, root, font,
                                         QColor(Qt::black), QBrush(Qt::gray),
                                         &stats, &pending);
    const qint64 elapsedMs = timer.elapsed();
    QCOMPARE(stats.formulaCount, 5000);
    QVERIFY(!stats.formulaLimitReached);
    QCOMPARE(pending.size(), 1);
    QVERIFY2(elapsedMs < 1000,
             qPrintable(QStringLiteral("inline math scan took %1 ms")
                            .arg(elapsedMs)));
  }

  void externalPreviewIsolatesFormulaState() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir(dir.path()).filePath("notes");
    QVERIFY(QDir().mkpath(root));
    QFont font(QStringLiteral("Arial"));
    font.setPointSizeF(11);

    // Both formulas run in one batch on the same worker engine. A macro
    // definition whose expansion cannot be rasterized must not make the
    // second formula fail (with the shared-state leak it would expand to the
    // oversized rule and be dropped; isolated, \lea is simply undefined).
    const QString markdown = QStringLiteral(
        "定义 $\\def\\lea{\\rule{100em}{100000em}}x$ 与使用 $\\lea$\n");
    QTextDocument doc;
    ExternalPreviewStats stats;
    buildExternalMarkdownPreview(&doc, markdown, root, font, QColor(Qt::black),
                                 QBrush(Qt::gray), &stats);
    QCOMPARE(stats.formulaCount, 2);
    QCOMPARE(stats.renderedFormulaCount, 2);
    int formulaImages = 0;
    for (QTextBlock block = doc.begin(); block.isValid(); block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat cf = it.fragment().charFormat();
        if (cf.isImageFormat() &&
            cf.toImageFormat().name().startsWith(
                QLatin1String("guidance-formula-")))
          ++formulaImages;
      }
    }
    QCOMPARE(formulaImages, 2);
    QVERIFY(!doc.toPlainText().contains(QStringLiteral("$\\lea$")));

    // Direct renderer calls exercise the same worker engine without the
    // preview batch glue: after defining a macro in one formula, using it in
    // the next formula must render as an undefined macro (MathJax's
    // noundefined package paints it red), not as the definition body.
    const QString defined = FormulaRenderer::renderSvg(
        QStringLiteral("\\def\\leak{X}\\leak"), false);
    QVERIFY(!defined.isEmpty());
    QVERIFY(!defined.contains(QLatin1String("fill=\"red\"")));
    const QString undefinedUse =
        FormulaRenderer::renderSvg(QStringLiteral("\\leak"), false);
    QVERIFY(!undefinedUse.isEmpty());
    QVERIFY(undefinedUse.contains(QLatin1String("fill=\"red\"")));

    const QString definedNew = FormulaRenderer::renderSvg(
        QStringLiteral("\\newcommand{\\leakb}{Y}\\leakb"), false);
    QVERIFY(!definedNew.isEmpty());
    QVERIFY(!definedNew.contains(QLatin1String("fill=\"red\"")));
    const QString undefinedNewUse =
        FormulaRenderer::renderSvg(QStringLiteral("\\leakb"), false);
    QVERIFY(!undefinedNewUse.isEmpty());
    QVERIFY(undefinedNewUse.contains(QLatin1String("fill=\"red\"")));
  }

  void formulaRendererAsyncBatchCancelAndTimeout() {
    struct TimeLimitGuard {
      int previous = FormulaRenderer::timeLimitMs();
      explicit TimeLimitGuard(int ms) { FormulaRenderer::setTimeLimitMs(ms); }
      ~TimeLimitGuard() { FormulaRenderer::setTimeLimitMs(previous); }
    };
    QObject context;
    QEventLoop loop;
    QVector<QString> results;
    bool called = false;
    const quint64 batchId = FormulaRenderer::renderBatchAsync(
        QList<QPair<QString, bool>>{{QStringLiteral("x^2"), false},
                                    {QStringLiteral("\\frac{a}{b}"), true},
                                    {QString(), false},
                                    {QStringLiteral("x^2"), false}},
        &context, [&](const QVector<QString> &rendered) {
          called = true;
          results = rendered;
          loop.quit();
        });
    QVERIFY(batchId != 0);
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec();
    QVERIFY(called);
    QCOMPARE(results.size(), 4);
    QVERIFY(!results.at(0).isEmpty());
    QVERIFY(!results.at(1).isEmpty());
    QVERIFY(results.at(2).isEmpty());
    QCOMPARE(results.at(3), results.at(0));

    // Cancelling an actively blocked job must drop its callback.
    const QString slowSource = QStringLiteral("gated_renderer_cancel");
    bool cancelledCalled = false;
    {
      FormulaRenderGate gate;
      gate.block(slowSource);
      const quint64 cancelledId = FormulaRenderer::renderBatchAsync(
          QList<QPair<QString, bool>>{{slowSource, false}}, &context,
          [&](const QVector<QString> &) { cancelledCalled = true; });
      QVERIFY(cancelledId != 0);
      QVERIFY(gate.waitUntilActive(slowSource, 5000));
      FormulaRenderer::cancelBatch(cancelledId);
      QVERIFY(gate.waitUntilInterrupted(slowSource, 5000));
      QApplication::processEvents();
    }
    QVERIFY(!cancelledCalled);

    // The worker recovers after a cancelled job.
    QEventLoop recoveryLoop;
    QVector<QString> recovery;
    const quint64 recoveryId = FormulaRenderer::renderBatchAsync(
        QList<QPair<QString, bool>>{{QStringLiteral("y^2"), false}}, &context,
        [&](const QVector<QString> &rendered) {
          recovery = rendered;
          recoveryLoop.quit();
        });
    QVERIFY(recoveryId != 0);
    QTimer::singleShot(5000, &recoveryLoop, &QEventLoop::quit);
    recoveryLoop.exec();
    QCOMPARE(recovery.size(), 1);
    QVERIFY(!recovery.at(0).isEmpty());

    // A blocked job exceeding the per-formula time limit is interrupted and
    // reported as an empty result, leaving the real renderer usable afterwards.
    const QString timeoutSource = QStringLiteral("gated_renderer_timeout");
    QString timedOutSvg;
    {
      FormulaRenderGate gate;
      gate.block(timeoutSource);
      TimeLimitGuard guard(100);
      QElapsedTimer timer;
      timer.start();
      timedOutSvg = FormulaRenderer::renderSvg(timeoutSource, false);
      QVERIFY2(timer.elapsed() < 1500,
               qPrintable(QStringLiteral("timeout took %1 ms")
                              .arg(timer.elapsed())));
    }
    QVERIFY(timedOutSvg.isEmpty());
    // With the test hook removed the same source renders through MathJax,
    // proving the empty result came from the timeout and the worker remains
    // usable.
    QVERIFY(!FormulaRenderer::renderSvg(timeoutSource, false).isEmpty());
    QVERIFY(!FormulaRenderer::renderSvg(QStringLiteral("z^2"), false).isEmpty());
  }

  void formulaRendererStreamsProgressAndReleasesIdleWorkers() {
    QObject context;
    const QList<QPair<QString, bool>> requests{
        {QStringLiteral("x^2 + y^2"), false},
        {QStringLiteral("\\frac{a}{b}"), true},
        {QStringLiteral("z_1"), false}};

    auto run = [&](QVector<int> *progress, QVector<QString> *finished) {
      QEventLoop loop;
      bool done = false;
      const quint64 id = FormulaRenderer::renderBatchAsync(
          requests, &context,
          [&](const QVector<QString> &rendered) {
            *finished = rendered;
            done = true;
            loop.quit();
          },
          [progress](int index, const QString &svg) {
            if (!svg.isEmpty())
              progress->append(index);
          },
          2);
      QVERIFY(id != 0);
      QTimer::singleShot(5000, &loop, &QEventLoop::quit);
      loop.exec();
      QVERIFY(done);
    };

    QVector<int> progress;
    QVector<QString> finished;
    run(&progress, &finished);
    QCOMPARE(finished.size(), 3);
    QVERIFY(!finished.at(0).isEmpty());
    QVERIFY(!finished.at(1).isEmpty());
    QVERIFY(!finished.at(2).isEmpty());
    QCOMPARE(progress.size(), 3);
    QCOMPARE(QSet<int>(progress.begin(), progress.end()), QSet<int>({0, 1, 2}));

    // Cached requests still produce per-request progress before the final
    // callback so the preview can apply them through the same path.
    QVector<int> cachedProgress;
    QVector<QString> cachedFinished;
    run(&cachedProgress, &cachedFinished);
    QCOMPARE(cachedProgress.size(), 3);
    QCOMPARE(cachedFinished, finished);

    // Releasing an idle pool must not clear the SVG cache or break rendering.
    FormulaRenderer::releaseIdleWorkers();
    QVERIFY(!FormulaRenderer::renderSvg(QStringLiteral("\\sqrt{2}"), false)
                 .isEmpty());
  }

  void externalPreviewRendersLongFormulaTableWithoutScrolling() {
    Editor editor;
    editor.resize(900, 420);
    editor.show();
    QCoreApplication::processEvents();

    QString markdown = QStringLiteral(
        "| 项目 | 参数公式 | 说明 |\n|---|---|---|\n");
    constexpr int kRows = 18;
    for (int i = 0; i < kRows; ++i) {
      markdown += QStringLiteral("| 第 %1 项 | $R_%2 = %3\\,\\mathrm{k}\\Omega$ | 说明文字 %1 |\n")
                      .arg(i + 1)
                      .arg(i + 1)
                      .arg(i + 1);
    }
    editor.loadExternal(markdown, QString());
    editor.setSourceMode(false);
    QCoreApplication::processEvents();
    QTextDocument *doc = richDocumentOf(editor);
    QVERIFY(doc);
    QCOMPARE(Markdown::tables(doc).size(), 1);
    QTextTable *table = Markdown::tables(doc).first();
    QVERIFY(table->format().property(PreviewMeta::FormulaTable).toBool());
    QVERIFY(table->format()
                .property(PreviewMeta::FormulaTablePending)
                .toBool());
    // The table extends well below the viewport; its whole formula group must
    // still render, because partial table fits corrupt column widths.
    QTRY_VERIFY_WITH_TIMEOUT(countFormulaImages(doc) == kRows, 12000);
    QVERIFY(!table->format()
                 .property(PreviewMeta::FormulaTablePending)
                 .toBool());
    QCOMPARE(writingPageOf(editor)->verticalScrollBar()->value(), 0);
  }

  void externalPreviewHoldsFormulaTableUntilWholeGroupSettles() {
    FormulaRenderGate gate;
    const QString slow = QStringLiteral("gated_table_slow");
    const QStringList fast = {QStringLiteral("gated_table_fast_1"),
                              QStringLiteral("gated_table_fast_2"),
                              QStringLiteral("gated_table_fast_3"),
                              QStringLiteral("gated_table_fast_4")};
    for (const QString &source : fast)
      gate.block(source);
    gate.block(slow);

    Editor editor;
    editor.resize(900, 520);
    editor.show();
    QCoreApplication::processEvents();

    QString markdown = QStringLiteral(
        "| 项目 | 公式 | 说明 |\n|---|---|---|\n");
    for (int i = 0; i < fast.size(); ++i)
      markdown += QStringLiteral("| 快 %1 | $%2$ | 内容 |\n")
                      .arg(i + 1)
                      .arg(fast.at(i));
    markdown += QStringLiteral("| 慢 | $") + slow + QStringLiteral("$ | 内容 |\n");

    editor.loadExternal(markdown, QString());
    editor.setSourceMode(false);
    QCoreApplication::processEvents();
    QTextDocument *doc = richDocumentOf(editor);
    QVERIFY(doc);
    QCOMPARE(Markdown::tables(doc).size(), 1);
    QTextTable *table = Markdown::tables(doc).first();
    QVERIFY(table->format().property(PreviewMeta::FormulaTablePending).toBool());
    const QList<QTextLength> initial = table->format().columnWidthConstraints();

    // Let every fast request finish while the slow one is gated: none may be
    // inserted into the table and the table must not be fitted from mixed
    // input.
    for (const QString &source : fast)
      gate.releaseSuccess(source);
    QVERIFY(gate.waitUntilActive(slow, 5000));
    QVERIFY(gate.waitUntilCompleted(QSet<QString>(fast.begin(), fast.end()),
                                    5000));
    QApplication::processEvents();
    QCOMPARE(countFormulaImages(doc), 0);
    QCOMPARE(table->format().columnWidthConstraints(), initial);
    QVERIFY(table->format().property(PreviewMeta::FormulaTablePending).toBool());

    gate.releaseFailure(slow);
    QTRY_COMPARE_WITH_TIMEOUT(countFormulaImages(doc), 4, 5000);
    QVERIFY(!table->format()
                 .property(PreviewMeta::FormulaTablePending)
                 .toBool());
    QVERIFY(doc->toPlainText().contains(QStringLiteral("$") + slow +
                                        QStringLiteral("$")));
  }

  void externalPreviewClearsPendingForTablesSharingFormula() {
    Editor editor;
    editor.resize(900, 520);
    editor.show();
    QCoreApplication::processEvents();

    const QString markdown = QStringLiteral(
        "| a | b |\n| --- | --- |\n| 1 | $x$ |\n\n"
        "| a | b |\n| --- | --- |\n| 2 | $x$ |\n");
    editor.loadExternal(markdown, QString());
    editor.setSourceMode(false);
    QCoreApplication::processEvents();
    QTextDocument *doc = richDocumentOf(editor);
    QVERIFY(doc);
    QTRY_COMPARE_WITH_TIMEOUT(countFormulaImages(doc), 2, 5000);
    const QList<QTextTable *> tables = Markdown::tables(doc);
    QCOMPARE(tables.size(), 2);
    for (QTextTable *table : tables) {
      QVERIFY(!table->format()
                   .property(PreviewMeta::FormulaTablePending)
                   .toBool());
      const QList<int> widths = Markdown::widths(table);
      QCOMPARE(widths.size(), 2);
      QVERIFY(widths.at(0) > 0);
      QVERIFY(widths.at(1) > 0);
    }
  }

  void externalPreviewKeepsOffscreenSharedFormulaTableLazy() {
    Editor editor;
    editor.resize(900, 360);
    editor.show();
    QCoreApplication::processEvents();

    QString markdown = QStringLiteral("正文 $x$\n\n");
    for (int i = 0; i < 60; ++i)
      markdown += QStringLiteral("填充段落 %1。\n\n").arg(i);
    markdown += QStringLiteral(
        "| a | b |\n| --- | --- |\n| 1 | $x$ |\n| 2 | $y$ |\n");
    editor.loadExternal(markdown, QString());
    editor.setSourceMode(false);
    QCoreApplication::processEvents();
    QTextDocument *doc = richDocumentOf(editor);
    QVERIFY(doc);
    QTRY_COMPARE_WITH_TIMEOUT(countFormulaImages(doc), 1, 5000);
    QTest::qWait(250);
    QApplication::processEvents();
    QCOMPARE(countFormulaImages(doc), 1);
    QCOMPARE(Markdown::tables(doc).size(), 1);
    QTextTable *table = Markdown::tables(doc).first();
    QVERIFY(table->format().property(PreviewMeta::FormulaTablePending).toBool());
    QVERIFY(doc->toPlainText().contains(QStringLiteral("$y$")));
  }

  void externalPreviewKeepsTableAtomicWithSharedFormula() {
    FormulaRenderGate gate;
    const QString shared = QStringLiteral("gated_table_shared");
    const QString slow = QStringLiteral("gated_table_slow");
    gate.block(slow);

    Editor editor;
    editor.resize(900, 360);
    editor.show();
    QCoreApplication::processEvents();

    QString markdown = QStringLiteral(
        "| 项目 | 公式 |\n| --- | --- |\n| A | $%1$ |\n| B | $%2$ |\n\n")
        .arg(shared, slow);
    for (int i = 0; i < 60; ++i)
      markdown += QStringLiteral("填充段落 %1。\n\n").arg(i);
    markdown += QStringLiteral(
        "| 项目 | 公式 |\n| --- | --- |\n| C | $%1$ |\n")
        .arg(shared);

    editor.loadExternal(markdown, QString());
    editor.setSourceMode(false);
    QCoreApplication::processEvents();
    QTextDocument *doc = richDocumentOf(editor);
    QVERIFY(doc);
    QCOMPARE(Markdown::tables(doc).size(), 2);
    QVERIFY(gate.waitUntilActive(slow, 5000));
    QVERIFY(gate.waitUntilCompleted({shared}, 5000));
    // The shared request completed quickly but the slow one is still pending;
    // the table must remain fully literal until the whole group settles.
    QTest::qWait(200);
    QApplication::processEvents();
    QCOMPARE(countFormulaImages(doc), 0);
    QTextTable *firstTable = Markdown::tables(doc).at(0);
    QVERIFY(firstTable->format()
                .property(PreviewMeta::FormulaTablePending)
                .toBool());

    gate.releaseFailure(slow);
    QTRY_VERIFY_WITH_TIMEOUT(
        !firstTable->format()
             .property(PreviewMeta::FormulaTablePending)
             .toBool(),
        5000);
    QTRY_COMPARE_WITH_TIMEOUT(countFormulaImages(doc), 1, 5000);
    QVERIFY(doc->toPlainText().contains(QStringLiteral("$") + slow +
                                        QStringLiteral("$")));
    QTextTable *secondTable = Markdown::tables(doc).at(1);
    QVERIFY(secondTable->format()
                .property(PreviewMeta::FormulaTablePending)
                .toBool());
    QVERIFY(doc->toPlainText().contains(QStringLiteral("$") + shared +
                                        QStringLiteral("$")));
  }

  void externalPreviewRefreshesFittedTableFormulaRasterWithOffscreenFormulas() {
    Editor editor;
    editor.resize(360, 520);
    editor.show();
    QCoreApplication::processEvents();

    QString longFormula =
        QStringLiteral("R_f = 20\\,\\mathrm{k}\\Omega");
    for (int i = 0; i < 8; ++i) {
      longFormula += QStringLiteral(",\\ R_%1 = %2\\,\\mathrm{k}\\Omega")
                         .arg(i + 1)
                         .arg((i + 1) * 10);
    }
    QString markdown = QStringLiteral(
        "| 项目 | 公式 |\n| --- | --- |\n"
        "| A | $%1$ |\n"
        "| B | $v_o = -(v_{i1} + v_{i2} + v_{i3} + v_{i4})$ |\n"
        "| C | $R_1 = R_2 = R_f = 20\\,\\mathrm{k}\\Omega$ |\n"
        "| D | $A_u = -R_f/R_1 = -2$ |\n\n")
        .arg(longFormula);
    for (int i = 0; i < 40; ++i)
      markdown += QStringLiteral("离屏段落 %1。\n\n").arg(i);
    for (int i = 0; i < 20; ++i)
      markdown += QStringLiteral("离屏公式 $q_%1$。\n\n").arg(i);

    editor.loadExternal(markdown, QString());
    editor.setSourceMode(false);
    QCoreApplication::processEvents();
    QTextDocument *doc = richDocumentOf(editor);
    QVERIFY(doc);
    QCOMPARE(Markdown::tables(doc).size(), 1);
    QTextTable *table = Markdown::tables(doc).first();
    QTRY_VERIFY_WITH_TIMEOUT(
        !table->format()
             .property(PreviewMeta::FormulaTablePending)
             .toBool(),
        8000);
    QVERIFY(doc->toPlainText().contains(QStringLiteral("$q_")));
    const QList<FormulaImageSnapshot> images = formulaImageSnapshots(doc);
    QVERIFY(!images.isEmpty());
    double dpr = writingPageOf(editor)->devicePixelRatioF();
    if (!(dpr > 0.0))
      dpr = 1.0;
    bool sawShrunk = false;
    for (const FormulaImageSnapshot &snap : images) {
      QVERIFY(!snap.image.isNull());
      if (snap.width + 0.5 < snap.baseWidth)
        sawShrunk = true;
      QCOMPARE(snap.image.width(),
               int(std::lround(qRound(snap.width) * dpr)));
      QCOMPARE(snap.image.height(),
               int(std::lround(qRound(snap.height) * dpr)));
    }
    QVERIFY(sawShrunk);
  }

  void externalPreviewFormulaTableWrapsAtCjkPunctuation() {
    FormulaRenderGate gate;
    gate.setSvgSize(6000, 1000);
    const QString markdown = QStringLiteral(
        "| 滤波器 | 元件参数 | 计算公式 | 计算结果 |\n"
        "| --- | --- | --- | --- |\n"
        "| 一阶低通 | $R=10\\,\\mathrm{k}\\Omega$，$C=0.01\\,\\mu\\mathrm{F}$，$R_1=R_f=1.5\\,\\mathrm{k}\\Omega$ | $f_L=\\dfrac{1}{2\\pi RC}$，$A_m=1+\\dfrac{R_f}{R_1}$ | $f_L=1.59\\,\\mathrm{kHz}$，$A_m=2$（$6.02\\,\\mathrm{dB}$） |\n"
        "| 二阶低通 | 同上 | $f_0=\\dfrac{1}{2\\pi RC}$，$A_o=1+\\dfrac{R_f}{R_1}$，$Q=\\dfrac{1}{3-A_o}$ | $f_0=1.59\\,\\mathrm{kHz}$，$A_o=2$，$Q=1$ |\n"
        // This label intentionally uses ASCII words: Linux CI only ships
        // DejaVu without CJK fonts, so CJK glyph advances cannot calibrate a
        // column-width assertion there. The CJK punctuation/label measurement
        // is covered by the core fitPreviewFormulaTable test; this integration
        // test asserts layout semantics (no formula shrink, 1-2 label lines).
        "| Third Order Butterworth LPF | $R_{32}=10\\,\\mathrm{k}\\Omega$，$C_{12}=50\\,\\mathrm{nF}$；$R_{35}=R_{36}=10\\,\\mathrm{k}\\Omega$，$C_{13}=100\\,\\mathrm{nF}$，$C_{14}=25\\,\\mathrm{nF}$；$R_{33}=10\\,\\mathrm{k}\\Omega$，$R_{34}=30\\,\\mathrm{k}\\Omega$ | $H=\\dfrac{4}{(1+s/\\omega_c)(1+s/(Q\\omega_c)+s^2/\\omega_c^2)}$ | $\\omega_c=2000\\,\\mathrm{rad/s}$，$f_c=318.3\\,\\mathrm{Hz}$，增益 $4$（$12.04\\,\\mathrm{dB}$），$Q=1$ |\n");
    const int expectedImages = markdown.count(QLatin1Char('$')) / 2;

    Editor editor;
    editor.resize(1100, 760);
    editor.show();
    QCoreApplication::processEvents();
    editor.setSourceMode(true);
    editor.loadExternal(markdown, QString());
    editor.setSourceMode(false);
    QCoreApplication::processEvents();

    QTextDocument *doc = richDocumentOf(editor);
    QVERIFY(doc);
    QTRY_COMPARE_WITH_TIMEOUT(countFormulaImages(doc), expectedImages, 5000);
    QCOMPARE(Markdown::tables(doc).size(), 1);
    QTextTable *table = Markdown::tables(doc).first();
    QVERIFY(table);
    QVERIFY(table->format().property(PreviewMeta::FormulaTable).toBool());
    QVERIFY(!table->format()
                 .property(PreviewMeta::FormulaTablePending)
                 .toBool());

    struct Result {
      QList<int> widths;
      qint64 widthTotal = 0;
      int images = 0;
      int shrunk = 0;
      bool fitsPage = false;
      int labelLines = 0;
      int chainLines = 0;
    };
    const auto inspect = [&]() {
      Result result;
      result.widths = Markdown::widths(table);
      if (result.widths.size() != table->columns())
        return result;
      for (int width : result.widths)
        result.widthTotal += width;
      const double overhead = Markdown::tableFrameOverhead(
          table->format(), table->columns());
      result.fitsPage =
          result.widthTotal + overhead <= doc->textWidth() + 0.5;
      const double zoomFactor =
          ZoomMeta::factor(doc) > 0.01 ? ZoomMeta::factor(doc) : 1.0;
      for (int row = 0; row < table->rows(); ++row) {
        for (int col = 0; col < table->columns(); ++col) {
          QTextBlock block =
              table->cellAt(row, col).firstCursorPosition().block();
          const QTextBlock last =
              table->cellAt(row, col).lastCursorPosition().block();
          for (; block.isValid(); block = block.next()) {
            for (auto it = block.begin(); !it.atEnd(); ++it) {
              const QTextCharFormat cf = it.fragment().charFormat();
              if (!cf.isImageFormat() || !PreviewMeta::hasFormulaBase(cf))
                continue;
              const QTextImageFormat img = cf.toImageFormat();
              const double baseWidth =
                  cf.property(PreviewMeta::FormulaBaseWidth).toDouble();
              ++result.images;
              if (img.width() + 0.05 < baseWidth * zoomFactor)
                ++result.shrunk;
            }
            if (block == last)
              break;
          }
        }
      }
      doc->documentLayout()->documentSize();
      result.labelLines =
          table->cellAt(3, 0).firstCursorPosition().block().layout()->lineCount();
      result.chainLines =
          table->cellAt(3, 1).firstCursorPosition().block().layout()->lineCount();
      return result;
    };

    const Result wide = inspect();
    QVERIFY2(wide.fitsPage,
             qPrintable(QStringLiteral("widths %1 exceed page %2")
                            .arg(wide.widthTotal)
                            .arg(doc->textWidth())));
    QCOMPARE(wide.images, expectedImages);
    QCOMPARE(wide.shrunk, 0);
    QStringList widthText;
    for (int width : wide.widths)
      widthText << QString::number(width);
    QVERIFY2(wide.labelLines >= 1 && wide.labelLines <= 2,
             qPrintable(QStringLiteral("label wrapped into %1 lines; widths %2, "
                                       "page %3, overhead %4, font %5")
                            .arg(wide.labelLines)
                            .arg(widthText.join(QLatin1Char(',')))
                            .arg(doc->textWidth())
                            .arg(Markdown::tableFrameOverhead(
                                table->format(), table->columns()))
                            .arg(doc->defaultFont().family())));
    QVERIFY(wide.chainLines >= 2);
    QScrollBar *horizontal = writingPageOf(editor)->horizontalScrollBar();
    QVERIFY(horizontal);
    QCOMPARE(horizontal->maximum(), 0);

    // Narrowing still fits the table budget without shrinking formulas while
    // the punctuation-delimited minimum segments fit, and restores on widen.
    editor.resize(760, 760);
    QCoreApplication::processEvents();
    const Result narrowWindow = inspect();
    QVERIFY(narrowWindow.fitsPage);
    QCOMPARE(narrowWindow.images, expectedImages);
    QCOMPARE(narrowWindow.shrunk, 0);
    QVERIFY(writingPageOf(editor)->horizontalScrollBar()->maximum() == 0);

    editor.resize(1100, 760);
    QCoreApplication::processEvents();
    const Result restored = inspect();
    QVERIFY(restored.fitsPage);
    QCOMPARE(restored.widths, wide.widths);
    QCOMPARE(restored.shrunk, 0);
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);
  }

  void externalPreviewFormulaTablesFitCellsAcrossResizeAndZoom() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dataDir = QDir(dir.path()).filePath("data");
    const QString root = QDir(dir.path()).filePath("notes");
    QVERIFY(QDir().mkpath(dataDir));
    QVERIFY(QDir().mkpath(root));
    RestoreDir guard(dataDirectory());
    dataDirectory() = dataDir;

    const QString markdown = QStringLiteral(
        "| 项目 | 参数 | 电阻 | 输入 | 输出 | 增益 |\n"
        "| --- | --- | --- | --- | --- | --- |\n"
        "| 反相比例器 | $R_1 = 10\\,\\mathrm{k}\\Omega,\\ R_f = 20\\,\\mathrm{k}\\Omega$ | 6.8 kΩ | 100 mV 直流 | −200 mV | $A_u = -R_f/R_1 = -2$ |\n"
        "| 同相比例器 | 同上 | 6.8 kΩ | 100 mV 直流 | +300 mV | $A_u = 1 + R_f/R_1 = 3$ |\n"
        "| 反相加法器 | $R_1 = R_2 = R_f = 20\\,\\mathrm{k}\\Omega$ | 6.8 kΩ | 100 mV、200 mV | −300 mV | $v_o = -(v_{i1} + v_{i2})$ |\n"
        "| 减法器 | $R_1 = R_2 = R = R_f = 20\\,\\mathrm{k}\\Omega$ | 不需另加 | 100 mV、200 mV | +100 mV | $v_o = v_{i2} - v_{i1}$ |\n"
        "| 反相比例器（正弦） | 同反相比例器 | 6.8 kΩ | 1 kHz 正弦，幅值 100 mV | 幅值 200 mV，反相 180° | $v_o = -2v_i$ |\n"
        "| 反相加法器（正弦） | 同反相加法器 | 6.8 kΩ | 1 kHz 正弦，100 mV 与 200 mV | 幅值 300 mV，反相 | $v_o = -(v_{i1} + v_{i2})$ |\n"
        "| 减法器（正弦） | 同减法器 | 不需另加 | 1 kHz 正弦，同减法器 | 幅值 100 mV，反相 | $v_o = v_{i2} - v_{i1}$ |\n");

    Editor editor;
    editor.resize(1000, 720);
    editor.show();
    QCoreApplication::processEvents();
    editor.setSourceMode(true);
    editor.loadExternal(markdown, root);
    editor.setSourceMode(false);
    QCoreApplication::processEvents();

    QTextDocument *doc = richDocumentOf(editor);
    QVERIFY(doc);
    QTRY_VERIFY_WITH_TIMEOUT(countFormulaImages(doc) == 10, 5000);
    QCOMPARE(Markdown::tables(doc).size(), 1);
    QTextTable *table = Markdown::tables(doc).at(0);
    QVERIFY(table);
    QVERIFY(table->format().property(PreviewMeta::FormulaTable).toBool());

    struct Snapshot {
      QList<int> widths;
      QList<double> formulaWidths;
      QList<double> baseWidths;
      int available = 0;
      bool ok = true;
      QString error;
    };
    auto snapshot = [](QTextDocument *sourceDoc, QTextTable *sourceTable,
                       int availableOverride = 0) {
      Snapshot result;
      result.available = availableOverride > 0
                             ? availableOverride
                             : qRound(sourceDoc->textWidth());
      result.widths = Markdown::widths(sourceTable);
      if (result.widths.size() != sourceTable->columns()) {
        result.ok = false;
        result.error = QStringLiteral("unexpected column count");
        return result;
      }
      int total = 0;
      for (int width : result.widths) {
        if (width <= 0) {
          result.ok = false;
          result.error = QStringLiteral("non-positive column width");
        }
        total += width;
      }
      if (total > result.available) {
        result.ok = false;
        result.error = QStringLiteral("table %1 > page %2")
                           .arg(total)
                           .arg(result.available);
      }
      const double padding = sourceTable->format().cellPadding();
      for (int row = 0; row < sourceTable->rows(); ++row) {
        for (int col = 0; col < sourceTable->columns(); ++col) {
          const QTextTableCell cell = sourceTable->cellAt(row, col);
          if (!cell.isValid() || cell.row() != row || cell.column() != col)
            continue;
          QTextBlock block = cell.firstCursorPosition().block();
          const QTextBlock last = cell.lastCursorPosition().block();
          for (; block.isValid(); block = block.next()) {
            for (auto it = block.begin(); !it.atEnd(); ++it) {
              const QTextCharFormat cf = it.fragment().charFormat();
              if (!cf.isImageFormat() ||
                  !PreviewMeta::hasFormulaBase(cf))
                continue;
              const QTextImageFormat img = cf.toImageFormat();
              const double contentWidth =
                  result.widths.at(col) - 2.0 * padding - 2.0;
              if (img.width() > contentWidth + 0.01) {
                result.ok = false;
                result.error = QStringLiteral("formula %1 > cell %2")
                                   .arg(img.width())
                                   .arg(contentWidth);
              }
              const double baseW =
                  img.property(PreviewMeta::FormulaBaseWidth).toDouble();
              const double baseH =
                  img.property(PreviewMeta::FormulaBaseHeight).toDouble();
              const double expectedHeight = img.width() * baseH / baseW;
              if (!(baseW > 0 && baseH > 0) ||
                  qAbs(img.height() - expectedHeight) >=
                      qMax(0.05, expectedHeight * 0.01)) {
                result.ok = false;
                result.error = QStringLiteral("formula aspect mismatch");
              }
              result.formulaWidths << img.width();
              result.baseWidths << baseW;
            }
            if (block == last)
              break;
          }
        }
      }
      return result;
    };
    const Snapshot initial = snapshot(doc, table);
    QVERIFY2(initial.ok, qPrintable(initial.error));
    QCOMPARE(initial.formulaWidths.size(), 10);
    QVERIFY(initial.widths.at(1) > initial.widths.at(2));
    QVERIFY(initial.widths.at(5) > initial.widths.at(2));
    QCOMPARE(Markdown::storedWidths(table), QList<int>({0, 0, 0, 0, 0, 0}));

    // Repeated fitting is idempotent.
    writingPageOf(editor)->fitTablesToWidth();
    const Snapshot repeated = snapshot(doc, table);
    QVERIFY2(repeated.ok, qPrintable(repeated.error));
    QCOMPARE(repeated.widths, initial.widths);
    QCOMPARE(repeated.formulaWidths, initial.formulaWidths);

    // Narrowing first wraps text while leaving formulas at natural size.
    editor.resize(650, 720);
    QCoreApplication::processEvents();
    const Snapshot wrapped = snapshot(doc, table);
    QVERIFY2(wrapped.ok, qPrintable(wrapped.error));
    QVERIFY(wrapped.available < initial.available);
    QCOMPARE(wrapped.formulaWidths, initial.formulaWidths);
    QVERIFY(wrapped.widths.at(1) < initial.widths.at(1));

    // When even the minimum content no longer fits, all formulas in the
    // table shrink together; widening restores their natural sizes.
    QTextDocument narrowDoc;
    const QFont narrowFont = doc->defaultFont();
    buildExternalMarkdownPreview(&narrowDoc, markdown, root, narrowFont,
                                 QColor(Qt::black));
    QCOMPARE(Markdown::tables(&narrowDoc).size(), 1);
    QTextTable *narrowTable = Markdown::tables(&narrowDoc).at(0);
    Markdown::fitPreviewFormulaTable(narrowTable, 300, 1.0);
    const Snapshot narrow = snapshot(&narrowDoc, narrowTable, 300);
    QVERIFY2(narrow.ok, qPrintable(narrow.error));
    QVERIFY(narrow.available < wrapped.available);
    double narrowRatio = 0.0;
    bool uniform = true;
    bool anyShrunk = false;
    for (int i = 0; i < qMin(narrow.formulaWidths.size(),
                             initial.formulaWidths.size());
         ++i) {
      QVERIFY(narrow.formulaWidths.at(i) <= initial.formulaWidths.at(i) + 0.01);
      if (narrow.formulaWidths.at(i) < initial.formulaWidths.at(i) - 0.01) {
        anyShrunk = true;
        const double currentRatio =
            narrow.formulaWidths.at(i) / initial.formulaWidths.at(i);
        if (narrowRatio <= 0.0)
          narrowRatio = currentRatio;
        else if (qAbs(currentRatio - narrowRatio) > 0.001)
          uniform = false;
      }
    }
    QVERIFY(anyShrunk);
    QVERIFY(uniform);

    editor.resize(1000, 720);
    QCoreApplication::processEvents();
    const Snapshot restored = snapshot(doc, table);
    QVERIFY2(restored.ok, qPrintable(restored.error));
    QCOMPARE(restored.widths, initial.widths);
    QCOMPARE(restored.formulaWidths, initial.formulaWidths);

    // Zooming recomputes the table layout from the immutable base sizes.
    QAction *grow = nullptr;
    QAction *resetZoom = nullptr;
    for (QAction *action : editor.findChildren<QAction *>()) {
      if (action->text() == QStringLiteral("放大"))
        grow = action;
      else if (action->text() == QStringLiteral("恢复默认大小"))
        resetZoom = action;
    }
    QVERIFY(grow);
    QVERIFY(resetZoom);
    grow->trigger();
    QCoreApplication::processEvents();
    const Snapshot zoomed = snapshot(doc, table);
    QVERIFY2(zoomed.ok, qPrintable(zoomed.error));
    QCOMPARE(zoomed.formulaWidths.size(), zoomed.baseWidths.size());
    const double zoomFactor = ZoomMeta::factor(doc);
    QVERIFY(zoomFactor > 1.0);
    double zoomedRatio = 0.0;
    for (int i = 0; i < zoomed.formulaWidths.size(); ++i) {
      const double ratio = zoomed.formulaWidths.at(i) / zoomed.baseWidths.at(i);
      QVERIFY(ratio > 1.0 && ratio <= zoomFactor + 0.001);
      if (zoomedRatio <= 0.0)
        zoomedRatio = ratio;
      else
        QVERIFY(qAbs(ratio - zoomedRatio) < 0.001);
    }
    QVERIFY(qAbs(zoomedRatio - zoomFactor) < 0.001);
    resetZoom->trigger();
    QCoreApplication::processEvents();
    const Snapshot afterZoom = snapshot(doc, table);
    QVERIFY2(afterZoom.ok, qPrintable(afterZoom.error));
    QCOMPARE(afterZoom.widths, initial.widths);
    QCOMPARE(afterZoom.formulaWidths, initial.formulaWidths);
    QCOMPARE(Markdown::storedWidths(table), QList<int>({0, 0, 0, 0, 0, 0}));

    // The source document is authoritative and untouched.
    QCOMPARE(sourceDocumentOf(editor)->toPlainText(), markdown);
    QVERIFY(!sourceDocumentOf(editor)->toPlainText().contains(
        QStringLiteral("guidance-tables")));
  }

  void notebookTreeOnlyShowsTopLevelNotebooks() {
    Tree tree;
    QVERIFY(!tree.rootIsDecorated());
    QVERIFY(!tree.itemsExpandable());
    auto *notebook = new Entry(tree.invisibleRootItem(),
                               QStringLiteral("活页本"));
    auto *document = new Entry(notebook, QStringLiteral("文档"));
    QCOMPARE(notebook->childCount(), 1);
    // The model still holds documents for Branch, but the notebook column
    // must not show them even when expansion is requested programmatically.
    tree.expandItem(notebook);
    QApplication::processEvents();
    QVERIFY(!tree.isExpanded(tree.indexFromItem(notebook)));
    tree.expandAll();
    QApplication::processEvents();
    QVERIFY(!tree.isExpanded(tree.indexFromItem(notebook)));
    Branch branch(&tree);
    branch.showBranch(notebook);
    QVERIFY(branch.rootIndex().isValid());
    QCOMPARE(tree.model()->rowCount(branch.rootIndex()), 1);
    tree.setCurrentItem(notebook);
    branch.selectItem(document);
    selectRestoredEntry(&tree, &branch, document);
    QVERIFY(!tree.isExpanded(tree.indexFromItem(notebook)));
    QCOMPARE(tree.currentItem(), notebook);
    QCOMPARE(branch.current(), document);
  }

  void treeAdapterPreservesLinkRole() {
    Tree tree;
    auto *notebook = new Entry(tree.invisibleRootItem(),
                               QStringLiteral("实验报告"));
    auto *linked = new Entry(notebook, QStringLiteral("实验1-report.md"));
    linked->setData(0, EntryLink, QStringLiteral("/tmp/report.md"));
    const EntryRecord root = collectEntryRecords(tree.invisibleRootItem());
    QCOMPARE(root.children.size(), 1);
    QCOMPARE(root.children.at(0).children.size(), 1);
    QCOMPARE(root.children.at(0).children.at(0).link,
             QStringLiteral("/tmp/report.md"));
    QTreeWidget copyTree;
    copyTree.setColumnCount(1);
    populateTreeFromRecords(root, copyTree.invisibleRootItem());
    QCOMPARE(copyTree.topLevelItemCount(), 1);
    QCOMPARE(copyTree.topLevelItem(0)->childCount(), 1);
    QCOMPARE(copyTree.topLevelItem(0)->child(0)->data(0, EntryLink).toString(),
             QStringLiteral("/tmp/report.md"));
  }
};

QObject *createExternalDocumentTests() { return new ExternalDocumentTests; }

#include "test_external_docs.moc"
