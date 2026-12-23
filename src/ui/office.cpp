#include "office.h"
#include "document.h"
#include "entry_files.h"
#include "formatting.h"
#include "guidance_highlighter.h"
#include "image_utils.h"
#include "size_limits.h"
#include "markdown.h"
#include "monometrics.h"
#include "path_utils.h"
#include "pdf_export_dialog.h"
#include "preferences.h"
#include "writing_page.h"
#include <QSvgRenderer>
#include <QtWidgets>
#include <cmath>
#include <memory>

namespace {
constexpr double kDocumentDpi = 96.0;
// Mirrors QTextDocument::print(): non-paginated documents get
// int((2/2.54) * qt_defaultDpiX()) logical units of margin on each
// side around the root frame, independent of the printer margins.
constexpr int kPrintDocumentMarginDocUnits =
    int((2.0 / 2.54) * kDocumentDpi);
} // namespace

double printableContentWidthDocUnits(const QPageLayout &pageLayout,
                                     int resolution) {
  if (resolution <= 0)
    return 0.0;
  const QRect paint = pageLayout.paintRectPixels(resolution);
  if (paint.width() <= 0)
    return 0.0;
  const double pageWidthDoc =
      double(paint.width()) * kDocumentDpi / double(resolution);
  return qMax(0.0, pageWidthDoc - 2.0 * kPrintDocumentMarginDocUnits);
}

double printableContentWidthDocUnits(const QPrinter &printer) {
  return printableContentWidthDocUnits(printer.pageLayout(),
                                       printer.resolution());
}

namespace {
QString &systemStyleNameStorage() {
  static QString name;
  return name;
}
} // namespace

QString &systemStyleName() { return systemStyleNameStorage(); }

void applyInterfaceStyle(const QString &key) {
    preferences().setValue(PreferenceKey::kStyle, key);
    preferences().sync();
    const QString target = key.isEmpty() ? systemStyleName() : key;
    if (target.isEmpty())
      return;
    QString match;
    for (const QString &candidate : QStyleFactory::keys())
      if (candidate.compare(target, Qt::CaseInsensitive) == 0) {
        match = candidate;
        break;
      }
    if (auto *style = QStyleFactory::create(match.isEmpty() ? target : match))
      QApplication::setStyle(style);
  }

void ElidedLineEdit::paintEvent(QPaintEvent *event) {
    if (hasFocus()) {
      QLineEdit::paintEvent(event);
      return;
    }
    QPainter painter(this);
    QStyleOptionFrame option;
    initStyleOption(&option);
    option.rect = rect();
    style()->drawPrimitive(QStyle::PE_PanelLineEdit, &option, &painter, this);
    QRect content =
        style()->subElementRect(QStyle::SE_LineEditContents, &option, this);
    const QMargins margins = textMargins();
    content.adjust(margins.left(), margins.top(), -margins.right(),
                   -margins.bottom());
    const QString shown = fontMetrics().elidedText(
        text(), Qt::ElideRight, qMax(0, content.width()));
    painter.setPen(palette().color(isEnabled() ? QPalette::Active
                                                : QPalette::Disabled,
                                   QPalette::Text));
    painter.drawText(content,
                     Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine,
                     shown);
  }

FormatPainterButton::FormatPainterButton(QWidget *parent)
      : QToolButton(parent) {}

void FormatPainterButton::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton) {
      setDown(false);
      if (ignoreNextRelease) {
        ignoreNextRelease = false;
      } else if (singleClick) {
        singleClick();
      }
      event->accept();
      return;
    }
    QToolButton::mouseReleaseEvent(event);
  }

void FormatPainterButton::mouseDoubleClickEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton) {
      ignoreNextRelease = true;
      if (doubleClick)
        doubleClick();
      event->accept();
      return;
    }
    QToolButton::mouseDoubleClickEvent(event);
  }

QFont Office::defaultFont() const { return page->document()->defaultFont(); }

QIcon Office::image(QString name, QIcon fallback) {
    // Keep the coloured Oxygen artwork, but use thin Breeze line icons only
    // for monochrome text-formatting controls.
    static const QStringList darkIcons = {
        "format-text-bold", "format-text-italic", "format-text-underline",
        "format-text-strikethrough", "format-text-superscript",
        "format-text-subscript", "format-justify-left", "format-justify-center",
        "format-justify-right", "format-justify-fill", "format-indent-less",
        "format-indent-more", "format-line-spacing-double",
        "format-line-spacing-normal", "format-line-spacing-triple",
        "format-font-size-less", "format-font-size-more",
        "draw-eraser", "draw-text"};
    if (darkIcons.contains(name)) {
      const QString breeze = ":/icons/breeze/" + name + ".svg";
      if (QFile::exists(breeze)) {
        QFile file(breeze);
        if (file.open(QIODevice::ReadOnly)) {
          QByteArray svg = file.readAll();
          const QColor ink = QApplication::palette().color(QPalette::WindowText);
          svg.replace("currentColor", ink.name().toUtf8());
          QSvgRenderer renderer(svg);
          if (renderer.isValid()) {
            QPixmap pixmap(32, 32);
            pixmap.fill(Qt::transparent);
            QPainter painter(&pixmap);
            renderer.render(&painter);
            painter.end();
            pixmap.setDevicePixelRatio(2);
            return QIcon(pixmap);
          }
        }
      }
    }
    const QString oxygen = ":/icons/oxygen/" + name + ".png";
    if (QFile::exists(oxygen))
      return QIcon(oxygen);
    return QIcon::fromTheme(name, fallback);
  }

QIcon Office::colorIcon(bool highlight, const QColor &color) {
    QPixmap pixmap(64, 64);
    pixmap.setDevicePixelRatio(4);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    const QColor ink = QApplication::palette().color(QPalette::WindowText);
    painter.setRenderHint(QPainter::Antialiasing);
    if (highlight) {
      painter.setPen(
          QPen(ink, 1.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      painter.drawPolygon(QPolygonF{{4, 7}, {10.5, 0.5}, {14, 4}, {7.5, 10.5}});
      painter.setPen(Qt::NoPen);
      painter.setBrush(ink);
      painter.drawPolygon(QPolygonF{{4.5, 7.5}, {7, 10}, {5, 12}, {1, 12}});
    } else {
      painter.setPen(
          QPen(ink, 1.7, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
      painter.drawPolyline(QPolygonF{{3, 11.5}, {7.5, 1}, {8.5, 1}, {13, 11.5}});
      painter.drawLine(QLineF(5, 8, 11, 8));
    }
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.fillRect(QRect(0, 13, 16, 3), color);
    painter.end();
    return QIcon(pixmap);
  }

void Office::setupColorButton(QAction *action, QMenu *formatMenuWidget,
                              bool highlight) {
    (highlight ? highlightAction : fontColorAction) = action;
    action->setCheckable(true);
    action->setObjectName(highlight ? "highlightAction" : "fontColorAction");
    connect(action, &QAction::triggered, this, &Office::sync);
    auto *button = qobject_cast<QToolButton *>(formatBar->widgetForAction(action));
    const QString key = highlight ? PreferenceKey::kHighlightColor
                                  : PreferenceKey::kFontColor;
    const QString title = highlight ? "高亮颜色" : "字体颜色";
    if (button) {
      button->setObjectName(key + "Button");
      button->setPopupMode(QToolButton::MenuButtonPopup);
    }
    auto *menu = new QMenu(button ? static_cast<QWidget *>(button) : this);
    if (button)
      button->setMenu(menu);
    auto *customAction = new QAction(title + "…", this);
    customAction->setObjectName(highlight ? "highlightColorAction"
                                          : "fontColorDialogAction");
    auto refreshAppearance = [this, action, button, customAction, highlight,
                              title] {
      const QColor color = Formatting::textColor(highlight);
      action->setIcon(colorIcon(highlight, color));
      customAction->setIcon(colorIcon(highlight, color));
      const QString tip = action->text() + "（当前颜色 " + color.name() +
                          "，点击切换，箭头选择颜色）";
      action->setToolTip(tip);
      if (button) {
        button->setToolTip(tip);
        button->setAccessibleName(action->text());
      }
      customAction->setToolTip(title + "…（当前 " + color.name() + "）");
    };
    auto choose = [this, action, key, highlight,
                   refreshAppearance](const QColor &color) {
      if (!action->isEnabled())
        return;
      if (color.isValid()) {
        preferences().setValue(key, color.name());
        preferences().sync();
      }
      refreshAppearance();
      formatting->applyColor(highlight, color);
      sync();
      page->setFocus();
    };
    connect(customAction, &QAction::triggered, this,
            [this, choose, highlight, title] {
              const QColor color = QColorDialog::getColor(
                  Formatting::textColor(highlight), page, title);
              if (color.isValid())
                choose(color);
            });
    formatMenuWidget->addAction(customAction);
    auto *clearFormatAction = formatMenuWidget->addAction(
        highlight ? "清除高亮" : "清除文字颜色", this,
        [choose] { choose(QColor()); });
    clearFormatAction->setObjectName(highlight ? "clearHighlightAction"
                                               : "clearFontColorAction");
    clearFormatAction->setToolTip(highlight ? "清除高亮（无颜色）"
                                            : "清除文字颜色（自动）");
    auto *clearMenuAction = menu->addAction(
        highlight ? "无颜色" : "自动", this, [choose] { choose(QColor()); });
    clearMenuAction->setObjectName(highlight ? "clearHighlightMenuAction"
                                             : "clearFontColorMenuAction");
    menu->addSeparator();
    auto *palette = new QWidgetAction(menu);
    auto *tiles = new QWidget;
    auto *grid = new QGridLayout(tiles);
    grid->setContentsMargins(6, 4, 6, 4);
    grid->setSpacing(1);
    const QStringList colors = {
        "#ffffff", "#e7e6e6", "#bfbfbf", "#a5a5a5", "#808080", "#595959",
        "#404040", "#000000", "#ffcccc", "#ffe0b2", "#fff2cc", "#d9ead3",
        "#ccffff", "#cfe2f3", "#d9d2e9", "#f4cccc", "#ff6666", "#ffb347",
        "#ffff66", "#92d050", "#66e0da", "#66b2ff", "#b4a7d6", "#ff99cc",
        "#ff0000", "#ff9900", "#ffff00", "#00ff00", "#00ffff", "#0070c0",
        "#7030a0", "#ff00ff", "#c00000", "#c65911", "#bf9000", "#008000",
        "#008080", "#0000ff", "#4c2682", "#c00060", "#800000", "#843c0c",
        "#806000", "#385723", "#005050", "#002060", "#3a165b", "#800040"};
    int i = 0;
    for (const auto &name : colors) {
      auto *tile = new QToolButton(tiles);
      tile->setFixedSize(21, 21);
      tile->setToolTip(name);
      tile->setAccessibleName(name);
      tile->setStyleSheet(
          QString("QToolButton { background:%1; border:1px solid #bdbdbd; }"
                  "QToolButton:hover, QToolButton:focus { border:2px solid #2270b5; }")
              .arg(name));
      grid->addWidget(tile, i / 8, i % 8);
      ++i;
      connect(tile, &QToolButton::clicked, menu, [menu, choose, name] {
        menu->close();
        choose(QColor(name));
      });
    }
    palette->setDefaultWidget(tiles);
    menu->addAction(palette);
    menu->addSeparator();
    menu->addAction("其他颜色…", this, [this, choose, highlight, title] {
      const QColor color = QColorDialog::getColor(
          Formatting::textColor(highlight), page, title);
      if (color.isValid())
        choose(color);
    });
    refreshAppearance();
  }

void Office::applyMenuBarStyle(const QColor &sampled) {
    const QPalette appPalette = QApplication::palette();
    const QColor barColor =
        sampled.isValid() ? sampled : appPalette.color(QPalette::Button);
    const QColor normalText = appPalette.color(QPalette::WindowText);
    // Keep disabled menu titles visibly muted on both light and dark
    // sampled toolbar backgrounds. Defining only an active palette group or
    // an unconditional stylesheet color makes disabled top-level menus look
    // identical to enabled ones.
    const QColor disabledText = QColor::fromRgbF(
        (normalText.redF() + barColor.redF()) * 0.5,
        (normalText.greenF() + barColor.greenF()) * 0.5,
        (normalText.blueF() + barColor.blueF()) * 0.5);
    QPalette menuPalette = menus->palette();
    menuPalette.setColor(QPalette::Window, barColor);
    menuPalette.setColor(QPalette::Button, barColor);
    menuPalette.setColor(QPalette::Active, QPalette::WindowText, normalText);
    menuPalette.setColor(QPalette::Inactive, QPalette::WindowText, normalText);
    menuPalette.setColor(QPalette::Disabled, QPalette::WindowText, disabledText);
    menuPalette.setColor(QPalette::Active, QPalette::ButtonText, normalText);
    menuPalette.setColor(QPalette::Inactive, QPalette::ButtonText, normalText);
    menuPalette.setColor(QPalette::Disabled, QPalette::ButtonText, disabledText);
    menus->setPalette(menuPalette);
    menus->setAutoFillBackground(true);
    menus->setStyleSheet(
        QString("QMenuBar { background-color: %1; color: %2; }"
                "QMenuBar::item:disabled { color: %3; }"
                "QMenuBar::item:disabled:selected { background: transparent; }")
            .arg(barColor.name())
            .arg(normalText.name())
            .arg(disabledText.name()));
  }

void Office::matchMenuBarToToolbar() {
    QColor background;
    for (auto *bar : {standard, extraBar, zoomBar, formatBar}) {
      if (!bar || bar->width() < 4 || bar->height() < 4)
        continue;
      const QImage image =
          bar->grab().toImage().convertToFormat(QImage::Format_RGB32);
      QHash<QRgb, int> counts;
      const int rows = qMin(3, image.height());
      for (int y = 0; y < rows; ++y)
        for (int x = 0; x < image.width(); ++x)
          ++counts[image.pixel(x, y)];
      int best = 0;
      for (auto it = counts.begin(); it != counts.end(); ++it)
        if (it.value() > best) {
          best = it.value();
          background = QColor::fromRgb(it.key());
        }
      if (background.isValid())
        break;
    }
    applyMenuBarStyle(background);
  }

void Office::decorate(QAction *action, const QString &name) {
    action->setIcon(image(name, action->icon()));
    action->setToolTip(action->text() +
                       (action->shortcut().isEmpty()
                            ? ""
                            : " (" + action->shortcut().toString() + ")"));
  }

void Office::fillFonts() {
    QSignalBlocker block(family);
    auto value = family->currentText();
    auto recent = preferences().value(PreferenceKey::kRecentFonts).toStringList();
    auto installed = QFontDatabase::families();
    family->clear();
    family->addItem("字体选项…");
    family->insertSeparator(family->count());
    bool recentAdded = false;
    for (const auto &s : recent)
      if (installed.contains(s)) {
        family->addItem(s);
        recentAdded = true;
      }
    if (recentAdded)
      family->insertSeparator(family->count());
    for (const auto &s : installed)
      if (!recent.contains(s))
        family->addItem(s);
    family->setCurrentText(value);
  }

void Office::changeFont(bool changeSize) {
    if (page->isReadOnly())
      return;
    const auto c = page->textCursor();
    if (Markdown::code(c.block()) && !c.hasSelection())
      return;
    const auto name = family->currentText();
    auto points = size->currentText().toDouble();
    if (changeSize && (points < 5 || points > 200))
      return;
    if (!changeSize) {
      if (!QFontDatabase::families().contains(name))
        return;
      auto recent = preferences().value(PreferenceKey::kRecentFonts).toStringList();
      recent.removeAll(name);
      recent.prepend(name);
      preferences().setValue(PreferenceKey::kRecentFonts, recent.mid(0, PreferenceDefault::kRecentFontsLimit));
      fillFonts();
    }
    const double factor = ZoomMeta::factor(page->document());
    auto update = [=](QTextCharFormat &f) {
      if (changeSize) {
        ZoomMeta::setDisplayPointSize(f, points, factor);
        f.clearProperty(QTextFormat::FontSizeAdjustment);
        f.clearProperty(InlineMeta::HeadingSize);
      } else {
        f.setFontFamilies({name});
        f.clearProperty(FontMeta::AutoFamily);
        f.clearProperty(FontMeta::Queue);
        f.clearProperty(FontMeta::English);
      }
    };
    if (c.hasSelection())
      formatting->changeSelection(update);
    else if (!Markdown::special(c.charFormat()) ||
             (c.charFormat().fontFixedPitch() && changeSize)) {
      QTextCharFormat f;
      update(f);
      page->mergeCurrentCharFormat(f);
      const QTextBlock block = c.block();
      if (block.isValid() && block.textList() && !Markdown::code(block)) {
        QTextCursor markerCursor(block);
        auto marker = markerCursor.blockCharFormat();
        if (changeSize) {
          ZoomMeta::setDisplayPointSize(marker, points, factor);
          marker.clearProperty(QTextFormat::FontSizeAdjustment);
        } else {
          marker.setFontFamilies({name});
          marker.setProperty(FontMeta::Queue, QStringList{name});
          marker.clearProperty(FontMeta::English);
          marker.clearProperty(FontMeta::AutoFamily);
        }
        markerCursor.setBlockCharFormat(marker);
        page->refreshListFormatting(block);
      }
    }
    page->setFocus();
  }

void Office::paragraph() {
    if (page->isReadOnly())
      return;
    auto f = page->textCursor().blockFormat();
    QDialog dialog(this);
    dialog.setWindowTitle("段落");
    QFormLayout layout(&dialog);
    auto field = [&](QString name, int value, int low = 0, int high = 500) {
      auto *spin = new QSpinBox;
      spin->setRange(low, high);
      spin->setValue(value);
      layout.addRow(name, spin);
      return spin;
    };
    auto *left = field("左缩进", f.leftMargin()),
         *right = field("右缩进", f.rightMargin());
    auto *first = field("首行缩进", f.textIndent(), -200);
    auto *before = field("段前间距", f.topMargin()),
         *after = field("段后间距", f.bottomMargin());
    auto *height =
        field("行距 (%)", f.lineHeight() > 0 ? f.lineHeight() : 100, 70, 400);
    QDialogButtonBox ok(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout.addRow(&ok);
    connect(&ok, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(&ok, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (!dialog.exec())
      return;
    QTextBlockFormat b;
    b.setLeftMargin(left->value());
    b.setRightMargin(right->value());
    b.setTextIndent(first->value());
    b.setTopMargin(before->value());
    b.setBottomMargin(after->value());
    b.setLineHeight(height->value(), QTextBlockFormat::ProportionalHeight);
    page->textCursor().mergeBlockFormat(b);
  }

void Office::openFile() {
    auto name = QFileDialog::getOpenFileName(
        this, "在光标处插入文档", {},
        "文档 (*.md *.markdown *.txt *.html *.htm)");
    if (name.isEmpty())
      return;
    QFile file(name);
    if (!file.open(QIODevice::ReadOnly)) {
      QMessageBox::warning(this, "读取失败", file.errorString());
      return;
    }
    if (file.size() > kMaxOpenedDocumentBytes) {
      QMessageBox::warning(this, "读取失败", "文件过大（超过 16 MiB）。");
      return;
    }
    auto content = QString::fromUtf8(file.readAll());
    auto suffix = QFileInfo(file).suffix().toLower();
    if (suffix == "txt")
      page->insertPlainText(content);
    else if (suffix.startsWith("htm")) {
      QTextCursor insert = page->textCursor();
      const int startPos =
          insert.hasSelection() ? insert.selectionStart() : insert.position();
      insert.beginEditBlock();
      insert.insertHtml(content);
      const int endPos = insert.position();
      const auto removed = Markdown::stripInvalidImages(page->document());
      int shift = 0;
      for (int pos : removed)
        if (pos >= startPos && pos < endPos)
          ++shift;
      const int insertedEnd = qMax(startPos, endPos - shift);
      page->normalizeInsertedZoom(startPos, insertedEnd);
      insert.setPosition(insertedEnd);
      insert.endEditBlock();
    }
    else {
      GuidanceDocument doc;
      doc.setBaseUrl(page->document()->baseUrl());
      Markdown::read(&doc, content, page->palette().mid());
      QTextCursor insert = page->textCursor();
      const int startPos =
          insert.hasSelection() ? insert.selectionStart() : insert.position();
      insert.beginEditBlock();
      insert.insertFragment(QTextDocumentFragment(&doc));
      const int endPos = insert.position();
      page->normalizeInsertedZoom(startPos, endPos);
      insert.endEditBlock();
    }
  }

bool Office::cleanedOutputDocument(std::unique_ptr<QTextDocument> *out,
                                   const QString &verb) {
    if (!out)
      return false;
    out->reset();
    auto *doc = page ? page->document() : nullptr;
    if (!doc)
      return false;
    // Every output path goes through the same cleaned clone
    // (prepareOutputDocument): images are pre-resolved into its
    // resource cache and validated, so no path can leak a local/
    // remote image reference, follow a symlink out of assets/, or
    // embed an oversized/undecodable file -- html/md serialization,
    // PDF/ODT writing and printing alike. Prompt on the actual
    // removed fragment count.
    int removed = 0;
    *out = prepareOutputDocument(doc, &removed);
    if (removed > 0 &&
        QMessageBox::question(
            this, verb + QStringLiteral("图片"),
            QString("有 %1 张图片无法%2（不在素材目录中、经符号"
                    "链接指向外部、过大或无法解码），%2时将被移除。"
                    "继续？")
                .arg(removed)
                .arg(verb),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) !=
            QMessageBox::Yes) {
      out->reset();
      return false;
    }
    return true;
  }

bool Office::preparedOutputDocument(std::unique_ptr<QTextDocument> *out,
                                    const QString &verb,
                                    const ExternalMarkdownExportStyle *exportStyle) {
  if (!out)
    return false;
  if (externalMarkdown && externalMarkdown()) {
    if (!externalOutputDocument)
      return false;
    auto doc = std::make_unique<GuidanceDocument>();
    QString notice;
    if (!externalOutputDocument(doc.get(), &notice, exportStyle)) {
      QMessageBox::warning(
          this, verb + QStringLiteral("失败"),
          notice.isEmpty() ? QStringLiteral("无法准备 Markdown 输出文档。")
                           : notice);
      return false;
    }
    if (!notice.isEmpty() &&
        QMessageBox::question(
            this, verb + QStringLiteral("提示"),
            notice + QStringLiteral("\n继续？"),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) !=
            QMessageBox::Yes)
      return false;
    *out = std::move(doc);
    return true;
  }
  return cleanedOutputDocument(out, verb);
}

void Office::exportFile(QString type) {
    const bool external = externalMarkdown && externalMarkdown();
    if (external && type != QLatin1String("pdf"))
      return;
    PdfExportSettings pdfSettings;
    bool hasPdfSettings = false;
    if (type == "pdf") {
      const bool markdownDocument = external;
      const PdfExportSettings initial =
          loadPdfExportSettings(printer.pageLayout());
      PdfExportDialog dialog(this, markdownDocument, printer.pageLayout(),
                             initial);
      if (dialog.exec() != QDialog::Accepted)
        return;
      pdfSettings = dialog.settings();
      if (!markdownDocument)
        pdfSettings = pdfSettings.withFontOverridesFrom(initial);
      savePdfExportSettings(pdfSettings);
      hasPdfSettings = true;
    }
    auto name = QFileDialog::getSaveFileName(this, "导出当前文档",
                                             "日记." + type, "*." + type);
    if (name.isEmpty())
      return;
    if (!name.endsWith("." + type, Qt::CaseInsensitive))
      name += "." + type;
    std::unique_ptr<QTextDocument> cleaned;
    ExternalMarkdownExportStyle exportStyle;
    if (hasPdfSettings)
      exportStyle = pdfSettings.toExternalStyle();
    if (!preparedOutputDocument(
            &cleaned, QStringLiteral("导出"),
            external && hasPdfSettings ? &exportStyle : nullptr))
      return;
    if (type == "pdf") {
      QPrinter pdf(QPrinter::HighResolution);
      pdf.setOutputFormat(QPrinter::PdfFormat);
      pdf.setPageLayout(hasPdfSettings
                            ? pdfSettings.buildPageLayout(printer.pageLayout())
                            : printer.pageLayout());
      pdf.setOutputFileName(name);
      // Internal rich-text clones bypass Editor::prepareExternalOutputDocument:
      // pin variable-font weights for the PDF face-id workaround here too.
      stabilizeVariableFontWeights(cleaned.get());
      fitOutputDocumentToPage(cleaned.get(),
                              printableContentWidthDocUnits(pdf));
      cleaned->print(&pdf);
      if (pdf.printerState() == QPrinter::Error || !QFileInfo::exists(name))
        QMessageBox::warning(this, "导出失败", name);
      return;
    }
    QSaveFile file(name);
    bool ok = file.open(QIODevice::WriteOnly);
    if (ok && type == "odt") {
      QByteArray data;
      QBuffer buffer(&data);
      QTextDocumentWriter writer(&buffer, "ODF");
      ok = writer.write(cleaned.get()) && file.write(data) == data.size();
    } else if (ok) {
      // Serialize only the cleaned clone so invalid image names
      // (which may contain characters that HTML-escaping would mangle,
      // e.g. '&' or spaces) never reach the output string at all.
      QTextDocument *exportDoc = cleaned.get();
      QString result = type == "md"    ? Markdown::write(exportDoc)
                       : type == "txt" ? exportDoc->toPlainText()
                                       : exportDoc->toHtml();
      if (type == "html")
        result = embedAssetImagesInHtml(result, exportDoc);
      auto bytes = result.toUtf8();
      ok = file.write(bytes) == bytes.size();
    }
    if (!ok || !file.commit())
      QMessageBox::warning(this, "导出失败", file.errorString());
  }

QTextDocument *Office::searchDocument() const {
    return activeDocument ? activeDocument() : page->document();
  }

QTextCursor Office::searchCursor() const {
    return activeCursor ? activeCursor() : page->textCursor();
  }

void Office::setSearchCursor(const QTextCursor &cursor) {
    if (cursor.isNull() || cursor.document() != searchDocument())
      return;
    if (setActiveCursor)
      setActiveCursor(cursor);
    else
      page->setTextCursor(cursor);
  }

void Office::buildSearch() {
    auto *row = new QHBoxLayout(search);
    row->setContentsMargins(3, 2, 3, 2);
    findText->setPlaceholderText("查找");
    replacement->setPlaceholderText("替换为");
    row->addWidget(findText);
    row->addWidget(replacement);
    row->addWidget(matchCase);
    auto addButton = [&](const QString &name, std::function<void()> fn) {
      auto *b = new QPushButton(name);
      row->addWidget(b);
      connect(b, &QPushButton::clicked, this, std::move(fn));
      return b;
    };
    connect(findText, &QLineEdit::returnPressed, this, [this] { runFind(); });
    addButton("上一个", [this] { runFind(true); });
    addButton("下一个", [this] { runFind(); });
    replaceButton = addButton("替换", [this] { runReplace(); });
    replaceAllButton = addButton("全部替换", [this] { runReplaceAll(); });
    addButton("关闭", [this] {
      search->hide();
      if (focusActiveEditor)
        focusActiveEditor();
      else
        page->setFocus();
    });
    search->hide();
  }

void Office::updateSourceModeActions(bool on, bool readOnlyPreview,
                                     bool externalSource) {
    for (auto *menu : {insertMenu, formatMenu, toolsMenu, tableMenu})
      if (menu)
        menu->setEnabled(!on);
    if (fileMenu)
      fileMenu->setEnabled(!on || externalSource || readOnlyPreview);
    if (editMenu)
      editMenu->setEnabled(true);
    const bool externalOutput = readOnlyPreview || externalSource;
    QList<QAction *> kept{findAction, undoLimitAction};
    if (!readOnlyPreview)
      kept << replaceAction;
    if (readOnlyPreview) {
      if (copyAction)
        kept << copyAction;
      if (copyRichAction)
        kept << copyRichAction;
      if (copyPlainAction)
        kept << copyPlainAction;
    }
    if (externalSource && saveAction)
      kept << saveAction;
    if (externalOutput) {
      if (exportMenu)
        kept << exportMenu->menuAction();
      if (exportPdfAction)
        kept << exportPdfAction;
      if (printAction)
        kept << printAction;
      if (printPreviewAction)
        kept << printPreviewAction;
      if (pageSetupAction)
        kept << pageSetupAction;
    }
    if (replaceButton)
      replaceButton->setEnabled(!readOnlyPreview);
    if (replaceAllButton)
      replaceAllButton->setEnabled(!readOnlyPreview);
    QList<QAction *> all;
    auto collect = [&all](const QList<QAction *> &actions) {
      for (auto *action : actions)
        if (action && !all.contains(action))
          all << action;
    };
    for (auto *menu : {fileMenu, editMenu, insertMenu, formatMenu, toolsMenu,
                       tableMenu})
      if (menu)
        collect(menu->actions());
    if (exportMenu)
      collect(exportMenu->actions());
    collect(standard->actions());
    if (on) {
      // Remember each action's own enabled state (undo/redo are
      // availability-driven and may legitimately be disabled) so
      // leaving source mode restores it instead of enabling all.
      if (!sourceActionsTaken) {
        savedActionEnabled.clear();
        for (auto *action : all)
          savedActionEnabled[action] = action->isEnabled();
        sourceActionsTaken = true;
      }
      for (auto *action : all)
        action->setEnabled(kept.contains(action));
      if (page->isReadOnly()) {
        if (resetPainter)
          resetPainter();
        if (standardPainter)
          standardPainter->setEnabled(false);
        if (formatPainter)
          formatPainter->setEnabled(false);
      }
    } else {
      if (sourceActionsTaken) {
        for (auto *action : all)
          action->setEnabled(savedActionEnabled.value(action, true));
        savedActionEnabled.clear();
        sourceActionsTaken = false;
      }
      if (standardPainter)
        standardPainter->setEnabled(true);
      if (formatPainter)
        formatPainter->setEnabled(true);
    }
  }

void Office::updateModeControls(bool sourceEditable, bool richEditable) {
    const bool formatControlsEnabled = sourceEditable || richEditable;
    if (styles)
      styles->setEnabled(formatControlsEnabled);
    if (family)
      family->setEnabled(richEditable);
    if (size)
      size->setEnabled(richEditable);
    if (painter)
      painter->setEnabled(richEditable);
    if (standardPainter)
      standardPainter->setEnabled(richEditable);
    if (formatPainter)
      formatPainter->setEnabled(richEditable);
}

void Office::sync() {
    // In source mode the visible document is not the rich page:
    // only the status line (paragraph, column, character count,
    // selection) and the heading style selector follow the source
    // cursor; the other font/size/style controls belong to the rich
    // page and stay untouched.
    if (activeDocument) {
      if (auto *doc = activeDocument()) {
        if (doc != page->document()) {
          const QTextCursor c =
              activeCursor ? activeCursor() : QTextCursor(doc);
          status->setText(QString("  第 %1 段    第 %2 列    %3 字符%4")
                              .arg(c.blockNumber() + 1)
                              .arg(c.positionInBlock() + 1)
                              .arg(doc->characterCount() - 1)
                              .arg(c.hasSelection()
                                       ? QString("    已选 %1 字符")
                                             .arg(c.selectionEnd() -
                                                  c.selectionStart())
                                       : ""));
          if (styles && styles->count() > 0) {
            const int blockState = c.block().userState();
            const bool codeLine =
                GuidanceMarkdownHighlighter::isCodeBlock(blockState) ||
                GuidanceMarkdownHighlighter::isCodeBlockEnd(blockState) ||
                blockState == GuidanceMarkdownHighlighter::CodeBlockIndented;
            int level = 0;
            if (!codeLine) {
              const QString line = c.block().text();
              int pos = 0;
              while (pos < line.size() &&
                     (line.at(pos) == QLatin1Char(' ') ||
                      line.at(pos) == QLatin1Char('\t')))
                ++pos;
              while (pos + level < line.size() &&
                     line.at(pos + level) == QLatin1Char('#'))
                ++level;
              if (level > 6 ||
                  (pos + level < line.size() &&
                   !line.at(pos + level).isSpace()))
                level = 0;
            }
            QSignalBlocker block(styles);
            styles->setCurrentIndex(qBound(0, level, styles->count() - 1));
          }
          return;
        }
      }
    }
    auto c = page->textCursor();
    auto f = c.charFormat();
    if (!family->hasFocus()) {
      QString display;
      if (f.hasProperty(FontMeta::Queue) ||
          f.hasProperty(FontMeta::English)) {
        display = f.property(FontMeta::Queue).toStringList().join(",");
        const QString english = f.property(FontMeta::English).toString();
        if (!english.isEmpty())
          display += "+" + english;
      } else if (f.property(FontMeta::AutoFamily).toBool()) {
        QStringList queue;
        QString english;
        if (activeScriptFonts) {
          const auto fonts = activeScriptFonts();
          queue = fonts.first;
          english = fonts.second;
        }
        if (queue.isEmpty())
          queue = defaultFont().families();
        display = queue.join(",");
        if (!english.isEmpty())
          display += "+" + english;
      } else {
        QStringList families = f.fontFamilies().toStringList();
        if (families.isEmpty()) {
          QStringList queue;
          QString english;
          if (activeScriptFonts) {
            const auto fonts = activeScriptFonts();
            queue = fonts.first;
            english = fonts.second;
          }
          if (!queue.isEmpty()) {
            display = queue.join(",");
            if (!english.isEmpty())
              display += "+" + english;
          } else {
            families = defaultFont().families();
            if (families.isEmpty())
              families << defaultFont().family();
            display = families.join(",");
          }
        } else {
          display = families.join(",");
        }
      }
      family->setCurrentText(display);
      family->lineEdit()->setCursorPosition(0);
      family->lineEdit()->deselect();
    }
    if (!size->hasFocus()) {
      const double logicalSize = ZoomMeta::basePointSize(f);
      size->setCurrentText(QString::number(
          logicalSize > 0
              ? logicalSize
              : preferences()
                    .value(PreferenceKey::kFontSize,
                           QFontInfo(QApplication::font()).pointSizeF())
                    .toDouble()));
    }
    styles->setCurrentIndex(qBound(
        0, c.blockFormat().headingLevel(), qMax(0, styles->count() - 1)));
    for (auto *a : alignments->actions())
      a->setChecked(
          page->alignment().testFlag(Qt::AlignmentFlag(a->data().toInt())));
    bool hasText = false, colored = true, highlighted = true;
    auto sampleColors = [&](const QTextCharFormat &format) {
      if (Markdown::special(format) && !format.fontFixedPitch())
        return;
      hasText = true;
      const QBrush foreground = format.foreground();
      const QBrush background = format.background();
      colored &= foreground.style() != Qt::NoBrush &&
                 foreground.color().alpha() > 0;
      highlighted &= background.style() != Qt::NoBrush &&
                     background.color().alpha() > 0;
    };
    if (!c.hasSelection()) {
      if (!Markdown::code(c.block()))
        sampleColors(f);
    } else {
      const int start = c.selectionStart(), end = c.selectionEnd();
      for (auto block = page->document()->findBlock(start);
           block.isValid() && block.position() < end; block = block.next()) {
        if (Markdown::code(block))
          continue;
        for (auto it = block.begin(); !it.atEnd(); ++it) {
          const auto frag = it.fragment();
          if (qMax(start, frag.position()) >=
              qMin(end, frag.position() + frag.length()))
            continue;
          sampleColors(frag.charFormat());
        }
      }
    }
    const bool colorAllowed = hasText;
    if (fontColorAction) {
      QSignalBlocker blocker(fontColorAction);
      fontColorAction->setChecked(colorAllowed && colored);
    }
    if (highlightAction) {
      QSignalBlocker blocker(highlightAction);
      highlightAction->setChecked(colorAllowed && highlighted);
    }
    status->setText(QString("  第 %1 段    第 %2 列    %3 字符%4")
                        .arg(c.blockNumber() + 1)
                        .arg(c.positionInBlock() + 1)
                        .arg(page->document()->characterCount() - 1)
                        .arg(c.hasSelection() ? QString("    已选 %1 字符")
                                                    .arg(c.selectionEnd() -
                                                         c.selectionStart())
                                              : ""));
  }

QMenuBar *Office::menuWidget() const { return menus; }

void Office::matchMenuBarStyle() { matchMenuBarToToolbar(); }

QList<QToolBar *> Office::toolbars() const {
    return {standard, extraBar, zoomBar, formatBar, tableBar, codeBar,
            inlineBar};
  }

QList<QToolBar *> Office::contextToolbars() const { return {tableBar, codeBar, inlineBar}; }

void Office::syncToolbarChecks() {
    for (auto it = visibilityChecks.begin(); it != visibilityChecks.end(); ++it) {
      QSignalBlocker block(it.value());
      const bool shown = !it.key()->isHidden();
      it.value()->setChecked(shown);
      preferences().setValue(
          QString(PreferenceKey::kToolbarPrefix) + it.key()->windowTitle(),
          shown);
    }
  }

void Office::setSearchText(const QString &text) { findText->setText(text); }

QString Office::searchText() const { return findText->text(); }

void Office::setReplacementText(const QString &text) { replacement->setText(text); }

void Office::setMatchCase(bool on) { matchCase->setChecked(on); }

QString Office::statusText() const { return status->text(); }

void Office::flashStatus(const QString &message) { status->setText(message); }

bool Office::isSearchVisible() const { return search->isVisible(); }

bool Office::isStatusVisible() const { return status->isVisible(); }

void Office::runFind(bool backwards) {
    if (findText->text().isEmpty())
      return;
    auto *doc = searchDocument();
    if (!doc)
      return;
    QTextDocument::FindFlags flags;
    if (matchCase->isChecked())
      flags |= QTextDocument::FindCaseSensitively;
    if (backwards)
      flags |= QTextDocument::FindBackward;
    QTextCursor found =
        doc->find(findText->text(), searchCursor(), flags);
    if (found.isNull()) {
      const auto old = searchCursor();
      QTextCursor start(doc);
      start.movePosition(backwards ? QTextCursor::End
                                   : QTextCursor::Start);
      found = doc->find(findText->text(), start, flags);
      if (found.isNull()) {
        setSearchCursor(old);
        status->setText(QStringLiteral("找不到：") + findText->text());
        return;
      }
    }
    setSearchCursor(found);
  }

void Office::runReplace() {
    if (findText->text().isEmpty() ||
        (activeReadOnly && activeReadOnly()))
      return;
    auto *doc = searchDocument();
    if (!doc)
      return;
    auto cursor = searchCursor();
    if (cursor.document() == doc && cursor.hasSelection() &&
        !cursor.selectedText().compare(
            findText->text(), matchCase->isChecked()
                                  ? Qt::CaseSensitive
                                  : Qt::CaseInsensitive)) {
      // Editing through the active document's cursor keeps this on
      // the normal path: the visible widget emits textChanged, which
      // Editor forwards to its edited callback / dirty saving.
      cursor.insertText(replacement->text());
      setSearchCursor(cursor);
    }
    runFind(false);
  }

void Office::runReplaceAll() {
    if (findText->text().isEmpty() ||
        (activeReadOnly && activeReadOnly()))
      return;
    auto *doc = searchDocument();
    if (!doc)
      return;
    const auto flags = matchCase->isChecked()
                           ? QTextDocument::FindCaseSensitively
                           : QTextDocument::FindFlags();
    QTextCursor edit(doc);
    int count = 0;
    edit.beginEditBlock();
    while (true) {
      const QTextCursor match = doc->find(findText->text(), edit, flags);
      if (match.isNull())
        break;
      edit = match;
      edit.insertText(replacement->text());
      ++count;
      // insertText leaves the cursor after the inserted text, so the
      // next search advances even when the replacement itself
      // contains the needle (or is empty, deleting the match).
    }
    edit.endEditBlock();
    if (count)
      setSearchCursor(edit);
    status->setText(QStringLiteral("已替换 %1 处").arg(count));
  }

void Office::showSearch() {
    search->show();
    const auto cursor = searchCursor();
    if (cursor.hasSelection()) {
      const QString selected = cursor.selectedText().replace(
          QChar::ParagraphSeparator, QChar('\n'));
      // A multi-line selection cannot seed a single-line find
      // field usefully; clear it instead of seeding the break.
      if (selected.contains(QChar('\n')) ||
          selected.contains(QChar(0x2028)))
        findText->clear();
      else
        findText->setText(selected);
    }
    findText->setFocus();
    findText->selectAll();
  }

Office::Office(WritingPage *p, Formatting *f, QWidget *parent)
      : QWidget(parent), page(p), formatting(f) {
    menus->setParent(this);
    standard->setParent(this);
    family->setLineEdit(new ElidedLineEdit(family));
    page->viewport()->installEventFilter(this);
  }

bool Office::eventFilter(QObject *watched, QEvent *event) {
    if (watched == page->viewport() && event->type() == QEvent::MouseButtonRelease &&
        static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton &&
        painterActive && applyPainterSelection && !page->isReadOnly())
      QTimer::singleShot(0, this, [this] {
        if (painterActive && applyPainterSelection && !page->isReadOnly())
          applyPainterSelection();
      });
    return QWidget::eventFilter(watched, event);
  }

void Office::build(QVBoxLayout *layout, QToolBar *format, QToolBar *extra,
             QToolBar *tables, QToolBar *code, QToolBar *inlineTools,
             QToolButton *mode, QToolBar *zoom,
             std::function<void(int)> heading) {
    formatBar = format;
    extraBar = extra;
    tableBar = tables;
    codeBar = code;
    inlineBar = inlineTools;
    zoomBar = zoom;
    auto *rows = new QVBoxLayout(this);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(0);
    rows->addWidget(menus);
    menus->setNativeMenuBar(false);
    applyMenuBarStyle();
    auto *file = menus->addMenu("文件(&F)"), *edit = menus->addMenu("编辑(&E)");
    auto *view = menus->addMenu("视图(&V)"),
         *insert = menus->addMenu("插入(&I)");
    auto *fmt = menus->addMenu("格式(&O)"), *tools = menus->addMenu("工具(&T)");
    auto *table = menus->addMenu("表格(&A)"),
         *help = menus->addMenu("帮助(&H)");
    fileMenu = file;
    editMenu = edit;
    insertMenu = insert;
    formatMenu = fmt;
    toolsMenu = tools;
    tableMenu = table;
    for (auto *bar : {standard, format, extra, tables, code, inlineTools, zoom}) {
      bar->setIconSize({16, 16});
    }
    standard->setObjectName("standardToolbar");
    extra->setObjectName("insertToolbar");
    zoom->setObjectName("zoomToolbar");
    format->setObjectName("formatToolbar");
    tables->setObjectName("tableToolbar");
    code->setObjectName("codeToolbar");
    inlineTools->setObjectName("inlineToolbar");
    zoom->setWindowTitle("缩放");
    tables->setWindowTitle("表格操作");
    code->setWindowTitle("代码块操作");
    inlineTools->setWindowTitle("行内代码操作");
    format->setWindowTitle("格式");
    extra->setWindowTitle("插入与文字效果");
    QHash<QString, QAction *> commands;
    for (auto *bar : {format, extra})
      for (auto *a : bar->actions())
        if (!a->text().isEmpty())
          commands[a->text()] = a;
    buildFileAndEditMenus(file, edit, insert, fmt, format, layout, commands);
    buildFormatAndInsertMenus(commands, fmt, insert, table, tools, format,
                              extra, tables, code, heading);
    buildViewAndStatus(layout, view, help, format, extra, zoom, mode);
    connect(page, &QTextEdit::cursorPositionChanged, this, &Office::sync);
    connect(page, &QTextEdit::currentCharFormatChanged, this, &Office::sync);
    connect(page, &QTextEdit::textChanged, this, &Office::sync);
    if (auto *fontCommand = commands.value(QStringLiteral("字体和字号")))
      connect(fontCommand, &QAction::triggered, this, [this] {
        fillFonts();
        sync();
      });
    sync();
  }

void Office::buildFileAndEditMenus(QMenu *file, QMenu *edit, QMenu *insert,
                                   QMenu *fmt, QToolBar *format,
                                   QVBoxLayout *layout,
                                   QHash<QString, QAction *> &commands) {
    auto standardAction = [this](QMenu *menu, QString name, QString id,
                                 auto callback) {
      auto *act = menu->addAction(image(id), name, this, callback);
      standard->addAction(act);
      return act;
    };
    standardAction(file, "新建活页本", "document-new", [this] {
      if (newEntry)
        newEntry();
    });
    standardAction(file, "插入文档…", "document-open", [this] { openFile(); });
    saveAction = standardAction(file, "保存", "document-save", [this] {
      if (save)
        save();
    });
    exportMenu = file->addMenu(image("document-save-as"), "导出为");
    for (QString type : {"html", "odt", "pdf", "md", "txt"}) {
      auto *action = exportMenu->addAction(
          type.toUpper() + "…", this, [this, type] { exportFile(type); });
      if (type == QLatin1String("pdf"))
        exportPdfAction = action;
    }
    pageSetupAction = file->addAction("页面设置…", this,
                    [this] { QPageSetupDialog(&printer, this).exec(); });
    standard->addSeparator();
    printAction = standardAction(file, "打印…", "document-print", [this] {
      if (QPrintDialog(&printer, this).exec() != QDialog::Accepted)
        return;
      // Print the cleaned clone, never the live page: no runtime
      // spacing, no fitted display sizes, no unvalidated assets.
      std::unique_ptr<QTextDocument> cleaned;
      if (!preparedOutputDocument(&cleaned, QStringLiteral("打印")))
        return;
      stabilizeVariableFontWeights(cleaned.get());
      fitOutputDocumentToPage(cleaned.get(),
                              printableContentWidthDocUnits(printer));
      cleaned->print(&printer);
    });
    printAction->setShortcut(QKeySequence::Print);
    printPreviewAction = standardAction(file, "打印预览", "document-print-preview", [this] {
      std::unique_ptr<QTextDocument> cleaned;
      if (!preparedOutputDocument(&cleaned, QStringLiteral("打印")))
        return;
      stabilizeVariableFontWeights(cleaned.get());
      QPrintPreviewDialog preview(&printer, this);
      connect(&preview, &QPrintPreviewDialog::paintRequested, this,
              [&cleaned](QPrinter *previewPrinter) {
                // Fit a fresh clone for the preview printer's current
                // page setup so repeated previews (including after a
                // page-setup change) start from the restored original
                // sizes rather than re-fitting an already fitted clone.
                std::unique_ptr<QTextDocument> fitted(cleaned->clone());
                fitOutputDocumentToPage(
                    fitted.get(),
                    printableContentWidthDocUnits(*previewPrinter));
                fitted->print(previewPrinter);
              });
      preview.exec();
    });
    auto *locationMenu = file->addMenu("数据保存位置");
    auto *locationGroup = new QActionGroup(locationMenu);
    locationGroup->setExclusive(true);
    auto addLocation = [&](const QString &label, const QString &key) {
      auto *a = locationMenu->addAction(label);
      a->setCheckable(true);
      a->setChecked(preferences().value(PreferenceKey::kDataLocation, PreferenceDefault::kDataLocation).toString() == key);
      a->setToolTip(dataDirForLocationKey(key));
      locationGroup->addAction(a);
      connect(a, &QAction::triggered, this, [this, key] {
        if (chooseDataLocation)
          chooseDataLocation(key);
      });
    };
    addLocation("用户目录 ~/.Guidance（默认）", "home");
    addLocation("当前目录 ./.Guidance", "portable");
    auto *customLocation = locationMenu->addAction("自定义…");
    customLocation->setCheckable(true);
    customLocation->setChecked(
        preferences().value(PreferenceKey::kDataLocation, PreferenceDefault::kDataLocation).toString() == "custom");
    customLocation->setToolTip(
        preferences().value(PreferenceKey::kCustomDataLocation).toString());
    locationGroup->addAction(customLocation);
    connect(customLocation, &QAction::triggered, this, [this, customLocation] {
      const QString start = preferences()
                                .value(PreferenceKey::kCustomDataLocation)
                                .toString()
                                .isEmpty()
                            ? dataDirForLocationKey(
                                  preferences().value(PreferenceKey::kDataLocation, PreferenceDefault::kDataLocation).toString())
                            : preferences().value(PreferenceKey::kCustomDataLocation).toString();
      const QString dir = QFileDialog::getExistingDirectory(
          this, "选择自定义数据目录", start);
      if (dir.isEmpty()) {
        customLocation->setChecked(
            preferences().value(PreferenceKey::kDataLocation, PreferenceDefault::kDataLocation).toString() ==
            "custom");
        return;
      }
      preferences().setValue(PreferenceKey::kCustomDataLocation, dir);
      preferences().sync();
      customLocation->setToolTip(dir);
      bool ok = false;
      if (chooseDataLocation)
        ok = chooseDataLocation("custom");
      if (!ok)
        customLocation->setChecked(
            preferences().value(PreferenceKey::kDataLocation, PreferenceDefault::kDataLocation).toString() ==
            "custom");
    });
    file->addSeparator();
    file->addAction("关闭", this, [this] { window()->close(); });
    standard->addSeparator();
    standardAction(edit, "剪切", "edit-cut", [this] { page->cut(); });
    auto copyDefault = [this] {
      if (preferences().value(PreferenceKey::kCopyRichByDefault, PreferenceDefault::kCopyRichByDefault).toBool()) {
        if (copyRich)
          copyRich();
        else
          page->copy();
      } else if (copyPlain) {
        copyPlain();
      } else {
        QApplication::clipboard()->setText(
            page->textCursor().selectedText().replace(QChar::ParagraphSeparator,
                                                      '\n'));
      }
    };
    auto pasteDefault = [this] {
      if (preferences().value(PreferenceKey::kPasteRichByDefault, PreferenceDefault::kPasteRichByDefault).toBool()) {
        if (pasteRich)
          pasteRich();
        else
          page->paste();
      } else if (pastePlain) {
        pastePlain();
      } else {
        page->insertPlainText(QApplication::clipboard()->text());
      }
    };
    copyAction = standardAction(edit, "复制", "edit-copy", copyDefault);
    standardAction(edit, "粘贴", "edit-paste", pasteDefault);
    copyRichAction = edit->addAction("复制（保留格式）", this, [this] {
      if (copyRich)
        copyRich();
      else
        page->copy();
    });
    copyPlainAction = edit->addAction("复制为纯文本", this, [this] {
      if (copyPlain)
        copyPlain();
      else
        QApplication::clipboard()->setText(
            page->textCursor().selectedText().replace(QChar::ParagraphSeparator,
                                                      '\n'));
    });
    edit->addAction("粘贴（保留格式）", this, [this] {
      if (pasteRich)
        pasteRich();
      else
        page->paste();
    });
    edit->addAction("粘贴为纯文本", this, [this] {
      if (pastePlain)
        pastePlain();
      else
        page->insertPlainText(QApplication::clipboard()->text());
    });
    edit->addAction("复制格式", QKeySequence("Ctrl+Shift+C"), this, [this] {
      brush = page->currentCharFormat();
    });
    edit->addAction("粘贴格式", QKeySequence("Ctrl+Shift+V"), this, [this] {
      if (page->textCursor().hasSelection())
        formatting->changeSelection([this](auto &f) { f = brush; });
      else
        page->mergeCurrentCharFormat(brush);
    });
    edit->addSeparator();
    auto *copyRichDefault = edit->addAction("复制默认保留格式");
    copyRichDefault->setCheckable(true);
    copyRichDefault->setChecked(
        preferences().value(PreferenceKey::kCopyRichByDefault, PreferenceDefault::kCopyRichByDefault).toBool());
    connect(copyRichDefault, &QAction::toggled, this, [](bool on) {
      preferences().setValue(PreferenceKey::kCopyRichByDefault, on);
      preferences().sync();
    });
    auto *pasteRichDefault = edit->addAction("粘贴默认保留格式");
    pasteRichDefault->setCheckable(true);
    pasteRichDefault->setChecked(
        preferences().value(PreferenceKey::kPasteRichByDefault, PreferenceDefault::kPasteRichByDefault).toBool());
    connect(pasteRichDefault, &QAction::toggled, this, [](bool on) {
      preferences().setValue(PreferenceKey::kPasteRichByDefault, on);
      preferences().sync();
    });
    edit->addSeparator();
    edit->addAction("全选", page, &QTextEdit::selectAll);
    painter = fmt->addAction(image("draw-brush"), "格式刷");
    painter->setCheckable(true);
    painter->setToolTip("格式刷：单击使用一次，双击保持，再次点击取消");
    standardPainter = new FormatPainterButton;
    standardPainter->setIcon(image("draw-brush"));
    standardPainter->setCheckable(true);
    standardPainter->setToolTip("格式刷：单击使用一次，双击保持，再次点击取消");
    standard->addWidget(standardPainter);
    formatPainter = new FormatPainterButton;
    formatPainter->setIcon(image("draw-brush"));
    formatPainter->setCheckable(true);
    formatPainter->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    formatPainter->setText("格式刷");
    formatPainter->setToolTip("格式刷：单击使用一次，双击保持，再次点击取消");
    format->addWidget(formatPainter);
    auto syncPainterUi = [this] {
      const bool active = painterActive;
      painter->setChecked(active);
      standardPainter->setChecked(active);
      formatPainter->setChecked(active);
      QString tip = active && painterLocked
                        ? "格式刷（持续模式）：再次点击取消"
                        : "格式刷：单击使用一次，双击保持，再次点击取消";
      painter->setToolTip(tip);
      standardPainter->setToolTip(tip);
      formatPainter->setToolTip(tip);
    };
    auto startPainter = [this, syncPainterUi](bool locked) {
      if (page->isReadOnly())
        return;
      brush = page->currentCharFormat();
      painterActive = true;
      painterLocked = locked;
      painterApplying = true;
      page->setFocus();
      painterApplying = false;
      syncPainterUi();
    };
    auto stopPainter = [this, syncPainterUi] {
      painterActive = false;
      painterLocked = false;
      syncPainterUi();
    };
    resetPainter = stopPainter;
    auto singlePainter = [this, startPainter, stopPainter] {
      if (page->isReadOnly())
        return;
      if (painterActive)
        stopPainter();
      else
        startPainter(false);
    };
    auto lockedPainter = [this, startPainter, syncPainterUi] {
      if (page->isReadOnly())
        return;
      if (!painterActive || !painterLocked)
        startPainter(true);
      else {
        painterLocked = true;
        syncPainterUi();
      }
    };
    connect(painter, &QAction::triggered, this, [singlePainter] { singlePainter(); });
    for (auto *button : {standardPainter, formatPainter}) {
      button->singleClick = singlePainter;
      button->doubleClick = lockedPainter;
    }
    applyPainterSelection = [this, stopPainter] {
      if (!painterActive || painterApplying || page->isReadOnly() ||
          !page->textCursor().hasSelection())
        return;
      painterApplying = true;
      formatting->changeSelection([this](auto &f) { f = brush; });
      painterApplying = false;
      if (!painterLocked)
        stopPainter();
    };
    standard->addSeparator();
    for (QString s : {"撤销", "重做", "链接"}) {
      auto *a = commands.value(s);
      if (!a)
        continue;
      format->removeAction(a);
      decorate(a, s == "撤销"   ? "edit-undo"
                  : s == "重做" ? "edit-redo"
                                : "insert-link");
      standard->addAction(a);
      (s == "链接" ? insert : edit)->addAction(a);
    }
    buildSearch();
    layout->insertWidget(layout->count() - 1, search);
    undoLimitAction = edit->addAction("撤销历史次数…", this, [this] {
      if (configureUndoLimit)
        configureUndoLimit();
    });
    findAction = standardAction(edit, "查找", "edit-find", [this] {
      showSearch();
    });
    findAction->setShortcut(QKeySequence::Find);
    replaceAction = standardAction(edit, "替换", "edit-find-replace", [this] {
      showSearch();
    });
    replaceAction->setShortcut(QKeySequence("Ctrl+H"));
    edit->addAction("定位到段落…", QKeySequence("Ctrl+G"), this, [this] {
      bool ok;
      int n = QInputDialog::getInt(this, "定位", "段落", 1, 1,
                                   page->document()->blockCount(), 1, &ok);
      if (ok)
        page->setTextCursor(
            QTextCursor(page->document()->findBlockByNumber(n - 1)));
    });
}

void Office::buildFormatAndInsertMenus(QHash<QString, QAction *> &commands,
                                       QMenu *fmt, QMenu *insert, QMenu *table,
                                       QMenu *tools, QToolBar *format,
                                       QToolBar *extra, QToolBar *tables,
                                       QToolBar *code,
                                       std::function<void(int)> heading) {
    auto *before = format->actions().first();
    styles->addItems(
        {"正文", "标题 1", "标题 2", "标题 3", "标题 4", "标题 5", "标题 6"});
    styles->setFixedWidth(96);
    connect(styles, &QComboBox::activated, this, heading);
    family->setEditable(true);
    family->setFixedWidth(180);
    family->setInsertPolicy(QComboBox::NoInsert);
    fillFonts();
    family->completer()->setFilterMode(Qt::MatchContains);
    family->completer()->setCompletionMode(QCompleter::PopupCompletion);
    size->setEditable(true);
    size->setFixedWidth(68);
    size->setInsertPolicy(QComboBox::NoInsert);
    size->addItems({"8", "9", "10", "10.5", "11", "12", "14", "16", "18", "20",
                    "22", "24", "26", "28", "32", "36", "48", "56", "72"});
    auto *sizeValidator = new QDoubleValidator(5, 200, 1, size);
    sizeValidator->setNotation(QDoubleValidator::StandardNotation);
    sizeValidator->setLocale(QLocale::c());
    size->setValidator(sizeValidator);
    for (auto *combo : {styles, family, size})
      format->insertWidget(before, combo);
    auto fontFamilyActivated = [this] {
      if (family->currentText() == "字体选项…") {
        if (openFontOptions)
          openFontOptions();
        sync();
        return;
      }
      changeFont(false);
    };
    connect(family, &QComboBox::activated, this,
            [fontFamilyActivated](int) { fontFamilyActivated(); });
    connect(family->lineEdit(), &QLineEdit::returnPressed, this,
            fontFamilyActivated);
    connect(size, &QComboBox::activated, this, [this] { changeFont(true); });
    connect(size->lineEdit(), &QLineEdit::returnPressed, this,
            [this] { changeFont(true); });
    for (auto pair :
         QList<QPair<QString, QString>>{{"加粗", "format-text-bold"},
                                        {"斜体", "format-text-italic"},
                                        {"下划线", "format-text-underline"},
                                        {"删除线", "format-text-strikethrough"},
                                        {"无序列表", "format-list-unordered"},
                                        {"有序列表", "format-list-ordered"},
                                        {"文字颜色", "format-text-color"},
                                        {"高亮", "format-fill-color"},
                                        {"清除选中格式", "draw-eraser"},
                                        {"字体和字号", "draw-text"}}) {
      auto *a = commands.value(pair.first);
      if (!a)
        continue;
      decorate(a, pair.second);
      fmt->addAction(a);
    }
    if (auto *a = commands.value(QStringLiteral("字体和字号")))
      a->setShortcut(QKeySequence("Ctrl+D"));
    if (auto *a = commands.value(QStringLiteral("清除选中格式")))
      a->setShortcut(QKeySequence("Ctrl+Space"));
    auto *underlineCommand = commands.value(QStringLiteral("下划线"));
    auto *strikeCommand = commands.value(QStringLiteral("删除线"));
    auto *boldCommand = commands.value(QStringLiteral("加粗"));
    if (underlineCommand) {
      extra->removeAction(underlineCommand);
      if (strikeCommand)
        format->insertAction(strikeCommand, underlineCommand);
    }
    for (const QString &name : {"字体和字号", "高亮", "文字颜色", "清除选中格式"}) {
      auto *command = commands.value(name);
      if (!command)
        continue;
      extra->removeAction(command);
      if (boldCommand)
        format->insertAction(boldCommand, command);
    }
    for (bool highlight : {true, false}) {
      if (auto *action =
              commands.value(highlight ? QStringLiteral("高亮")
                                       : QStringLiteral("文字颜色")))
        setupColorButton(action, fmt, highlight);
    }
    format->addSeparator();
    for (auto pair : QList<QPair<QString, Qt::AlignmentFlag>>{
             {"左对齐", Qt::AlignLeft},
             {"居中", Qt::AlignHCenter},
             {"右对齐", Qt::AlignRight},
             {"两端对齐", Qt::AlignJustify}}) {
      auto id = QStringList{"left", "center", "right",
                            "fill"}[alignments->actions().size()];
      const QString iconName = "format-justify-" + id;
      auto *a =
          format->addAction(image(iconName), pair.first, this,
                            [this, pair] {
                              if (page->isReadOnly())
                                return;
                              page->setAlignment(pair.second);
                            });
      a->setCheckable(true);
      a->setData(int(pair.second));
      if (pair.second == Qt::AlignLeft)
        a->setShortcut(QKeySequence("Ctrl+L"));
      else if (pair.second == Qt::AlignHCenter)
        a->setShortcut(QKeySequence("Ctrl+E"));
      else if (pair.second == Qt::AlignRight)
        a->setShortcut(QKeySequence("Ctrl+R"));
      else if (pair.second == Qt::AlignJustify)
        a->setShortcut(QKeySequence("Ctrl+J"));
      alignments->addAction(a);
      fmt->addAction(a);
    }
    for (int delta : {-1, 1}) {
      const QString iconName = delta > 0 ? "format-indent-more" : "format-indent-less";
      auto *a = format->addAction(
          image(iconName),
          delta > 0 ? "增加缩进" : "减少缩进", this, [this, delta] {
            if (page->isReadOnly())
              return;
            auto c = page->textCursor();
            QTextBlockFormat b;
            b.setIndent(qMax(0, c.blockFormat().indent() + delta));
            c.mergeBlockFormat(b);
          });
      a->setShortcut(delta > 0 ? QKeySequence("Ctrl+M")
                               : QKeySequence("Ctrl+Shift+M"));
      fmt->addAction(a);
    }
    auto *para = format->addAction(image("format-line-spacing-double"),
                                   "段落和行距…", this, &Office::paragraph);
    fmt->addAction(para);
    auto addLineSpacing = [&](const QString &label, const QString &key,
                              int percent) {
      auto *a = fmt->addAction(label, this, [this, percent] {
        if (page->isReadOnly())
          return;
        auto c = page->textCursor();
        const int start = c.selectionStart(), end = c.selectionEnd();
        QTextCursor edit(page->document());
        edit.beginEditBlock();
        for (auto b = page->document()->findBlock(start);
             b.isValid() && b.position() <= end; b = b.next()) {
          QTextCursor line(b);
          auto f = b.blockFormat();
          f.setLineHeight(percent, QTextBlockFormat::ProportionalHeight);
          line.setBlockFormat(f);
        }
        edit.endEditBlock();
      });
      a->setShortcut(QKeySequence(key));
    };
    addLineSpacing("单倍行距", "Ctrl+1", 100);
    addLineSpacing("1.5 倍行距", "Ctrl+5", 150);
    addLineSpacing("两倍行距", "Ctrl+2", 200);
    fmt->addSeparator();
    for (int level = 1; level <= 3; ++level) {
      auto *a = fmt->addAction(QString("标题 %1").arg(level), this,
                               [heading, level] { heading(level); });
      a->setShortcut(QKeySequence(QString("Ctrl+Alt+%1").arg(level)));
    }
    auto *normalStyle =
        fmt->addAction("正文", this, [heading] { heading(0); });
    normalStyle->setShortcut(QKeySequence("Ctrl+Shift+N"));
    auto bumpSize = [this](bool up) {
      if (page->isReadOnly())
        return;
      auto nextFor = [](double current, bool increase) {
        static const QList<double> steps = {8,  9,  10, 10.5, 11, 12, 14, 16,
                                            18, 20, 22, 24,   26, 28, 32, 36,
                                            48, 56, 72};
        double next = current;
        if (increase) {
          for (double s : steps)
            if (s > current + 0.01) {
              next = s;
              break;
            }
          if (next == current)
            next = current + 1;
        } else {
          for (auto it = steps.crbegin(); it != steps.crend(); ++it)
            if (*it < current - 0.01) {
              next = *it;
              break;
            }
          if (next == current)
            next = qMax(1.0, current - 1);
        }
        return next;
      };
      const double factor = ZoomMeta::factor(page->document());
      const double fallbackPoints = page->document()->defaultFont().pointSizeF();
      double fallback = fallbackPoints > 0 ? fallbackPoints / factor : 0.0;
      if (fallback <= 0)
        fallback = preferences()
                     .value(PreferenceKey::kFontSize,
                            PreferenceDefault::kFontSizeFallback)
                     .toDouble();
      auto c = page->textCursor();
      if (c.hasSelection()) {
        formatting->changeSelection([&](QTextCharFormat &f) {
          const double base = ZoomMeta::basePointSize(f);
          const double current = base > 0 ? base : fallback;
          ZoomMeta::setDisplayPointSize(f, nextFor(current, up), factor);
          f.clearProperty(QTextFormat::FontSizeAdjustment);
        });
      } else if (!Markdown::code(c.block())) {
        QTextCharFormat f = c.charFormat();
        const double base = ZoomMeta::basePointSize(f);
        const double current = base > 0 ? base : fallback;
        const double next = nextFor(current, up);
        ZoomMeta::setDisplayPointSize(f, next, factor);
        f.clearProperty(QTextFormat::FontSizeAdjustment);
        page->mergeCurrentCharFormat(f);
        const QTextBlock block = c.block();
        if (block.isValid() && block.textList()) {
          QTextCursor markerCursor(block);
          auto marker = markerCursor.blockCharFormat();
          ZoomMeta::setDisplayPointSize(marker, next, factor);
          marker.clearProperty(QTextFormat::FontSizeAdjustment);
          markerCursor.setBlockCharFormat(marker);
          page->refreshListFormatting(block);
        }
      }
    };
    auto *grow = fmt->addAction("增大字号", this, [bumpSize] { bumpSize(true); });
    grow->setShortcut(QKeySequence("Ctrl+]"));
    grow->setIcon(image("format-font-size-more"));
    auto *shrink =
        fmt->addAction("减小字号", this, [bumpSize] { bumpSize(false); });
    shrink->setShortcut(QKeySequence("Ctrl+["));
    shrink->setIcon(image("format-font-size-less"));
    if (auto *fontCommand = commands.value(QStringLiteral("字体和字号"))) {
      format->insertAction(fontCommand, grow);
      format->insertAction(fontCommand, shrink);
    }
    for (bool up : {true, false}) {
      const QString iconName = up ? "format-text-superscript" : "format-text-subscript";
      auto *a = extra->addAction(
          image(iconName),
          up ? "上标" : "下标", this, [this, up] {
            if (page->isReadOnly())
              return;
            auto type = up ? QTextCharFormat::AlignSuperScript
                           : QTextCharFormat::AlignSubScript;
            QTextCharFormat f;
            f.setVerticalAlignment(
                page->currentCharFormat().verticalAlignment() == type
                    ? QTextCharFormat::AlignNormal
                    : type);
            page->mergeCurrentCharFormat(f);
          });
      a->setShortcut(up ? QKeySequence("Ctrl+Shift+=")
                        : QKeySequence("Ctrl+="));
      fmt->addAction(a);
    }
    for (const QString &name : {"图片", "表格", "分隔线", "行内代码", "代码块",
                                "引用", "任务列表：待办 / 完成 / 普通列表"})
      if (auto *command = commands.value(name))
        insert->addAction(command);
    if (auto *command = commands.value(QStringLiteral("图片")))
      decorate(command, "insert-image");
    if (auto *command = commands.value(QStringLiteral("表格")))
      decorate(command, "insert-table");
    if (auto *command = commands.value(QStringLiteral("分隔线")))
      decorate(command, "insert-horizontal-rule");
    insert->addAction("日期", this, [this] {
      if (page->isReadOnly())
        return;
      page->insertPlainText(QDate::currentDate().toString(Qt::ISODate));
    });
    insert->addAction("时间", this, [this] {
      if (page->isReadOnly())
        return;
      page->insertPlainText(QTime::currentTime().toString("HH:mm:ss"));
    });
    insert->addAction("分页符", this, [this] {
      if (page->isReadOnly())
        return;
      QTextBlockFormat b;
      b.setPageBreakPolicy(QTextFormat::PageBreak_AlwaysBefore);
      page->textCursor().insertBlock(b);
    });
    auto *symbols = insert->addMenu("符号");
    for (auto s : QString("℃°±×÷≈≠≤≥∞∑√π∫→←·©®™§①②③"))
      symbols->addAction(QString(s), this, [this, s] {
        if (page->isReadOnly())
          return;
        page->insertPlainText(QString(s));
      });
    if (auto *command = commands.value(QStringLiteral("表格")))
      table->addAction(command);
    table->addSeparator();
    table->addActions(tables->actions());
    table->addAction(image("edit-table-cell-merge"), "合并选中单元格",
                     this, [this] {
                       if (page->isReadOnly())
                         return;
                       auto c = page->textCursor();
                       if (auto *t = c.currentTable();
                           t && c.hasComplexSelection())
                         t->mergeCells(c);
                     });

    table->addAction(image("edit-table-cell-split"), "拆分合并的单元格",
                     this, [this] {
                       if (page->isReadOnly())
                         return;
                       auto c = page->textCursor();
                       if (auto *t = c.currentTable()) {
                         auto cell = t->cellAt(c);
                         t->splitCell(cell.row(), cell.column(), 1, 1);
                       }
                     });

    table->addAction("单元格底色…", this, [this] {
      if (page->isReadOnly())
        return;
      auto c = page->textCursor();
      if (auto *t = c.currentTable()) {
        auto color = QColorDialog::getColor(Qt::white, this);
        if (!color.isValid())
          return;
        auto cell = t->cellAt(c);
        auto f = cell.format();
        f.setBackground(color);
        cell.setFormat(f);
      }
    });
    tools->addAction("字数统计", this, [this] {
      auto c = page->textCursor();
      auto text = c.hasSelection() ? c.selectedText() : page->toPlainText();
      int chars = text.size();
      int paragraphs = text.count(QRegularExpression("[\\n\\x{2029}]")) + 1;
      text.remove(QRegularExpression("\\s"));
      QMessageBox::information(this, "字数统计",
                               QString("字符：%1\n不计空白：%2\n段落：%3")
                                   .arg(chars)
                                   .arg(text.size())
                                   .arg(paragraphs));
    });
    if (auto *command = commands.value(QStringLiteral("字体和字号")))
      tools->addAction(command);
    auto *codeMenu = tools->addMenu("代码块");
    if (auto *command = commands.value(QStringLiteral("代码块")))
      codeMenu->addAction(command);
    codeMenu->addActions(code->actions());
}

void Office::buildViewAndStatus(QVBoxLayout *layout, QMenu *view, QMenu *help,
                                QToolBar *format, QToolBar *extra,
                                QToolBar *zoom, QToolButton *mode) {
    status->setFrameStyle(QFrame::Panel | QFrame::Sunken);
    layout->addWidget(status);
    status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    navAction = view->addAction("导航窗格");
    navAction->setCheckable(true);
    navAction->setChecked(preferences().value(PreferenceKey::kNavigation, PreferenceDefault::kNavigation).toBool());
    connect(navAction, &QAction::toggled, this, [this](bool on) {
      preferences().setValue(PreferenceKey::kNavigation, on);
      if (navigation)
        navigation(on);
    });
    view->addAction(QStringLiteral("Markdown 预览字体…"), this, [this] {
      if (openPreviewFontOptions)
        openPreviewFontOptions();
    });
    view->addAction(QStringLiteral("源码模式字体…"), this, [this] {
      if (openSourceFontOptions)
        openSourceFontOptions();
    });
    if (systemStyleName().isEmpty())
      systemStyleName() = QApplication::style()->objectName();
    auto *styleMenu = view->addMenu("界面样式");
    auto *styleGroup = new QActionGroup(styleMenu);
    styleGroup->setExclusive(true);
    const QString currentStyle = preferences().value(PreferenceKey::kStyle, PreferenceDefault::kStyle).toString();
    auto addStyleAction = [&](const QString &label, const QString &key) {
      auto *a = styleMenu->addAction(label);
      a->setCheckable(true);
      a->setChecked(currentStyle.compare(key, Qt::CaseInsensitive) == 0);
      styleGroup->addAction(a);
      connect(a, &QAction::triggered, this, [this, key] {
        applyInterfaceStyle(key);
        matchMenuBarToToolbar();
      });
    };
    addStyleAction("跟随系统（" + systemStyleName() + "）", "");
    styleMenu->addSeparator();
    for (const QString &key : QStyleFactory::keys()) {
      QString label = key;
      if (key.compare("Fusion", Qt::CaseInsensitive) == 0)
        label = "Fusion（紧凑，默认）";
      addStyleAction(label, key);
    }
    auto *marginMenu = view->addMenu("左右留白");
    auto *marginGroup = new QActionGroup(marginMenu);
    marginGroup->setExclusive(true);
    const int currentMargin = preferences().value(PreferenceKey::kEditorMarginPreset, PreferenceDefault::kEditorMarginPreset).toInt();
    const QStringList marginLabels = {"紧凑（铺满）", "适中", "宽松"};
    for (int i = 0; i < marginLabels.size(); ++i) {
      auto *a = marginMenu->addAction(marginLabels[i]);
      a->setCheckable(true);
      a->setChecked(currentMargin == i);
      marginGroup->addAction(a);
      connect(a, &QAction::triggered, this, [this, i] {
        if (setMarginPreset)
          setMarginPreset(i);
      });
    }
    marginMenu->addSeparator();
    marginMenu->addAction("自定义档位…", this, [this] {
      if (editMarginPresets)
        editMarginPresets();
    });
    auto *fitImages = view->addAction("缩小超大图片");
    fitImages->setCheckable(true);
    fitImages->setChecked(preferences().value(PreferenceKey::kFitLargeImages, PreferenceDefault::kFitLargeImages).toBool());
    connect(fitImages, &QAction::toggled, this, [this](bool on) {
      if (setFitLargeImages)
        setFitLargeImages(on);
    });
    auto *copyPasted = view->addAction(
        QStringLiteral("粘贴时保存内嵌图片到素材目录（不联网，最多 %1 张）")
            .arg(kMaxEmbeddedDataImagesPerPaste));
    copyPasted->setCheckable(true);
    copyPasted->setChecked(preferences().value(PreferenceKey::kCopyPastedImages, PreferenceDefault::kCopyPastedImages).toBool());
    connect(copyPasted, &QAction::toggled, this, [](bool on) {
      preferences().setValue(PreferenceKey::kCopyPastedImages, on);
      preferences().sync();
    });
    auto *blink = view->addAction("光标闪烁");
    blink->setCheckable(true);
    blink->setChecked(preferences().value(PreferenceKey::kCursorBlink, PreferenceDefault::kCursorBlink).toBool());
    connect(blink, &QAction::toggled, this, [this](bool on) {
      if (cursorBlink)
        cursorBlink(on);
    });
    auto *block = view->addAction("实心块光标");
    block->setCheckable(true);
    block->setChecked(preferences().value(PreferenceKey::kBlockCursor, PreferenceDefault::kBlockCursor).toBool());
    connect(block, &QAction::toggled, this, [this](bool on) {
      if (blockCursor)
        blockCursor(on);
    });
    auto *bars = view->addMenu("工具栏");
    for (auto *bar : {standard, format, extra, zoom}) {
      auto *a = bars->addAction(bar->windowTitle());
      a->setCheckable(true);
      auto key =
          QString(PreferenceKey::kToolbarPrefix) + bar->windowTitle();
      a->setChecked(
          preferences().value(key, PreferenceDefault::kToolbarVisible).toBool());
      bar->setVisible(a->isChecked());
      visibilityChecks[bar] = a;
      connect(a, &QAction::toggled, this, [bar, key](bool on) {
        bar->setVisible(on);
        preferences().setValue(key, on);
      });
      connect(bar, &QToolBar::visibilityChanged, this, [this, bar] {
        if (auto *check = visibilityChecks.value(bar)) {
          QSignalBlocker block(check);
          check->setChecked(!bar->isHidden());
        }
      });
    }
    auto *raw = view->addAction("源码", QKeySequence("Ctrl+Alt+M"),
                                mode, &QToolButton::click);
    raw->setCheckable(true);
    connect(mode, &QToolButton::toggled, raw, &QAction::setChecked);
    view->addSeparator();
    view->addAction("恢复默认布局", this, [this] {
      if (resetLayout)
        resetLayout();
    });
    // The source-mode menu/toolbar state is applied by the Editor
    // through updateSourceModeActions() whenever the mode switches
    // (button click or programmatic setSourceMode alike).
    help->addAction("快捷键", this, [this] {
      QMessageBox::information(
          this, "Guidance",
          "新建活页本：Ctrl+N\n新建文档：Ctrl+Alt+N\n加粗/斜体/下划线："
          "Ctrl+B / Ctrl+I / Ctrl+U\n对齐：Ctrl+L / Ctrl+E / Ctrl+R / "
          "Ctrl+J\n行距：Ctrl+1 / Ctrl+5 / Ctrl+2\n缩进：Ctrl+M / "
          "Ctrl+Shift+M\n字体：Ctrl+D\n复制/粘贴格式：Ctrl+Shift+C / "
          "Ctrl+Shift+V\n标题 1-3：Ctrl+Alt+1/2/3\n正文：Ctrl+Shift+N\n"
          "代码块：Ctrl+Alt+C\n退出代码块：Ctrl+Enter\n编辑图片：双击图片\n"
          "缩放：Ctrl+滚轮\n恢复缩放：Ctrl+0\n切换源码：Ctrl+Alt+M");
    });
}
