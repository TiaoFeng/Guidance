#include "test_support.h"
#include <QAbstractTextDocumentLayout>
#include <QFontMetricsF>
#include <QImage>
#include <QInputMethodEvent>
#include <QPainter>
#include <QTextList>
#include <QTextTable>
#include <QtTest>
#include <QApplication>
#include <QDialog>
#include <QMenu>
#include <QTimer>
#include <memory>

namespace {
int imageCount(QTextDocument *doc) {
  int count = 0;
  for (auto b = doc->begin(); b.isValid(); b = b.next())
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      const auto format = it.fragment().charFormat();
      if (!format.isImageFormat())
        continue;
      count += it.fragment().text().count(QChar::ObjectReplacementCharacter);
    }
  return count;
}

int imagePositionIn(QTextDocument *doc) {
  for (auto b = doc->begin(); b.isValid(); b = b.next())
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      if (it.fragment().charFormat().isImageFormat())
        return it.fragment().position();
    }
  return -1;
}

QRect imageDisplayRect(QTextEdit *page, int pos) {
  QTextCursor a(page->document()), b(page->document());
  a.setPosition(pos);
  b.setPosition(pos + 1);
  const QRect r1 = page->cursorRect(a);
  const QRect r2 = page->cursorRect(b);
  const int width = qMax(1, r2.left() - r1.left());
  const int height = qMax(1, qMax(r1.height(), r2.height()));
  return QRect(r1.left(), r1.top(), width, height);
}

void dragMouse(QWidget *viewport, const QPoint &from, const QPoint &to,
               int steps = 1) {
  QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, from);
  for (int i = 1; i <= steps; ++i) {
    const QPoint p(
        qRound(from.x() + (to.x() - from.x()) * double(i) / steps),
        qRound(from.y() + (to.y() - from.y()) * double(i) / steps));
    QTest::mouseMove(viewport, p);
    QCoreApplication::processEvents();
  }
  QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, to);
  QCoreApplication::processEvents();
}

// Hover shape for a point: send the move directly, because
// QTest::mouseMove drives the real OS cursor and a window that is not
// under it never sees the hover.
Qt::CursorShape hoverCursorShape(QWidget *viewport, const QPoint &p) {
  QMouseEvent move(QEvent::MouseMove, QPointF(p),
                   QPointF(viewport->mapToGlobal(p)), Qt::NoButton,
                   Qt::NoButton, Qt::NoModifier,
                   QPointingDevice::primaryPointingDevice());
  QCoreApplication::sendEvent(viewport, &move);
  QCoreApplication::processEvents();
  return viewport->cursor().shape();
}

bool isResizeShape(Qt::CursorShape shape) {
  return shape == Qt::SizeHorCursor || shape == Qt::SizeVerCursor ||
         shape == Qt::SizeFDiagCursor || shape == Qt::SizeBDiagCursor;
}

// Bounding box of the solid red test image as actually painted in
// the viewport: independent of the widget's own geometry math.
QRect paintedRedRect(QWidget *viewport) {
  QImage shot(viewport->size(), QImage::Format_ARGB32);
  shot.fill(Qt::white);
  viewport->render(&shot);
  int minX = shot.width(), minY = shot.height(), maxX = -1, maxY = -1;
  for (int y = 0; y < shot.height(); ++y) {
    for (int x = 0; x < shot.width(); ++x) {
      const QColor color = shot.pixelColor(x, y);
      if (color.red() > 180 && color.green() < 90 && color.blue() < 90) {
        minX = qMin(minX, x);
        minY = qMin(minY, y);
        maxX = qMax(maxX, x);
        maxY = qMax(maxY, y);
      }
    }
  }
  if (maxX < minX || maxY < minY)
    return {};
  return QRect(minX, minY, maxX - minX + 1, maxY - minY + 1);
}

void scheduleAcceptNextDialog() {
  auto *timer = new QTimer;
  timer->setInterval(5);
  QObject::connect(timer, &QTimer::timeout, timer, [timer] {
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog)
      return;
    timer->stop();
    timer->deleteLater();
    dialog->accept();
  });
  timer->start();
  QTimer::singleShot(2000, timer, [timer] {
    if (!timer->isActive())
      return;
    timer->stop();
    timer->deleteLater();
    if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
      dialog->reject();
  });
}

void armDialogTimeout(QTimer &timer) {
  QTimer::singleShot(2000, &timer, [&timer] {
    if (!timer.isActive())
      return;
    timer.stop();
    if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
      dialog->reject();
  });
}

bool triggerContextMenuAction(QWidget *target, const QPoint &pos,
                              const QString &text) {
  auto fired = std::make_shared<bool>(false);
  auto *timer = new QTimer;
  timer->setInterval(5);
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
} // namespace

namespace {
struct ColorPrefsGuard {
  bool hadHighlight = preferences().contains("highlightColor");
  QVariant highlight = preferences().value("highlightColor");
  bool hadFont = preferences().contains("fontColor");
  QVariant font = preferences().value("fontColor");
  ~ColorPrefsGuard() {
    if (hadHighlight)
      preferences().setValue("highlightColor", highlight);
    else
      preferences().remove("highlightColor");
    if (hadFont)
      preferences().setValue("fontColor", font);
    else
      preferences().remove("fontColor");
    preferences().sync();
  }
};

QToolBar *formatToolbarOf(Editor &editor) {
  for (auto *bar : editor.toolbars())
    if (bar && bar->objectName() == QStringLiteral("formatToolbar"))
      return bar;
  return nullptr;
}

QAction *toolbarAction(QToolBar *bar, const QString &text) {
  if (!bar)
    return nullptr;
  for (auto *action : bar->actions())
    if (action && action->text() == text)
      return action;
  return nullptr;
}
} // namespace

namespace {
struct ListMarkerProbe {
  qreal space = 0;
  qreal width = 0;
  QFontMetricsF metrics;
  explicit ListMarkerProbe(const QTextBlock &b)
      : metrics(b.charFormat().font()) {
    space = metrics.horizontalAdvance(QLatin1Char(' '));
    const QTextList *list = b.textList();
    int style = list->format().style();
    if (b.blockFormat().hasProperty(QTextFormat::ListStyle))
      style = b.blockFormat().intProperty(QTextFormat::ListStyle);
    const bool bullet = style == QTextListFormat::ListDisc ||
                        style == QTextListFormat::ListCircle ||
                        style == QTextListFormat::ListSquare;
    if (bullet) {
      width = metrics.lineSpacing() / 3.0;
      if (b.blockFormat().marker() !=
          QTextBlockFormat::MarkerType::NoMarker)
        width += 2.0 * (metrics.lineSpacing() / 6.0);
    } else {
      width = metrics.horizontalAdvance(
          const_cast<QTextList *>(list)->itemText(b));
    }
  }
  // Qt draws a marker one space left of the item's first line.
  qreal left(qreal textLeft) const { return textLeft - space - width; }
};

QStringList markerFontGuardKeys() {
  return {QStringLiteral("fontQueue"),
          QStringLiteral("englishFontOverride"),
          QStringLiteral("font"),
          QStringLiteral("fontSize"),
          QStringLiteral("zoom"),
          QStringLiteral("recentFonts"),
          QStringLiteral("useFontQueue")};
}

struct MarkerPrefsGuard {
  QVariantMap saved;
  MarkerPrefsGuard() {
    for (const QString &key : markerFontGuardKeys())
      if (preferences().contains(key))
        saved.insert(key, preferences().value(key));
  }
  ~MarkerPrefsGuard() {
    for (const QString &key : markerFontGuardKeys()) {
      if (saved.contains(key))
        preferences().setValue(key, saved.value(key));
      else
        preferences().remove(key);
    }
    preferences().sync();
  }
};

struct PrefGuard {
  QString key;
  bool had = false;
  QVariant value;
  explicit PrefGuard(const QString &k) : key(k) {
    had = preferences().contains(key);
    if (had)
      value = preferences().value(key);
  }
  ~PrefGuard() {
    if (had)
      preferences().setValue(key, value);
    else
      preferences().remove(key);
    preferences().sync();
  }
};

struct CursorFlashGuard {
  int saved = QApplication::cursorFlashTime();
  ~CursorFlashGuard() { QApplication::setCursorFlashTime(saved); }
};

QList<QTextBlock> blocksWithList(QTextDocument *doc) {
  QList<QTextBlock> result;
  for (auto b = doc->begin(); b.isValid(); b = b.next())
    if (b.textList())
      result << b;
  return result;
}

QImage renderDocument(QTextDocument *doc, const QColor &text = Qt::black) {
  const int width =
      qCeil(qMax(doc->textWidth(), doc->size().width()) +
            2.0 * doc->documentMargin()) +
      8;
  const int height = qCeil(doc->size().height()) + 8;
  QImage image(qMax(1, width), qMax(1, height),
               QImage::Format_ARGB32_Premultiplied);
  image.fill(Qt::white);
  QPainter painter(&image);
  QAbstractTextDocumentLayout::PaintContext context;
  context.palette = QPalette();
  context.palette.setColor(QPalette::Text, text);
  context.palette.setColor(QPalette::Base, Qt::white);
  context.clip = QRectF(0, 0, image.width(), image.height());
  doc->documentLayout()->draw(&painter, context);
  painter.end();
  return image;
}

bool nearColor(const QColor &a, const QColor &b, int tolerance = 3) {
  return qAbs(a.red() - b.red()) <= tolerance &&
         qAbs(a.green() - b.green()) <= tolerance &&
         qAbs(a.blue() - b.blue()) <= tolerance;
}
} // namespace

namespace {
// Saves/restores the preferences the zoom tests override so later
// suites see the original defaults.
struct ZoomPrefsGuard {
  QVariant fontSize, zoom;
  bool hadFontSize = false, hadZoom = false;
  ZoomPrefsGuard() {
    hadFontSize = preferences().contains("fontSize");
    if (hadFontSize)
      fontSize = preferences().value("fontSize");
    hadZoom = preferences().contains("zoom");
    if (hadZoom)
      zoom = preferences().value("zoom");
  }
  ~ZoomPrefsGuard() {
    if (hadFontSize)
      preferences().setValue("fontSize", fontSize);
    else
      preferences().remove("fontSize");
    if (hadZoom)
      preferences().setValue("zoom", zoom);
    else
      preferences().remove("zoom");
    preferences().sync();
  }
};

QAction *findEditorAction(Editor &editor, const QString &text) {
  for (auto *action : editor.findChildren<QAction *>())
    if (action->text() == text)
      return action;
  for (auto *bar : editor.toolbars() + editor.contextToolbars())
    for (auto *action : bar->actions())
      if (action->text() == text)
        return action;
  if (editor.officeWidget() && editor.officeWidget()->menuWidget())
    for (auto *action :
         editor.officeWidget()->menuWidget()->findChildren<QAction *>())
      if (action->text() == text)
        return action;
  return nullptr;
}
} // namespace

class EditorTests : public QObject {
  Q_OBJECT

private slots:


  void writingPageInsertFromMimeDataStripsDisallowedImages() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage good(8, 8, QImage::Format_ARGB32);
    good.fill(Qt::green);
    QVERIFY(good.save(QDir(dir.path()).filePath("assets/ok.png"), "PNG"));
    QImage secret(8, 8, QImage::Format_ARGB32);
    secret.fill(Qt::red);
    QVERIFY(secret.save(QDir(dir.path()).filePath("secret.png"), "PNG"));

    WritingPage page;
    QVERIFY(dynamic_cast<GuidanceDocument *>(page.document()));
    QMimeData mime;
    mime.setHtml(QStringLiteral(
        "<p>hello</p>"
        "<img src=\"https://example.com/a.png\">"
        "<img src=\"file:///tmp/secret.png\">"
        "<img src=\"assets/../secret.png\">"
        "<img src=\"assets/ok.png\">"));
    page.insertFromMimeData(&mime);

    int images = 0;
    for (auto b = page.document()->begin(); b.isValid(); b = b.next()) {
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const auto format = it.fragment().charFormat();
        if (!format.isImageFormat())
          continue;
        ++images;
        QCOMPARE(format.toImageFormat().name(),
                 QStringLiteral("assets/ok.png"));
      }
    }
    QCOMPARE(images, 1);
    QVERIFY(page.toPlainText().contains(QStringLiteral("hello")));
    QVERIFY(!page.document()
                 ->resource(QTextDocument::ImageResource,
                            QUrl::fromLocalFile(
                                QDir(dir.path()).filePath("secret.png")))
                 .isValid());
  }



  void pasteReportsDroppedImages() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    auto dataUrlFor = [](const QColor &color) {
      QImage image(8, 8, QImage::Format_ARGB32);
      image.fill(color);
      QByteArray bytes;
      QBuffer buffer(&bytes);
      buffer.open(QIODevice::WriteOnly);
      if (!image.save(&buffer, "PNG"))
        return QString();
      return QStringLiteral("data:image/png;base64,") +
             QString::fromLatin1(bytes.toBase64());
    };
    auto countImages = [](QTextDocument *document) {
      int count = 0;
      for (auto b = document->begin(); b.isValid(); b = b.next())
        for (auto it = b.begin(); !it.atEnd(); ++it)
          if (it.fragment().charFormat().isImageFormat())
            ++count;
      return count;
    };
    const QString one = dataUrlFor(QColor(Qt::blue));
    QVERIFY(!one.isEmpty());

    // Under the cap with localization on: kept, nothing reported.
    {
      WritingPage page;
      int dropped = -1;
      page.droppedPasteImages = [&dropped](int n) { dropped = n; };
      QVERIFY(page.pasteHtml(
          QStringLiteral("<p>x</p><img src=\"%1\">").arg(one)));
      QCOMPARE(dropped, -1);
      QCOMPARE(countImages(page.document()), 1);
    }
    // Over the per-paste cap: the excess data: images are dropped
    // and the exact count is reported.
    {
      QString html = QStringLiteral("<p>x</p>");
      for (int i = 0; i < kMaxEmbeddedDataImagesPerPaste + 2; ++i)
        html += QStringLiteral("<img src=\"%1\">")
                    .arg(dataUrlFor(QColor(i, i * 3, i * 7)));
      WritingPage page;
      int dropped = -1;
      page.droppedPasteImages = [&dropped](int n) { dropped = n; };
      QVERIFY(page.pasteHtml(html));
      QCOMPARE(dropped, 2);
      QCOMPARE(countImages(page.document()),
               kMaxEmbeddedDataImagesPerPaste);
    }
    // Localization turned off: data: images are dropped instead of
    // being stored, and that is reported too.
    {
      preferences().setValue("copyPastedImages", false);
      WritingPage page;
      int dropped = -1;
      page.droppedPasteImages = [&dropped](int n) { dropped = n; };
      QVERIFY(page.pasteHtml(
          QStringLiteral("<p>x</p><img src=\"%1\"><img src=\"%1\">")
              .arg(one)));
      preferences().remove("copyPastedImages");
      QCOMPARE(dropped, 2);
      QCOMPARE(countImages(page.document()), 0);
      QVERIFY(page.toPlainText().contains(QStringLiteral("x")));
    }
    // Oversized paste is rejected wholesale and reported, not
    // silently dropped.
    {
      WritingPage page;
      bool tooLarge = false;
      int dropped = -1;
      page.pasteTooLarge = [&tooLarge] { tooLarge = true; };
      page.droppedPasteImages = [&dropped](int n) { dropped = n; };
      const QString huge = QStringLiteral("<p>") +
                           QString(16 * 1024 * 1024 + 1, QChar('x')) +
                           QStringLiteral("</p>");
      QVERIFY(!page.pasteHtml(huge));
      QVERIFY(tooLarge);
      QCOMPARE(dropped, -1);
      QVERIFY(page.toPlainText().isEmpty());
    }
    // Through the Editor the notices land on the status line.
    {
      Editor editor;
      editor.resize(900, 600);
      editor.edited = [](const QString &, const QString &) {};
      editor.load(QStringLiteral("start\n"), QString());
      auto *page = static_cast<WritingPage *>(
          editor.findChild<QTextEdit *>());
      QVERIFY(page);
      auto *office = editor.officeWidget();
      QVERIFY(office);
      QVERIFY(page->pasteHtml(
          QStringLiteral("<p>x</p><img src=\"https://example.com/a.png\">")));
      QVERIFY(office->statusText().contains(QStringLiteral("已丢弃")));
      const QString huge = QStringLiteral("<p>") +
                           QString(16 * 1024 * 1024 + 1, QChar('y')) +
                           QStringLiteral("</p>");
      QVERIFY(!page->pasteHtml(huge));
      QVERIFY(office->statusText().contains(QStringLiteral("过大")));
    }
  }



  void multiLineSelectionDoesNotSeedSearch() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));

    Editor editor;
    editor.resize(900, 600);
    editor.edited = [](const QString &, const QString &) {};
    editor.load(QStringLiteral("Alpha beta\n\nGamma delta\n"), QString());
    auto *office = editor.officeWidget();
    QVERIFY(office);
    auto selectRange = [&editor](int from, int to) {
      QTextCursor cursor(editor.activeDocument());
      cursor.setPosition(from);
      cursor.setPosition(to, QTextCursor::KeepAnchor);
      editor.setActiveCursor(cursor);
    };
    // Single-line selection seeds the find field as before.
    selectRange(6, 10);
    office->showSearch();
    QCOMPARE(office->searchText(), QStringLiteral("beta"));
    // A selection spanning paragraphs does not seed (and clears
    // whatever was there) instead of inserting line breaks.
    selectRange(6, 14);
    office->setSearchText(QStringLiteral("previous"));
    office->showSearch();
    QCOMPARE(office->searchText(), QString());
  }



  void editorSerializationIsDebouncedAndFlushed() {
    Editor editor;
    editor.resize(900, 600);
    QStringList bodies, riches;
    editor.edited = [&bodies, &riches](const QString &body,
                                       const QString &rich) {
      bodies << body;
      riches << rich;
    };
    editor.load(QStringLiteral("hello"), QString());
    QVERIFY(bodies.isEmpty());

    auto appendActive = [&editor](const QString &text) {
      QTextCursor cursor(editor.activeDocument());
      cursor.movePosition(QTextCursor::End);
      cursor.insertText(text);
      editor.setActiveCursor(cursor);
    };

    // Typing does not serialize immediately; an explicit flush
    // delivers exactly one edited() with the current content.
    appendActive(QStringLiteral(" world"));
    QVERIFY(bodies.isEmpty());
    QVERIFY(editor.flushPendingEdits());
    QCOMPARE(bodies.size(), 1);
    QVERIFY(bodies.last().contains(QStringLiteral("hello world")));
    QVERIFY(riches.last().contains(QStringLiteral("hello world")));
    QVERIFY(!editor.flushPendingEdits());
    QCOMPARE(bodies.size(), 1);

    // The debounce timer delivers on its own after the interval.
    appendActive(QStringLiteral("!"));
    QVERIFY(bodies.size() == 1);
    QTest::qWait(250);
    QCOMPARE(bodies.size(), 2);
    QVERIFY(bodies.last().contains(QStringLiteral("hello world!")));

    // Switching to source flushes the rich edit first, so the
    // source view already contains it.
    appendActive(QStringLiteral("?"));
    QCOMPARE(bodies.size(), 2);
    editor.setSourceMode(true);
    QCOMPARE(bodies.size(), 3);
    QVERIFY(bodies.last().contains(QStringLiteral("hello world!?")));
    QVERIFY(editor.activeDocument()->toPlainText().contains(
        QStringLiteral("hello world!?")));

    // A source edit is flushed by switching back, and renders.
    appendActive(QStringLiteral(" src"));
    QCOMPARE(bodies.size(), 3);
    editor.setSourceMode(false);
    QCOMPARE(bodies.size(), 4);
    QVERIFY(bodies.last().contains(QStringLiteral("src")));
    QVERIFY(editor.activeDocument()->toPlainText().contains(
        QStringLiteral("src")));

    // Loading another entry flushes the outgoing edit first, then
    // replaces the document.
    appendActive(QStringLiteral(" last"));
    QCOMPARE(bodies.size(), 4);
    editor.load(QStringLiteral("fresh"), QString());
    QCOMPARE(bodies.size(), 5);
    QVERIFY(bodies.last().contains(QStringLiteral("last")));
    QCOMPARE(editor.activeDocument()->toPlainText().trimmed(),
             QStringLiteral("fresh"));
  }

  void extremeHeadingMetadataThroughEditorAndClipboard() {
    // heading = 2e9 in stored metadata must be rejected at the
    // document boundary: load/render and the outline rebuild stay
    // safe, and even a programmatically forced out-of-range level
    // is clamped before the outline allocates its indent string.
    QJsonArray blocks;
    blocks.append(QJsonObject{{"block", 0}, {"heading", 2000000000}});
    blocks.append(QJsonObject{{"block", 1}, {"heading", 2}});
    const QString rich =
        QStringLiteral("<p>evil</p><p>good</p>\n<!--Guidance:") +
        QJsonDocument(blocks).toJson(QJsonDocument::Compact).toBase64() +
        QStringLiteral("-->");
    Editor editor;
    editor.resize(900, 600);
    editor.edited = [](const QString &, const QString &) {};
    editor.load(QStringLiteral("evil\ngood\n"), rich);
    auto *doc = editor.activeDocument();
    QVERIFY(doc);
    QCOMPARE(doc->findBlockByNumber(0).blockFormat().headingLevel(), 0);
    QCOMPARE(doc->findBlockByNumber(1).blockFormat().headingLevel(), 2);

    // Force an out-of-range level onto a block and let the
    // debounced outline rebuild run: the indent must come out at
    // the level-6 width, not an allocation sized by the raw value.
    {
      auto *page = static_cast<WritingPage *>(
          editor.findChild<QTextEdit *>());
      QVERIFY(page);
      QTextCursor cursor(page->document());
      cursor.setPosition(doc->findBlockByNumber(0).position());
      QTextBlockFormat format;
      format.setHeadingLevel(2000000000);
      cursor.setBlockFormat(format);
    }
    QTest::qWait(300);
    bool sawEvil = false;
    for (auto *outline : editor.findChildren<QListWidget *>()) {
      for (int i = 0; i < outline->count(); ++i) {
        const QString text = outline->item(i)->text();
        if (!text.contains(QStringLiteral("evil")))
          continue;
        sawEvil = true;
        QCOMPARE(text.count(QChar(0x3000)),
                 2 * (RichDocument::kMaxHeadingLevel - 1));
        QVERIFY(text.size() < 64);
      }
    }
    QVERIFY(sawEvil);

    // The clipboard rich path goes through the same read() gate.
    WritingPage page;
    page.resize(900, 600);
    QMimeData mime;
    mime.setData(QStringLiteral("application/x-guidance-rich"),
                 rich.toUtf8());
    QVERIFY(page.insertGuidanceRich(&mime));
    QVERIFY(page.toPlainText().contains(QStringLiteral("evil")));
    for (auto b = page.document()->begin(); b.isValid(); b = b.next())
      QVERIFY(b.blockFormat().headingLevel() >= 0 &&
              b.blockFormat().headingLevel() <=
                  RichDocument::kMaxHeadingLevel);
  }



  void imageFittingIgnoresExtremeWantedSize() {
    // A wanted display size of 1e308 (crafted metadata) must not
    // be trusted by fitLargeImages(): the image keeps its real
    // size and the bogus properties are dropped.
    WritingPage page;
    page.resize(320, 400);
    QTextImageFormat format;
    format.setName(QStringLiteral("assets/ok.png"));
    format.setWidth(100);
    format.setHeight(100);
    format.setProperty(ImageMeta::WantedWidth, 1e308);
    format.setProperty(ImageMeta::WantedHeight, 1e308);
    QTextCursor cursor(page.document());
    cursor.insertImage(format);
    page.fitLargeImages();
    const auto fitted =
        charFormatAt(page.document(), 0).toImageFormat();
    QCOMPARE(fitted.name(), QStringLiteral("assets/ok.png"));
    QCOMPARE(fitted.width(), 100.0);
    QCOMPARE(fitted.height(), 100.0);
    QVERIFY(!fitted.hasProperty(ImageMeta::WantedWidth));
    QVERIFY(!fitted.hasProperty(ImageMeta::WantedHeight));
  }


  void highlightActionIsVisibleTogglesAndUndoesInOneStep() {
    ColorPrefsGuard guard;
    preferences().setValue("highlightColor", "#00ff00");
    preferences().sync();
    Editor editor;
    editor.resize(900, 600);
    editor.edited = [](const QString &, const QString &) {};
    editor.load(QStringLiteral("alpha beta\n"), QString());
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    auto *doc = editor.activeDocument();
    QVERIFY(doc);
    auto *bar = formatToolbarOf(editor);
    QVERIFY(bar);
    auto *highlight = toolbarAction(bar, QStringLiteral("高亮"));
    QVERIFY(highlight);
    auto select = [&](int from, int to) {
      QTextCursor cursor(doc);
      cursor.setPosition(from);
      cursor.setPosition(to, QTextCursor::KeepAnchor);
      page->setTextCursor(cursor);
    };
    auto alphaFormat = [&] { return charFormatAt(doc, 0); };

    select(0, 5);
    QVERIFY(page->textCursor().hasSelection());
    highlight->trigger();
    // Collapsing makes the applied background immediately visible
    // instead of leaving it hidden under Qt's selection overlay.
    QVERIFY(!page->textCursor().hasSelection());
    QCOMPARE(page->textCursor().position(), 5);
    QCOMPARE(alphaFormat().background().color(), QColor("#00ff00"));
    QCOMPARE(alphaFormat().background().style(), Qt::SolidPattern);
    QCOMPARE(alphaFormat().foreground().style(), Qt::NoBrush);
    QCOMPARE(page->currentCharFormat().background().color(),
             QColor("#00ff00"));
    QVERIFY(highlight->isChecked());
    // A single undo/redo step reverts/reapplies the whole selection edit.
    page->undo();
    QCOMPARE(alphaFormat().background().style(), Qt::NoBrush);
    QCOMPARE(alphaFormat().foreground().style(), Qt::NoBrush);
    page->redo();
    QCOMPARE(alphaFormat().background().color(), QColor("#00ff00"));

    // Re-selecting and triggering the same color toggles it off.
    select(0, 5);
    highlight->trigger();
    QVERIFY(!page->textCursor().hasSelection());
    QCOMPARE(page->textCursor().position(), 5);
    QCOMPARE(alphaFormat().background().style(), Qt::NoBrush);
    QCOMPARE(alphaFormat().foreground().style(), Qt::NoBrush);
    QVERIFY(!highlight->isChecked());
    // One undo restores the highlight; a second undoes the first apply.
    page->undo();
    QCOMPARE(alphaFormat().background().color(), QColor("#00ff00"));
    page->undo();
    QCOMPARE(alphaFormat().background().style(), Qt::NoBrush);
  }

  void colorControlsUseIndependentPreferencesAndPalette() {
    ColorPrefsGuard guard;
    preferences().remove("highlightColor");
    preferences().remove("fontColor");
    preferences().sync();
    QCOMPARE(Formatting::textColor(true), QColor("#ffff00"));
    QCOMPARE(Formatting::textColor(false), QColor("#ff0000"));
    preferences().setValue("highlightColor", "#00ff00");
    preferences().setValue("fontColor", "#0070c0");
    preferences().sync();

    Editor editor;
    editor.resize(900, 600);
    editor.edited = [](const QString &, const QString &) {};
    editor.load(QStringLiteral("alpha beta\n"), QString());
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    auto *doc = editor.activeDocument();
    auto *bar = formatToolbarOf(editor);
    QVERIFY(bar);
    auto *highlightButton =
        bar->findChild<QToolButton *>("highlightColorButton");
    auto *fontButton = bar->findChild<QToolButton *>("fontColorButton");
    QVERIFY(highlightButton);
    QVERIFY(fontButton);
    QCOMPARE(highlightButton->popupMode(), QToolButton::MenuButtonPopup);
    QCOMPARE(fontButton->popupMode(), QToolButton::MenuButtonPopup);
    QVERIFY(highlightButton->toolTip().contains("#00ff00"));
    QVERIFY(fontButton->toolTip().contains("#0070c0"));
    auto *highlightAction = toolbarAction(bar, QStringLiteral("高亮"));
    auto *fontAction = toolbarAction(bar, QStringLiteral("文字颜色"));
    QVERIFY(highlightAction && highlightAction->isCheckable());
    QVERIFY(fontAction && fontAction->isCheckable());

    auto select = [&](int from, int to) {
      QTextCursor cursor(doc);
      cursor.setPosition(from);
      cursor.setPosition(to, QTextCursor::KeepAnchor);
      page->setTextCursor(cursor);
    };
    // Main buttons reuse the stored preferences and toggle independently.
    select(0, 5);
    highlightAction->trigger();
    QCOMPARE(charFormatAt(doc, 0).background().color(), QColor("#00ff00"));
    QCOMPARE(charFormatAt(doc, 0).foreground().style(), Qt::NoBrush);
    select(6, 10);
    fontAction->trigger();
    QCOMPARE(charFormatAt(doc, 6).foreground().color(), QColor("#0070c0"));
    QCOMPARE(charFormatAt(doc, 6).background().style(), Qt::NoBrush);

    auto paletteTile = [](QMenu *menu, const QString &hex) {
      QWidget *palette = nullptr;
      for (auto *action : menu->actions())
        if (auto *widgetAction = qobject_cast<QWidgetAction *>(action))
          palette = widgetAction->defaultWidget();
      if (!palette)
        return static_cast<QToolButton *>(nullptr);
      for (auto *tile : palette->findChildren<QToolButton *>())
        if (tile->toolTip() == hex)
          return tile;
      return static_cast<QToolButton *>(nullptr);
    };
    auto *highlightMenu = highlightButton->menu();
    QVERIFY(highlightMenu);
    bool hasClear = false, hasOther = false;
    for (auto *action : highlightMenu->actions()) {
      hasClear |= action->text() == QStringLiteral("无颜色");
      hasOther |= action->text() == QStringLiteral("其他颜色…");
    }
    QVERIFY(hasClear);
    QVERIFY(hasOther);
    auto *tile = paletteTile(highlightMenu, QStringLiteral("#0070c0"));
    QVERIFY(tile);
    select(0, 5);
    tile->click();
    QCoreApplication::processEvents();
    QCOMPARE(preferences().value("highlightColor").toString(),
             QStringLiteral("#0070c0"));
    QCOMPARE(charFormatAt(doc, 0).background().color(), QColor("#0070c0"));
    QVERIFY(highlightAction->toolTip().contains("#0070c0"));
    QVERIFY(highlightAction->isChecked());

    // The format menu retains the named custom-color entry and has
    // explicit clear actions for each property.
    auto *office = editor.officeWidget();
    QVERIFY(office);
    QAction *customHighlight = nullptr, *customFont = nullptr;
    QAction *clearHighlight = nullptr, *clearFont = nullptr;
    for (auto *action : office->findChildren<QAction *>()) {
      if (action->text() == QStringLiteral("高亮颜色…"))
        customHighlight = action;
      else if (action->text() == QStringLiteral("字体颜色…"))
        customFont = action;
      else if (action->text() == QStringLiteral("清除高亮"))
        clearHighlight = action;
      else if (action->text() == QStringLiteral("清除文字颜色"))
        clearFont = action;
    }
    QVERIFY(customHighlight);
    QVERIFY(customFont);
    QVERIFY(clearHighlight);
    QVERIFY(clearFont);
    QVERIFY(customHighlight->toolTip().contains("#0070c0"));

    QAction *clearMenuAction = nullptr;
    for (auto *action : highlightMenu->actions())
      if (action->text() == QStringLiteral("无颜色"))
        clearMenuAction = action;
    QVERIFY(clearMenuAction);
    select(0, 5);
    clearMenuAction->trigger();
    QCOMPARE(charFormatAt(doc, 0).background().style(), Qt::NoBrush);
    QVERIFY(!highlightAction->isChecked());
    // Clearing one property never touches the other.
    select(0, 5);
    highlightAction->trigger();
    select(0, 5);
    fontAction->trigger();
    QCOMPARE(charFormatAt(doc, 0).background().color(), QColor("#0070c0"));
    QCOMPARE(charFormatAt(doc, 0).foreground().color(), QColor("#0070c0"));
    select(0, 5);
    clearHighlight->trigger();
    QCOMPARE(charFormatAt(doc, 0).background().style(), Qt::NoBrush);
    QCOMPARE(charFormatAt(doc, 0).foreground().color(), QColor("#0070c0"));
    select(0, 5);
    highlightAction->trigger();
    select(0, 5);
    clearFont->trigger();
    QCOMPARE(charFormatAt(doc, 0).background().color(), QColor("#0070c0"));
    QCOMPARE(charFormatAt(doc, 0).foreground().style(), Qt::NoBrush);
    QCOMPARE(preferences().value("highlightColor").toString(),
             QStringLiteral("#0070c0"));
    QCOMPARE(preferences().value("fontColor").toString(),
             QStringLiteral("#0070c0"));
  }

  void colorIndependenceMixedToggleNoSelectionAndCodeGuards() {
    ColorPrefsGuard guard;
    WritingPage page;
    page.resize(700, 500);
    Formatting formatting(&page);
    page.setPlainText(QStringLiteral("one two three\n\n"));
    auto *doc = page.document();
    auto select = [&](int from, int to) {
      QTextCursor cursor(doc);
      cursor.setPosition(from);
      cursor.setPosition(to, QTextCursor::KeepAnchor);
      page.setTextCursor(cursor);
    };
    auto formatAt = [&](int pos) { return charFormatAt(doc, pos); };

    select(0, 3);
    formatting.applyColor(false, QColor("#112233"));
    QCOMPARE(formatAt(0).foreground().color(), QColor("#112233"));
    QCOMPARE(formatAt(0).background().style(), Qt::NoBrush);
    QVERIFY(!page.textCursor().hasSelection());
    QCOMPARE(page.textCursor().position(), 3);

    select(0, 3);
    formatting.applyColor(true, QColor("#ffff00"));
    QCOMPARE(formatAt(0).foreground().color(), QColor("#112233"));
    QCOMPARE(formatAt(0).background().color(), QColor("#ffff00"));

    select(0, 3);
    formatting.applyColor(false, QColor());
    QCOMPARE(formatAt(0).foreground().style(), Qt::NoBrush);
    QCOMPARE(formatAt(0).background().color(), QColor("#ffff00"));

    select(0, 3);
    formatting.applyColor(false, QColor("#445566"));
    formatting.applyColor(true, QColor());
    QCOMPARE(formatAt(0).background().style(), Qt::NoBrush);
    QCOMPARE(formatAt(0).foreground().color(), QColor("#445566"));

    // Explicit clear removes the property regardless of mixed values.
    select(0, 3);
    formatting.applyColor(true, QColor("#ffff00"));
    select(4, 7);
    formatting.applyColor(true, QColor("#00ff00"));
    select(0, 7);
    formatting.applyColor(true, QColor());
    QCOMPARE(formatAt(0).background().style(), Qt::NoBrush);
    QCOMPARE(formatAt(4).background().style(), Qt::NoBrush);
    QCOMPARE(formatAt(0).foreground().color(), QColor("#445566"));

    // Toggle on a mixed selection applies to all, then removes on the
    // next toggle once every target fragment matches.
    select(0, 3);
    formatting.applyColor(true, QColor("#ffff00"));
    select(4, 7);
    formatting.applyColor(true, QColor("#00ff00"));
    select(0, 7);
    formatting.applyColor(true, QColor("#ffff00"), true);
    QCOMPARE(formatAt(0).background().color(), QColor("#ffff00"));
    QCOMPARE(formatAt(4).background().color(), QColor("#ffff00"));
    // One undo restores the mixed pre-toggle state as a whole.
    doc->undo();
    QCOMPARE(formatAt(0).background().color(), QColor("#ffff00"));
    QCOMPARE(formatAt(4).background().color(), QColor("#00ff00"));
    doc->redo();
    QCOMPARE(formatAt(4).background().color(), QColor("#ffff00"));
    select(0, 7);
    formatting.applyColor(true, QColor("#ffff00"), true);
    QCOMPARE(formatAt(0).background().style(), Qt::NoBrush);
    QCOMPARE(formatAt(4).background().style(), Qt::NoBrush);

    // Uniform different color: toggle applies the requested color.
    select(0, 3);
    formatting.applyColor(true, QColor("#00ff00"));
    formatting.applyColor(true, QColor("#ffff00"), true);
    QCOMPARE(formatAt(0).background().color(), QColor("#ffff00"));
    // No selection: a plain word under the cursor is formatted and
    // the selection is collapsed to its end.
    {
      QTextCursor cursor(doc);
      cursor.setPosition(5);
      page.setTextCursor(cursor);
    }
    formatting.applyColor(true, QColor("#ffff00"), true);
    QCOMPARE(formatAt(4).background().color(), QColor("#ffff00"));
    QVERIFY(!page.textCursor().hasSelection());
    QCOMPARE(page.textCursor().position(), 7);
    {
      QTextCursor cursor(doc);
      cursor.setPosition(5);
      page.setTextCursor(cursor);
    }
    formatting.applyColor(true, QColor("#ffff00"), true);
    QCOMPARE(formatAt(4).background().style(), Qt::NoBrush);
    QVERIFY(!page.textCursor().hasSelection());
    QCOMPARE(page.textCursor().position(), 7);

    // Empty paragraph: no word, so the insertion format is changed
    // and toggling it again clears it.
    page.setPlainText(QStringLiteral("word\n"));
    QTextCursor empty(doc);
    empty.movePosition(QTextCursor::End);
    page.setTextCursor(empty);
    formatting.applyColor(true, QColor("#ffff00"), false);
    QTextCursor typed = page.textCursor();
    typed.insertText(QStringLiteral("typed"));
    page.setTextCursor(typed);
    QVERIFY(charFormatAt(doc, 5).background().color() == QColor("#ffff00"));
    {
      WritingPage emptyPage;
      emptyPage.resize(400, 300);
      Formatting emptyFormatting(&emptyPage);
      emptyPage.setPlainText(QString());
      QTextCursor cursor(emptyPage.document());
      cursor.movePosition(QTextCursor::End);
      emptyPage.setTextCursor(cursor);
      emptyFormatting.applyColor(true, QColor("#ffff00"), false);
      QCOMPARE(emptyPage.currentCharFormat().background().color(),
               QColor("#ffff00"));
      emptyFormatting.applyColor(true, QColor("#ffff00"), true);
      QCOMPARE(emptyPage.currentCharFormat().background().style(),
               Qt::NoBrush);
    }

    // Code blocks are skipped; inline code keeps its fixed-pitch
    // family while still allowing foreground/background colors.
    page.setPlainText(QString());
    WritingPage codePage;
    codePage.resize(700, 500);
    codePage.setPlainText(QStringLiteral("code\nplain inline\n"));
    Formatting codeFormatting(&codePage);
    auto *codeDoc = codePage.document();
    auto codeSelect = [&](int from, int to) {
      QTextCursor cursor(codeDoc);
      cursor.setPosition(from);
      cursor.setPosition(to, QTextCursor::KeepAnchor);
      codePage.setTextCursor(cursor);
    };
    QTextCursor codeBlock(codeDoc);
    codeBlock.setPosition(0);
    QTextBlockFormat codeBlockFormat;
    codeBlockFormat.setProperty(QTextFormat::BlockCodeLanguage,
                                QStringLiteral("cpp"));
    codeBlock.setBlockFormat(codeBlockFormat);
    const int inlineStart =
        codeDoc->toPlainText().indexOf(QStringLiteral("inline"));
    QVERIFY(inlineStart >= 0);
    {
      QTextCursor inlineCursor(codeDoc);
      inlineCursor.setPosition(inlineStart);
      inlineCursor.setPosition(inlineStart + 6, QTextCursor::KeepAnchor);
      QTextCharFormat inlineCode;
      inlineCode.setFontFixedPitch(true);
      inlineCode.setFontFamilies({QStringLiteral("Courier New")});
      inlineCursor.setCharFormat(inlineCode);
    }
    codeSelect(0, 4);
    codeFormatting.applyColor(true, QColor("#ffff00"));
    QCOMPARE(charFormatAt(codeDoc, 0).background().style(), Qt::NoBrush);
    QVERIFY(codePage.textCursor().hasSelection());
    codeSelect(0, 0);
    codeFormatting.applyColor(true, QColor("#ffff00"));
    QCOMPARE(charFormatAt(codeDoc, 0).background().style(), Qt::NoBrush);
    QVERIFY(!codePage.textCursor().hasSelection());
    codeSelect(inlineStart, inlineStart + 6);
    codeFormatting.applyColor(true, QColor("#ffff00"));
    codeSelect(inlineStart, inlineStart + 6);
    codeFormatting.applyColor(false, QColor("#112233"));
    const auto inlineFormat = charFormatAt(codeDoc, inlineStart);
    QCOMPARE(inlineFormat.background().color(), QColor("#ffff00"));
    QCOMPARE(inlineFormat.foreground().color(), QColor("#112233"));
    QVERIFY(inlineFormat.fontFixedPitch());
    QCOMPARE(inlineFormat.fontFamilies().toStringList(),
             QStringList{QStringLiteral("Courier New")});
  }

  void zoomScalesExplicitBlocksAndImagesAndRoundTrips() {
    ZoomPrefsGuard prefsGuard;
    preferences().setValue("fontSize", 12.0);
    preferences().setValue("zoom", 0);
    preferences().sync();

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage wide(400, 200, QImage::Format_ARGB32);
    wide.fill(Qt::green);
    QVERIFY(wide.save(QDir(dir.path()).filePath("assets/wide.png"), "PNG"));

    Editor editor;
    editor.resize(1000, 700);
    editor.show();
    QCoreApplication::processEvents();
    QStringList edited;
    editor.edited = [&edited](const QString &, const QString &) {
      edited << QStringLiteral("edit");
    };
    editor.load(QStringLiteral("plain text\n"), QString());
    auto *doc = richDocumentOf(editor);
    QVERIFY(doc);
    const double base = doc->defaultFont().pointSizeF();
    QCOMPARE(base, 12.0);

    // One explicit-size fragment, one list block with an explicit
    // block-char size (marker), and one explicitly sized image.
    {
      QTextCursor cursor(doc);
      cursor.movePosition(QTextCursor::End);
      cursor.insertBlock();
      QTextCharFormat explicitFormat;
      explicitFormat.setFontPointSize(20);
      cursor.insertText(QStringLiteral("explicit"), explicitFormat);
      cursor.insertBlock();
      cursor.insertText(QStringLiteral("listitem"));
      cursor.createList(QTextListFormat::ListDisc);
      QTextBlock listBlock = doc->findBlock(cursor.position());
      QVERIFY(listBlock.isValid());
      QTextCursor marker(listBlock);
      QTextCharFormat markerFormat;
      markerFormat.setFontPointSize(16);
      marker.setBlockCharFormat(markerFormat);
      QTextCursor imageCursor(doc);
      imageCursor.movePosition(QTextCursor::End);
      imageCursor.insertBlock();
      QTextImageFormat imageFormat;
      imageFormat.setName(QStringLiteral("assets/wide.png"));
      imageFormat.setWidth(200);
      imageFormat.setHeight(100);
      imageCursor.insertImage(imageFormat);
    }
    int explicitPos = -1;
    int imagePos = -1;
    int listBlockNumber = -1;
    for (auto b = doc->begin(); b.isValid(); b = b.next()) {
      if (b.text() == QStringLiteral("explicit"))
        explicitPos = b.position();
      else if (b.text() == QStringLiteral("listitem"))
        listBlockNumber = b.blockNumber();
      else if (b.text().contains(QChar::ObjectReplacementCharacter)) {
        for (auto it = b.begin(); !it.atEnd(); ++it)
          if (it.fragment().charFormat().isImageFormat())
            imagePos = it.fragment().position();
      }
    }
    QVERIFY(explicitPos >= 0);
    QVERIFY(imagePos >= 0);
    QVERIFY(listBlockNumber >= 0);
    QVERIFY(editor.flushPendingEdits());
    edited.clear();
    const int stepsBefore = doc->availableUndoSteps();
    const bool modifiedBefore = doc->isModified();

    QAction *grow = findEditorAction(editor, QStringLiteral("放大"));
    QAction *shrink = findEditorAction(editor, QStringLiteral("缩小"));
    QAction *reset = findEditorAction(editor, QStringLiteral("恢复默认大小"));
    QVERIFY(grow);
    QVERIFY(shrink);
    QVERIFY(reset);

    const auto imageFmt = [&] {
      return charFormatAt(doc, imagePos).toImageFormat();
    };
    const auto checkZoomed = [&](double factor) {
      QVERIFY2(qAbs(doc->defaultFont().pointSizeF() - base * factor) < 1e-4,
               qPrintable(QString::number(doc->defaultFont().pointSizeF())));
      const auto explicitFmt = charFormatAt(doc, explicitPos);
      QVERIFY2(qAbs(explicitFmt.fontPointSize() - 20.0 * factor) < 1e-4,
               qPrintable(QString::number(explicitFmt.fontPointSize())));
      QVERIFY(qAbs(ZoomMeta::basePointSize(explicitFmt) - 20.0) < 1e-6);
      const auto blockFmt =
          doc->findBlockByNumber(listBlockNumber).charFormat();
      QVERIFY2(qAbs(blockFmt.fontPointSize() - 16.0 * factor) < 1e-4,
               qPrintable(QString::number(blockFmt.fontPointSize())));
      QVERIFY(qAbs(ZoomMeta::basePointSize(blockFmt) - 16.0) < 1e-6);
      const auto img = imageFmt();
      QVERIFY2(qAbs(img.width() - 200.0 * factor) < 1e-3,
               qPrintable(QString::number(img.width())));
      QVERIFY2(qAbs(img.height() - 100.0 * factor) < 1e-3,
               qPrintable(QString::number(img.height())));
      QVERIFY(qAbs(ZoomMeta::baseImageWidth(img) - 200.0) < 1e-6);
      QVERIFY(qAbs(ZoomMeta::baseImageHeight(img) - 100.0) < 1e-6);
    };

    // Zoom in: every explicit size, block-char/list marker and image
    // scales with the default font, without undo/dirty/edited side effects.
    grow->trigger();
    QCoreApplication::processEvents();
    const double factorIn1 = (base + 1.0) / base;
    checkZoomed(factorIn1);
    QCOMPARE(doc->availableUndoSteps(), stepsBefore);
    QCOMPARE(doc->isModified(), modifiedBefore);
    QVERIFY(edited.isEmpty());

    // Serialization while the live document is zoomed stays logical.
    const QString markdown = Markdown::write(doc);
    QVERIFY2(markdown.contains(QStringLiteral("font-size:20pt")),
             qPrintable(markdown));
    QVERIFY2(!markdown.contains(QStringLiteral("|217x")),
             qPrintable(markdown));
    QVERIFY2(markdown.contains(QStringLiteral("|200x100]")),
             qPrintable(markdown));
    const QString rich = RichDocument::write(doc);
    {
      QTextDocument restored;
      QVERIFY(RichDocument::read(&restored, rich));
      int restoredExplicit = -1, restoredImage = -1;
      for (auto b = restored.begin(); b.isValid(); b = b.next()) {
        if (b.text() == QStringLiteral("explicit"))
          restoredExplicit = b.position();
        for (auto it = b.begin(); !it.atEnd(); ++it)
          if (it.fragment().charFormat().isImageFormat())
            restoredImage = it.fragment().position();
      }
      QVERIFY(restoredExplicit >= 0 && restoredImage >= 0);
      QVERIFY(qAbs(charFormatAt(&restored, restoredExplicit).fontPointSize() -
                   20.0) < 0.05);
      const auto restoredImg =
          charFormatAt(&restored, restoredImage).toImageFormat();
      QVERIFY(qAbs(restoredImg.width() - 200.0) < 0.1);
      QVERIFY(qAbs(restoredImg.height() - 100.0) < 0.1);
    }
    {
      const auto cleaned = prepareOutputDocument(doc);
      QVERIFY(cleaned);
      QCOMPARE(ZoomMeta::factor(cleaned.get()), 1.0);
      QVERIFY(qAbs(cleaned->defaultFont().pointSizeF() - base) < 1e-4);
      int cleanedExplicit = -1, cleanedImage = -1;
      for (auto b = cleaned->begin(); b.isValid(); b = b.next()) {
        if (b.text() == QStringLiteral("explicit"))
          cleanedExplicit = b.position();
        for (auto it = b.begin(); !it.atEnd(); ++it)
          if (it.fragment().charFormat().isImageFormat())
            cleanedImage = it.fragment().position();
      }
      QVERIFY(cleanedExplicit >= 0 && cleanedImage >= 0);
      const auto cf = charFormatAt(cleaned.get(), cleanedExplicit);
      QVERIFY(qAbs(cf.fontPointSize() - 20.0) < 1e-4);
      QVERIFY(!cf.hasProperty(ZoomMeta::PointSize));
      const auto bcf = cleaned->findBlockByNumber(listBlockNumber).charFormat();
      QVERIFY(qAbs(bcf.fontPointSize() - 16.0) < 1e-4);
      QVERIFY(!bcf.hasProperty(ZoomMeta::PointSize));
      const auto img =
          charFormatAt(cleaned.get(), cleanedImage).toImageFormat();
      QVERIFY(qAbs(img.width() - 200.0) < 1e-4);
      QVERIFY(qAbs(img.height() - 100.0) < 1e-4);
      QVERIFY(!img.hasProperty(ZoomMeta::ImageWidth));
      QVERIFY(!img.hasProperty(ZoomMeta::ImageHeight));
    }

    // Repeated zoom in/out then reset returns exact base sizes and
    // keeps logical metadata stable (no cumulative scaling).
    grow->trigger();
    QCoreApplication::processEvents();
    checkZoomed((base + 2.0) / base);
    shrink->trigger();
    QCoreApplication::processEvents();
    checkZoomed(factorIn1);
    reset->trigger();
    QCoreApplication::processEvents();
    QVERIFY(qAbs(doc->defaultFont().pointSizeF() - base) < 1e-4);
    QCOMPARE(ZoomMeta::factor(doc), 1.0);
    QVERIFY(!ZoomMeta::hasZoomState(doc));
    const auto resetExplicit = charFormatAt(doc, explicitPos);
    QVERIFY(qAbs(resetExplicit.fontPointSize() - 20.0) < 1e-4);
    QVERIFY(!resetExplicit.hasProperty(ZoomMeta::PointSize));
    const auto resetBlock =
        doc->findBlockByNumber(listBlockNumber).charFormat();
    QVERIFY(qAbs(resetBlock.fontPointSize() - 16.0) < 1e-4);
    QVERIFY(!resetBlock.hasProperty(ZoomMeta::PointSize));
    const auto resetImage = imageFmt();
    QVERIFY(qAbs(resetImage.width() - 200.0) < 1e-4);
    QVERIFY(qAbs(resetImage.height() - 100.0) < 1e-4);
    QVERIFY(!resetImage.hasProperty(ZoomMeta::ImageWidth));
    QVERIFY(!resetImage.hasProperty(ZoomMeta::ImageHeight));
    QCOMPARE(doc->availableUndoSteps(), stepsBefore);
    QCOMPARE(doc->isModified(), modifiedBefore);
    QVERIFY(edited.isEmpty());

    // Creating a heading while zoomed stores the logical heading size
    // (12pt * 2) and displays it scaled.
    grow->trigger();
    QCoreApplication::processEvents();
    {
      QTextCursor inside(doc);
      inside.setPosition(0);
      editor.setActiveCursor(inside);
      QAction *heading1 = findEditorAction(editor, QStringLiteral("标题 1"));
      QVERIFY(heading1);
      heading1->trigger();
      QCoreApplication::processEvents();
      const auto headingBlock = doc->findBlockByNumber(0);
      QCOMPARE(headingBlock.blockFormat().headingLevel(), 1);
      const auto headingFmt = charFormatAt(doc, headingBlock.position());
      QVERIFY2(qAbs(headingFmt.fontPointSize() - 24.0 * factorIn1) < 1e-4,
               qPrintable(QString::number(headingFmt.fontPointSize())));
      QVERIFY(qAbs(ZoomMeta::basePointSize(headingFmt) - 24.0) < 1e-4);
    }
  }

  void pagedOutputFitsZoomedDocumentAtLogicalSizes() {
    ZoomPrefsGuard prefsGuard;
    preferences().setValue("fontSize", 12.0);
    preferences().setValue("zoom", 1);
    preferences().sync();

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage wide(400, 200, QImage::Format_ARGB32);
    wide.fill(Qt::green);
    QVERIFY(wide.save(QDir(dir.path()).filePath("assets/wide.png"), "PNG"));

    QTextDocument saved;
    QFont savedFont = saved.defaultFont();
    savedFont.setPointSizeF(12.0);
    saved.setDefaultFont(savedFont);
    QTextCursor cursor(&saved);
    cursor.insertText(QStringLiteral("plain "));
    QTextCharFormat explicitFormat;
    explicitFormat.setFontPointSize(20);
    cursor.insertText(QStringLiteral("explicit"), explicitFormat);
    cursor.insertBlock();
    cursor.insertText(QStringLiteral("Heading"));
    cursor.insertBlock();
    QTextImageFormat savedImage;
    savedImage.setName(QStringLiteral("assets/wide.png"));
    savedImage.setWidth(200);
    savedImage.setHeight(100);
    cursor.insertImage(savedImage);
    const QString savedRich = RichDocument::write(&saved);

    Editor editor;
    editor.resize(1000, 700);
    editor.show();
    QCoreApplication::processEvents();
    editor.edited = [](const QString &, const QString &) {};
    editor.load(QString(), savedRich);
    auto *doc = richDocumentOf(editor);
    QVERIFY(doc);
    const double factor = 13.0 / 12.0;
    QVERIFY(qAbs(doc->defaultFont().pointSizeF() - 13.0) < 1e-3);
    int explicitPos = -1, headingPos = -1, imagePos = -1;
    for (auto b = doc->begin(); b.isValid(); b = b.next()) {
      if (b.text().contains(QStringLiteral("explicit")))
        explicitPos =
            b.position() + b.text().indexOf(QStringLiteral("explicit"));
      if (b.text() == QStringLiteral("Heading"))
        headingPos = b.position();
      for (auto it = b.begin(); !it.atEnd(); ++it)
        if (it.fragment().charFormat().isImageFormat())
          imagePos = it.fragment().position();
    }
    QVERIFY(explicitPos >= 0 && headingPos >= 0 && imagePos >= 0);
    QAction *headingAction = findEditorAction(editor, QStringLiteral("标题 1"));
    QVERIFY(headingAction);
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    {
      QTextCursor headingCursor(doc);
      headingCursor.setPosition(headingPos);
      headingCursor.setPosition(headingPos + 7, QTextCursor::KeepAnchor);
      page->setTextCursor(headingCursor);
      headingAction->trigger();
      QCoreApplication::processEvents();
    }
    QVERIFY(qAbs(charFormatAt(doc, explicitPos).fontPointSize() -
                 20.0 * factor) < 1e-3);
    const double liveHeadingSize = charFormatAt(doc, headingPos).fontPointSize();
    QVERIFY2(qAbs(liveHeadingSize - 24.0 * factor) < 1e-3,
             qPrintable(QStringLiteral("heading %1 expected %2")
                            .arg(liveHeadingSize)
                            .arg(24.0 * factor)));
    const auto liveImage =
        charFormatAt(doc, imagePos).toImageFormat();
    QVERIFY(qAbs(liveImage.width() - 200.0 * factor) < 1e-2);
    QVERIFY(qAbs(liveImage.height() - 100.0 * factor) < 1e-2);

    auto cleaned = prepareOutputDocument(doc);
    QVERIFY(cleaned);
    fitOutputDocumentToPage(cleaned.get(), 150.0);
    QCOMPARE(ZoomMeta::factor(cleaned.get()), 1.0);
    QVERIFY(qAbs(cleaned->defaultFont().pointSizeF() - 12.0) < 1e-3);
    const auto explicitFmt = charFormatAt(cleaned.get(), explicitPos);
    QVERIFY(qAbs(explicitFmt.fontPointSize() - 20.0) < 1e-4);
    QVERIFY(!explicitFmt.hasProperty(ZoomMeta::PointSize));
    const auto headingFmt = charFormatAt(cleaned.get(), headingPos);
    QVERIFY(qAbs(headingFmt.fontPointSize() - 24.0) < 1e-4);
    QVERIFY(!headingFmt.hasProperty(ZoomMeta::PointSize));
    const auto fittedImage =
        charFormatAt(cleaned.get(), imagePos).toImageFormat();
    QVERIFY(qAbs(fittedImage.width() - 150.0) < 1e-2);
    QVERIFY(qAbs(fittedImage.height() - 75.0) < 1e-2);
    QVERIFY(!fittedImage.hasProperty(ZoomMeta::ImageWidth));
    QVERIFY(!fittedImage.hasProperty(ZoomMeta::ImageHeight));

    // The live zoomed document stays untouched by paged fitting.
    QVERIFY(qAbs(doc->defaultFont().pointSizeF() - 13.0) < 1e-3);
    QVERIFY(qAbs(ZoomMeta::factor(doc) - factor) < 1e-4);
    const auto liveAfter =
        charFormatAt(doc, imagePos).toImageFormat();
    QVERIFY(qAbs(liveAfter.width() - 200.0 * factor) < 1e-2);
    QVERIFY(qAbs(liveAfter.height() - 100.0 * factor) < 1e-2);
  }

  void zoomLoadSavedBodyAppliesZoomAndCleansOutputs() {
    ZoomPrefsGuard prefsGuard;
    preferences().setValue("fontSize", 12.0);
    preferences().setValue("zoom", 1);
    preferences().sync();

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage wide(400, 200, QImage::Format_ARGB32);
    wide.fill(Qt::green);
    QVERIFY(wide.save(QDir(dir.path()).filePath("assets/wide.png"), "PNG"));

    // Saved rich document at logical sizes (base 12pt).
    QTextDocument saved;
    QFont savedFont = saved.defaultFont();
    savedFont.setPointSizeF(12.0);
    saved.setDefaultFont(savedFont);
    QTextCursor sc(&saved);
    sc.insertText(QStringLiteral("plain "));
    QTextCharFormat explicitFormat;
    explicitFormat.setFontPointSize(20);
    sc.insertText(QStringLiteral("explicit"), explicitFormat);
    sc.insertBlock();
    QTextImageFormat image;
    image.setName(QStringLiteral("assets/wide.png"));
    image.setWidth(200);
    image.setHeight(100);
    sc.insertImage(image);
    const QString savedRich = RichDocument::write(&saved);
    const QString savedMarkdown = Markdown::write(&saved);

    Editor editor;
    editor.resize(1000, 700);
    editor.show();
    QCoreApplication::processEvents();
    editor.edited = [](const QString &, const QString &) {};
    editor.load(QString(), savedRich);
    auto *doc = richDocumentOf(editor);
    QVERIFY(doc);
    const double factor = 13.0 / 12.0;
    QVERIFY(qAbs(doc->defaultFont().pointSizeF() - 13.0) < 1e-3);
    int explicitPos = -1;
    int imagePos = -1;
    for (auto b = doc->begin(); b.isValid(); b = b.next()) {
      if (b.text().contains(QStringLiteral("explicit")))
        explicitPos = b.position() + b.text().indexOf(QStringLiteral("explicit"));
      for (auto it = b.begin(); !it.atEnd(); ++it)
        if (it.fragment().charFormat().isImageFormat())
          imagePos = it.fragment().position();
    }
    QVERIFY(explicitPos >= 0 && imagePos >= 0);
    const auto loadedExplicit = charFormatAt(doc, explicitPos);
    QVERIFY(qAbs(loadedExplicit.fontPointSize() - 20.0 * factor) < 1e-3);
    QVERIFY(qAbs(ZoomMeta::basePointSize(loadedExplicit) - 20.0) < 1e-4);
    const auto loadedImage =
        charFormatAt(doc, imagePos).toImageFormat();
    QVERIFY(qAbs(loadedImage.width() - 200.0 * factor) < 1e-2);
    QVERIFY(qAbs(loadedImage.height() - 100.0 * factor) < 1e-2);
    QVERIFY(qAbs(ZoomMeta::baseImageWidth(loadedImage) - 200.0) < 1e-4);

    // Saving rich/markdown/export/copy output remains unzoomed logical.
    const QString markdown = Markdown::write(doc);
    QVERIFY2(markdown.contains(QStringLiteral("font-size:20pt")),
             qPrintable(markdown));
    QVERIFY2(markdown.contains(QStringLiteral("|200x100]")),
             qPrintable(markdown));
    const QString rich = RichDocument::write(doc);
    {
      QTextDocument restored;
      QVERIFY(RichDocument::read(&restored, rich));
      int rp = -1, ri = -1;
      for (auto b = restored.begin(); b.isValid(); b = b.next()) {
        if (b.text().contains(QStringLiteral("explicit")))
          rp = b.position() +
               b.text().indexOf(QStringLiteral("explicit"));
        for (auto it = b.begin(); !it.atEnd(); ++it)
          if (it.fragment().charFormat().isImageFormat())
            ri = it.fragment().position();
      }
      QVERIFY(rp >= 0 && ri >= 0);
      QVERIFY(qAbs(charFormatAt(&restored, rp).fontPointSize() - 20.0) < 0.05);
      const auto riImg = charFormatAt(&restored, ri).toImageFormat();
      QVERIFY(qAbs(riImg.width() - 200.0) < 0.1);
    }
    {
      const auto cleaned = prepareOutputDocument(doc);
      QVERIFY(cleaned);
      QCOMPARE(ZoomMeta::factor(cleaned.get()), 1.0);
      QVERIFY(qAbs(cleaned->defaultFont().pointSizeF() - 12.0) < 1e-3);
      int cp = -1, ci = -1;
      for (auto b = cleaned->begin(); b.isValid(); b = b.next()) {
        if (b.text().contains(QStringLiteral("explicit")))
          cp = b.position() +
               b.text().indexOf(QStringLiteral("explicit"));
        for (auto it = b.begin(); !it.atEnd(); ++it)
          if (it.fragment().charFormat().isImageFormat())
            ci = it.fragment().position();
      }
      QVERIFY(cp >= 0 && ci >= 0);
      QVERIFY(qAbs(charFormatAt(cleaned.get(), cp).fontPointSize() - 20.0) <
              0.05);
      const auto ciImg = charFormatAt(cleaned.get(), ci).toImageFormat();
      QVERIFY(qAbs(ciImg.width() - 200.0) < 0.1);
    }
    {
      QTextCursor all(doc);
      all.select(QTextCursor::Document);
      editor.setActiveCursor(all);
      auto *page = static_cast<WritingPage *>(
          editor.findChild<QTextEdit *>());
      QVERIFY(page);
      page->copyRich();
      QCoreApplication::processEvents();
      const auto *mime = QApplication::clipboard()->mimeData();
      if (mime && mime->hasFormat(QStringLiteral("application/x-guidance-rich"))) {
        const QString htmlFlavor = mime->html();
        const QString guidance = QString::fromUtf8(mime->data(
            QStringLiteral("application/x-guidance-rich")));
        for (const QString &flavor : {htmlFlavor, guidance}) {
          QVERIFY2(flavor.contains(QStringLiteral("20pt")),
                   qPrintable(flavor.left(200)));
          QVERIFY2(!flavor.contains(QStringLiteral("21.66")),
                   qPrintable(flavor.left(200)));
          QVERIFY2(flavor.contains(QStringLiteral("width=\"200\"")),
                   qPrintable(flavor.left(200)));
        }
      }
    }

    // Markdown/HTML fallback loading also applies the configured zoom.
    editor.load(savedMarkdown, QString());
    doc = richDocumentOf(editor);
    QVERIFY(doc);
    QVERIFY(qAbs(doc->defaultFont().pointSizeF() - 13.0) < 1e-3);
    int mdImagePos = -1;
    for (auto b = doc->begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it)
        if (it.fragment().charFormat().isImageFormat())
          mdImagePos = it.fragment().position();
    QVERIFY(mdImagePos >= 0);
    const auto mdImage =
        charFormatAt(doc, mdImagePos).toImageFormat();
    QVERIFY(qAbs(mdImage.width() - 200.0 * factor) < 1e-2);
    QVERIFY(qAbs(ZoomMeta::baseImageWidth(mdImage) - 200.0) < 1e-4);

    // A Markdown heading normalized while loading at a non-zero zoom
    // stores its logical heading size and displays it scaled.
    editor.load(QStringLiteral("# Loaded heading\n"), QString());
    doc = richDocumentOf(editor);
    QVERIFY(doc);
    const auto headingBlock = doc->findBlockByNumber(0);
    QCOMPARE(headingBlock.blockFormat().headingLevel(), 1);
    const auto headingFmt = charFormatAt(doc, headingBlock.position());
    QVERIFY(qAbs(ZoomMeta::basePointSize(headingFmt) - 24.0) < 0.05);
    QVERIFY(qAbs(headingFmt.fontPointSize() - 24.0 * factor) < 0.05);
    const QString headingMarkdown = Markdown::write(doc);
    QVERIFY2(headingMarkdown.contains(QStringLiteral("font-size:24pt")),
             qPrintable(headingMarkdown));
    QVERIFY2(!headingMarkdown.contains(QStringLiteral("font-size:26")),
             qPrintable(headingMarkdown));

    // Pasting HTML while zoomed treats pasted explicit sizes/images as
    // logical, scales them for display, and stores the logical bases
    // in one undo step.
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    {
      QTextCursor endCursor(doc);
      endCursor.movePosition(QTextCursor::End);
      page->setTextCursor(endCursor);
      const int pasteSteps = doc->availableUndoSteps();
      QVERIFY(page->pasteHtml(QStringLiteral(
          "<p>plain pasted</p>"
          "<p><span style=\"font-size:20pt\">sized pasted</span></p>"
          "<img src=\"assets/wide.png\" width=\"200\" height=\"100\">")));
      QCoreApplication::processEvents();
      QVERIFY(doc->availableUndoSteps() > pasteSteps);
      int plainPos = -1, sizedPos = -1, pastedImagePos = -1;
      for (auto b = doc->begin(); b.isValid(); b = b.next()) {
        if (b.text().contains(QStringLiteral("plain pasted")))
          plainPos =
              b.position() + b.text().indexOf(QStringLiteral("plain pasted"));
        if (b.text().contains(QStringLiteral("sized pasted")))
          sizedPos =
              b.position() + b.text().indexOf(QStringLiteral("sized pasted"));
        for (auto it = b.begin(); !it.atEnd(); ++it)
          if (it.fragment().charFormat().isImageFormat())
            pastedImagePos = it.fragment().position();
      }
      QVERIFY(plainPos >= 0 && sizedPos >= 0 && pastedImagePos >= 0);
      const auto plainFmt = charFormatAt(doc, plainPos);
      QVERIFY2(plainFmt.fontPointSize() <= 0,
               qPrintable(QString::number(plainFmt.fontPointSize())));
      const auto sizedFmt = charFormatAt(doc, sizedPos);
      QVERIFY(qAbs(sizedFmt.fontPointSize() - 20.0 * factor) < 1e-3);
      QVERIFY(qAbs(ZoomMeta::basePointSize(sizedFmt) - 20.0) < 1e-4);
      const auto pastedImg =
          charFormatAt(doc, pastedImagePos).toImageFormat();
      QVERIFY(qAbs(pastedImg.width() - 200.0 * factor) < 1e-2);
      QVERIFY(qAbs(ZoomMeta::baseImageWidth(pastedImg) - 200.0) < 1e-4);
    }
  }

  void zoomFitLargeImagesUsesDisplayWidthAndSavesLogicalOriginal() {
    ZoomPrefsGuard prefsGuard;
    preferences().setValue("fontSize", 12.0);
    preferences().setValue("zoom", 1);
    preferences().sync();

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage wide(1600, 800, QImage::Format_ARGB32);
    wide.fill(Qt::green);
    QVERIFY(wide.save(QDir(dir.path()).filePath("assets/wide.png"), "PNG"));

    Editor editor;
    editor.resize(500, 500);
    editor.show();
    QCoreApplication::processEvents();
    editor.edited = [](const QString &, const QString &) {};
    editor.load(QStringLiteral("![x|1600x800](assets/wide.png)\n"), QString());
    QCoreApplication::processEvents();
    auto *doc = richDocumentOf(editor);
    QVERIFY(doc);
    const auto imageFmt = [doc] {
      for (auto b = doc->begin(); b.isValid(); b = b.next())
        for (auto it = b.begin(); !it.atEnd(); ++it) {
          const auto format = it.fragment().charFormat();
          if (format.isImageFormat())
            return format.toImageFormat();
        }
      return QTextImageFormat();
    };
    const double factor = 13.0 / 12.0;
    QVERIFY(qAbs(doc->defaultFont().pointSizeF() - 13.0) < 1e-3);
    const int stepsAfterLoad = doc->availableUndoSteps();
    const bool modifiedAfterLoad = doc->isModified();
    // Display width fits the display width available at the zoomed
    // window; WantedWidth/Height keep the logical original.
    QVERIFY2(qRound(imageFmt().width()) == qRound(doc->textWidth()),
             qPrintable(QStringLiteral("display %1 vs width %2")
                            .arg(imageFmt().width())
                            .arg(doc->textWidth())));
    QVERIFY(doc->textWidth() < 1600.0 * factor);
    QCOMPARE(imageFmt().property(ImageMeta::WantedWidth).toDouble(), 1600.0);
    QCOMPARE(imageFmt().property(ImageMeta::WantedHeight).toDouble(), 800.0);
    QCOMPARE(imageFmt().property(ZoomMeta::ImageWidth).toDouble(), 1600.0);
    QCOMPARE(imageFmt().property(ZoomMeta::ImageHeight).toDouble(), 800.0);
    const double narrowDisplay = imageFmt().width();
    const QString markdown = Markdown::write(doc);
    QVERIFY2(markdown.contains(QStringLiteral("|1600x800]")),
             qPrintable(markdown));
    const QString rich = RichDocument::write(doc);
    QVERIFY2(rich.contains(QStringLiteral("width=\"1600\"")),
             qPrintable(rich.left(300)));
    QVERIFY2(rich.contains(QStringLiteral("height=\"800\"")),
             qPrintable(rich.left(300)));
    QCOMPARE(imageFmt().width(), narrowDisplay);
    QCOMPARE(doc->availableUndoSteps(), stepsAfterLoad);
    QCOMPARE(doc->isModified(), modifiedAfterLoad);

    // Widen past the scaled original: Wanted is cleared and the
    // logical original is shown at the scaled display size.
    editor.resize(3000, 900);
    QCoreApplication::processEvents();
    QVERIFY(qAbs(imageFmt().width() - 1600.0 * factor) < 1.0);
    QVERIFY(!imageFmt().hasProperty(ImageMeta::WantedWidth));
    QVERIFY(!imageFmt().hasProperty(ImageMeta::WantedHeight));
    QCOMPARE(doc->availableUndoSteps(), stepsAfterLoad);
    QCOMPARE(doc->isModified(), modifiedAfterLoad);

    // Reset to 100% restores the exact logical original size.
    QAction *reset = findEditorAction(editor, QStringLiteral("恢复默认大小"));
    QVERIFY(reset);
    reset->trigger();
    QCoreApplication::processEvents();
    QVERIFY(qAbs(doc->defaultFont().pointSizeF() - 12.0) < 1e-3);
    QVERIFY(qAbs(imageFmt().width() - 1600.0) < 1e-3);
    QVERIFY(qAbs(imageFmt().height() - 800.0) < 1e-3);
    QVERIFY(!imageFmt().hasProperty(ZoomMeta::ImageWidth));
    QVERIFY(!imageFmt().hasProperty(ZoomMeta::ImageHeight));
    QCOMPARE(doc->availableUndoSteps(), stepsAfterLoad);
    QCOMPARE(doc->isModified(), modifiedAfterLoad);
  }

  void zoomWheelPreservesAnchorCursorUndoAndHandlesHighResolution() {
    ZoomPrefsGuard prefsGuard;
    preferences().setValue("fontSize", 12.0);
    preferences().setValue("zoom", 0);
    preferences().sync();

    Editor editor;
    editor.resize(700, 420);
    editor.show();
    QCoreApplication::processEvents();
    QStringList edited;
    editor.edited = [&edited](const QString &, const QString &) {
      edited << QStringLiteral("edit");
    };
    QString body;
    for (int i = 0; i < 120; ++i)
      body += QStringLiteral("line number %1 with some long text\n\n").arg(i);
    editor.load(body, QString());
    QCoreApplication::processEvents();
    auto *doc = richDocumentOf(editor);
    QVERIFY(doc);
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    // Put the cursor and viewport in the middle of the document.
    QTextCursor cursor(doc);
    const auto targetBlock = doc->findBlockByNumber(60);
    QVERIFY(targetBlock.isValid());
    cursor.setPosition(targetBlock.position() + 3);
    editor.setActiveCursor(cursor);
    page->verticalScrollBar()->setValue(
        qBound(0, 500, page->verticalScrollBar()->maximum()));
    QCoreApplication::processEvents();
    const int cursorBefore = editor.activeCursor().position();
    const int anchorBlockBefore =
        page->cursorForPosition(QPoint(2, 2)).block().blockNumber();
    const int stepsBefore = doc->availableUndoSteps();
    const bool modifiedBefore = doc->isModified();
    edited.clear();

    auto sendWheel = [&](QWidget *target, int pixelDelta, int angleDelta,
                         Qt::KeyboardModifiers modifiers) {
      QWheelEvent event(QPointF(10, 10),
                        target->mapToGlobal(QPoint(10, 10)),
                        QPoint(0, pixelDelta), QPoint(0, angleDelta),
                        Qt::NoButton, modifiers, Qt::NoScrollPhase, false);
      QCoreApplication::sendEvent(target, &event);
    };
    // A partial high-resolution (pixelDelta) notch does not zoom yet;
    // an ordinary wheel resets the stale accumulator, then two half
    // notches produce exactly one zoom step.
    sendWheel(page->viewport(), 60, 0, Qt::ControlModifier);
    QCoreApplication::processEvents();
    QVERIFY(qAbs(doc->defaultFont().pointSizeF() - 12.0) < 1e-3);
    sendWheel(page->viewport(), 0, 0, Qt::NoModifier);
    sendWheel(page->viewport(), 60, 0, Qt::ControlModifier);
    QCoreApplication::processEvents();
    QVERIFY(qAbs(doc->defaultFont().pointSizeF() - 12.0) < 1e-3);
    sendWheel(page->viewport(), 60, 0, Qt::ControlModifier);
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    QVERIFY(qAbs(doc->defaultFont().pointSizeF() - 13.0) < 1e-3);
    QCOMPARE(editor.activeCursor().position(), cursorBefore);
    QCOMPARE(page->cursorForPosition(QPoint(2, 2)).block().blockNumber(),
             anchorBlockBefore);
    QCOMPARE(doc->availableUndoSteps(), stepsBefore);
    QCOMPARE(doc->isModified(), modifiedBefore);
    QVERIFY(edited.isEmpty());

    // Source-mode Ctrl+wheel keeps the source widget font in sync
    // with the rich default size and preserves its anchor/cursor.
    editor.setSourceMode(true);
    QCoreApplication::processEvents();
    auto *source = editor.findChild<QMarkdownTextEdit *>();
    QVERIFY(source);
    const int sourceCursorBefore = editor.activeCursor().position();
    const int sourceTop =
        source->cursorForPosition(QPoint(2, 2)).position();
    sendWheel(source->viewport(), 0, 120, Qt::ControlModifier);
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    QVERIFY(qAbs(richDocumentOf(editor)->defaultFont().pointSizeF() - 14.0) <
            1e-3);
    QVERIFY(qAbs(source->font().pointSizeF() -
                 richDocumentOf(editor)->defaultFont().pointSizeF()) < 1e-3);
    QVERIFY(qAbs(source->document()->defaultFont().pointSizeF() -
                 richDocumentOf(editor)->defaultFont().pointSizeF()) < 1e-3);
    QCOMPARE(editor.activeCursor().position(), sourceCursorBefore);
    QVERIFY(qAbs(source->cursorForPosition(QPoint(2, 2)).position() -
                 sourceTop) <= 2);
    QCOMPARE(doc->availableUndoSteps(), stepsBefore);
    QCOMPARE(doc->isModified(), modifiedBefore);
    QVERIFY(edited.isEmpty());
  }

  void derivedAutoFamilyDoesNotLeakThroughEditorOutputs() {
    // With a configured font queue / English override, loading
    // marks the applied families AutoFamily-derived. That derived
    // state must never reach the debounced Markdown/rich payload,
    // the source view, the HTML export clone, or either clipboard
    // flavor -- while an explicit user family survives all of it.
    struct FontPrefsGuard {
      ~FontPrefsGuard() {
        preferences().remove("fontQueue");
        preferences().remove("englishFontOverride");
        preferences().remove("font");
        preferences().remove("fontSize");
        preferences().sync();
      }
    } prefsGuard;
    preferences().setValue(
        "fontQueue", QStringList{QStringLiteral("DerivedQueueFont")});
    preferences().setValue("englishFontOverride",
                           QStringLiteral("DerivedEnglishFont"));
    preferences().sync();

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));

    Editor editor;
    editor.resize(900, 600);
    QStringList bodies, riches;
    editor.edited = [&bodies, &riches](const QString &body,
                                       const QString &rich) {
      bodies << body;
      riches << rich;
    };
    editor.load(QStringLiteral("Alpha beta\n\n中文 explicit\n"), QString());
    auto *doc = richDocumentOf(editor);
    QVERIFY(doc);
    QVERIFY(Markdown::hasDerivedFontFamilies(doc));

    // An explicit user family on the CJK word (no AutoFamily mark).
    int chinesePos = -1;
    for (auto b = doc->begin(); b.isValid() && chinesePos < 0; b = b.next()) {
      const int at = b.text().indexOf(QStringLiteral("中文"));
      if (at >= 0)
        chinesePos = b.position() + at;
    }
    QVERIFY(chinesePos >= 0);
    {
      QTextCursor cursor(doc);
      cursor.setPosition(chinesePos);
      cursor.setPosition(chinesePos + 2, QTextCursor::KeepAnchor);
      QTextCharFormat explicitFormat;
      explicitFormat.setFontFamilies({QStringLiteral("ExplicitSerif")});
      cursor.setCharFormat(explicitFormat);
    }
    {
      QTextCursor cursor(doc);
      cursor.movePosition(QTextCursor::End);
      cursor.insertText(QStringLiteral(" tail"));
      editor.setActiveCursor(cursor);
    }
    QVERIFY(editor.flushPendingEdits());
    QVERIFY(!bodies.isEmpty());
    const QString markdown = bodies.last();
    const QString rich = riches.last();
    for (const QString &derived :
         {QStringLiteral("DerivedQueueFont"),
          QStringLiteral("DerivedEnglishFont")}) {
      QVERIFY2(!markdown.contains(derived), qPrintable(derived));
      QVERIFY2(!rich.contains(derived), qPrintable(derived));
    }
    QVERIFY(markdown.contains(QStringLiteral("ExplicitSerif")));
    QVERIFY(rich.contains(QStringLiteral("ExplicitSerif")));

    // Source view shows the same cleaned Markdown.
    editor.setSourceMode(true);
    const QString source = editor.activeDocument()->toPlainText();
    QVERIFY(!source.contains(QStringLiteral("DerivedQueueFont")));
    QVERIFY(!source.contains(QStringLiteral("DerivedEnglishFont")));
    QVERIFY(source.contains(QStringLiteral("ExplicitSerif")));
    editor.setSourceMode(false);

    // The shared export preparation strips derived families from
    // every fragment of the clone (the document default font in
    // the HTML head/body is the configured default, not a derived
    // fragment span, so assert at fragment level here).
    doc = richDocumentOf(editor);
    QVERIFY(doc);
    const auto cleaned = prepareOutputDocument(doc);
    QVERIFY(cleaned);
    QVERIFY(!Markdown::hasDerivedFontFamilies(cleaned.get()));
    bool sawExplicit = false;
    for (auto b = cleaned->begin(); b.isValid(); b = b.next()) {
      for (auto it = b.begin(); !it.atEnd(); ++it) {
        const QStringList families =
            it.fragment().charFormat().fontFamilies().toStringList();
        QVERIFY(!families.contains(QStringLiteral("DerivedQueueFont")));
        QVERIFY(!families.contains(QStringLiteral("DerivedEnglishFont")));
        sawExplicit =
            sawExplicit || families.contains(QStringLiteral("ExplicitSerif"));
      }
    }
    QVERIFY(sawExplicit);
    QVERIFY(cleaned->toHtml().contains(QStringLiteral("ExplicitSerif")));

    // Clipboard: neither the HTML flavor nor the Guidance payload
    // may carry a derived family.
    auto *page =
        static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    {
      QTextCursor all(doc);
      all.select(QTextCursor::Document);
      editor.setActiveCursor(all);
    }
    page->copyRich();
    QCoreApplication::processEvents();
    const auto *mime = QApplication::clipboard()->mimeData();
    if (mime && mime->hasFormat(QStringLiteral("application/x-guidance-rich"))) {
      const QString htmlFlavor = mime->html();
      const QString guidance =
          QString::fromUtf8(mime->data(
              QStringLiteral("application/x-guidance-rich")));
      for (const QString &derived :
           {QStringLiteral("DerivedQueueFont"),
            QStringLiteral("DerivedEnglishFont")}) {
        QVERIFY2(!htmlFlavor.contains(derived), qPrintable(derived));
        QVERIFY2(!guidance.contains(derived), qPrintable(derived));
      }
      QVERIFY(htmlFlavor.contains(QStringLiteral("ExplicitSerif")));
      QVERIFY(guidance.contains(QStringLiteral("ExplicitSerif")));
    }
  }

  void imageMoveDragPreservesFormatAndUndo() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage pixels(120, 80, QImage::Format_ARGB32);
    pixels.fill(QColor("#336699"));
    QVERIFY(pixels.save(QDir(dir.path()).filePath("assets/move.png"), "PNG"));

    WritingPage page;
    page.resize(700, 500);
    page.show();
    QCoreApplication::processEvents();
    QTextDocument *doc = page.document();
    doc->setPlainText(QStringLiteral("Alpha\nBeta\nGamma"));
    QTextImageFormat format;
    format.setName(QStringLiteral("assets/move.png"));
    format.setWidth(120);
    format.setHeight(80);
    format.setProperty(QTextFormat::ImageAltText, QStringLiteral("alt text"));
    format.setProperty(ImageMeta::Original, QStringLiteral("assets/move.png"));
    format.setProperty(ImageMeta::Rotation, 90.0);
    format.setProperty(ImageMeta::WantedWidth, 120.0);
    format.setProperty(ImageMeta::WantedHeight, 80.0);
    QTextCursor insert(doc->findBlockByNumber(0));
    insert.movePosition(QTextCursor::EndOfBlock);
    insert.insertImage(format);
    QCoreApplication::processEvents();
    QCOMPARE(imageCount(doc), 1);
    QCOMPARE(imagePositionIn(doc), 5);
    auto checkImage = [&]() {
      const int pos = imagePositionIn(doc);
      QVERIFY(pos >= 0);
      const auto img = charFormatAt(doc, pos).toImageFormat();
      QCOMPARE(img.name(), QStringLiteral("assets/move.png"));
      QCOMPARE(img.width(), 120.0);
      QCOMPARE(img.height(), 80.0);
      QCOMPARE(img.stringProperty(QTextFormat::ImageAltText),
               QStringLiteral("alt text"));
      QCOMPARE(img.property(ImageMeta::Original).toString(),
               QStringLiteral("assets/move.png"));
      QCOMPARE(img.property(ImageMeta::Rotation).toDouble(), 90.0);
      QCOMPARE(img.property(ImageMeta::WantedWidth).toDouble(), 120.0);
      QCOMPARE(img.property(ImageMeta::WantedHeight).toDouble(), 80.0);
      const QImage resource =
          doc->resource(QTextDocument::ImageResource,
                        QUrl(QStringLiteral("assets/move.png")))
              .value<QImage>();
      QCOMPARE(resource.size(), QSize(120, 80));
    };
    checkImage();
    const int stepsBefore = doc->availableUndoSteps();

    // A simple click without dragging selects the image only.
    const QPoint imageCenter = imageDisplayRect(&page, 5).center();
    QTest::mouseClick(page.viewport(), Qt::LeftButton, Qt::NoModifier,
                      imageCenter);
    QCoreApplication::processEvents();
    QVERIFY(page.textCursor().hasSelection());
    QCOMPARE(page.textCursor().selectionStart(), 5);
    QCOMPARE(page.textCursor().selectionEnd(), 6);
    QCOMPARE(imagePositionIn(doc), 5);
    QCOMPARE(doc->availableUndoSteps(), stepsBefore);

    // Move to the end of the Beta block.
    QTextCursor betaEnd(doc->findBlockByNumber(1));
    betaEnd.movePosition(QTextCursor::EndOfBlock);
    const QPoint betaEndPoint =
        page.cursorRect(betaEnd).center() + QPoint(3, 0);
    dragMouse(page.viewport(), imageCenter, betaEndPoint, 3);
    QCOMPARE(imageCount(doc), 1);
    QCOMPARE(doc->findBlockByNumber(0).text(), QStringLiteral("Alpha"));
    QCOMPARE(doc->findBlockByNumber(1).text(),
             QStringLiteral("Beta") + QChar(QChar::ObjectReplacementCharacter));
    checkImage();
    QCOMPARE(page.textCursor().selectionStart(), imagePositionIn(doc));
    QCOMPARE(page.textCursor().selectionEnd(), imagePositionIn(doc) + 1);
    doc->undo();
    QCoreApplication::processEvents();
    QCOMPARE(doc->findBlockByNumber(0).text(),
             QStringLiteral("Alpha") + QChar(QChar::ObjectReplacementCharacter));
    QCOMPARE(doc->findBlockByNumber(1).text(), QStringLiteral("Beta"));
    QCOMPARE(imagePositionIn(doc), 5);
    QCOMPARE(doc->availableUndoSteps(), stepsBefore);
    checkImage();

    // Move before the Gamma paragraph.
    const QPoint centerNow = imageDisplayRect(&page, 5).center();
    QTextCursor gammaStart(doc->findBlockByNumber(2));
    const QRect gammaRect = page.cursorRect(gammaStart);
    const QPoint gammaPoint(gammaRect.left() + 1, gammaRect.center().y());
    dragMouse(page.viewport(), centerNow, gammaPoint, 2);
    QCOMPARE(imageCount(doc), 1);
    QCOMPARE(doc->findBlockByNumber(2).text(),
             QString(QChar(QChar::ObjectReplacementCharacter)) +
                 QStringLiteral("Gamma"));
    QCOMPARE(doc->findBlockByNumber(0).text(), QStringLiteral("Alpha"));
    QCOMPARE(doc->findBlockByNumber(1).text(), QStringLiteral("Beta"));
    checkImage();
    doc->undo();
    QCoreApplication::processEvents();
    QCOMPARE(imagePositionIn(doc), 5);
    checkImage();

    // Move to the end of the document (end of the last paragraph).
    QTextCursor docEnd(doc->lastBlock());
    docEnd.movePosition(QTextCursor::EndOfBlock);
    const QRect endRect = page.cursorRect(docEnd);
    const QPoint endPoint(endRect.left() + 3, endRect.center().y());
    dragMouse(page.viewport(), imageDisplayRect(&page, 5).center(), endPoint,
              3);
    QCOMPARE(imageCount(doc), 1);
    QCOMPARE(doc->lastBlock().text(),
             QStringLiteral("Gamma") +
                 QChar(QChar::ObjectReplacementCharacter));
    checkImage();
    doc->undo();
    QCoreApplication::processEvents();
    QCOMPARE(imagePositionIn(doc), 5);
    checkImage();

    // Dragging into the blank area below the last block lands at the
    // end of the document.
    QTextCursor lastEnd(doc->lastBlock());
    lastEnd.movePosition(QTextCursor::EndOfBlock);
    const QRect lastEndRect = page.cursorRect(lastEnd);
    const QPoint belowPoint(lastEndRect.left() + 3,
                            lastEndRect.bottom() + 30);
    QVERIFY(belowPoint.y() < page.viewport()->height());
    dragMouse(page.viewport(), imageDisplayRect(&page, 5).center(),
              belowPoint, 2);
    QCOMPARE(doc->lastBlock().text(),
             QStringLiteral("Gamma") +
                 QChar(QChar::ObjectReplacementCharacter));
    checkImage();
    doc->undo();
    QCoreApplication::processEvents();
    QCOMPARE(imagePositionIn(doc), 5);
    checkImage();

    // Escape cancels an in-progress move drag without editing.
    const QPoint escapeStart = imageDisplayRect(&page, 5).center();
    QTest::mousePress(page.viewport(), Qt::LeftButton, Qt::NoModifier,
                      escapeStart);
    QTest::mouseMove(page.viewport(), escapeStart + QPoint(40, 40));
    QCoreApplication::processEvents();
    QTest::keyClick(&page, Qt::Key_Escape);
    QTest::mouseRelease(page.viewport(), Qt::LeftButton, Qt::NoModifier,
                        escapeStart + QPoint(40, 40));
    QCoreApplication::processEvents();
    QCOMPARE(imagePositionIn(doc), 5);
    QCOMPARE(doc->availableUndoSteps(), stepsBefore);
    checkImage();
  }

  void imageMoveRejectsCodeAndTableTargets() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage pixels(80, 60, QImage::Format_ARGB32);
    pixels.fill(Qt::darkCyan);
    QVERIFY(pixels.save(QDir(dir.path()).filePath("assets/move.png"), "PNG"));

    WritingPage page;
    page.resize(700, 500);
    page.show();
    QCoreApplication::processEvents();
    QTextDocument *doc = page.document();
    doc->setPlainText(QStringLiteral("One\n\nTarget\n\n"));
    QTextImageFormat format;
    format.setName(QStringLiteral("assets/move.png"));
    format.setWidth(80);
    format.setHeight(60);
    QTextCursor insert(doc->findBlockByNumber(0));
    insert.movePosition(QTextCursor::EndOfBlock);
    insert.insertImage(format);
    QTextBlockFormat codeFormat =
        doc->findBlockByNumber(2).blockFormat();
    codeFormat.setProperty(QTextFormat::BlockCodeLanguage,
                           QStringLiteral("cpp"));
    QTextCursor codeCursor(doc->findBlockByNumber(2));
    codeCursor.setBlockFormat(codeFormat);
    QCoreApplication::processEvents();
    const int stepsBefore = doc->availableUndoSteps();
    const QString textBefore = doc->toPlainText();
    const int imageBefore = imagePositionIn(doc);
    const QPoint imageCenter = imageDisplayRect(&page, imageBefore).center();

    // Dropping into a code block is rejected without an edit.
    QTextCursor codeTarget(doc->findBlockByNumber(2));
    codeTarget.setPosition(codeTarget.position() + 2);
    const QPoint codePoint = page.cursorRect(codeTarget).center();
    dragMouse(page.viewport(), imageCenter, codePoint, 2);
    QCOMPARE(imagePositionIn(doc), imageBefore);
    QCOMPARE(doc->toPlainText(), textBefore);
    QCOMPARE(doc->availableUndoSteps(), stepsBefore);

    // Dropping into a table cell is rejected without an edit.
    QTextCursor endCursor(doc);
    endCursor.movePosition(QTextCursor::End);
    QTextTable *table = endCursor.insertTable(1, 1);
    QTextCursor cell = table->cellAt(0, 0).firstCursorPosition();
    cell.insertText(QStringLiteral("cell text"));
    QCoreApplication::processEvents();
    const int stepsWithTable = doc->availableUndoSteps();
    const QString textWithTable = doc->toPlainText();
    const QPoint cellPoint =
        page.cursorRect(table->cellAt(0, 0).firstCursorPosition()).center() +
        QPoint(20, 0);
    dragMouse(page.viewport(), imageDisplayRect(&page, imageBefore).center(),
              cellPoint, 2);
    QCOMPARE(imagePositionIn(doc), imageBefore);
    QCOMPARE(doc->toPlainText(), textWithTable);
    QCOMPARE(doc->availableUndoSteps(), stepsWithTable);
  }

  void imageResizeHandlesAnchorTopLeftAndUndoSingleStep() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage pixels(400, 200, QImage::Format_ARGB32);
    pixels.fill(Qt::darkGreen);
    QVERIFY(pixels.save(QDir(dir.path()).filePath("assets/pic.png"), "PNG"));

    WritingPage page;
    page.resize(800, 600);
    page.show();
    QCoreApplication::processEvents();
    QTextDocument *doc = page.document();
    QTextImageFormat format;
    format.setName(QStringLiteral("assets/pic.png"));
    format.setWidth(200);
    format.setHeight(100);
    format.setProperty(QTextFormat::ImageAltText, QStringLiteral("pic"));
    format.setProperty(ImageMeta::Original, QStringLiteral("assets/pic.png"));
    format.setProperty(ImageMeta::Rotation, 45.0);
    QTextCursor insert(doc);
    insert.insertImage(format);
    QCoreApplication::processEvents();
    const int baseSteps = doc->availableUndoSteps();
    const QPoint originalTopLeft = imageDisplayRect(&page, 0).topLeft();
    auto imageFormat = [&]() {
      return charFormatAt(doc, 0).toImageFormat();
    };
    auto checkMeta = [&](const QTextImageFormat &img) {
      QCOMPARE(img.name(), QStringLiteral("assets/pic.png"));
      QCOMPARE(img.stringProperty(QTextFormat::ImageAltText),
               QStringLiteral("pic"));
      QCOMPARE(img.property(ImageMeta::Original).toString(),
               QStringLiteral("assets/pic.png"));
      QCOMPARE(img.property(ImageMeta::Rotation).toDouble(), 45.0);
    };
    QCOMPARE(imageDisplayRect(&page, 0).width(), 200);
    QCOMPARE(imageDisplayRect(&page, 0).height(), 100);

    // Right edge: width changes, height and top-left stay put.
    QRect rect = imageDisplayRect(&page, 0);
    dragMouse(page.viewport(), QPoint(rect.right(), rect.center().y()),
              QPoint(rect.right() + 50, rect.center().y()), 2);
    auto resized = imageFormat();
    checkMeta(resized);
    QCOMPARE(resized.width(), 250.0);
    QCOMPARE(resized.height(), 100.0);
    QVERIFY(!resized.hasProperty(ImageMeta::WantedWidth));
    QCOMPARE(imageDisplayRect(&page, 0).topLeft(), originalTopLeft);
    doc->undo();
    QCoreApplication::processEvents();
    resized = imageFormat();
    checkMeta(resized);
    QCOMPARE(resized.width(), 200.0);
    QCOMPARE(resized.height(), 100.0);
    QCOMPARE(doc->availableUndoSteps(), baseSteps);

    // Bottom edge: height changes, width and top-left stay put.
    rect = imageDisplayRect(&page, 0);
    dragMouse(page.viewport(), QPoint(rect.center().x(), rect.bottom()),
              QPoint(rect.center().x(), rect.bottom() + 40), 2);
    resized = imageFormat();
    checkMeta(resized);
    QCOMPARE(resized.width(), 200.0);
    QCOMPARE(resized.height(), 140.0);
    QCOMPARE(imageDisplayRect(&page, 0).topLeft(), originalTopLeft);
    doc->undo();
    QCoreApplication::processEvents();
    QCOMPARE(charFormatAt(doc, 0).toImageFormat().height(), 100.0);

    // Bottom-right corner keeps the aspect ratio; multiple moves are
    // coalesced into one undo step.
    rect = imageDisplayRect(&page, 0);
    const QPoint corner = rect.bottomRight();
    QTest::mousePress(page.viewport(), Qt::LeftButton, Qt::NoModifier,
                      corner);
    for (const QPoint &delta : {QPoint(10, 0), QPoint(25, 0),
                                QPoint(60, 0)}) {
      QTest::mouseMove(page.viewport(), corner + delta);
      QCoreApplication::processEvents();
    }
    QTest::mouseRelease(page.viewport(), Qt::LeftButton, Qt::NoModifier,
                        corner + QPoint(60, 0));
    QCoreApplication::processEvents();
    resized = imageFormat();
    checkMeta(resized);
    QCOMPARE(resized.width(), 260.0);
    QCOMPARE(resized.height(), 130.0);
    QVERIFY(qAbs(resized.width() / resized.height() - 2.0) < 0.001);
    QCOMPARE(imageDisplayRect(&page, 0).topLeft(), originalTopLeft);
    doc->undo();
    QCoreApplication::processEvents();
    resized = imageFormat();
    checkMeta(resized);
    QCOMPARE(resized.width(), 200.0);
    QCOMPARE(resized.height(), 100.0);
    QCOMPARE(doc->availableUndoSteps(), baseSteps);

    // A vertical-dominant corner drag follows the vertical delta and
    // still keeps the aspect ratio.
    rect = imageDisplayRect(&page, 0);
    dragMouse(page.viewport(), rect.bottomRight(),
              rect.bottomRight() + QPoint(10, 50), 2);
    resized = imageFormat();
    checkMeta(resized);
    QCOMPARE(resized.width(), 300.0);
    QCOMPARE(resized.height(), 150.0);
    QVERIFY(qAbs(resized.width() / resized.height() - 2.0) < 0.001);
    QCOMPARE(imageDisplayRect(&page, 0).topLeft(), originalTopLeft);
    doc->undo();
    QCoreApplication::processEvents();

    // Minimum size stays 16.
    rect = imageDisplayRect(&page, 0);
    dragMouse(page.viewport(), QPoint(rect.right(), rect.center().y()),
              QPoint(rect.right() - 250, rect.center().y()));
    resized = imageFormat();
    checkMeta(resized);
    QCOMPARE(resized.width(), 16.0);
    QCOMPARE(resized.height(), 100.0);
    doc->undo();
    QCoreApplication::processEvents();

    // Only right/bottom/bottom-right produce resize cursors; left and
    // top areas are not resize handles.
    rect = imageDisplayRect(&page, 0);
    auto hoverShape = [&](const QPoint &p) {
      return hoverCursorShape(page.viewport(), p);
    };
    QCOMPARE(hoverShape(QPoint(rect.right(), rect.center().y())),
             Qt::SizeHorCursor);
    QCOMPARE(hoverShape(QPoint(rect.center().x(), rect.bottom())),
             Qt::SizeVerCursor);
    QCOMPARE(hoverShape(rect.bottomRight()), Qt::SizeFDiagCursor);
    const auto notResize = [](Qt::CursorShape shape) {
      return !isResizeShape(shape);
    };
    // Hits are centered on the painted handles, not the whole edge.
    QCOMPARE(hoverShape(QPoint(rect.right(), rect.center().y()) + QPoint(0, 5)),
             Qt::SizeHorCursor);
    QCOMPARE(hoverShape(QPoint(rect.center().x(), rect.bottom()) + QPoint(5, 0)),
             Qt::SizeVerCursor);
    QCOMPARE(hoverShape(rect.bottomRight() + QPoint(-4, -4)),
             Qt::SizeFDiagCursor);
    QVERIFY(notResize(hoverShape(QPoint(rect.right(), rect.top() + 10))));
    QVERIFY(notResize(hoverShape(QPoint(rect.left(), rect.center().y()))));
    QVERIFY(notResize(hoverShape(QPoint(rect.center().x(), rect.top()))));
    QVERIFY(notResize(hoverShape(rect.topLeft())));
    QVERIFY(notResize(hoverShape(rect.bottomLeft())));
    const int stepsBeforeNoResize = doc->availableUndoSteps();
    const QPoint leftMid(rect.left(), rect.center().y());
    dragMouse(page.viewport(), leftMid, leftMid + QPoint(2, 0));
    const QPoint topMid(rect.center().x(), rect.top());
    dragMouse(page.viewport(), topMid, topMid + QPoint(0, 2));
    resized = imageFormat();
    checkMeta(resized);
    QCOMPARE(resized.width(), 200.0);
    QCOMPARE(resized.height(), 100.0);
    QCOMPARE(doc->availableUndoSteps(), stepsBeforeNoResize);
  }

  void imageResizeKeepsLogicalTargetWithFitOnAndOff() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage pixels(400, 200, QImage::Format_ARGB32);
    pixels.fill(Qt::darkBlue);
    QVERIFY(pixels.save(QDir(dir.path()).filePath("assets/pic.png"), "PNG"));
    const QVariant savedFit = preferences().value("fitLargeImages", true);
    struct FitRestore {
      QVariant value;
      ~FitRestore() {
        preferences().setValue("fitLargeImages", value);
        preferences().sync();
      }
    } fitGuard{savedFit};

    WritingPage page;
    page.resize(800, 600);
    page.show();
    QCoreApplication::processEvents();
    QTextDocument *doc = page.document();
    QTextCursor setup(doc);
    QTextBlockFormat blockFormat;
    blockFormat.setRightMargin(250);
    setup.setBlockFormat(blockFormat);
    QTextImageFormat format;
    format.setName(QStringLiteral("assets/pic.png"));
    format.setWidth(800);
    format.setHeight(400);
    format.setProperty(QTextFormat::ImageAltText, QStringLiteral("wide"));
    setup.insertImage(format);
    page.setFitLargeImages(true);
    QCoreApplication::processEvents();
    const int available = qMax(
        40, qRound(doc->textWidth() - 250));
    QVERIFY(available < 600);
    auto current = [&] { return charFormatAt(doc, 0).toImageFormat(); };
    auto fitted = current();
    QCOMPARE(fitted.property(ImageMeta::WantedWidth).toDouble(), 800.0);
    QCOMPARE(fitted.property(ImageMeta::WantedHeight).toDouble(), 400.0);
    QCOMPARE(qRound(fitted.width()), available);
    const int fittedHeight = qRound(fitted.height());
    QVERIFY(fittedHeight > 0);
    QRect rect = imageDisplayRect(&page, 0);
    QCOMPARE(rect.width(), available);
    QCOMPARE(rect.height(), fittedHeight);
    const QPoint topLeft = rect.topLeft();

    // Shrinking a fitted image follows the pointer at once: the drag
    // starts from the visible size, not from the hidden 800px target.
    dragMouse(page.viewport(), QPoint(rect.right(), rect.center().y()),
              QPoint(rect.right() - 50, rect.center().y()), 2);
    auto shrunk = current();
    QCOMPARE(qRound(shrunk.width()), available - 50);
    QCOMPARE(qRound(shrunk.height()), fittedHeight);
    QVERIFY(!shrunk.hasProperty(ImageMeta::WantedWidth));
    QVERIFY(!shrunk.hasProperty(ImageMeta::WantedHeight));
    QCOMPARE(imageDisplayRect(&page, 0).topLeft(), topLeft);
    doc->undo();
    QCoreApplication::processEvents();
    auto restored = current();
    QCOMPARE(restored.property(ImageMeta::WantedWidth).toDouble(), 800.0);
    QCOMPARE(restored.property(ImageMeta::WantedHeight).toDouble(), 400.0);
    QCOMPARE(qRound(restored.width()), available);

    // Growing past the available width stops at the visible ceiling
    // and commits exactly that visible size: no hidden larger target
    // is stored for a later jump.
    rect = imageDisplayRect(&page, 0);
    dragMouse(page.viewport(), QPoint(rect.right(), rect.center().y()),
              QPoint(rect.right() + 300, rect.center().y()), 2);
    auto capped = current();
    QCOMPARE(qRound(capped.width()), available);
    QVERIFY(!capped.hasProperty(ImageMeta::WantedWidth));
    QVERIFY(!capped.hasProperty(ImageMeta::WantedHeight));
    // Shrinking from the cap also moves immediately.
    rect = imageDisplayRect(&page, 0);
    dragMouse(page.viewport(), QPoint(rect.right(), rect.center().y()),
              QPoint(rect.right() - 50, rect.center().y()), 2);
    QCOMPARE(qRound(current().width()), available - 50);
    doc->undo();
    QCoreApplication::processEvents();
    doc->undo();
    QCoreApplication::processEvents();
    QCOMPARE(qRound(current().width()), available);

    // Fit disabled: exact 1:1 size beyond the available width.
    page.setFitLargeImages(false);
    QCoreApplication::processEvents();
    rect = imageDisplayRect(&page, 0);
    const int unclamped = qRound(current().width());
    QVERIFY(unclamped > available);
    dragMouse(page.viewport(), QPoint(rect.right(), rect.center().y()),
              QPoint(rect.right() + 100, rect.center().y()), 2);
    auto exact = current();
    QCOMPARE(qRound(exact.width()), unclamped + 100);
    QCOMPARE(qRound(exact.height()), 400);
    QVERIFY(!exact.hasProperty(ImageMeta::WantedWidth));
    QVERIFY(!exact.hasProperty(ImageMeta::WantedHeight));
    QVERIFY(Markdown::write(doc).contains(QStringLiteral("|%1x400]")
                                             .arg(unclamped + 100)));

    // Zoom factor: display deltas stay 1:1 while the stored logical
    // size is the display size divided by the factor.
    doc->clear();
    page.setFitLargeImages(false);
    QTextCursor zoomSetup(doc);
    QTextImageFormat zoomFormat;
    zoomFormat.setName(QStringLiteral("assets/pic.png"));
    zoomFormat.setWidth(200);
    zoomFormat.setHeight(100);
    zoomSetup.insertImage(zoomFormat);
    doc->setProperty("guidanceZoomFactor", 2.0);
    QCoreApplication::processEvents();
    rect = imageDisplayRect(&page, 0);
    QCOMPARE(rect.size(), QSize(200, 100));
    dragMouse(page.viewport(), QPoint(rect.right(), rect.center().y()),
              QPoint(rect.right() + 40, rect.center().y()), 2);
    auto zoomed = current();
    QCOMPARE(qRound(zoomed.width()), 240);
    QCOMPARE(qRound(zoomed.height()), 100);
    QCOMPARE(qRound(zoomed.property(ZoomMeta::ImageWidth).toDouble()), 120);
    QCOMPARE(qRound(zoomed.property(ZoomMeta::ImageHeight).toDouble()), 50);
  }

  void imageHandleDragKeepsViewportScrollPosition() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage pixels(400, 200, QImage::Format_ARGB32);
    pixels.fill(Qt::darkMagenta);
    QVERIFY(pixels.save(QDir(dir.path()).filePath("assets/tall.png"), "PNG"));
    const QVariant savedFit = preferences().value("fitLargeImages", true);
    struct FitRestore {
      QVariant value;
      ~FitRestore() {
        preferences().setValue("fitLargeImages", value);
        preferences().sync();
      }
    } fitGuard{savedFit};

    WritingPage page;
    page.resize(700, 300);
    page.show();
    page.setFitLargeImages(false);
    QCoreApplication::processEvents();
    QTextDocument *doc = page.document();
    QTextImageFormat format;
    format.setName(QStringLiteral("assets/tall.png"));
    format.setWidth(400);
    format.setHeight(800);
    QTextCursor insert(doc);
    insert.insertImage(format);
    QCoreApplication::processEvents();

    auto *vbar = page.verticalScrollBar();
    auto imageFormat = [&]() { return charFormatAt(doc, 0).toImageFormat(); };
    QCOMPARE(imageFormat().width(), 400.0);
    QCOMPARE(imageFormat().height(), 800.0);
    QVERIFY(imageDisplayRect(&page, 0).height() > page.viewport()->height());

    // Scroll until the lower handles are visible: the image is taller
    // than the viewport, so pressing a lower handle used to select the
    // image cursor and jump the view back to the image top.
    const auto scrollToLowerHandle = [&]() {
      QCoreApplication::processEvents();
      // An undo can leave a pending cursor-visibility pass that resets
      // the bar after it is first set; set it again once layout settled.
      for (int attempt = 0; attempt < 2; ++attempt) {
        const QRect full = imageDisplayRect(&page, 0);
        vbar->setValue(qMin(vbar->maximum(),
                           full.bottom() - page.viewport()->height() + 30));
        QCoreApplication::processEvents();
        if (vbar->value() > 0)
          break;
      }
    };
    scrollToLowerHandle();
    QVERIFY(vbar->value() > 0);
    QRect rect = imageDisplayRect(&page, 0);
    QVERIFY(rect.bottom() > 0);
    QVERIFY(rect.bottom() < page.viewport()->height());

    // Bottom edge: scroll position and image top stay put from press
    // through move to release; height follows the pointer 1:1, width
    // does not change, and one undo restores the original size.
    const int scroll = vbar->value();
    const int top = rect.top();
    const QPoint bottomHandle(rect.center().x(), rect.bottom());
    QTest::mousePress(page.viewport(), Qt::LeftButton, Qt::NoModifier,
                      bottomHandle);
    QCOMPARE(vbar->value(), scroll);
    QCOMPARE(imageDisplayRect(&page, 0).top(), top);
    QTest::mouseMove(page.viewport(), bottomHandle - QPoint(0, 80));
    QCoreApplication::processEvents();
    QCOMPARE(vbar->value(), scroll);
    QCOMPARE(imageDisplayRect(&page, 0).top(), top);
    QCOMPARE(imageFormat().width(), 400.0);
    QCOMPARE(imageFormat().height(), 720.0);
    QTest::mouseRelease(page.viewport(), Qt::LeftButton, Qt::NoModifier,
                        bottomHandle - QPoint(0, 80));
    QCoreApplication::processEvents();
    QCOMPARE(vbar->value(), scroll);
    const QRect movedRect = imageDisplayRect(&page, 0);
    QCOMPARE(movedRect.top(), top);
    QCOMPARE(movedRect.height(), 720);
    QCOMPARE(movedRect.bottom(), bottomHandle.y() - 80);
    QCOMPARE(imageFormat().height(), 720.0);
    doc->undo();
    QCoreApplication::processEvents();
    QCOMPARE(imageFormat().width(), 400.0);
    QCOMPARE(imageFormat().height(), 800.0);

    // Bottom-right corner: same stable viewport, and the displayed
    // aspect ratio is kept while both dimensions scale together.
    scrollToLowerHandle();
    rect = imageDisplayRect(&page, 0);
    QVERIFY(vbar->value() > 0);
    QVERIFY(rect.bottom() > 0);
    QVERIFY(rect.bottom() < page.viewport()->height());
    const int cornerScroll = vbar->value();
    const int cornerTop = rect.top();
    const QPoint corner = rect.bottomRight();
    QTest::mousePress(page.viewport(), Qt::LeftButton, Qt::NoModifier, corner);
    QCOMPARE(vbar->value(), cornerScroll);
    QCOMPARE(imageDisplayRect(&page, 0).top(), cornerTop);
    const QPoint cornerEnd = corner - QPoint(40, 80);
    QTest::mouseMove(page.viewport(), cornerEnd);
    QCoreApplication::processEvents();
    QCOMPARE(vbar->value(), cornerScroll);
    QCOMPARE(imageDisplayRect(&page, 0).top(), cornerTop);
    auto cornerFormat = imageFormat();
    QCOMPARE(cornerFormat.width(), 360.0);
    QCOMPARE(cornerFormat.height(), 720.0);
    QVERIFY(qAbs(cornerFormat.width() / cornerFormat.height() - 0.5) < 0.001);
    QTest::mouseRelease(page.viewport(), Qt::LeftButton, Qt::NoModifier,
                        cornerEnd);
    QCoreApplication::processEvents();
    QCOMPARE(vbar->value(), cornerScroll);
    const QRect cornerRect = imageDisplayRect(&page, 0);
    QCOMPARE(cornerRect.top(), cornerTop);
    QCOMPARE(cornerRect.size(), QSize(360, 720));
    QVERIFY(qAbs(cornerRect.bottomRight().x() - cornerEnd.x()) <= 1);
    QVERIFY(qAbs(cornerRect.bottomRight().y() - cornerEnd.y()) <= 1);
    doc->undo();
    QCoreApplication::processEvents();
    QCOMPARE(imageFormat().width(), 400.0);
    QCOMPARE(imageFormat().height(), 800.0);

    // A plain click on the image body selects it without scrolling
    // either.
    scrollToLowerHandle();
    rect = imageDisplayRect(&page, 0);
    const int clickScroll = vbar->value();
    const QPoint body(rect.left() + 20, page.viewport()->height() / 2);
    QVERIFY(body.y() > 0);
    QVERIFY(body.y() < page.viewport()->height());
    QTest::mousePress(page.viewport(), Qt::LeftButton, Qt::NoModifier, body);
    QCOMPARE(vbar->value(), clickScroll);
    QVERIFY(page.textCursor().hasSelection());
    QCOMPARE(page.textCursor().selectionStart(), 0);
    QCOMPARE(page.textCursor().selectionEnd(), 1);
    QTest::mouseRelease(page.viewport(), Qt::LeftButton, Qt::NoModifier, body);
    QCoreApplication::processEvents();
    QCOMPARE(vbar->value(), clickScroll);
    QCOMPARE(imageFormat().width(), 400.0);
    QCOMPARE(imageFormat().height(), 800.0);
  }

  // During a resize the document must lay out after every move, not only
  // when the mouse is released: the painted image has to follow the
  // pointer while the button is still down. An edit block kept open
  // across events freezes the line ascent, so a bottom drag paints the
  // top edge moving while the bottom edge stays fixed.
  void imageResizeRepaintsImmediatelyWhileDragging() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage pixels(200, 300, QImage::Format_ARGB32);
    pixels.fill(Qt::red);
    QVERIFY(pixels.save(QDir(dir.path()).filePath("assets/red.png"), "PNG"));

    WritingPage page;
    page.resize(700, 500);
    page.show();
    QCoreApplication::processEvents();
    QTextDocument *doc = page.document();
    QTextImageFormat format;
    format.setName(QStringLiteral("assets/red.png"));
    format.setWidth(200);
    format.setHeight(300);
    QTextCursor insert(doc);
    insert.insertImage(format);
    QCoreApplication::processEvents();

    auto imageFormat = [&]() {
      return charFormatAt(doc, 0).toImageFormat();
    };
    // The image selection tint hides the red pixels; park the widget
    // caret so the painted geometry stays measurable. The drag itself
    // works from its own cursor and captured geometry.
    auto parkCaret = [&] {
      QTextCursor caret = page.textCursor();
      caret.clearSelection();
      page.setTextCursor(caret);
      QCoreApplication::processEvents();
    };
    auto *vbar = page.verticalScrollBar();
    QRect painted = paintedRedRect(page.viewport());
    QCOMPARE(painted.size(), QSize(200, 300));
    const int scroll = vbar->value();

    // Bottom handle, mid-drag: the top edge stays anchored and the
    // bottom edge follows the pointer. The selection overlay paints over
    // the outer image pixel ring, so the mid-drag assertions compare
    // against a baseline taken right after the press (same overlay);
    // exact geometry is checked on the formats and on clean paints.
    QPoint handle(painted.center().x(), painted.bottom());
    QTest::mousePress(page.viewport(), Qt::LeftButton, Qt::NoModifier, handle);
    parkCaret();
    const QRect baseline = paintedRedRect(page.viewport());
    QVERIFY(!baseline.isEmpty());
    QTest::mouseMove(page.viewport(), handle - QPoint(0, 40));
    QCoreApplication::processEvents();
    QRect during = paintedRedRect(page.viewport());
    QCOMPARE(during.top(), baseline.top());
    QCOMPARE(during.height(), baseline.height() - 40);
    QCOMPARE(during.width(), baseline.width());
    QCOMPARE(vbar->value(), scroll);
    QCOMPARE(imageFormat().width(), 200.0);
    QCOMPARE(imageFormat().height(), 260.0);
    QTest::mouseRelease(page.viewport(), Qt::LeftButton, Qt::NoModifier,
                        handle - QPoint(0, 40));
    QCoreApplication::processEvents();
    page.clearImageSelection();
    QCoreApplication::processEvents();
    QCOMPARE(paintedRedRect(page.viewport()).top(), painted.top());
    QCOMPARE(paintedRedRect(page.viewport()).height(), 260);
    doc->undo();
    QCoreApplication::processEvents();
    QCOMPARE(imageFormat().width(), 200.0);
    QCOMPARE(imageFormat().height(), 300.0);
    QCOMPARE(paintedRedRect(page.viewport()).size(), QSize(200, 300));

    // Bottom-right corner, mid-drag: both edges follow the pointer
    // while the top stays anchored (the 2:3 aspect ratio is kept).
    painted = paintedRedRect(page.viewport());
    QCOMPARE(painted.size(), QSize(200, 300));
    const QPoint corner = painted.bottomRight();
    QTest::mousePress(page.viewport(), Qt::LeftButton, Qt::NoModifier, corner);
    parkCaret();
    const QRect cornerBaseline = paintedRedRect(page.viewport());
    QTest::mouseMove(page.viewport(), corner - QPoint(20, 30));
    QCoreApplication::processEvents();
    during = paintedRedRect(page.viewport());
    QCOMPARE(during.top(), cornerBaseline.top());
    QCOMPARE(during.width(), cornerBaseline.width() - 20);
    QCOMPARE(during.height(), cornerBaseline.height() - 30);
    // One overlay pixel ring: the measured interior grows back to the
    // visible corner, which tracks the pointer.
    QVERIFY((during.bottomRight() + QPoint(1, 1) - (corner - QPoint(20, 30)))
                .manhattanLength() <= 2);
    QCOMPARE(imageFormat().width(), 180.0);
    QCOMPARE(imageFormat().height(), 270.0);
    QTest::mouseRelease(page.viewport(), Qt::LeftButton, Qt::NoModifier,
                        corner - QPoint(20, 30));
    QCoreApplication::processEvents();
    page.clearImageSelection();
    QCoreApplication::processEvents();
    doc->undo();
    QCoreApplication::processEvents();

    // Right handle, mid-drag: only the width changes; the vertical
    // geometry stays put.
    painted = paintedRedRect(page.viewport());
    QCOMPARE(painted.size(), QSize(200, 300));
    handle = QPoint(painted.right(), painted.center().y());
    QTest::mousePress(page.viewport(), Qt::LeftButton, Qt::NoModifier, handle);
    parkCaret();
    const QRect rightBaseline = paintedRedRect(page.viewport());
    QTest::mouseMove(page.viewport(), handle + QPoint(30, 0));
    QCoreApplication::processEvents();
    during = paintedRedRect(page.viewport());
    QCOMPARE(during.top(), rightBaseline.top());
    QCOMPARE(during.bottom(), rightBaseline.bottom());
    QCOMPARE(during.width(), rightBaseline.width() + 30);
    QCOMPARE(imageFormat().width(), 230.0);
    QCOMPARE(imageFormat().height(), 300.0);
    QTest::mouseRelease(page.viewport(), Qt::LeftButton, Qt::NoModifier,
                        handle + QPoint(30, 0));
    QCoreApplication::processEvents();
    page.clearImageSelection();
    QCoreApplication::processEvents();
    doc->undo();
    QCoreApplication::processEvents();
    QCOMPARE(imageFormat().width(), 200.0);
    QCOMPARE(imageFormat().height(), 300.0);
  }

  // Every move commits immediately, but the joined edit blocks still
  // remain one undo action for the whole gesture.
  void imageResizeMultiStepDragIsOneUndoStep() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage pixels(200, 300, QImage::Format_ARGB32);
    pixels.fill(Qt::red);
    QVERIFY(pixels.save(QDir(dir.path()).filePath("assets/red.png"), "PNG"));

    WritingPage page;
    page.resize(700, 500);
    page.show();
    QCoreApplication::processEvents();
    QTextDocument *doc = page.document();
    QTextImageFormat format;
    format.setName(QStringLiteral("assets/red.png"));
    format.setWidth(200);
    format.setHeight(300);
    QTextCursor insert(doc);
    insert.insertImage(format);
    QCoreApplication::processEvents();

    auto imageFormat = [&]() {
      return charFormatAt(doc, 0).toImageFormat();
    };
    const int baseSteps = doc->availableUndoSteps();
    const QRect painted = paintedRedRect(page.viewport());
    const QPoint handle(painted.center().x(), painted.bottom());
    QTest::mousePress(page.viewport(), Qt::LeftButton, Qt::NoModifier, handle);
    for (const QPoint &end : {handle - QPoint(0, 20), handle - QPoint(0, 40),
                              handle - QPoint(0, 60)}) {
      QTest::mouseMove(page.viewport(), end);
      QCoreApplication::processEvents();
    }
    QTest::mouseRelease(page.viewport(), Qt::LeftButton, Qt::NoModifier,
                        handle - QPoint(0, 60));
    QCoreApplication::processEvents();
    QCOMPARE(imageFormat().height(), 240.0);
    // Qt counts raw undo commands, so the joined gesture can span
    // several entries; one undo() must still consume the whole block.
    const int stepsAfterDrag = doc->availableUndoSteps();
    QVERIFY(stepsAfterDrag > baseSteps);
    doc->undo();
    QCoreApplication::processEvents();
    QCOMPARE(imageFormat().height(), 300.0);
    QCOMPARE(doc->availableUndoSteps(), baseSteps);
    doc->redo();
    QCoreApplication::processEvents();
    QCOMPARE(imageFormat().height(), 240.0);
    QCOMPARE(doc->availableUndoSteps(), stepsAfterDrag);
    // A following ordinary edit is its own undo step and does not undo
    // the image size.
    QTextCursor tail(doc);
    tail.movePosition(QTextCursor::End);
    tail.insertText(QStringLiteral("later"));
    QCOMPARE(doc->availableUndoSteps(), stepsAfterDrag + 1);
    doc->undo();
    QCoreApplication::processEvents();
    QCOMPARE(imageFormat().height(), 240.0);
    QVERIFY(!doc->toPlainText().contains(QStringLiteral("later")));
  }

  // Escape rolls the committed moves back into the same undo command;
  // no edit block may stay open, so later edits and undos keep working.
  void imageResizeEscapeRestoresFormatAndKeepsHistoryUsable() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage pixels(200, 300, QImage::Format_ARGB32);
    pixels.fill(Qt::red);
    QVERIFY(pixels.save(QDir(dir.path()).filePath("assets/red.png"), "PNG"));

    WritingPage page;
    page.resize(700, 500);
    page.show();
    QCoreApplication::processEvents();
    QTextDocument *doc = page.document();
    QTextImageFormat format;
    format.setName(QStringLiteral("assets/red.png"));
    format.setWidth(200);
    format.setHeight(300);
    QTextCursor insert(doc);
    insert.insertImage(format);
    QCoreApplication::processEvents();

    auto imageFormat = [&]() {
      return charFormatAt(doc, 0).toImageFormat();
    };
    const QTextImageFormat before = imageFormat();
    const int baseSteps = doc->availableUndoSteps();
    const QRect painted = paintedRedRect(page.viewport());
    const QPoint handle(painted.center().x(), painted.bottom());
    QTest::mousePress(page.viewport(), Qt::LeftButton, Qt::NoModifier, handle);
    QTest::mouseMove(page.viewport(), handle - QPoint(0, 60));
    QCoreApplication::processEvents();
    QCOMPARE(imageFormat().height(), 240.0);
    page.setFocus();
    QTest::keyClick(&page, Qt::Key_Escape);
    QCoreApplication::processEvents();
    QTest::mouseRelease(page.viewport(), Qt::LeftButton, Qt::NoModifier,
                        handle - QPoint(0, 60));
    QCoreApplication::processEvents();
    QCOMPARE(imageFormat().width(), before.width());
    QCOMPARE(imageFormat().height(), before.height());
    page.clearImageSelection();
    QTextCursor caret = page.textCursor();
    caret.clearSelection();
    page.setTextCursor(caret);
    QCoreApplication::processEvents();
    QCOMPARE(paintedRedRect(page.viewport()).size(), QSize(200, 300));
    // The rollback is joined to the resize command. Whether Qt keeps
    // that now-empty command or drops it, a later edit must be a
    // separate step and undo must leave the image intact.
    const int stepsAfterCancel = doc->availableUndoSteps();
    QVERIFY(stepsAfterCancel >= baseSteps);
    QTextCursor tail(doc);
    tail.movePosition(QTextCursor::End);
    tail.insertText(QStringLiteral("after"));
    QCOMPARE(doc->availableUndoSteps(), stepsAfterCancel + 1);
    doc->undo();
    QCoreApplication::processEvents();
    QVERIFY(!doc->toPlainText().contains(QStringLiteral("after")));
    QCOMPARE(imageFormat().height(), before.height());
    while (doc->availableUndoSteps() > baseSteps) {
      doc->undo();
      QCoreApplication::processEvents();
      QCOMPARE(imageFormat().height(), before.height());
    }
    QCOMPARE(doc->availableUndoSteps(), baseSteps);
  }

  void imageRectMatchesPaintedImageNotLineBox() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage tiny(24, 18, QImage::Format_ARGB32);
    tiny.fill(Qt::red);
    QVERIFY(tiny.save(QDir(dir.path()).filePath("assets/small.png"), "PNG"));
    QImage zoomPixels(96, 72, QImage::Format_ARGB32);
    zoomPixels.fill(Qt::red);
    QVERIFY(zoomPixels.save(QDir(dir.path()).filePath("assets/zoom.png"), "PNG"));
    const QVariant savedFit = preferences().value("fitLargeImages", true);
    struct FitRestore {
      QVariant value;
      ~FitRestore() {
        preferences().setValue("fitLargeImages", value);
        preferences().sync();
      }
    } fitGuard{savedFit};

    WritingPage page;
    page.resize(700, 400);
    page.show();
    QCoreApplication::processEvents();
    QTextDocument *doc = page.document();
    QTextCursor c(doc);
    QTextCharFormat textFormat;
    textFormat.setFontPointSize(36);
    c.setCharFormat(textFormat);
    c.insertText(QStringLiteral("Ag"));
    const int imagePos = c.position();
    QTextImageFormat format;
    format.setName(QStringLiteral("assets/small.png"));
    format.setWidth(24);
    format.setHeight(18);
    c.insertImage(format);
    c.insertText(QStringLiteral("gj"));
    QCoreApplication::processEvents();

    // The 36pt text makes the line box much taller than the small
    // inline image; the image sits on the baseline, not the line top.
    const QRect painted = paintedRedRect(page.viewport());
    QCOMPARE(painted.size(), QSize(24, 18));
    QTextCursor at(doc);
    at.setPosition(imagePos);
    const QRect lineRect = page.cursorRect(at);
    QVERIFY(lineRect.height() > painted.height() + 16);
    QVERIFY(painted.top() > lineRect.top());
    QVERIFY(painted.bottom() < lineRect.bottom());

    // Handles are exactly the three painted ones, around the image.
    QCOMPARE(hoverCursorShape(page.viewport(),
                              QPoint(painted.center().x(), painted.bottom())),
             Qt::SizeVerCursor);
    QCOMPARE(hoverCursorShape(page.viewport(),
                              QPoint(painted.right(), painted.center().y())),
             Qt::SizeHorCursor);
    QCOMPARE(hoverCursorShape(page.viewport(), painted.bottomRight()),
             Qt::SizeFDiagCursor);
    QVERIFY(!isResizeShape(hoverCursorShape(
        page.viewport(), QPoint(painted.center().x(), lineRect.bottom()))));
    QVERIFY(!isResizeShape(hoverCursorShape(
        page.viewport(), QPoint(painted.center().x(), lineRect.top()))));

    // A click high in the line box is text, not the image: the old
    // whole-line rect would have selected the image there.
    QTest::mouseClick(page.viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(painted.center().x(), lineRect.top() + 2));
    QCoreApplication::processEvents();
    QVERIFY(!page.textCursor().hasSelection());

    // Right handle: only the width follows the pointer.
    const QRect before = paintedRedRect(page.viewport());
    const QPoint rightCenter(before.right(), before.center().y());
    dragMouse(page.viewport(), rightCenter, rightCenter + QPoint(20, 0), 2);
    auto parkCaret = [&] {
      QTextCursor away(doc);
      away.setPosition(qMax(0, doc->characterCount() - 1));
      page.setTextCursor(away);
      page.clearImageSelection();
      QCoreApplication::processEvents();
    };
    parkCaret();
    auto resized = charFormatAt(doc, imagePos).toImageFormat();
    QCOMPARE(qRound(resized.width()), 44);
    QCOMPARE(qRound(resized.height()), 18);
    QCOMPARE(paintedRedRect(page.viewport()).topLeft(), painted.topLeft());

    // Zoomed standalone image: handles sit on the displayed edges and
    // the stored logical size is the display size divided by zoom.
    doc->clear();
    page.setFitLargeImages(false);
    QTextCursor zoomSetup(doc);
    QTextImageFormat zoomFormat;
    zoomFormat.setName(QStringLiteral("assets/zoom.png"));
    zoomFormat.setWidth(96);
    zoomFormat.setHeight(72);
    zoomSetup.insertImage(zoomFormat);
    doc->setProperty("guidanceZoomFactor", 2.0);
    QCoreApplication::processEvents();
    parkCaret();
    const QRect zoomPainted = paintedRedRect(page.viewport());
    QCOMPARE(zoomPainted.size(), QSize(96, 72));
    QCOMPARE(hoverCursorShape(page.viewport(),
                              QPoint(zoomPainted.right(),
                                     zoomPainted.center().y())),
             Qt::SizeHorCursor);
    QCOMPARE(hoverCursorShape(page.viewport(),
                              QPoint(zoomPainted.center().x(),
                                     zoomPainted.bottom())),
             Qt::SizeVerCursor);
    QCOMPARE(hoverCursorShape(page.viewport(), zoomPainted.bottomRight()),
             Qt::SizeFDiagCursor);
    dragMouse(page.viewport(),
              QPoint(zoomPainted.right(), zoomPainted.center().y()),
              QPoint(zoomPainted.right() + 30, zoomPainted.center().y()), 2);
    page.clearImageSelection();
    QCoreApplication::processEvents();
    auto zoomResized = charFormatAt(doc, 0).toImageFormat();
    QCOMPARE(qRound(zoomResized.width()), 126);
    QCOMPARE(qRound(zoomResized.height()), 72);
    QCOMPARE(qRound(zoomResized.property(ZoomMeta::ImageWidth).toDouble()), 63);
    QCOMPARE(qRound(zoomResized.property(ZoomMeta::ImageHeight).toDouble()), 36);
  }

  void pictureInsertionAddsParagraphBelowAtEnd() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage image(80, 40, QImage::Format_ARGB32);
    image.fill(Qt::magenta);

    WritingPage page;
    page.resize(700, 500);
    page.show();
    QCoreApplication::processEvents();
    QTextDocument *doc = page.document();
    QTextCursor start(doc);
    start.setPosition(0);
    page.setTextCursor(start);
    scheduleAcceptNextDialog();
    Formatting formatting(&page);
    formatting.picture(image);
    QCoreApplication::processEvents();
    QCOMPARE(imageCount(doc), 1);
    QVERIFY(doc->blockCount() >= 2);
    QCOMPARE(imagePositionIn(doc), 0);
    QCOMPARE(page.textCursor().blockNumber(), 1);
    QVERIFY(!page.textCursor().hasSelection());
    page.setFocus();
    QCoreApplication::processEvents();
    QTest::keyClicks(&page, QStringLiteral("below"));
    QCOMPARE(doc->findBlockByNumber(0).text(),
             QString(QChar(QChar::ObjectReplacementCharacter)));
    QCOMPARE(doc->findBlockByNumber(1).text(), QStringLiteral("below"));
    QCOMPARE(imageCount(doc), 1);

    // Inline insertion in the middle of text does not force a break.
    WritingPage inlinePage;
    inlinePage.resize(700, 500);
    inlinePage.show();
    QCoreApplication::processEvents();
    QTextDocument *inlineDoc = inlinePage.document();
    inlineDoc->setPlainText(QStringLiteral("hello world"));
    QTextCursor mid(inlineDoc);
    mid.setPosition(5);
    inlinePage.setTextCursor(mid);
    scheduleAcceptNextDialog();
    Formatting inlineFormatting(&inlinePage);
    inlineFormatting.picture(image);
    QCoreApplication::processEvents();
    QCOMPARE(inlineDoc->blockCount(), 1);
    QCOMPARE(imageCount(inlineDoc), 1);
    QCOMPARE(inlineDoc->findBlockByNumber(0).text(),
             QStringLiteral("hello") +
                 QChar(QChar::ObjectReplacementCharacter) +
                 QStringLiteral(" world"));
    QVERIFY(inlinePage.textCursor().position() > 5);
  }

  void imageCaretBelowWideImageAndShiftClick() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage pixels(120, 100, QImage::Format_ARGB32);
    pixels.fill(Qt::darkYellow);
    QVERIFY(pixels.save(QDir(dir.path()).filePath("assets/wide.png"), "PNG"));
    const QVariant savedFit = preferences().value("fitLargeImages", true);
    struct FitRestore {
      QVariant value;
      ~FitRestore() {
        preferences().setValue("fitLargeImages", value);
        preferences().sync();
      }
    } fitGuard{savedFit};

    WritingPage page;
    page.resize(500, 400);
    page.show();
    QCoreApplication::processEvents();
    page.setFitLargeImages(false);
    QTextDocument *doc = page.document();
    QTextImageFormat format;
    format.setName(QStringLiteral("assets/wide.png"));
    format.setWidth(1200);
    format.setHeight(100);
    QTextCursor insert(doc);
    insert.insertImage(format);
    QCoreApplication::processEvents();
    QCOMPARE(doc->blockCount(), 1);
    QRect imgRect = imageDisplayRect(&page, 0);
    QVERIFY(imgRect.width() > 500);
    const QPoint blankBelow(30, imgRect.bottom() + 25);
    QVERIFY(blankBelow.y() < page.viewport()->height());
    const int stepsBefore = doc->availableUndoSteps();
    QTest::mouseClick(page.viewport(), Qt::LeftButton, Qt::NoModifier,
                      blankBelow);
    QCoreApplication::processEvents();
    QCOMPARE(page.textCursor().position(), doc->characterCount() - 1);
    QVERIFY(!page.textCursor().hasSelection());
    QCOMPARE(doc->availableUndoSteps(), stepsBefore);
    QCOMPARE(imageCount(doc), 1);

    // Far bottom blank area behaves the same.
    QTest::mouseClick(page.viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(30, page.viewport()->height() - 20));
    QCoreApplication::processEvents();
    QCOMPARE(page.textCursor().position(), doc->characterCount() - 1);
    QVERIFY(!page.textCursor().hasSelection());

    // Normal click selects the image; Shift+click bypasses the image
    // selection overlay and places a plain caret.
    QTest::mouseClick(page.viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(60, imgRect.center().y()));
    QCoreApplication::processEvents();
    QVERIFY(page.textCursor().hasSelection());
    QCOMPARE(page.textCursor().selectionStart(), 0);
    QCOMPARE(page.textCursor().selectionEnd(), 1);
    QTest::mouseClick(page.viewport(), Qt::LeftButton, Qt::ShiftModifier,
                      blankBelow);
    QCoreApplication::processEvents();
    QVERIFY(!page.textCursor().hasSelection());
    QCOMPARE(imageCount(doc), 1);
  }

  void imageEnterAndContextActionInsertParagraphBelow() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage pixels(100, 60, QImage::Format_ARGB32);
    pixels.fill(Qt::darkRed);
    QVERIFY(pixels.save(QDir(dir.path()).filePath("assets/pic.png"), "PNG"));

    WritingPage page;
    page.resize(600, 400);
    page.show();
    QCoreApplication::processEvents();
    QTextDocument *doc = page.document();
    auto resetDoc = [&]() {
      doc->clear();
      QTextImageFormat format;
      format.setName(QStringLiteral("assets/pic.png"));
      format.setWidth(100);
      format.setHeight(60);
      QTextCursor insert(doc);
      insert.insertImage(format);
      QCoreApplication::processEvents();
    };

    // Enter with the image character selected preserves the image and
    // moves the caret into a new paragraph below.
    resetDoc();
    QRect rect = imageDisplayRect(&page, 0);
    QTest::mouseClick(page.viewport(), Qt::LeftButton, Qt::NoModifier,
                      rect.center());
    QCoreApplication::processEvents();
    QVERIFY(page.textCursor().hasSelection());
    QCOMPARE(page.textCursor().selectionStart(), 0);
    QCOMPARE(page.textCursor().selectionEnd(), 1);
    page.setFocus();
    QTest::keyClick(&page, Qt::Key_Return);
    QCoreApplication::processEvents();
    QCOMPARE(doc->blockCount(), 2);
    QCOMPARE(imageCount(doc), 1);
    QCOMPARE(doc->findBlockByNumber(0).text(),
             QString(QChar(QChar::ObjectReplacementCharacter)));
    QVERIFY(doc->findBlockByNumber(1).text().isEmpty());
    QCOMPARE(page.textCursor().blockNumber(), 1);
    QVERIFY(!page.textCursor().hasSelection());
    QTest::keyClicks(&page, QStringLiteral("below"));
    QCOMPARE(doc->findBlockByNumber(1).text(), QStringLiteral("below"));
    QCOMPARE(imageCount(doc), 1);

    // Context-menu action inserts a paragraph after the image block.
    resetDoc();
    doc = page.document();
    rect = imageDisplayRect(&page, 0);
    const QPoint contextPos = rect.center();
    QVERIFY(triggerContextMenuAction(page.viewport(), contextPos,
                                     QStringLiteral("在图片后插入段落")));
    QCoreApplication::processEvents();
    QCOMPARE(doc->blockCount(), 2);
    QCOMPARE(imageCount(doc), 1);
    QCOMPARE(imagePositionIn(doc), 0);
    QCOMPARE(page.textCursor().blockNumber(), 1);
    QVERIFY(!page.textCursor().hasSelection());
    page.setFocus();
    QCoreApplication::processEvents();
    QTest::keyClicks(&page, QStringLiteral("after"));
    QCOMPARE(doc->findBlockByNumber(1).text(), QStringLiteral("after"));
    QCOMPARE(imageCount(doc), 1);
  }

  void listMarkerFontsFollowConfiguredAndFormatting() {
    MarkerPrefsGuard prefsGuard;
    const QString derivedPrimary = QStringLiteral("DerivedMarkerPrimary");
    const QString derivedEnglish = QStringLiteral("DerivedMarkerEnglish");
    preferences().setValue("fontQueue", QStringList{derivedPrimary});
    preferences().setValue("englishFontOverride", derivedEnglish);
    preferences().setValue("fontSize", 11.0);
    preferences().setValue("zoom", 0);
    preferences().sync();

    Editor editor;
    editor.resize(900, 600);
    editor.show();
    QStringList bodies, riches;
    editor.edited = [&bodies, &riches](const QString &body,
                                       const QString &rich) {
      bodies << body;
      riches << rich;
    };
    QCoreApplication::processEvents();
    editor.load(QStringLiteral("1. alpha\n2. beta\n\n- gamma\n\nplain\n"),
                QString());
    QCoreApplication::processEvents();
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    auto *doc = page->document();
    auto findText = [doc](const QString &text) {
      for (auto b = doc->begin(); b.isValid(); b = b.next())
        if (b.text() == text)
          return b;
      return QTextBlock();
    };
    auto markerFormat = [](const QTextBlock &b) {
      return QTextCursor(b).blockCharFormat();
    };

    QTextBlock firstOrdered = findText(QStringLiteral("alpha"));
    QTextBlock secondOrdered = findText(QStringLiteral("beta"));
    QTextBlock bullet = findText(QStringLiteral("gamma"));
    QVERIFY(firstOrdered.isValid() && secondOrdered.isValid() &&
            bullet.isValid());
    QVERIFY(firstOrdered.textList()->format().style() ==
            QTextListFormat::ListDecimal);
    QCOMPARE(markerFormat(firstOrdered).fontFamilies().toStringList(),
             QStringList{derivedEnglish});
    QVERIFY(markerFormat(firstOrdered).property(FontMeta::AutoFamily).toBool());
    QCOMPARE(markerFormat(bullet).fontFamilies().toStringList(),
             QStringList{derivedPrimary});
    QVERIFY(markerFormat(bullet).property(FontMeta::AutoFamily).toBool());
    QVERIFY(qAbs(firstOrdered.charFormat().font().pointSizeF() - 11.0) < 0.01);

    // Enter creates a new list item whose marker inherits the configured font.
    QTextCursor endOfFirst(firstOrdered);
    endOfFirst.movePosition(QTextCursor::EndOfBlock);
    page->setTextCursor(endOfFirst);
    page->setFocus();
    QCoreApplication::processEvents();
    QTest::keyClick(page, Qt::Key_Return);
    QCoreApplication::processEvents();
    QTextBlock newItem = page->textCursor().block();
    QVERIFY(newItem.textList());
    QCOMPARE(newItem.textList()->format().style(),
             QTextListFormat::ListDecimal);
    QCOMPARE(markerFormat(newItem).fontFamilies().toStringList(),
             QStringList{derivedEnglish});
    QVERIFY(markerFormat(newItem).property(FontMeta::AutoFamily).toBool());

    // Font dialog "Save" on a selection updates the existing marker font/size.
    Formatting formatting(page);
    QTextBlock betaBlock = findText(QStringLiteral("beta"));
    QVERIFY(betaBlock.isValid());
    QTextCursor betaSelection(betaBlock);
    betaSelection.movePosition(QTextCursor::EndOfBlock,
                               QTextCursor::KeepAnchor);
    page->setTextCursor(betaSelection);
    formatting.applyFontConfig({QStringLiteral("ExplicitQueueFont")},
                               QStringLiteral("ExplicitMarkerEnglish"), 18.0);
    QTextBlock betaAfter = findText(QStringLiteral("beta"));
    QCOMPARE(markerFormat(betaAfter).fontFamilies().toStringList(),
             QStringList{QStringLiteral("ExplicitMarkerEnglish")});
    QVERIFY(!markerFormat(betaAfter).property(FontMeta::AutoFamily).toBool());
    QVERIFY(qAbs(markerFormat(betaAfter).fontPointSize() - 18.0) < 0.01);
    // A default refresh must not overwrite this explicit marker font.
    page->refreshListFormatting();
    QCOMPARE(markerFormat(betaAfter).fontFamilies().toStringList(),
             QStringList{QStringLiteral("ExplicitMarkerEnglish")});
    QVERIFY(!markerFormat(betaAfter).property(FontMeta::AutoFamily).toBool());
    // Enter after an explicitly formatted item keeps its marker font too.
    {
      QTextCursor betaEnd(betaAfter);
      betaEnd.movePosition(QTextCursor::EndOfBlock);
      page->setTextCursor(betaEnd);
      QTest::keyClick(page, Qt::Key_Return);
      QCoreApplication::processEvents();
      QTextBlock inherited = page->textCursor().block();
      QVERIFY(inherited.textList());
      QCOMPARE(markerFormat(inherited).fontFamilies().toStringList(),
               QStringList{QStringLiteral("ExplicitMarkerEnglish")});
    }

    // Toolbar-style selection formatting (Formatting::changeSelection).
    QTextBlock gammaBlock = findText(QStringLiteral("gamma"));
    QVERIFY(gammaBlock.isValid());
    QTextCursor gammaSelection(gammaBlock);
    gammaSelection.movePosition(QTextCursor::EndOfBlock,
                                QTextCursor::KeepAnchor);
    page->setTextCursor(gammaSelection);
    formatting.changeSelection([](QTextCharFormat &f) {
      f.setFontFamilies({QStringLiteral("ExplicitToolbarFont")});
      f.clearProperty(FontMeta::Queue);
      f.clearProperty(FontMeta::English);
      f.clearProperty(FontMeta::AutoFamily);
      f.setFontPointSize(22.0);
    });
    QTextBlock gammaAfter = findText(QStringLiteral("gamma"));
    QCOMPARE(markerFormat(gammaAfter).fontFamilies().toStringList(),
             QStringList{QStringLiteral("ExplicitToolbarFont")});
    QVERIFY(!markerFormat(gammaAfter).property(FontMeta::AutoFamily).toBool());
    QVERIFY(qAbs(markerFormat(gammaAfter).fontPointSize() - 22.0) < 0.01);
    page->refreshListFormatting();
    QCOMPARE(markerFormat(gammaAfter).fontFamilies().toStringList(),
             QStringList{QStringLiteral("ExplicitToolbarFont")});

    // A document default size/zoom-like change moves auto marker point sizes
    // (which were never explicitly set) without fighting explicit sizes.
    QFont larger = doc->defaultFont();
    larger.setPointSizeF(31.0);
    doc->setDefaultFont(larger);
    page->applyMonoSpacing();
    page->refreshListFormatting();
    QCoreApplication::processEvents();
    QTextBlock alphaAfter = findText(QStringLiteral("alpha"));
    QVERIFY(alphaAfter.isValid());
    QVERIFY(qAbs(alphaAfter.charFormat().font().pointSizeF() - 31.0) < 0.01);
    QVERIFY(qAbs(markerFormat(betaAfter).fontPointSize() - 18.0) < 0.01);
    QVERIFY(qAbs(markerFormat(gammaAfter).fontPointSize() - 22.0) < 0.01);

    // Derived marker families must not leak into Markdown/rich/copy clones.
    {
      std::unique_ptr<QTextDocument> cleaned(doc->clone());
      Markdown::stripDerivedFontFamilies(cleaned.get());
      QVERIFY(!Markdown::hasDerivedFontFamilies(cleaned.get()));
      for (auto b = cleaned->begin(); b.isValid(); b = b.next()) {
        QVERIFY(!QTextCursor(b)
                     .blockCharFormat()
                     .property(FontMeta::AutoFamily)
                     .toBool());
        QVERIFY(!b.charFormat().property(FontMeta::AutoFamily).toBool());
      }
    }
    QTextCursor tail(doc);
    tail.movePosition(QTextCursor::End);
    tail.insertText(QStringLiteral("!"));
    editor.setActiveCursor(tail);
    QVERIFY(editor.flushPendingEdits());
    QVERIFY(!bodies.isEmpty());
    const QString markdown = bodies.last();
    const QString rich = riches.last();
    for (const QString &derived : {derivedPrimary, derivedEnglish}) {
      QVERIFY2(!markdown.contains(derived), qPrintable(derived));
      QVERIFY2(!rich.contains(derived), qPrintable(derived));
    }
  }

  void listGutterReservesSpaceForLargeMarkers() {
    MarkerPrefsGuard prefsGuard;
    const QStringList families = QFontDatabase::families();
    QVERIFY2(!families.isEmpty(), "installed font required");
    const QString primary = families.value(0);
    const QString english =
        families.size() > 1 ? families.value(1) : primary;
    preferences().setValue("fontQueue", QStringList{primary});
    preferences().setValue("englishFontOverride", english);
    preferences().setValue("fontSize", 12.0);
    preferences().setValue("zoom", 0);
    preferences().sync();

    Editor editor;
    editor.resize(1000, 700);
    editor.show();
    editor.edited = [](const QString &, const QString &) {};
    QCoreApplication::processEvents();
    QStringList lines;
    for (int i = 1; i <= 12; ++i)
      lines << QStringLiteral("%1. item %2").arg(i).arg(i);
    editor.load(lines.join(QLatin1Char('\n')) +
                    QStringLiteral("\n\n- bullet\n\nplain\n"),
                QString());
    QCoreApplication::processEvents();
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    auto *doc = page->document();
    auto findText = [doc](const QString &text) {
      for (auto b = doc->begin(); b.isValid(); b = b.next())
        if (b.text() == text)
          return b;
      return QTextBlock();
    };
    // Add a level-2 nested list block manually.
    {
      QTextCursor c(doc);
      c.movePosition(QTextCursor::End);
      c.insertBlock();
      c.insertText(QStringLiteral("nested item"));
      QTextListFormat nested;
      nested.setStyle(QTextListFormat::ListDisc);
      nested.setIndent(2);
      c.createList(nested);
    }
    // Turn the bullet into a task marker (wider painted box).
    QTextBlock bullet = findText(QStringLiteral("bullet"));
    QVERIFY(bullet.isValid() && bullet.textList());
    {
      QTextCursor bc(bullet);
      auto bf = bullet.blockFormat();
      bf.setMarker(QTextBlockFormat::MarkerType::Unchecked);
      bc.setBlockFormat(bf);
    }
    QTextBlock nested = findText(QStringLiteral("nested item"));
    QVERIFY(nested.isValid() && nested.textList());
    QVERIFY(nested.textList()->format().indent() >= 2);

    page->refreshListFormatting();
    QCoreApplication::processEvents();
    auto checkGeometry = [&](const char *tag) {
      for (auto b : blocksWithList(doc)) {
        if (Markdown::code(b))
          continue;
        const qreal textLeft = page->cursorRect(QTextCursor(b)).left();
        const ListMarkerProbe probe(b);
        const qreal markerLeft = probe.left(textLeft);
        const int units =
            b.blockFormat().indent() + b.textList()->format().indent();
        QVERIFY(units >= 1);
        QVERIFY2(markerLeft >= 0.0,
                 qPrintable(QStringLiteral("%1: marker left %2 "
                                           "(text %3 width %4 space %5)")
                                .arg(tag)
                                .arg(markerLeft)
                                .arg(textLeft)
                                .arg(probe.width)
                                .arg(probe.space)));
        QVERIFY(probe.space > 0);
        // Marker right edge stays one space left of the item text.
        QVERIFY(markerLeft + probe.width <= textLeft - probe.space + 0.01);
      }
    };
    checkGeometry("12pt");

    // Large default size (zoom-like font change) must grow the gutter.
    QFont larger = doc->defaultFont();
    larger.setPointSizeF(31.0);
    doc->setDefaultFont(larger);
    page->applyMonoSpacing();
    page->refreshListFormatting();
    QCoreApplication::processEvents();
    QVERIFY(doc->indentWidth() > 40.0);
    checkGeometry("31pt");

    // List starting at a large number (3-digit markers) and nested levels.
    QTextBlock firstItem = findText(QStringLiteral("item 1"));
    QVERIFY(firstItem.isValid() && firstItem.textList());
    {
      QTextList *list = firstItem.textList();
      QTextListFormat listFormat = list->format();
      listFormat.setStart(98);
      list->setFormat(listFormat);
      QVERIFY(list->itemText(firstItem).contains(QStringLiteral("98")));
    }
    page->applyMonoSpacing();
    page->refreshListFormatting();
    QCoreApplication::processEvents();
    checkGeometry("start98");

    // Pixel check: with a document margin the marker must not paint to the
    // left of the content edge (it used to spill into the margin at 31pt).
    doc->setDocumentMargin(20.0);
    page->applyListLayout();
    QCoreApplication::processEvents();
    checkGeometry("margin20");
    const QImage image = renderDocument(doc, Qt::black);
    const int margin = qRound(doc->documentMargin());
    QVERIFY(image.width() > margin + 10);
    bool anyDark = false;
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        const QColor color = image.pixelColor(x, y);
        if (color.red() < 130 && color.green() < 130 && color.blue() < 130)
          anyDark = true;
        if (x < margin) {
          QVERIFY2(color.red() > 245 && color.green() > 245 &&
                       color.blue() > 245,
                   qPrintable(QStringLiteral("marker painted in left "
                                             "margin at %1,%2 (%3)")
                                  .arg(x)
                                  .arg(y)
                                  .arg(color.name())));
        }
      }
    }
    QVERIFY(anyDark);

    // Export/print clone recomputes the list gutter after derived marker
    // fonts are stripped, so PDF output keeps markers inside the page margin.
    std::unique_ptr<QTextDocument> cleaned = prepareOutputDocument(doc, nullptr);
    QVERIFY(cleaned);
    QVERIFY(cleaned->indentWidth() >= 40.0);
    cleaned->setDocumentMargin(20.0);
    for (auto b = cleaned->begin(); b.isValid(); b = b.next()) {
      if (Markdown::code(b) || !b.textList())
        continue;
      const int units =
          b.blockFormat().indent() + b.textList()->format().indent();
      const qreal textLeft =
          cleaned->documentMargin() +
          units * cleaned->indentWidth() + b.blockFormat().leftMargin() +
          b.blockFormat().textIndent();
      const ListMarkerProbe probe(b);
      QVERIFY2(probe.left(textLeft) >= cleaned->documentMargin() - 0.01,
               qPrintable(QStringLiteral("export marker left %1 margin %2")
                              .arg(probe.left(textLeft))
                              .arg(cleaned->documentMargin())));
    }
  }

  void codeBlocksPaintContinuouslyAndNormalize() {
    MarkerPrefsGuard prefsGuard;
    Editor editor;
    editor.resize(900, 700);
    editor.show();
    editor.edited = [](const QString &, const QString &) {};
    QCoreApplication::processEvents();
    editor.load(QStringLiteral("before\n\n```cpp\nfirst\nsecond\n\nfourth\n"
                               "```\n\nafter\n"),
                QString());
    QCoreApplication::processEvents();
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    auto *doc = page->document();
    QList<QTextBlock> codeBlocks;
    for (auto b = doc->begin(); b.isValid(); b = b.next())
      if (Markdown::code(b))
        codeBlocks << b;
    QVERIFY2(codeBlocks.size() >= 4, qPrintable(QString::number(codeBlocks.size())));
    QCOMPARE(codeBlocks.first().text(), QStringLiteral("first"));
    bool sawEmpty = false;
    for (const QTextBlock &b : codeBlocks)
      if (b.text().isEmpty())
        sawEmpty = true;
    QVERIFY(sawEmpty);
    for (int i = 0; i < codeBlocks.size(); ++i) {
      const auto bf = codeBlocks.at(i).blockFormat();
      QCOMPARE(bf.lineHeight(), 100.0);
      QCOMPARE(bf.lineHeightType(), QTextBlockFormat::ProportionalHeight);
      QCOMPARE(bf.background().color(), QColor(QStringLiteral("#edf1f6")));
      QCOMPARE(bf.stringProperty(QTextFormat::BlockCodeLanguage),
               QStringLiteral("cpp"));
      QVERIFY(bf.nonBreakableLines());
      QCOMPARE(bf.topMargin(), i == 0 ? 10.0 : 0.0);
      QCOMPARE(bf.bottomMargin(),
               i + 1 == codeBlocks.size() ? 10.0 : 0.0);
    }

    auto checkContinuous = [&](const QTextBlock &first,
                               const QTextBlock &last, const char *tag) {
      QCoreApplication::processEvents();
      const QImage image = renderDocument(doc, Qt::black);
      const int margin = qRound(doc->documentMargin());
      const int x0 = qMax(0, margin + 14);
      const int x1 = qMin(image.width() - 1,
                          image.width() - margin - 14);
      QVERIFY(x1 > x0 + 10);
      const int y0 = qMax(0, page->cursorRect(QTextCursor(first)).top());
      const int y1 =
          qMin(image.height() - 1, page->cursorRect(QTextCursor(last)).bottom());
      QVERIFY(y1 > y0);
      for (int y = y0; y <= y1; ++y) {
        int filled = 0;
        for (int x = x0; x <= x1; ++x) {
          const QColor color = image.pixelColor(x, y);
          if (!(color.red() > 250 && color.green() > 250 &&
                color.blue() > 250))
            ++filled;
        }
        QVERIFY2(filled > (x1 - x0 + 1) * 3 / 4,
                 qPrintable(QStringLiteral("%1: blank row inside code "
                                           "background at y=%2 (%3/%4)")
                                .arg(tag)
                                .arg(y)
                                .arg(filled)
                                .arg(x1 - x0 + 1)));
      }
    };
    checkContinuous(codeBlocks.first(), codeBlocks.last(), "code-run");

    // Wrapped code lines: non-breakable is not required for a continuous
    // background at 100% line height.
    const QString longLine =
        QStringLiteral("word ").repeated(90).trimmed();
    editor.load(QStringLiteral("```text\n") + longLine +
                    QStringLiteral("\n```\n"),
                QString());
    QCoreApplication::processEvents();
    doc = page->document();
    QTextBlock wrapped = doc->begin();
    QVERIFY(Markdown::code(wrapped));
    {
      QTextCursor wc(wrapped);
      auto wf = wrapped.blockFormat();
      wf.setNonBreakableLines(false);
      wc.setBlockFormat(wf);
    }
    QCoreApplication::processEvents();
    QVERIFY(wrapped.layout()->lineCount() > 1);
    checkContinuous(wrapped, wrapped, "wrapped-code");

    // Old rich HTML with 145% code line height must normalize on load.
    QTextDocument oldDoc;
    oldDoc.setDefaultFont(doc->defaultFont());
    {
      QTextCursor c(&oldDoc);
      c.insertText(QStringLiteral("before"));
      c.insertBlock();
      c.insertText(QStringLiteral("c1"));
      c.insertBlock();
      c.insertText(QStringLiteral("c2"));
      c.insertBlock();
      c.insertText(QStringLiteral("after"));
      int codeIndex = 0;
      for (auto b = oldDoc.begin(); b.isValid(); b = b.next()) {
        if (b.text() != QStringLiteral("c1") &&
            b.text() != QStringLiteral("c2"))
          continue;
        QTextCursor bc(b);
        auto bf = bc.blockFormat();
        bf.setLineHeight(145, QTextBlockFormat::ProportionalHeight);
        bf.setTopMargin(0);
        bf.setBottomMargin(0);
        bf.setLeftMargin(12);
        bf.setRightMargin(12);
        bf.setBackground(QColor(QStringLiteral("#edf1f6")));
        bf.setNonBreakableLines(true);
        bf.setProperty(QTextFormat::BlockCodeLanguage,
                       QStringLiteral("cpp"));
        bf.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`"));
        bc.setBlockFormat(bf);
        ++codeIndex;
      }
      QCOMPARE(codeIndex, 2);
    }
    const QString oldRich = RichDocument::write(&oldDoc);
    editor.load(QString(), oldRich);
    QCoreApplication::processEvents();
    doc = page->document();
    QList<QTextBlock> normalized;
    for (auto b = doc->begin(); b.isValid(); b = b.next())
      if (Markdown::code(b))
        normalized << b;
    QCOMPARE(normalized.size(), 2);
    QCOMPARE(normalized.at(0).blockFormat().lineHeight(), 100.0);
    QCOMPARE(normalized.at(1).blockFormat().lineHeight(), 100.0);
    QCOMPARE(normalized.at(0).blockFormat().topMargin(), 10.0);
    QCOMPARE(normalized.at(0).blockFormat().bottomMargin(), 0.0);
    QCOMPARE(normalized.at(1).blockFormat().topMargin(), 0.0);
    QCOMPARE(normalized.at(1).blockFormat().bottomMargin(), 10.0);
    QCOMPARE(normalized.at(0).blockFormat().stringProperty(
                 QTextFormat::BlockCodeLanguage),
             QStringLiteral("cpp"));

    // Turning code off restores standard paragraph spacing and alignment.
    editor.load(QStringLiteral("```cpp\nkept\n```\n"), QString());
    QCoreApplication::processEvents();
    doc = page->document();
    QTextBlock codeBlock = doc->begin();
    QVERIFY(Markdown::code(codeBlock));
    {
      QTextCursor ac(codeBlock);
      auto af = ac.blockFormat();
      af.setAlignment(Qt::AlignHCenter);
      ac.setBlockFormat(af);
    }
    page->setTextCursor(QTextCursor(codeBlock));
    QAction *codeAction = nullptr;
    if (Office *office = editor.officeWidget()) {
      for (QToolBar *bar : office->toolbars()) {
        for (QAction *action : bar->actions()) {
          if (action->text() == QStringLiteral("代码块")) {
            codeAction = action;
            break;
          }
        }
        if (codeAction)
          break;
      }
    }
    QVERIFY(codeAction);
    codeAction->trigger();
    QCoreApplication::processEvents();
    QTextBlock body = doc->findBlock(codeBlock.position());
    QVERIFY(!Markdown::code(body));
    const auto bodyFormat = body.blockFormat();
    QCOMPARE(bodyFormat.lineHeight(), 155.0);
    QCOMPARE(bodyFormat.lineHeightType(),
             QTextBlockFormat::ProportionalHeight);
    QCOMPARE(bodyFormat.topMargin(), 0.0);
    QCOMPARE(bodyFormat.bottomMargin(), 10.0);
    QVERIFY(bodyFormat.alignment() & Qt::AlignHCenter);
    QVERIFY(!bodyFormat.nonBreakableLines());
    QCOMPARE(body.text(), QStringLiteral("kept"));
  }

  void codeBlocksRespectLanguageAndTableBoundaries() {
    MarkerPrefsGuard prefsGuard;
    Editor editor;
    editor.resize(900, 700);
    editor.show();
    editor.edited = [](const QString &, const QString &) {};
    QCoreApplication::processEvents();
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    auto *doc = page->document();
    QFont baseFont = doc->defaultFont();
    if (baseFont.families().isEmpty() && !QFontDatabase::families().isEmpty())
      baseFont.setFamily(QFontDatabase::families().value(0));

    auto makeCodeFormat = [](QTextBlockFormat &bf, const QString &lang) {
      bf.setLineHeight(145, QTextBlockFormat::ProportionalHeight);
      bf.setTopMargin(0);
      bf.setBottomMargin(0);
      bf.setLeftMargin(12);
      bf.setRightMargin(12);
      bf.setBackground(QColor(QStringLiteral("#edf1f6")));
      bf.setNonBreakableLines(true);
      bf.setProperty(QTextFormat::BlockCodeLanguage, lang);
      bf.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`"));
    };

    QTextDocument oldDoc;
    oldDoc.setDefaultFont(baseFont);
    {
      QTextCursor c(&oldDoc);
      c.insertText(QStringLiteral("cpp1"));
      c.insertBlock();
      c.insertText(QStringLiteral("cpp2"));
      c.insertBlock();
      c.insertText(QStringLiteral("py1"));
      c.insertBlock();
      c.insertText(QStringLiteral("py2"));
      const QStringList langs = {QStringLiteral("cpp"), QStringLiteral("cpp"),
                                 QStringLiteral("python"),
                                 QStringLiteral("python")};
      int index = 0;
      for (auto b = oldDoc.begin(); b.isValid(); b = b.next(), ++index) {
        QTextCursor bc(b);
        auto bf = bc.blockFormat();
        makeCodeFormat(bf, langs.at(index));
        bc.setBlockFormat(bf);
      }
    }
    editor.load(QString(), RichDocument::write(&oldDoc));
    QCoreApplication::processEvents();
    doc = page->document();
    QList<QTextBlock> codeBlocks;
    for (auto b = doc->begin(); b.isValid(); b = b.next())
      if (Markdown::code(b))
        codeBlocks << b;
    QCOMPARE(codeBlocks.size(), 4);
    QCOMPARE(codeBlocks.at(0).blockFormat().stringProperty(
                 QTextFormat::BlockCodeLanguage),
             QStringLiteral("cpp"));
    QCOMPARE(codeBlocks.at(2).blockFormat().stringProperty(
                 QTextFormat::BlockCodeLanguage),
             QStringLiteral("python"));
    QVERIFY(Markdown::sameCodeBlock(codeBlocks.at(0), codeBlocks.at(1)));
    QVERIFY(!Markdown::sameCodeBlock(codeBlocks.at(1), codeBlocks.at(2)));
    QVERIFY(Markdown::sameCodeBlock(codeBlocks.at(2), codeBlocks.at(3)));
    QCOMPARE(codeBlocks.at(0).blockFormat().topMargin(), 10.0);
    QCOMPARE(codeBlocks.at(0).blockFormat().bottomMargin(), 0.0);
    QCOMPARE(codeBlocks.at(1).blockFormat().topMargin(), 0.0);
    QCOMPARE(codeBlocks.at(1).blockFormat().bottomMargin(), 10.0);
    QCOMPARE(codeBlocks.at(2).blockFormat().topMargin(), 10.0);
    QCOMPARE(codeBlocks.at(2).blockFormat().bottomMargin(), 0.0);
    QCOMPARE(codeBlocks.at(3).blockFormat().topMargin(), 0.0);
    QCOMPARE(codeBlocks.at(3).blockFormat().bottomMargin(), 10.0);
    for (const QTextBlock &b : codeBlocks)
      QCOMPARE(b.blockFormat().lineHeight(), 100.0);

    // Same-language code in adjacent table cells is not merged and each
    // cell keeps its own outer spacing.
    QTextDocument tableDoc;
    tableDoc.setDefaultFont(baseFont);
    {
      QTextCursor tc(&tableDoc);
      QTextTable *table = tc.insertTable(1, 2);
      for (int col = 0; col < 2; ++col) {
        QTextCursor cc = table->cellAt(0, col).firstCursorPosition();
        cc.insertText(col == 0 ? QStringLiteral("cellA")
                               : QStringLiteral("cellB"));
        auto bf = cc.blockFormat();
        makeCodeFormat(bf, QStringLiteral("cpp"));
        cc.setBlockFormat(bf);
      }
    }
    const QString tableRich = RichDocument::write(&tableDoc);
    editor.load(QString(), tableRich);
    QCoreApplication::processEvents();
    doc = page->document();
    QList<QTextBlock> cellBlocks;
    for (auto b = doc->begin(); b.isValid(); b = b.next())
      if (Markdown::code(b))
        cellBlocks << b;
    QVERIFY2(cellBlocks.size() >= 2,
             qPrintable(tableRich.left(400)));
    bool sawDistinctCells = false;
    for (int i = 0; i < cellBlocks.size(); ++i)
      for (int j = i + 1; j < cellBlocks.size(); ++j) {
        QTextTable *aTable = QTextCursor(cellBlocks.at(i)).currentTable();
        QTextTable *bTable = QTextCursor(cellBlocks.at(j)).currentTable();
        if (!aTable || aTable != bTable)
          continue;
        if (aTable->cellAt(cellBlocks.at(i).position()) ==
            aTable->cellAt(cellBlocks.at(j).position()))
          continue;
        sawDistinctCells = true;
        QVERIFY(!Markdown::sameCodeBlock(cellBlocks.at(i),
                                         cellBlocks.at(j)));
        for (const QTextBlock &b : {cellBlocks.at(i), cellBlocks.at(j)}) {
          QCOMPARE(b.blockFormat().lineHeight(), 100.0);
          QCOMPARE(b.blockFormat().topMargin(), 10.0);
          QCOMPARE(b.blockFormat().bottomMargin(), 10.0);
        }
      }
    QVERIFY(sawDistinctCells);
  }

  void imageParagraphLineHeightNormalizedOnLoad() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage pixels(80, 40, QImage::Format_ARGB32);
    pixels.fill(Qt::blue);
    QVERIFY(pixels.save(QDir(dir.path()).filePath("assets/pic.png"), "PNG"));

    Editor editor;
    editor.resize(900, 700);
    editor.show();
    QStringList edits;
    editor.edited = [&edits](const QString &, const QString &) {
      edits << QStringLiteral("edit");
    };
    QCoreApplication::processEvents();
    editor.load(
        QStringLiteral("before\n\n![pic|80x40](assets/pic.png)\n\nafter\n"),
        QString());
    QCoreApplication::processEvents();
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    auto *doc = page->document();
    const int imagePos = imagePositionIn(doc);
    QVERIFY(imagePos >= 0);
    const QTextBlock imageBlock = doc->findBlock(imagePos);
    QCOMPARE(imageBlock.blockFormat().lineHeight(), 100.0);
    QCOMPARE(imageBlock.blockFormat().lineHeightType(),
             QTextBlockFormat::ProportionalHeight);
    QVERIFY(imageBlock.blockFormat().hasProperty(BlockMeta::ImageLineHeight));
    bool sawBody = false;
    for (auto b = doc->begin(); b.isValid(); b = b.next()) {
      if (b.text() != QStringLiteral("before") &&
          b.text() != QStringLiteral("after"))
        continue;
      sawBody = true;
      QCOMPARE(b.blockFormat().lineHeight(), 155.0);
      QCOMPARE(b.blockFormat().lineHeightType(),
               QTextBlockFormat::ProportionalHeight);
      QVERIFY(!b.blockFormat().hasProperty(BlockMeta::ImageLineHeight));
    }
    QVERIFY(sawBody);
    // Normalization is derived state: it never serializes itself back.
    QTest::qWait(200);
    QVERIFY(edits.isEmpty());

    // An old Rich document that saved a 155% image paragraph is
    // normalized on load too.
    QTextDocument oldDoc;
    oldDoc.setDefaultFont(doc->defaultFont());
    {
      QTextCursor c(&oldDoc);
      c.insertText(QStringLiteral("text"));
      c.insertBlock();
      QTextImageFormat image;
      image.setName(QStringLiteral("assets/pic.png"));
      image.setWidth(80);
      image.setHeight(40);
      c.insertImage(image);
      auto format = c.blockFormat();
      format.setLineHeight(155, QTextBlockFormat::ProportionalHeight);
      c.setBlockFormat(format);
      QCOMPARE(c.blockFormat().lineHeight(), 155.0);
    }
    const QString oldRich = RichDocument::write(&oldDoc);
    editor.load(QString(), oldRich);
    QCoreApplication::processEvents();
    doc = page->document();
    const int richImagePos = imagePositionIn(doc);
    QVERIFY(richImagePos >= 0);
    const QTextBlock richImageBlock = doc->findBlock(richImagePos);
    QCOMPARE(richImageBlock.blockFormat().lineHeight(), 100.0);
    QCOMPARE(richImageBlock.blockFormat().lineHeightType(),
             QTextBlockFormat::ProportionalHeight);
    QVERIFY(richImageBlock.blockFormat().hasProperty(
        BlockMeta::ImageLineHeight));
  }

  void pictureInsertionNormalizesImageParagraphFormat() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage image(80, 40, QImage::Format_ARGB32);
    image.fill(Qt::magenta);

    WritingPage page;
    page.resize(700, 500);
    page.show();
    QCoreApplication::processEvents();
    QTextDocument *doc = page.document();
    Formatting formatting(&page);
    auto insertPicture = [&](const QTextCursor &where = QTextCursor()) {
      if (!where.isNull())
        page.setTextCursor(where);
      scheduleAcceptNextDialog();
      formatting.picture(image);
      QCoreApplication::processEvents();
    };

    // Standalone insertion: the image paragraph is 100%, the writable
    // paragraph created below it is a standard 155% body paragraph.
    const int baseSteps = doc->availableUndoSteps();
    QTextCursor start(doc);
    start.setPosition(0);
    insertPicture(start);
    QCOMPARE(imageCount(doc), 1);
    QTextBlock imageBlock = doc->findBlock(imagePositionIn(doc));
    QVERIFY(imageBlock.isValid());
    QCOMPARE(imageBlock.blockFormat().lineHeight(), 100.0);
    QCOMPARE(imageBlock.blockFormat().lineHeightType(),
             QTextBlockFormat::ProportionalHeight);
    QVERIFY(imageBlock.blockFormat().hasProperty(BlockMeta::ImageLineHeight));
    QTextBlock below = imageBlock.next();
    QVERIFY(below.isValid());
    QCOMPARE(below.blockFormat().lineHeight(), 155.0);
    QCOMPARE(below.blockFormat().lineHeightType(),
             QTextBlockFormat::ProportionalHeight);
    QVERIFY(!below.blockFormat().hasProperty(BlockMeta::ImageLineHeight));
    // The whole insertion is one undo step: one undo removes the image
    // and the paragraph created below it.
    doc->undo();
    QCoreApplication::processEvents();
    QCOMPARE(imageCount(doc), 0);
    QCOMPARE(doc->blockCount(), 1);
    QCOMPARE(doc->availableUndoSteps(), baseSteps);
    doc->redo();
    QCoreApplication::processEvents();
    QCOMPARE(imageCount(doc), 1);

    // Appending after a text line starts the image on its own paragraph
    // instead of sharing (and inflating) the text block.
    doc->clear();
    QTextCursor text(doc);
    text.insertText(QStringLiteral("hello"));
    insertPicture(text);
    QCOMPARE(doc->blockCount(), 3);
    QCOMPARE(doc->findBlockByNumber(0).text(), QStringLiteral("hello"));
    QCOMPARE(imagePositionIn(doc), doc->findBlockByNumber(1).position());
    QCOMPARE(doc->findBlockByNumber(1).blockFormat().lineHeight(), 100.0);
    QCOMPARE(doc->findBlockByNumber(2).blockFormat().lineHeight(), 155.0);

    // Inline insertion in the middle of text stays in the same block.
    doc->clear();
    QTextCursor inlineText(doc);
    inlineText.insertText(QStringLiteral("hello world"));
    inlineText.setPosition(5);
    insertPicture(inlineText);
    QCOMPARE(doc->blockCount(), 1);
    QCOMPARE(imageCount(doc), 1);
    QVERIFY(doc->begin().text().contains(
        QChar(QChar::ObjectReplacementCharacter)));

    // Editing an existing image keeps the block structure and leaves
    // the image paragraph normalized.
    const int editPos = imagePositionIn(doc);
    QTextCursor selection(doc);
    selection.setPosition(editPos);
    selection.setPosition(editPos + 1, QTextCursor::KeepAnchor);
    const int blocksBefore = doc->blockCount();
    scheduleAcceptNextDialog();
    formatting.picture(image, selection);
    QCoreApplication::processEvents();
    QCOMPARE(doc->blockCount(), blocksBefore);
    QCOMPARE(imageCount(doc), 1);
    QCOMPARE(doc->findBlock(editPos).blockFormat().lineHeight(), 100.0);
  }

  void imageRemovalRestoresBodyLineHeightAsDerivedState() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage pixels(80, 40, QImage::Format_ARGB32);
    pixels.fill(Qt::darkGreen);
    QVERIFY(pixels.save(QDir(dir.path()).filePath("assets/pic.png"), "PNG"));

    WritingPage page;
    page.resize(700, 500);
    page.show();
    QCoreApplication::processEvents();
    QTextDocument *doc = page.document();
    QTextImageFormat format;
    format.setName(QStringLiteral("assets/pic.png"));
    format.setWidth(80);
    format.setHeight(40);
    QTextCursor insert(doc);
    insert.insertImage(format);
    // Old saved body line height on the image paragraph.
    auto old = insert.blockFormat();
    old.setLineHeight(155, QTextBlockFormat::ProportionalHeight);
    insert.setBlockFormat(old);
    QCoreApplication::processEvents();
    QTextBlock block = doc->begin();
    QCOMPARE(block.blockFormat().lineHeight(), 100.0);
    QVERIFY(block.blockFormat().hasProperty(BlockMeta::ImageLineHeight));
    const int steps = doc->availableUndoSteps();
    const bool modified = doc->isModified();
    page.normalizeImageParagraphs();
    QCOMPARE(doc->availableUndoSteps(), steps);
    QCOMPARE(doc->isModified(), modified);

    // Deleting the image restores the standard body height; the
    // restoration adds no undo step of its own.
    QTextCursor remove(doc);
    remove.setPosition(0);
    remove.setPosition(1, QTextCursor::KeepAnchor);
    remove.removeSelectedText();
    QCoreApplication::processEvents();
    QCOMPARE(imageCount(doc), 0);
    block = doc->begin();
    QCOMPARE(block.blockFormat().lineHeight(), 155.0);
    QCOMPARE(block.blockFormat().lineHeightType(),
             QTextBlockFormat::ProportionalHeight);
    QVERIFY(!block.blockFormat().hasProperty(BlockMeta::ImageLineHeight));
    QCOMPARE(doc->availableUndoSteps(), steps + 1);

    // Undo brings back the image and its normalized height, redo drops
    // them again; neither adds a derived undo step.
    doc->undo();
    QCoreApplication::processEvents();
    QCOMPARE(imageCount(doc), 1);
    QCOMPARE(doc->begin().blockFormat().lineHeight(), 100.0);
    QCOMPARE(doc->availableUndoSteps(), steps);
    doc->redo();
    QCoreApplication::processEvents();
    QCOMPARE(imageCount(doc), 0);
    QCOMPARE(doc->begin().blockFormat().lineHeight(), 155.0);
    QCOMPARE(doc->availableUndoSteps(), steps + 1);

    // A heading that held an image returns to the heading height.
    doc->clear();
    QTextCursor heading(doc);
    heading.insertImage(format);
    auto headingFormat = heading.blockFormat();
    headingFormat.setHeadingLevel(2);
    heading.setBlockFormat(headingFormat);
    QCoreApplication::processEvents();
    QCOMPARE(doc->begin().blockFormat().lineHeight(), 100.0);
    QTextCursor removeHeading(doc);
    removeHeading.setPosition(0);
    removeHeading.setPosition(1, QTextCursor::KeepAnchor);
    removeHeading.removeSelectedText();
    QCoreApplication::processEvents();
    QCOMPARE(doc->begin().blockFormat().lineHeight(), 130.0);
    QVERIFY(!doc->begin().blockFormat().hasProperty(
        BlockMeta::ImageLineHeight));
  }


  void imageParagraphHeightMatchesDisplayedImage() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RestoreDir guard(dataDirectory());
    dataDirectory() = dir.path();
    QVERIFY(QDir(dir.path()).mkpath("assets"));
    QImage pixels(200, 100, QImage::Format_ARGB32);
    pixels.fill(Qt::darkCyan);
    QVERIFY(pixels.save(QDir(dir.path()).filePath("assets/pic.png"), "PNG"));

    WritingPage page;
    page.resize(700, 500);
    page.show();
    QCoreApplication::processEvents();
    QTextDocument *doc = page.document();
    QTextImageFormat format;
    format.setName(QStringLiteral("assets/pic.png"));
    format.setWidth(200);
    format.setHeight(100);
    QTextCursor insert(doc);
    insert.insertImage(format);
    insert.insertBlock();
    insert.insertText(QStringLiteral("below"));
    QCoreApplication::processEvents();
    QTextBlock block = doc->begin();
    QCOMPARE(block.blockFormat().lineHeight(), 100.0);
    QCOMPARE(block.blockFormat().lineHeightType(),
             QTextBlockFormat::ProportionalHeight);
    QVERIFY(block.blockFormat().hasProperty(BlockMeta::ImageLineHeight));
    {
      // Same bottom margin as a body paragraph, kept by the pass.
      QTextCursor marginCursor(block);
      auto marginFormat = block.blockFormat();
      marginFormat.setBottomMargin(10);
      marginCursor.setBlockFormat(marginFormat);
    }
    QCoreApplication::processEvents();
    block = doc->begin();
    QCOMPARE(block.blockFormat().lineHeight(), 100.0);
    QCOMPARE(block.blockFormat().bottomMargin(), 10.0);
    auto *layout = doc->documentLayout();
    const QRectF imageBox = layout->blockBoundingRect(block);
    const qreal height = imageBox.height();
    // The image line box is the image itself (plus at most the block
    // margin), not a proportional multiple of it.
    QVERIFY2(height >= 100.0, qPrintable(QString::number(height)));
    QVERIFY2(height <= 100.0 + 10.0 + 2.0,
             qPrintable(QString::number(height)));
    QVERIFY2(height < 130.0, qPrintable(QString::number(height)));
    QCOMPARE(imageDisplayRect(&page, 0).size(), QSize(200, 100));

    // The following paragraph starts right after the image, not after
    // an extra 55% of the image height (155% proportional leading).
    QTextBlock below = block.next();
    QVERIFY(below.isValid());
    const QRectF belowBox = layout->blockBoundingRect(below);
    const qreal gap = belowBox.top() - (imageBox.top() + 100.0);
    QVERIFY2(gap >= 0.0 && gap <= 12.0,
             qPrintable(QStringLiteral("image-to-text gap %1").arg(gap)));

    // The normalization is idempotent derived state.
    const int steps = doc->availableUndoSteps();
    page.normalizeImageParagraphs();
    QCOMPARE(doc->availableUndoSteps(), steps);
    QCOMPARE(doc->begin().blockFormat().lineHeight(), 100.0);
  }

  void bodyParagraphSpacingSurvivesEditingAndRoundTrip() {
    // Localized from upstream tests/probes/body-line-probe.cpp:
    // paragraph gaps stay visible after Return, joins, paste and
    // Markdown/rich round trips without adding trailing whitespace.
    MarkerPrefsGuard prefsGuard;
    preferences().setValue("fontSize", 11);
    preferences().setValue("zoom", 0);
    preferences().sync();

    Editor editor;
    editor.resize(1200, 700);
    editor.show();
    editor.edited = [](const QString &, const QString &) {};
    QCoreApplication::processEvents();
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    auto *doc = page->document();

    auto standardBody = [](const QTextBlock &b) {
      const auto format = b.blockFormat();
      return format.lineHeight() == 155.0 &&
             format.lineHeightType() ==
                 QTextBlockFormat::ProportionalHeight &&
             format.topMargin() == 0.0 && format.bottomMargin() == 10.0;
    };
    auto blockTexts = [](QTextDocument *document) {
      QStringList texts;
      for (auto b = document->begin(); b.isValid(); b = b.next())
        texts << (b.text().isEmpty() ? QStringLiteral("") : b.text());
      return texts;
    };
    auto verifyTwoLines = [&](const QString &a, const QString &b) {
      QCoreApplication::processEvents();
      doc = page->document();
      QCOMPARE(doc->blockCount(), 2);
      QCOMPARE(doc->begin().text(), a);
      QCOMPARE(doc->lastBlock().text(), b);
      QVERIFY(standardBody(doc->begin()));
      QVERIFY(standardBody(doc->lastBlock()));
      doc->documentLayout()->documentSize();
      const auto first = doc->begin();
      const qreal advance = doc->lastBlock().layout()->position().y() -
                            first.layout()->position().y();
      const qreal lineHeight = first.layout()->lineAt(0).height();
      const qreal gap = advance - lineHeight * 1.55;
      QVERIFY2(qAbs(gap - 10.0) < 0.5,
               qPrintable(QStringLiteral("advance %1 lineHeight %2 gap %3")
                              .arg(advance)
                              .arg(lineHeight)
                              .arg(gap)));
      const QString markdown = Markdown::write(doc);
      QVERIFY(markdown.contains(a) && markdown.contains(b));
      QVERIFY(!markdown.contains(QStringLiteral(" \n")));
      QVERIFY(!markdown.contains(QStringLiteral("\t")));
    };

    // A blank document's first Return must create the next paragraph
    // instead of being swallowed by Qt's empty-paragraph format reset.
    editor.load(QString(), QString());
    page->setFocus();
    QTest::keyClick(page, Qt::Key_Return);
    QCoreApplication::processEvents();
    doc = page->document();
    QCOMPARE(doc->blockCount(), 2);
    QVERIFY(standardBody(doc->begin()));
    QVERIFY(standardBody(doc->begin().next()));

    const QString a = QStringLiteral("纯洁干净的Markdown");
    const QString b = QStringLiteral("无添加，无污染");
    editor.load(QString(), QString());
    page->setFocus();
    page->insertPlainText(a);
    QTest::keyClick(page, Qt::Key_Return);
    page->insertPlainText(b);
    verifyTwoLines(a, b);

    // Both the rich cache and a pure Markdown reload keep the gap.
    const QString savedMd = Markdown::write(page->document());
    const QString savedRich = RichDocument::write(page->document());
    editor.load(savedMd, savedRich);
    verifyTwoLines(a, b);
    editor.load(savedMd, QString());
    verifyTwoLines(a, b);

    // Joining two paragraphs with Backspace or Delete keeps the
    // paragraph gap and is a single undo step.
    for (auto key : {Qt::Key_Backspace, Qt::Key_Delete}) {
      editor.load(QStringLiteral("left\n\nright\n\nnext"), QString());
      QCoreApplication::processEvents();
      doc = page->document();
      QCOMPARE(blockTexts(doc), QStringList({QStringLiteral("left"),
                                             QStringLiteral("right"),
                                             QStringLiteral("next")}));
      QTextCursor join(doc);
      join.setPosition(key == Qt::Key_Backspace ? 5 : 4);
      page->setTextCursor(join);
      QTest::keyClick(page, key);
      QCoreApplication::processEvents();
      QCOMPARE(blockTexts(doc), QStringList({QStringLiteral("leftright"),
                                             QStringLiteral("next")}));
      const auto format = doc->begin().blockFormat();
      QVERIFY2(format.bottomMargin() > 0 && format.lineHeight() > 0,
               key == Qt::Key_Backspace ? "backspace join" : "delete join");
      page->undo();
      QCoreApplication::processEvents();
      QCOMPARE(blockTexts(doc), QStringList({QStringLiteral("left"),
                                             QStringLiteral("right"),
                                             QStringLiteral("next")}));
      QVERIFY(standardBody(doc->begin()));
    }

    // Replacing a selection with Return leaves a real paragraph split
    // and undo restores the text together with the split.
    editor.load(QStringLiteral("leftRIGHTend"), QString());
    QCoreApplication::processEvents();
    doc = page->document();
    page->setTextCursor(doc->find(QStringLiteral("RIGHT")));
    QTest::keyClick(page, Qt::Key_Return);
    QCoreApplication::processEvents();
    QCOMPARE(blockTexts(doc), QStringList({QStringLiteral("left"),
                                           QStringLiteral("end")}));
    page->undo();
    QCoreApplication::processEvents();
    QCOMPARE(page->toPlainText(), QStringLiteral("leftRIGHTend"));

    // Consecutive Return presses preserve empty paragraphs across a
    // Markdown round trip. In particular, Qt's default Return on an
    // empty paragraph resets its format instead of inserting a block;
    // standard body spacing must not swallow the second Return.
    editor.load(QStringLiteral("left"), QString());
    page->setFocus();
    page->moveCursor(QTextCursor::End);
    for (int n = 1; n <= 3; ++n) {
      QTest::keyClick(page, Qt::Key_Return);
      QCoreApplication::processEvents();
      doc = page->document();
      QCOMPARE(doc->blockCount(), n + 1);
      QCOMPARE(doc->begin().text(), QStringLiteral("left"));
      for (int i = 1; i < doc->blockCount(); ++i) {
        const QTextBlock empty = doc->findBlockByNumber(i);
        QVERIFY(empty.text().isEmpty());
        QVERIFY(standardBody(empty));
      }
    }
    page->insertPlainText(QStringLiteral("right"));
    QCoreApplication::processEvents();
    QCOMPARE(blockTexts(doc),
             QStringList({QStringLiteral("left"), QStringLiteral(""),
                          QStringLiteral(""), QStringLiteral("right")}));
    // A newly typed line after the blank paragraphs keeps the standard
    // body spacing as well.
    QVERIFY(standardBody(doc->lastBlock()));
    // Local Markdown treats blank lines as paragraph separators (empty
    // paragraphs are not serialized as text); the surrounding
    // paragraphs still reload with standard body spacing.
    editor.load(Markdown::write(doc), QString());
    QCoreApplication::processEvents();
    const QStringList reloaded = blockTexts(page->document());
    QVERIFY(reloaded.contains(QStringLiteral("left")));
    QVERIFY(reloaded.contains(QStringLiteral("right")));
    for (auto block = page->document()->begin(); block.isValid();
         block = block.next())
      if (!block.text().isEmpty())
        QVERIFY(standardBody(block));

    // Pasting HTML whose blocks only specify a line height must keep
    // the default paragraph gap instead of flattening paragraphs.
    editor.load(QString(), QString());
    QCoreApplication::processEvents();
    doc = page->document();
    {
      QMimeData mime;
      mime.setHtml(QStringLiteral(
          "<p>前文</p>"
          "<div style=\"line-height:100%\">%1</div>"
          "<div style=\"line-height:100%\">%2</div>"
          "<p>末尾</p>")
                       .arg(QStringLiteral("上一段正文").repeated(12),
                            QStringLiteral("下一段正文").repeated(12)));
      QVERIFY(page->pasteHtml(mime.html()));
    }
    QCoreApplication::processEvents();
    doc = page->document();
    QVERIFY(doc->blockCount() >= 4);
    {
      const auto first = doc->find(QStringLiteral("上一段正文"));
      const auto next = doc->find(QStringLiteral("下一段正文"));
      QVERIFY(first.block().isValid() && next.block().isValid());
      QVERIFY(first.block().next() == next.block());
      for (const QTextBlock &pastedBlock : {first.block(), next.block()}) {
        const auto format = pastedBlock.blockFormat();
        QVERIFY2(format.bottomMargin() == 10.0,
                 qPrintable(QStringLiteral("pasted lineHeight=%1 bottom=%2")
                                .arg(format.lineHeight())
                                .arg(format.bottomMargin())));
      }
      doc->documentLayout()->documentSize();
      const qreal advance = next.block().layout()->position().y() -
                            first.block().layout()->position().y();
      const auto format = first.block().blockFormat();
      const qreal factor = format.lineHeight() > 0
                               ? format.lineHeight() / 100.0
                               : 1.0;
      const qreal gap =
          advance - first.block().layout()->lineAt(0).height() * factor;
      QVERIFY2(qAbs(gap - 10.0) < 0.5,
               qPrintable(QStringLiteral("pasted gap %1 (lineHeight %2)")
                              .arg(gap)
                              .arg(format.lineHeight())));
    }

    // Empty paragraphs inside table cells follow the same Return
    // behavior instead of being swallowed by Qt's format reset.
    editor.load(QStringLiteral("| A | B |\n|---|---|\n| x | y |\n"),
                QString());
    QCoreApplication::processEvents();
    doc = page->document();
    {
      QTextTable *table = Markdown::tables(doc).value(0);
      QVERIFY(table);
      QTextCursor cell = table->cellAt(1, 0).firstCursorPosition();
      cell.movePosition(QTextCursor::EndOfBlock);
      page->setTextCursor(cell);
      QCoreApplication::processEvents();
      const int before = doc->blockCount();
      QTest::keyClick(page, Qt::Key_Return);
      QCoreApplication::processEvents();
      QCOMPARE(doc->blockCount(), before + 1);
      QTest::keyClick(page, Qt::Key_Return);
      QCoreApplication::processEvents();
      QCOMPARE(doc->blockCount(), before + 2);
      QVERIFY(standardBody(page->textCursor().block()));
      table = Markdown::tables(doc).value(0);
      QVERIFY(table);
      QVERIFY(table->cellAt(1, 0).isValid());
      QCOMPARE(table->cellAt(1, 0).firstCursorPosition().block().text(),
               QStringLiteral("x"));
    }

    // An explicitly compact paragraph stored in rich metadata survives
    // reload (derived normalization must not overwrite user spacing).
    editor.load(QStringLiteral("compact\n\nbody"), QString());
    QCoreApplication::processEvents();
    doc = page->document();
    {
      QTextBlockFormat compact;
      compact.setBottomMargin(0);
      QTextCursor cursor(doc->begin());
      cursor.mergeBlockFormat(compact);
    }
    const QString compactMd = Markdown::write(doc);
    editor.load(compactMd, RichDocument::write(doc));
    QCoreApplication::processEvents();
    doc = page->document();
    QCOMPARE(doc->begin().text(), QStringLiteral("compact"));
    QCOMPARE(doc->begin().blockFormat().bottomMargin(), 0.0);
  }

  void styleTogglesAtSelectionBoundariesAndMixedSelections() {
    // Localized from upstream tests/probes/style-shortcut-probe.cpp:
    // character style actions apply across mixed selections as a whole,
    // preserve selection direction, skip protected code/objects, and
    // leave table columns outside the selection untouched.
    MarkerPrefsGuard prefsGuard;
    Editor editor;
    editor.resize(1000, 700);
    editor.show();
    editor.edited = [](const QString &, const QString &) {};
    QCoreApplication::processEvents();
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);

    struct StyleCase {
      const char *name;
      std::function<bool(const QTextCharFormat &)> active;
    };
    const QList<StyleCase> styles = {
        {"加粗", [](const QTextCharFormat &f) {
           return f.fontWeight() >= QFont::Bold;
         }},
        {"斜体", [](const QTextCharFormat &f) { return f.fontItalic(); }},
        {"下划线", [](const QTextCharFormat &f) {
           return f.fontUnderline();
         }},
        {"删除线", [](const QTextCharFormat &f) {
           return f.fontStrikeOut();
         }},
    };

    auto fragmentIsActiveOutside = [&](QTextDocument *document, int first,
                                       int last,
                                       const std::function<bool(const QTextCharFormat &)> &active) {
      for (auto b = document->begin(); b.isValid(); b = b.next()) {
        for (auto it = b.begin(); !it.atEnd(); ++it) {
          const auto frag = it.fragment();
          const int from = frag.position();
          const int to = from + frag.length();
          if (from >= first && to <= last)
            continue;
          if (!frag.text().trimmed().isEmpty() && active(frag.charFormat()))
            return true;
        }
      }
      return false;
    };

    const QList<QPair<QString, QString>> examples = {
        {QStringLiteral("aa目标bb"), QStringLiteral("目标")},
        {QStringLiteral("目标\n\nnext"), QStringLiteral("目标")},
        {QStringLiteral("目标`code`"), QStringLiteral("目标")},
        {QStringLiteral("`code`目标"), QStringLiteral("目标")},
        {QStringLiteral("甲目标乙"), QStringLiteral("目标")},
        {QStringLiteral("目标\n\n```\ncode\n```"), QStringLiteral("目标")},
        {QStringLiteral("[链接](https://example.com)目标"), QStringLiteral("目标")},
        {QStringLiteral("目标"), QStringLiteral("目标")},
    };
    for (const auto &style : styles) {
      QAction *action = findEditorAction(editor, QString::fromUtf8(style.name));
      QVERIFY2(action, style.name);
      QVERIFY2(action->isCheckable(), style.name);

      for (const auto &example : examples) {
        editor.load(example.first, QString());
        QCoreApplication::processEvents();
        QTextDocument *doc = page->document();
        const QTextCursor hit = doc->find(example.second);
        QVERIFY2(!hit.isNull(), qPrintable(example.first));
        const int first = hit.selectionStart();
        const int last = hit.selectionEnd();
        const bool selectAll =
            example.first.contains(QLatin1Char('`')) ||
            example.first.contains(QStringLiteral("]("));
        for (bool reverse : {false, true}) {
          int a = selectAll ? 0 : first;
          int b = selectAll ? doc->characterCount() - 1 : last;
          if (reverse)
            std::swap(a, b);
          QTextCursor selection(doc);
          selection.setPosition(a);
          selection.setPosition(b, QTextCursor::KeepAnchor);
          page->setTextCursor(selection);
          QCoreApplication::processEvents();
          const int anchor = page->textCursor().anchor();
          const int position = page->textCursor().position();
          const QString original = Markdown::write(doc);

          action->trigger();
          QCoreApplication::processEvents();
          QVERIFY2(style.active(doc->find(example.second).charFormat()),
                   qPrintable(QStringLiteral("%1 on %2")
                                  .arg(style.name, example.first)));
          QVERIFY2(!fragmentIsActiveOutside(doc, first, last, style.active),
                   qPrintable(QStringLiteral("%1 leaked on %2")
                                  .arg(style.name, example.first)));
          QVERIFY2(action->isChecked(), style.name);
          QCOMPARE(page->textCursor().anchor(), anchor);
          QCOMPARE(page->textCursor().position(), position);

          action->trigger();
          QCoreApplication::processEvents();
          QVERIFY2(!style.active(doc->find(example.second).charFormat()),
                   qPrintable(QStringLiteral("%1 off %2")
                                  .arg(style.name, example.first)));
          QVERIFY2(!action->isChecked(), style.name);
          QCOMPARE(Markdown::write(doc), original);
        }

        // Reverse selection cancels the style again.
        QTextCursor forward(doc);
        forward.setPosition(first);
        forward.setPosition(last, QTextCursor::KeepAnchor);
        page->setTextCursor(forward);
        action->trigger();
        QTextCursor backward(doc);
        backward.setPosition(last);
        backward.setPosition(first, QTextCursor::KeepAnchor);
        page->setTextCursor(backward);
        action->trigger();
        QCoreApplication::processEvents();
        QVERIFY(!style.active(doc->find(example.second).charFormat()));
      }

      // A mixed selection is unified first and cleared second.
      editor.load(QStringLiteral("left 中间 right"), QString());
      QCoreApplication::processEvents();
      QTextDocument *doc = page->document();
      QTextCursor middle = doc->find(QStringLiteral("中间"));
      page->setTextCursor(middle);
      action->trigger();
      QCoreApplication::processEvents();
      const QString mixed = Markdown::write(doc);
      page->selectAll();
      QCoreApplication::processEvents();
      auto uniform = [&](bool on) {
        if (!page->textCursor().hasSelection() ||
            action->isChecked() != on)
          return false;
        for (auto b = doc->begin(); b.isValid(); b = b.next())
          for (auto it = b.begin(); !it.atEnd(); ++it)
            if (!it.fragment().text().trimmed().isEmpty() &&
                style.active(it.fragment().charFormat()) != on)
              return false;
        return true;
      };
      action->trigger();
      QCoreApplication::processEvents();
      QVERIFY2(uniform(true), style.name);
      action->trigger();
      QCoreApplication::processEvents();
      QVERIFY2(uniform(false), style.name);
      page->undo();
      QCoreApplication::processEvents();
      page->selectAll();
      QCoreApplication::processEvents();
      QVERIFY2(uniform(true), style.name);
      page->undo();
      QCoreApplication::processEvents();
      QCOMPARE(Markdown::write(doc), mixed);
      page->redo();
      QCoreApplication::processEvents();
      page->selectAll();
      QCoreApplication::processEvents();
      QVERIFY2(uniform(true), style.name);
      page->undo();
      QCoreApplication::processEvents();

      // Two presses with a collapsed caret at the end of a styled run
      // keep the style active and leave the document text unchanged.
      QTextCursor edge = doc->find(QStringLiteral("中间"));
      edge.setPosition(edge.selectionEnd());
      page->setTextCursor(edge);
      QCoreApplication::processEvents();
      action->trigger();
      action->trigger();
      QCoreApplication::processEvents();
      QVERIFY2(style.active(page->currentCharFormat()), style.name);
      QCOMPARE(Markdown::write(doc), mixed);

      // Selecting a table column formats only that column.
      editor.load(QStringLiteral("| a | b | c |\n|---|---|---|\n"
                                 "| d | e | f |\n| g | h | i |"),
                  QString());
      QCoreApplication::processEvents();
      doc = page->document();
      QTextTable *table = Markdown::tables(doc).value(0);
      QVERIFY(table);
      QTextCursor column = table->cellAt(0, 1).firstCursorPosition();
      column.setPosition(table->cellAt(2, 1).lastPosition(),
                         QTextCursor::KeepAnchor);
      page->setTextCursor(column);
      QCoreApplication::processEvents();
      bool before[3][3] = {};
      for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col)
          before[row][col] = style.active(
              table->cellAt(row, col)
                  .firstCursorPosition()
                  .block()
                  .begin()
                  .fragment()
                  .charFormat());
      action->trigger();
      QCoreApplication::processEvents();
      table = Markdown::tables(doc).value(0);
      QVERIFY(table);
      for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
          const bool active =
              style.active(table->cellAt(row, col)
                               .firstCursorPosition()
                               .block()
                               .begin()
                               .fragment()
                               .charFormat());
          if (col == 1)
            QVERIFY2(active,
                     qPrintable(QStringLiteral("%1 table cell %2,%3")
                                    .arg(style.name)
                                    .arg(row)
                                    .arg(col)));
          else
            QVERIFY2(active == before[row][col],
                     qPrintable(QStringLiteral("%1 table cell %2,%3")
                                    .arg(style.name)
                                    .arg(row)
                                    .arg(col)));
        }
      }
    }
  }

  void outlineShowsHierarchyAndAlignsJumpsToTop() {
    // Localized from upstream tests/probes/outline-pane-probe.cpp:
    // headings populate the outline with level indentation, a click
    // selects the heading and puts its first line at the viewport top.
    MarkerPrefsGuard prefsGuard;
    PrefGuard navigationGuard(QStringLiteral("navigation"));
    Editor editor;
    editor.resize(900, 420);
    editor.show();
    editor.edited = [](const QString &, const QString &) {};
    QCoreApplication::processEvents();
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    auto *outline = editor.findChild<QListWidget *>();
    QVERIFY(outline);
    QAction *navigation = findEditorAction(editor, QStringLiteral("导航窗格"));
    QVERIFY(navigation);
    navigation->trigger();
    QCoreApplication::processEvents();
    QVERIFY(outline->isVisible());

    QString markdown = QStringLiteral("# 第一节\n\n## 小节\n\n");
    for (int i = 0; i < 32; ++i)
      markdown += QStringLiteral("正文 %1\n\n").arg(i);
    markdown += QStringLiteral("# 末节\n\n");
    for (int i = 0; i < 32; ++i)
      markdown += QStringLiteral("尾段 %1\n\n").arg(i);
    editor.load(markdown, QString());
    QCoreApplication::processEvents();
    QTextDocument *doc = page->document();
    QCOMPARE(outline->count(), 3);
    QCOMPARE(outline->item(0)->text(), QStringLiteral("第一节"));
    QCOMPARE(outline->item(1)->text(),
             QString(QChar(0x3000)) + QString(QChar(0x3000)) +
                 QStringLiteral("小节"));
    QCOMPARE(outline->item(2)->text(), QStringLiteral("末节"));
    QCOMPARE(outline->item(0)->toolTip(), QStringLiteral("第一节"));
    QCOMPARE(outline->item(1)->toolTip(), QStringLiteral("小节"));
    QCOMPARE(outline->item(2)->toolTip(), QStringLiteral("末节"));

    // The last heading starts below the fold; clicking its outline item
    // selects it and scrolls its first line to the top of the viewport.
    const QTextBlock lastHeading = doc->find(QStringLiteral("末节")).block();
    QVERIFY(lastHeading.isValid());
    QVERIFY(page->verticalScrollBar()->maximum() > 0);
    const QRect itemRect = outline->visualItemRect(outline->item(2));
    QVERIFY(itemRect.isValid());
    QTest::mouseClick(outline->viewport(), Qt::LeftButton, Qt::NoModifier,
                      itemRect.center());
    QCoreApplication::processEvents();
    QCOMPARE(page->textCursor().block(), lastHeading);
    QCOMPARE(page->textCursor().selectedText(), QStringLiteral("末节"));
    QVERIFY(page->verticalScrollBar()->value() > 0);
    const int top = page->cursorRect(QTextCursor(lastHeading)).top();
    QVERIFY2(qAbs(top) <= 2,
             qPrintable(QStringLiteral("heading top %1").arg(top)));

    // An empty document shows a disabled placeholder instead of a fake
    // heading.
    editor.load(QString(), QString());
    QCoreApplication::processEvents();
    QCOMPARE(outline->count(), 1);
    QVERIFY(!(outline->item(0)->flags() & Qt::ItemIsEnabled));
  }

  void cursorBlinkPreferenceRestoresFlashTimeAcrossEditors() {
    // Localized from upstream alternatives to 2da137f/options-actions-probe:
    // disabling cursor blink persists across a new editor/restart and
    // enabling it again restores the remembered default interval.
    PrefGuard blinkGuard(QStringLiteral("cursorBlink"));
    CursorFlashGuard flashGuard;
    preferences().setValue("cursorBlink", false);
    preferences().sync();

    Editor first;
    QCoreApplication::processEvents();
    QCOMPARE(QApplication::cursorFlashTime(), 0);
    QAction *blink = findEditorAction(first, QStringLiteral("光标闪烁"));
    QVERIFY(blink);
    QVERIFY(blink->isCheckable());
    QVERIFY(!blink->isChecked());

    blink->trigger();
    QCoreApplication::processEvents();
    QVERIFY(preferences().value("cursorBlink").toBool());
    QVERIFY(blink->isChecked());
    const int restored = QApplication::cursorFlashTime();
    QVERIFY(restored > 0);

    blink->trigger();
    QCoreApplication::processEvents();
    QVERIFY(!preferences().value("cursorBlink").toBool());
    QCOMPARE(QApplication::cursorFlashTime(), 0);

    blink->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(QApplication::cursorFlashTime(), restored);

    // Reopen with the disabled preference: flash time is off at startup;
    // toggling it on in the new editor uses the same remembered interval.
    preferences().setValue("cursorBlink", false);
    preferences().sync();
    Editor second;
    QCoreApplication::processEvents();
    QCOMPARE(QApplication::cursorFlashTime(), 0);
    QAction *secondBlink =
        findEditorAction(second, QStringLiteral("光标闪烁"));
    QVERIFY(secondBlink);
    QVERIFY(!secondBlink->isChecked());
    secondBlink->trigger();
    QCoreApplication::processEvents();
    QVERIFY(QApplication::cursorFlashTime() > 0);
    QCOMPARE(QApplication::cursorFlashTime(), restored);
  }

  void linkOpeningRequiresPairedCtrlPressAndRelease() {
    MarkerPrefsGuard prefsGuard;
    Editor editor;
    editor.resize(1000, 700);
    editor.show();
    editor.edited = [](const QString &, const QString &) {};
    QStringList opened;
    editor.linkOpened = [&opened](const QString &url) { opened << url; };
    QCoreApplication::processEvents();
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    const QString url = QStringLiteral("https://example.com/a");
    editor.load(QStringLiteral("before [example](%1) after\n\nsecond\n").arg(url),
                QString());
    QCoreApplication::processEvents();
    auto *doc = page->document();
    const QTextCursor linkHit = doc->find(QStringLiteral("example"));
    QVERIFY(!linkHit.isNull());
    QTextCursor linkMid(doc);
    linkMid.setPosition(linkHit.selectionStart() + 1);
    const QPoint linkPoint = page->cursorRect(linkMid).center();
    QCOMPARE(page->anchorAt(linkPoint), url);

    // Ctrl pressed only before releasing an ordinary click/drag must not
    // open the link.
    QTest::mousePress(page->viewport(), Qt::LeftButton, Qt::NoModifier,
                      linkPoint);
    QTest::mouseMove(page->viewport(), linkPoint + QPoint(8, 0));
    QTest::mouseRelease(page->viewport(), Qt::LeftButton,
                        Qt::ControlModifier, linkPoint);
    QCoreApplication::processEvents();
    QVERIFY(opened.isEmpty());

    // A paired Ctrl press without Ctrl on release does not follow either.
    QTest::mousePress(page->viewport(), Qt::LeftButton, Qt::ControlModifier,
                      linkPoint);
    QTest::mouseRelease(page->viewport(), Qt::LeftButton, Qt::NoModifier,
                        linkPoint);
    QCoreApplication::processEvents();
    QVERIFY(opened.isEmpty());

    // A paired Ctrl click that drags past the move threshold cancels
    // link activation even when the release lands on the same link.
    QTest::mousePress(page->viewport(), Qt::LeftButton, Qt::ControlModifier,
                      linkPoint);
    QTest::mouseMove(page->viewport(), linkPoint + QPoint(5, 0));
    QTest::mouseRelease(page->viewport(), Qt::LeftButton,
                        Qt::ControlModifier, linkPoint + QPoint(5, 0));
    QCoreApplication::processEvents();
    QVERIFY(opened.isEmpty());

    QTest::mouseClick(page->viewport(), Qt::LeftButton, Qt::ControlModifier,
                      linkPoint);
    QCoreApplication::processEvents();
    QCOMPARE(opened, QStringList{url});

    // Source mode uses the same paired press/release rule.
    editor.setSourceMode(true);
    QCoreApplication::processEvents();
    auto *source = editor.findChild<QMarkdownTextEdit *>();
    QVERIFY(source);
    QTextCursor srcHit = source->document()->find(QStringLiteral("example"));
    QVERIFY(!srcHit.isNull());
    QTextCursor srcMid(source->document());
    srcMid.setPosition(srcHit.selectionStart() + 1);
    const QPoint sourcePoint = source->cursorRect(srcMid).center();
    QTest::mousePress(source->viewport(), Qt::LeftButton, Qt::NoModifier,
                      sourcePoint);
    QTest::mouseRelease(source->viewport(), Qt::LeftButton,
                        Qt::ControlModifier, sourcePoint);
    QCoreApplication::processEvents();
    QCOMPARE(opened.size(), 1);
    QTest::mousePress(source->viewport(), Qt::LeftButton,
                      Qt::ControlModifier, sourcePoint);
    QTest::mouseMove(source->viewport(), sourcePoint + QPoint(5, 0));
    QTest::mouseRelease(source->viewport(), Qt::LeftButton,
                        Qt::ControlModifier, sourcePoint + QPoint(5, 0));
    QCoreApplication::processEvents();
    QCOMPARE(opened.size(), 1);
    QTest::mouseClick(source->viewport(), Qt::LeftButton,
                      Qt::ControlModifier, sourcePoint);
    QCoreApplication::processEvents();
    QCOMPARE(opened, QStringList({url, url}));
  }

  void formatPainterAppliesAfterSelectionAndStaysLocked() {
    MarkerPrefsGuard prefsGuard;
    Editor editor;
    editor.resize(1000, 700);
    editor.show();
    editor.edited = [](const QString &, const QString &) {};
    QCoreApplication::processEvents();
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    editor.load(QStringLiteral("source\n\nplain body text\n"), QString());
    QCoreApplication::processEvents();
    QTextDocument *doc = page->document();
    QAction *painterAction = findEditorAction(editor, QStringLiteral("格式刷"));
    QVERIFY(painterAction);
    QVERIFY(painterAction->isCheckable());

    const QTextCursor sourceHit = doc->find(QStringLiteral("source"));
    QVERIFY(!sourceHit.isNull());
    page->setTextCursor(sourceHit);
    QTextCharFormat style;
    style.setFontWeight(QFont::Bold);
    style.setForeground(QColor(QStringLiteral("#112233")));
    style.setBackground(QColor(QStringLiteral("#ffee00")));
    page->mergeCurrentCharFormat(style);
    QTextCursor caret(doc);
    caret.setPosition(sourceHit.selectionStart() + 1);
    page->setTextCursor(caret);
    QCoreApplication::processEvents();

    painterAction->trigger();
    QCoreApplication::processEvents();
    QVERIFY(painterAction->isChecked());

    // A release without any selected text must not paint or consume the
    // single-use painter.
    const QTextCursor bodyHit = doc->find(QStringLiteral("body"));
    QVERIFY(!bodyHit.isNull());
    QTest::mouseRelease(page->viewport(), Qt::LeftButton, Qt::NoModifier,
                        page->cursorRect(bodyHit).center());
    QCoreApplication::processEvents();
    QVERIFY(painterAction->isChecked());
    QVERIFY(doc->find(QStringLiteral("body")).charFormat().fontWeight() <
            QFont::Bold);

    auto paintWord = [&](const QString &word) {
      const QTextCursor hit = doc->find(word);
      QVERIFY(!hit.isNull());
      page->setTextCursor(hit);
      QCoreApplication::processEvents();
      QTest::mouseRelease(page->viewport(), Qt::LeftButton, Qt::NoModifier,
                          page->cursorRect(hit).center());
      QCoreApplication::processEvents();
      QCoreApplication::processEvents();
    };
    paintWord(QStringLiteral("body"));
    const auto painted = doc->find(QStringLiteral("body")).charFormat();
    QVERIFY(painted.fontWeight() >= QFont::Bold);
    QCOMPARE(painted.foreground().color(), QColor(QStringLiteral("#112233")));
    QCOMPARE(painted.background().color(), QColor(QStringLiteral("#ffee00")));
    QVERIFY(!painterAction->isChecked());
    page->undo();
    QCoreApplication::processEvents();
    QVERIFY(doc->find(QStringLiteral("body")).charFormat().fontWeight() <
            QFont::Bold);

    // Double-click starts a locked painter that survives a view switch.
    page->setTextCursor(caret);
    QCoreApplication::processEvents();
    FormatPainterButton *button = nullptr;
    for (QToolBar *bar : editor.toolbars()) {
      for (auto *candidate : bar->findChildren<QToolButton *>()) {
        auto *painterButton = dynamic_cast<FormatPainterButton *>(candidate);
        if (painterButton) {
          button = painterButton;
          break;
        }
      }
      if (button)
        break;
    }
    QVERIFY(button);
    QTest::mouseDClick(button, Qt::LeftButton, Qt::NoModifier,
                       button->rect().center());
    QCoreApplication::processEvents();
    QVERIFY(painterAction->isChecked());
    QVERIFY(painterAction->toolTip().contains(QStringLiteral("持续模式")));
    editor.setSourceMode(true);
    QCoreApplication::processEvents();
    editor.setSourceMode(false);
    QCoreApplication::processEvents();
    QVERIFY(painterAction->isChecked());
    QVERIFY(painterAction->toolTip().contains(QStringLiteral("持续模式")));
    paintWord(QStringLiteral("text"));
    QVERIFY(doc->find(QStringLiteral("text")).charFormat().fontWeight() >=
            QFont::Bold);
    QVERIFY(painterAction->isChecked());
    painterAction->trigger();
    QCoreApplication::processEvents();
    QVERIFY(!painterAction->isChecked());
  }

  void inlineCodeExitActionClearsWholeDerivedSpan() {
    // Localized from upstream tests/probes/inline-exit-probe.cpp:
    // derived CJK spacing splits an inline code span into fragments;
    // exiting at any fragment must convert the whole contiguous span.
    Editor editor;
    editor.resize(900, 600);
    editor.edited = [](const QString &, const QString &) {};
    editor.show();
    QCoreApplication::processEvents();
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    auto *doc = page->document();
    QAction *exit = findEditorAction(editor, QStringLiteral("退出行内代码"));
    QVERIFY(exit);

    editor.load(QStringLiteral("`abc中文def`"), QString());
    QCoreApplication::processEvents();
    page->applyMonoSpacing();
    const int zhong = doc->toPlainText().indexOf(QStringLiteral("中"));
    QVERIFY(zhong > 0);
    if (!charFormatAt(doc, zhong).hasProperty(MonoMeta::CjkSpacing))
      QSKIP("no measurable fixed-pitch font for CJK mono spacing");

    QTextCursor cursor(doc);
    cursor.setPosition(zhong);
    page->setTextCursor(cursor);
    QCoreApplication::processEvents();
    QVERIFY(exit->isEnabled());
    exit->trigger();
    QCoreApplication::processEvents();
    for (auto b = doc->begin(); b.isValid(); b = b.next())
      for (auto it = b.begin(); !it.atEnd(); ++it)
        QVERIFY(!it.fragment().charFormat().fontFixedPitch());
    QCOMPARE(page->toPlainText(), QStringLiteral("abc中文def"));
    QVERIFY(!exit->isEnabled());
    QVERIFY(!Markdown::write(doc).contains(QLatin1Char('`')));

    page->undo();
    QCoreApplication::processEvents();
    page->applyMonoSpacing();
    QVERIFY(charFormatAt(doc, zhong).fontFixedPitch());
    QVERIFY(Markdown::write(doc).contains(QStringLiteral("`abc中文def`")));
    page->redo();
    QCoreApplication::processEvents();

    QInputMethodEvent ime;
    ime.setCommitString(QStringLiteral("正文"));
    QApplication::sendEvent(page, &ime);
    QTest::keyClicks(page, QStringLiteral("body"));
    QCoreApplication::processEvents();
    const auto typed = doc->find(QStringLiteral("正文body"));
    QVERIFY(!typed.isNull());
    QVERIFY(!typed.charFormat().fontFixedPitch());
    QVERIFY(!typed.charFormat().hasProperty(MonoMeta::CjkSpacing));
    QVERIFY(!typed.charFormat().hasProperty(InlineMeta::FamilySet));
  }

  void inlineCodeExitAndTogglePathsKeepTypingPlain() {
    // Localized from inline-exit-probe applicable local paths: action at
    // span start/selection, toggle off/on, backspace removal, and
    // independent spans in the same paragraph.
    Editor editor;
    editor.resize(900, 600);
    editor.edited = [](const QString &, const QString &) {};
    editor.show();
    QCoreApplication::processEvents();
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    auto *doc = page->document();
    QAction *exit = findEditorAction(editor, QStringLiteral("退出行内代码"));
    QAction *toggle = findEditorAction(editor, QStringLiteral("行内代码"));
    QVERIFY(exit && toggle);
    auto load = [&](const QString &source) {
      editor.load(source, QString());
      QCoreApplication::processEvents();
    };
    auto place = [&](int pos) {
      QTextCursor c(doc);
      c.setPosition(pos);
      page->setTextCursor(c);
      QCoreApplication::processEvents();
    };
    auto typedStaysPlain = [&](const QString &expected) {
      QInputMethodEvent ime;
      ime.setCommitString(QStringLiteral("正文"));
      QApplication::sendEvent(page, &ime);
      QTest::keyClicks(page, QStringLiteral("body"));
      QCoreApplication::processEvents();
      const auto typed = doc->find(expected);
      return !typed.isNull() && !typed.charFormat().fontFixedPitch() &&
             !typed.charFormat().hasProperty(MonoMeta::CjkSpacing);
    };

    load(QStringLiteral("`abc`"));
    page->selectAll();
    QCoreApplication::processEvents();
    QVERIFY(exit->isEnabled());
    exit->trigger();
    QCoreApplication::processEvents();
    QVERIFY(!charFormatAt(doc, 0).fontFixedPitch());
    QVERIFY(typedStaysPlain(QStringLiteral("正文body")));

    load(QStringLiteral("`abc`"));
    place(3);
    toggle->trigger();
    QCoreApplication::processEvents();
    QVERIFY(!charFormatAt(doc, 0).fontFixedPitch());
    toggle->trigger();
    QCoreApplication::processEvents();
    QVERIFY(page->textCursor().charFormat().fontFixedPitch());

    load(QStringLiteral("`abc`"));
    place(3);
    for (int i = 0; i < 3; ++i)
      QTest::keyClick(page, Qt::Key_Backspace);
    QCoreApplication::processEvents();
    QVERIFY(typedStaysPlain(QStringLiteral("正文body")));

    load(QStringLiteral("`a` x `b`"));
    place(1);
    QVERIFY(exit->isEnabled());
    exit->trigger();
    QCoreApplication::processEvents();
    QVERIFY(!charFormatAt(doc, 0).fontFixedPitch());
    QVERIFY(charFormatAt(doc, 4).fontFixedPitch());

    load(QStringLiteral("x `abc` y"));
    place(2);
    QVERIFY2(exit->isEnabled(), "exit action must be available at span start");
  }

  void clipboardRichRoundTripUndoCutAndPlainCopy() {
    // Localized from upstream tests/probes/markdown-clipboard-probe.cpp:
    // rich copy carries HTML and native data, paste round-trips as one
    // undo step, cut/paste stays rich inside a paragraph, and plain
    // copy provides text only.
    Editor editor;
    editor.resize(1000, 700);
    editor.show();
    editor.edited = [](const QString &, const QString &) {};
    QCoreApplication::processEvents();
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    editor.load(QStringLiteral(
                    "# 标题\n\n**粗体** *斜体* ~~删除~~ `inline` "
                    "[Link](https://example.org)\n\n1. First\n2. Second\n\n"
                    "| A | B |\n|---|---|\n| C | D |\n"),
                QString());
    QCoreApplication::processEvents();
    QTextDocument *doc = page->document();
    page->selectAll();
    page->copyRich();
    QCoreApplication::processEvents();
    const QMimeData *mime = QApplication::clipboard()->mimeData();
    QVERIFY(mime);
    QVERIFY(mime->hasText());
    QVERIFY(mime->hasHtml());
    QVERIFY(mime->hasFormat(QStringLiteral("application/x-guidance-rich")));
    QVERIFY(mime->text().contains(QStringLiteral("粗体")));

    editor.load(QString(), QString());
    QCoreApplication::processEvents();
    doc = page->document();
    page->pasteRich();
    QCoreApplication::processEvents();
    QCOMPARE(doc->find(QStringLiteral("标题")).blockFormat().headingLevel(), 1);
    QVERIFY(doc->find(QStringLiteral("粗体")).charFormat().fontWeight() >=
            QFont::Bold);
    QVERIFY(doc->find(QStringLiteral("斜体")).charFormat().fontItalic());
    QVERIFY(doc->find(QStringLiteral("inline")).charFormat().fontFixedPitch());
    QVERIFY(doc->find(QStringLiteral("Link")).charFormat().isAnchor());
    QVERIFY(doc->find(QStringLiteral("First")).currentList());
    QCOMPARE(doc->find(QStringLiteral("First"))
                 .currentList()
                 ->format()
                 .style(),
             QTextListFormat::ListDecimal);
    QVERIFY(!Markdown::tables(doc).isEmpty());
    page->undo();
    QCoreApplication::processEvents();
    QVERIFY2(doc->isEmpty(), "one undo removes the whole rich paste");
    page->redo();
    QCoreApplication::processEvents();
    QVERIFY(doc->find(QStringLiteral("粗体")).charFormat().fontWeight() >=
            QFont::Bold);

    // Cut rich text and paste it inside an existing paragraph.
    editor.load(QStringLiteral("**bold**"), QString());
    QCoreApplication::processEvents();
    page->setFocus();
    page->selectAll();
    QTest::keyClick(page, Qt::Key_X, Qt::ControlModifier);
    QCoreApplication::processEvents();
    QVERIFY(page->document()->isEmpty());
    editor.load(QStringLiteral("prefix "), QString());
    QCoreApplication::processEvents();
    page->moveCursor(QTextCursor::End);
    QTest::keyClick(page, Qt::Key_V, Qt::ControlModifier);
    QCoreApplication::processEvents();
    QVERIFY(page->toPlainText().contains(QStringLiteral("prefix")));
    QVERIFY(page->toPlainText().contains(QStringLiteral("bold")));
    QVERIFY(doc->find(QStringLiteral("bold")).charFormat().fontWeight() >=
            QFont::Bold);

    // Plain copy publishes text only.
    page->selectAll();
    page->copyPlain();
    QCoreApplication::processEvents();
    const QMimeData *plain = QApplication::clipboard()->mimeData();
    QVERIFY(plain);
    QVERIFY(plain->hasText());
    QVERIFY(!plain->hasHtml());
    QVERIFY(!plain->hasFormat(QStringLiteral("application/x-guidance-rich")));
  }

  void fontOptionsDialogKeepsUndoHistory() {
    ZoomPrefsGuard zoomGuard;
    MarkerPrefsGuard markerGuard;
    Editor editor;
    editor.resize(900, 600);
    editor.show();
    editor.edited = [](const QString &, const QString &) {};
    QCoreApplication::processEvents();
    editor.load(QStringLiteral("alpha"), QString());
    QCoreApplication::processEvents();
    auto *doc = richDocumentOf(editor);
    QVERIFY(doc);
    QTextCursor edit(doc);
    edit.movePosition(QTextCursor::End);
    edit.insertText(QStringLiteral("R"));
    editor.setActiveCursor(edit);
    QCoreApplication::processEvents();
    QVERIFY(doc->availableUndoSteps() > 0);

    QAction *fontOptions = findEditorAction(editor, QStringLiteral("字体和字号"));
    QVERIFY(fontOptions);
    scheduleAcceptNextDialog();
    fontOptions->trigger();
    QCoreApplication::processEvents();
    QVERIFY2(doc->isUndoAvailable(),
             "refreshing derived script fonts must keep user undo history");
    doc->undo();
    QCoreApplication::processEvents();
    QVERIFY(!doc->toPlainText().endsWith(QStringLiteral("R")));
  }

  void defaultFormattingRoundTripsAndZoomPaste() {
    // Localized from upstream tests/probes/default-css-probe.cpp
    // (local subset): typed defaults and rich round trips stay free of
    // CSS/HTML spans, and explicit sizes pasted across zoom levels keep
    // their logical base while displaying at the destination zoom.
    ZoomPrefsGuard zoomGuard;
    MarkerPrefsGuard markerGuard;
    preferences().setValue("fontSize", 12.0);
    preferences().setValue("zoom", 0);
    preferences().sync();
    Editor editor;
    editor.resize(1000, 700);
    editor.show();
    editor.edited = [](const QString &, const QString &) {};
    QCoreApplication::processEvents();
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    QTextDocument *doc = page->document();

    editor.load(QString(), QString());
    page->setFocus();
    page->insertPlainText(QStringLiteral("Hello 中文测试 123"));
    QCoreApplication::processEvents();
    const QString typed = Markdown::write(doc);
    QVERIFY(typed.contains(QStringLiteral("Hello 中文测试 123")));
    QVERIFY(!typed.contains(QStringLiteral("style=")));
    QVERIFY(!typed.contains(QStringLiteral("<span")));
    QVERIFY(!typed.contains(QStringLiteral("<p ")));

    editor.load(QStringLiteral("# 标题\n\n正文 **粗体** 和 *斜体* 以及 `code`\n\n"
                               "1. 第一项\n2. 第二项\n\n"
                               "| A | B |\n|---|---|\n| 1 | 2 |\n"),
                QString());
    QCoreApplication::processEvents();
    doc = page->document();
    const QString rich = RichDocument::write(doc);
    QVERIFY(!rich.isEmpty());
    const QString markdown = Markdown::write(doc);
    QVERIFY(markdown.contains(QStringLiteral("标题")));
    QVERIFY(markdown.contains(QStringLiteral("**粗体**")));
    QVERIFY(markdown.contains(QStringLiteral("*斜体*")));
    QVERIFY(markdown.contains(QStringLiteral("`code`")));
    QVERIFY(markdown.contains(
        QStringLiteral("正文 **粗体** 和 *斜体* 以及 `code`")));
    QVERIFY(!markdown.contains(QStringLiteral("font-family:")));
    editor.load(markdown, rich);
    QCoreApplication::processEvents();
    doc = page->document();
    QCOMPARE(doc->find(QStringLiteral("标题")).blockFormat().headingLevel(), 1);
    QVERIFY(doc->find(QStringLiteral("粗体")).charFormat().fontWeight() >=
            QFont::Bold);
    QVERIFY(doc->find(QStringLiteral("斜体")).charFormat().fontItalic());
    QVERIFY(doc->find(QStringLiteral("code")).charFormat().fontFixedPitch());
    const QString reloaded = Markdown::write(doc);
    QVERIFY(reloaded.contains(QStringLiteral("**粗体**")));
    QVERIFY(reloaded.contains(QStringLiteral("*斜体*")));
    QVERIFY(!reloaded.contains(QStringLiteral("font-family:")));

    editor.load(QStringLiteral("Sized normal text"), QString());
    QCoreApplication::processEvents();
    doc = page->document();
    const QTextCursor sizedHit = doc->find(QStringLiteral("Sized"));
    QVERIFY(!sizedHit.isNull());
    QTextCursor explicitSize(doc);
    explicitSize.setPosition(sizedHit.selectionStart());
    explicitSize.setPosition(sizedHit.selectionEnd(), QTextCursor::KeepAnchor);
    QTextCharFormat large;
    large.setFontPointSize(24);
    explicitSize.setCharFormat(large);
    QCoreApplication::processEvents();
    page->selectAll();
    page->copyRich();
    QCoreApplication::processEvents();

    QAction *grow = findEditorAction(editor, QStringLiteral("放大"));
    QAction *reset = findEditorAction(editor, QStringLiteral("恢复默认大小"));
    QVERIFY(grow && reset);
    grow->trigger();
    grow->trigger();
    QCoreApplication::processEvents();
    const double zoomFactor = ZoomMeta::factor(doc);
    QVERIFY(zoomFactor > 1.0);
    editor.load(QString(), QString());
    QCoreApplication::processEvents();
    page->pasteRich();
    QCoreApplication::processEvents();
    doc = page->document();
    const QTextCursor pastedSize = doc->find(QStringLiteral("Sized"));
    QVERIFY(!pastedSize.isNull());
    QVERIFY(qAbs(ZoomMeta::basePointSize(pastedSize.charFormat()) - 24.0) <
            0.1);
    QVERIFY(qAbs(pastedSize.charFormat().fontPointSize() -
                 24.0 * zoomFactor) < 0.1);
    const QTextCursor pastedNormal = doc->find(QStringLiteral("normal"));
    QVERIFY(!pastedNormal.isNull());
    QVERIFY(!pastedNormal.charFormat().hasProperty(
        QTextFormat::FontPointSize));
    page->undo();
    QCoreApplication::processEvents();
    QVERIFY(doc->isEmpty());
    reset->trigger();
  }

  void headingSizeFollowsDefaultFontChange() {
    ZoomPrefsGuard zoomGuard;
    MarkerPrefsGuard markerGuard;
    preferences().setValue("fontSize", 12.0);
    preferences().setValue("zoom", 0);
    preferences().sync();
    Editor editor;
    editor.resize(900, 600);
    editor.show();
    editor.edited = [](const QString &, const QString &) {};
    QCoreApplication::processEvents();
    editor.load(QStringLiteral("# One\n\n正文\n"), QString());
    QCoreApplication::processEvents();
    auto *doc = richDocumentOf(editor);
    QVERIFY(doc);
    const int headingPos = doc->begin().position();
    QVERIFY(qAbs(charFormatAt(doc, headingPos).fontPointSize() - 24.0) < 0.1);

    QAction *fontOptions = findEditorAction(editor, QStringLiteral("字体和字号"));
    QVERIFY(fontOptions);
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);

    // Saving a selection without touching the size spin must keep the
    // derived heading marker so later default-font changes still apply.
    const QTextCursor headingHit = doc->find(QStringLiteral("One"));
    QVERIFY(!headingHit.isNull());
    page->setTextCursor(headingHit);
    QCoreApplication::processEvents();
    QTimer selectionTimer;
    selectionTimer.setInterval(5);
    bool savedSelection = false;
    connect(&selectionTimer, &QTimer::timeout, &selectionTimer, [&] {
      auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog)
        return;
      for (auto *button : dialog->findChildren<QPushButton *>()) {
        if (button->text() == QStringLiteral("保存")) {
          savedSelection = true;
          selectionTimer.stop();
          button->click();
          return;
        }
      }
    });
    selectionTimer.start();
    armDialogTimeout(selectionTimer);
    fontOptions->trigger();
    QVERIFY(savedSelection);
    QCoreApplication::processEvents();
    doc = richDocumentOf(editor);
    QVERIFY(doc);
    const auto afterSelectionSave = charFormatAt(doc, headingPos);
    QVERIFY(afterSelectionSave.hasProperty(InlineMeta::HeadingSize));
    QVERIFY(qAbs(afterSelectionSave.fontPointSize() - 24.0) < 0.1);

    QTextCursor bodyCursor(doc);
    bodyCursor.setPosition(doc->find(QStringLiteral("正文")).selectionStart());
    page->setTextCursor(bodyCursor);
    QCoreApplication::processEvents();

    QTimer timer;
    timer.setInterval(5);
    bool changed = false;
    connect(&timer, &QTimer::timeout, &timer, [&] {
      auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog)
        return;
      auto *points = dialog->findChild<QDoubleSpinBox *>();
      if (!points)
        return;
      changed = true;
      points->setValue(15.0);
      timer.stop();
      dialog->accept();
    });
    timer.start();
    armDialogTimeout(timer);
    fontOptions->trigger();
    QVERIFY(changed);
    QCoreApplication::processEvents();
    doc = richDocumentOf(editor);
    QVERIFY(doc);
    QVERIFY(qAbs(doc->defaultFont().pointSizeF() - 15.0) < 0.1);
    const auto headingFormat = charFormatAt(doc, doc->begin().position());
    QVERIFY2(qAbs(headingFormat.fontPointSize() - 30.0) < 0.1,
             qPrintable(QString::number(headingFormat.fontPointSize())));
    QVERIFY(qAbs(ZoomMeta::basePointSize(headingFormat) - 30.0) < 0.1);
    const QString markdown = Markdown::write(doc);
    QVERIFY2(markdown.contains(QStringLiteral("font-size:30pt")),
             qPrintable(markdown));
    QVERIFY(!markdown.contains(QStringLiteral("font-size:24pt")));

    // Converting an empty heading block back to body text must not leave
    // a derived heading marker in the block character format.
    editor.load(QString(), QString());
    QCoreApplication::processEvents();
    doc = richDocumentOf(editor);
    QVERIFY(doc);
    QAction *heading1 = findEditorAction(editor, QStringLiteral("标题 1"));
    QAction *body = findEditorAction(editor, QStringLiteral("正文"));
    QVERIFY(heading1 && body);
    heading1->trigger();
    QCoreApplication::processEvents();
    QVERIFY(doc->begin().charFormat().property(InlineMeta::HeadingSize).toBool());
    body->trigger();
    QCoreApplication::processEvents();
    QVERIFY(!doc->begin().charFormat().property(InlineMeta::HeadingSize).toBool());
  }

  void fontDialogSaveWithoutSizeChangePreservesInheritedSize() {
    ZoomPrefsGuard zoomGuard;
    MarkerPrefsGuard markerGuard;
    preferences().setValue("fontSize", 12.0);
    preferences().setValue("zoom", 0);
    preferences().sync();
    Editor editor;
    editor.resize(900, 600);
    editor.show();
    editor.edited = [](const QString &, const QString &) {};
    QCoreApplication::processEvents();
    editor.load(QStringLiteral("**bold** inherited\n"), QString());
    QCoreApplication::processEvents();
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    QTextDocument *doc = page->document();
    const QTextCursor inherited = doc->find(QStringLiteral("inherited"));
    QVERIFY(!inherited.isNull());
    QVERIFY(!inherited.charFormat().hasProperty(QTextFormat::FontPointSize));
    page->setTextCursor(inherited);
    QCoreApplication::processEvents();

    QAction *fontOptions = findEditorAction(editor, QStringLiteral("字体和字号"));
    QVERIFY(fontOptions);
    QTimer timer;
    timer.setInterval(5);
    bool saved = false;
    connect(&timer, &QTimer::timeout, &timer, [&] {
      auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog)
        return;
      for (auto *button : dialog->findChildren<QPushButton *>()) {
        if (button->text() == QStringLiteral("保存")) {
          saved = true;
          timer.stop();
          button->click();
          return;
        }
      }
    });
    timer.start();
    armDialogTimeout(timer);
    fontOptions->trigger();
    QVERIFY(saved);
    QCoreApplication::processEvents();
    const auto inheritedAfter = doc->find(QStringLiteral("inherited")).charFormat();
    QVERIFY2(!inheritedAfter.hasProperty(QTextFormat::FontPointSize),
             "unchanged font dialog baked an inherited size");
    QVERIFY(!inheritedAfter.hasProperty(ZoomMeta::PointSize));
    QVERIFY(doc->find(QStringLiteral("bold")).charFormat().fontWeight() >=
            QFont::Bold);

    // Applying only a font family through applyFontConfig(points = 0)
    // also leaves an existing list-marker size intact.
    WritingPage standalone;
    standalone.setPlainText(QStringLiteral("item"));
    QTextCursor listCursor(standalone.document());
    listCursor.select(QTextCursor::Document);
    listCursor.createList(QTextListFormat::ListDisc);
    QTextBlock listBlock = standalone.document()->begin();
    QTextCursor markerCursor(listBlock);
    QTextCharFormat marker = markerCursor.blockCharFormat();
    marker.setFontPointSize(16.0);
    markerCursor.setBlockCharFormat(marker);
    QTextCursor itemCursor(standalone.document());
    itemCursor.setPosition(listBlock.position());
    itemCursor.setPosition(listBlock.position() + listBlock.length() - 1,
                           QTextCursor::KeepAnchor);
    standalone.setTextCursor(itemCursor);
    Formatting formatting(&standalone);
    formatting.applyFontConfig({}, QString(), 0.0);
    QCOMPARE(standalone.document()->begin().charFormat().fontPointSize(),
             16.0);
  }

  void formattingAndEditingKeepLineBaselinesStable() {
    // Localized from upstream tests/probes/line-stability-probe.cpp:
    // selection formatting, mixed-size deletions and IME composition
    // must not shift following line/block baselines.
    Editor editor;
    editor.resize(1100, 700);
    editor.show();
    editor.edited = [](const QString &, const QString &) {};
    QCoreApplication::processEvents();
    auto *page = static_cast<WritingPage *>(editor.findChild<QTextEdit *>());
    QVERIFY(page);
    auto *doc = page->document();
    auto baselineOf = [&](const QTextBlock &block) {
      doc->documentLayout()->blockBoundingRect(block);
      const auto *layout = block.layout();
      if (!layout || layout->lineCount() == 0)
        return qreal(0);
      const QTextLine line = layout->lineAt(0);
      return layout->position().y() + line.y() + line.ascent();
    };
    auto allBaselines = [&] {
      QList<qreal> rows;
      for (auto block = doc->begin(); block.isValid(); block = block.next())
        rows << baselineOf(block);
      return rows;
    };
    auto sameBaselines = [](const QList<qreal> &a, const QList<qreal> &b) {
      if (a.size() != b.size())
        return false;
      for (int i = 0; i < a.size(); ++i)
        if (qAbs(a[i] - b[i]) > 0.15)
          return false;
      return true;
    };
    const QString text = QStringLiteral(
        "上段文字\n\n高亮测试 alpha\n\n中文和 English 混排\n\n"
        "**加粗的文字**\n\n下段文字");
    for (const QString &actionName :
         {QStringLiteral("高亮"), QStringLiteral("文字颜色"),
          QStringLiteral("加粗"), QStringLiteral("斜体")}) {
      editor.load(text, QString());
      QCoreApplication::processEvents();
      doc = page->document();
      QAction *action = findEditorAction(editor, actionName);
      QVERIFY2(action, qPrintable(actionName));
      const QList<qreal> before = allBaselines();
      QTextCursor selection(doc);
      selection.setPosition(doc->find(QStringLiteral("高亮")).selectionStart());
      selection.setPosition(doc->find(QStringLiteral("加粗")).selectionEnd(),
                             QTextCursor::KeepAnchor);
      page->setTextCursor(selection);
      QCoreApplication::processEvents();
      action->trigger();
      QCoreApplication::processEvents();
      const QList<qreal> after = allBaselines();
      QVERIFY2(sameBaselines(before, after), qPrintable(actionName));
    }

    // Deleting/backspacing a character inside a mixed-size CJK row must
    // not move the following paragraph baseline.
    editor.load(QStringLiteral("上段\n\n編輯這句話\n\n下段"), QString());
    QCoreApplication::processEvents();
    doc = page->document();
    {
      const QTextCursor line = doc->find(QStringLiteral("編輯這句話"));
      QTextCursor first(doc);
      first.setPosition(line.selectionStart());
      first.setPosition(line.selectionStart() + 1, QTextCursor::KeepAnchor);
      QTextCharFormat large;
      large.setFontPointSize(22);
      first.setCharFormat(large);
      QTextCursor rest(doc);
      rest.setPosition(line.selectionStart() + 1);
      rest.setPosition(line.selectionEnd(), QTextCursor::KeepAnchor);
      QTextCharFormat smallFormat;
      smallFormat.setFontPointSize(10);
      rest.setCharFormat(smallFormat);
    }
    QCoreApplication::processEvents();
    const QTextBlock following = doc->find(QStringLiteral("下段")).block();
    QVERIFY(following.isValid());
    const qreal originalBaseline = baselineOf(following);
    for (auto key : {Qt::Key_Backspace, Qt::Key_Delete}) {
      QTextCursor caret = doc->find(QStringLiteral("編輯這句話"));
      caret.setPosition(caret.selectionStart() + 3);
      page->setTextCursor(caret);
      QTest::keyClick(page, key);
      QCoreApplication::processEvents();
      const qreal moved = baselineOf(doc->find(QStringLiteral("下段")).block());
      QVERIFY2(qAbs(moved - originalBaseline) < 0.15,
               qPrintable(QStringLiteral("baseline %1 -> %2")
                              .arg(originalBaseline)
                              .arg(moved)));
      page->undo();
      QCoreApplication::processEvents();
    }

    // IME preedit/commit in a mixed-size row leaves the following
    // paragraph baseline unchanged.
    {
      QTextCursor caret = doc->find(QStringLiteral("這句話"));
      caret.setPosition(caret.selectionEnd());
      page->setTextCursor(caret);
      QCoreApplication::processEvents();
      const qreal beforeIme = baselineOf(following);
      QInputMethodEvent preedit(QStringLiteral("zhong"), {});
      QApplication::sendEvent(page, &preedit);
      QCoreApplication::processEvents();
      QVERIFY2(qAbs(baselineOf(following) - beforeIme) < 0.15,
               "preedit moved following baseline");
      QInputMethodEvent clearPreedit(QString(), {});
      QApplication::sendEvent(page, &clearPreedit);
      QInputMethodEvent commit;
      commit.setCommitString(QStringLiteral("中文"));
      QApplication::sendEvent(page, &commit);
      QCoreApplication::processEvents();
      QVERIFY2(qAbs(baselineOf(following) - beforeIme) < 0.15,
               "commit moved following baseline");
    }
  }

};

QObject *createEditorTests() { return new EditorTests; }

#include "test_editor.moc"
